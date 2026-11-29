#!/usr/bin/env node
// The cgull CLI: builds a C project into a Cloudflare Worker.

import { spawnSync } from "node:child_process";
import { createHash } from "node:crypto";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import { createRequire } from "node:module";
import { fileURLToPath, pathToFileURL } from "node:url";

const PKG = path.resolve(path.dirname(fileURLToPath(import.meta.url)), "..");
const RUNTIME = path.join(PKG, "runtime");
const VERSION = JSON.parse(fs.readFileSync(path.join(PKG, "package.json"), "utf8")).version;

const USAGE = `cgull ${VERSION}: Cloudflare Workers in C

Usage:
  cgull new <dir>            Make a new project (or: npm create cgull <dir>)
  cgull build [--debug]      Compile src/**/*.c to build/ (app.wasm + worker.js)
  cgull build --native       Compile a native CGI binary, build/app
  cgull run [options] <path>
                             Build, then run one request and print the response
      -X, --method <method>    GET by default (POST with -d)
      -H, --header 'Name: v'   Add a request header (repeatable)
      -d, --data <body>        Request body (@file reads a file), sent as a
                               form unless -H gives a Content-Type
      -e, --env NAME=value     Set a Worker var (repeatable)
      -i, --include            Print the status and headers too
      --native                 Run build/app instead of the wasm
  cgull dev [args]           wrangler dev
  cgull deploy [args]        wrangler deploy
  cgull setup                Download wasi-sdk if it isn't there yet

Compiler flags can go in package.json: "cgull": { "cflags": [...], "ldflags": [...] }.
wasi-sdk is looked for in $WASI_SDK_PATH, then ~/.cache/wasi-sdk.
`;

function die(msg) {
	console.error(`cgull: ${msg}`);
	process.exit(1);
}

function sh(cmd, args, opts = {}) {
	const r = spawnSync(cmd, args, { stdio: "inherit", ...opts });
	if (r.error) die(`couldn't run ${cmd}: ${r.error.message}`);
	if (r.status !== 0) process.exit(r.status ?? 1);
	return r;
}

// --- wasi-sdk --------------------------------------------------------------

const WASI_SDK_VERSION = "33";
const WASI_SDK_SHA256 = {
	"x86_64-linux": "0ba8b5bfaeb2adf3f29bab5841d76cf5318ab8e1642ea195f88baba1abd47bce",
	"arm64-linux": "4f98ee738c7abb45c81a94d1461fc53cc569d1cd01498951c8184d841a027844",
	"x86_64-macos": "18f3f201ba9734e6a4455b0b6410690395a55e9ffa9f6f5066f66083a94b93b3",
	"arm64-macos": "85c997a2665ead91673b5bb88b7d0df3fc8900df3bfa244f720d478187bbdc78",
};

function sdkPlatform() {
	const arch = { x64: "x86_64", arm64: "arm64" }[process.arch];
	const plat = { linux: "linux", darwin: "macos" }[process.platform];
	if (!arch || !plat) die(`no wasi-sdk build for ${process.platform}/${process.arch}`);
	return `${arch}-${plat}`;
}

function sdkCacheDir() {
	const cache = process.env.XDG_CACHE_HOME || path.join(os.homedir(), ".cache");
	return path.join(cache, "wasi-sdk", `wasi-sdk-${WASI_SDK_VERSION}.0-${sdkPlatform()}`);
}

function findWasiSdk() {
	const candidates = [process.env.WASI_SDK_PATH, sdkCacheDir(), "/opt/wasi-sdk"];
	return candidates.find((dir) => dir && fs.existsSync(path.join(dir, "bin", "clang")));
}

async function setup() {
	const found = findWasiSdk();
	if (found) return found;
	const dir = sdkCacheDir();
	const name = path.basename(dir);
	const url = `https://github.com/WebAssembly/wasi-sdk/releases/download/wasi-sdk-${WASI_SDK_VERSION}/${name}.tar.gz`;
	console.error(`cgull: downloading wasi-sdk ${WASI_SDK_VERSION} (about 120 MB, once)`);
	const res = await fetch(url);
	if (!res.ok) die(`download failed: ${res.status} ${url}`);
	const data = Buffer.from(await res.arrayBuffer());
	const sum = createHash("sha256").update(data).digest("hex");
	if (sum !== WASI_SDK_SHA256[sdkPlatform()]) die(`checksum mismatch for ${url}`);
	fs.mkdirSync(path.dirname(dir), { recursive: true });
	const tmp = fs.mkdtempSync(path.join(path.dirname(dir), "download."));
	try {
		fs.writeFileSync(path.join(tmp, "sdk.tar.gz"), data);
		sh("tar", ["xzf", "sdk.tar.gz"], { cwd: tmp });
		fs.renameSync(path.join(tmp, name), dir);
	} finally {
		fs.rmSync(tmp, { recursive: true, force: true });
	}
	console.error(`cgull: wasi-sdk is in ${dir}`);
	return dir;
}

// --- Building --------------------------------------------------------------

function projectRoot() {
	let dir = process.cwd();
	while (!fs.existsSync(path.join(dir, "package.json")) || !fs.existsSync(path.join(dir, "src"))) {
		const up = path.dirname(dir);
		if (up === dir) die("no project here (looked for package.json and src/)");
		dir = up;
	}
	return dir;
}

function sources(dir) {
	return fs
		.readdirSync(dir, { recursive: true })
		.filter((f) => f.endsWith(".c"))
		.sort()
		.map((f) => path.join(dir, f));
}

function projectFlags(root) {
	const pkg = JSON.parse(fs.readFileSync(path.join(root, "package.json"), "utf8"));
	const cfg = pkg.cgull ?? {};
	return { cflags: cfg.cflags ?? [], ldflags: cfg.ldflags ?? [] };
}

const WORKER_JS = `// Generated by cgull. Don't edit; it's rebuilt on every build.
import app from "./app.wasm";
import { runCgi } from "./shim.js";

export default {
	fetch(request, env) {
		return runCgi(app, request, env);
	},
};
`;

async function build({ debug = false, native = false } = {}) {
	const root = projectRoot();
	const src = path.join(root, "src");
	const out = path.join(root, "build");
	const files = sources(src);
	if (!files.length) die("no .c files in src/");
	fs.mkdirSync(out, { recursive: true });

	const { cflags, ldflags } = projectFlags(root);
	const common = [
		"-std=c17",
		"-Wall",
		"-Wextra",
		"-Wno-unused-parameter",
		`-DCGULL_VERSION="${VERSION}"`,
		`-I${RUNTIME}`,
		`-I${src}`,
		...(debug ? ["-O0", "-g"] : ["-O2"]),
		...cflags,
		...files,
		path.join(RUNTIME, "cgull.c"),
	];

	if (native) {
		const cc = process.env.CC || "cc";
		sh(cc, [...common, "-o", path.join(out, "app"), ...ldflags]);
		return path.join(out, "app");
	}

	const sdk = await setup();
	sh(path.join(sdk, "bin", "clang"), [
		"--target=wasm32-wasip1",
		...common,
		"-o",
		path.join(out, "app.wasm"),
		...(debug ? [] : ["-Wl,--strip-all"]),
		...ldflags,
	]);
	fs.copyFileSync(path.join(RUNTIME, "shim.js"), path.join(out, "shim.js"));
	fs.writeFileSync(path.join(out, "worker.js"), WORKER_JS);
	return path.join(out, "app.wasm");
}

// --- Running one request ---------------------------------------------------

function parseRunArgs(args) {
	const opts = { method: null, headers: [], data: null, env: {}, include: false, native: false, debug: false };
	let target = null;
	for (let i = 0; i < args.length; i++) {
		const a = args[i];
		const next = () => args[++i] ?? die(`${a} needs a value`);
		if (a === "-X" || a === "--method") opts.method = next().toUpperCase();
		else if (a === "-H" || a === "--header") opts.headers.push(next());
		else if (a === "-d" || a === "--data") opts.data = next();
		else if (a === "-e" || a === "--env") {
			const [k, ...v] = next().split("=");
			opts.env[k] = v.join("=");
		} else if (a === "-i" || a === "--include") opts.include = true;
		else if (a === "--native") opts.native = true;
		else if (a === "--debug") opts.debug = true;
		else if (a.startsWith("-")) die(`unknown option ${a}`);
		else target = a;
	}
	if (!target) die("run needs a path, e.g. cgull run /hello");
	opts.url = new URL(target, "http://localhost:8787/").href;
	if (opts.data?.startsWith("@")) opts.data = fs.readFileSync(opts.data.slice(1));
	opts.method ??= opts.data == null ? "GET" : "POST";
	return opts;
}

async function run(args) {
	const opts = parseRunArgs(args);
	const built = await build({ debug: opts.debug, native: opts.native });
	const headers = new Headers(
		opts.headers.map((h) => {
			const i = h.indexOf(":");
			if (i < 0) die(`bad header ${h}`);
			return [h.slice(0, i).trim(), h.slice(i + 1).trim()];
		}),
	);
	// As with curl -d, a body is a form unless it says otherwise.
	if (opts.data != null && !headers.has("content-type"))
		headers.set("content-type", "application/x-www-form-urlencoded");
	const request = new Request(opts.url, { method: opts.method, headers, body: opts.data });

	let response;
	if (opts.native) {
		response = await runNative(built, request, opts.env);
	} else {
		const { runCgi } = await import(pathToFileURL(path.join(path.dirname(built), "shim.js")));
		const module = new WebAssembly.Module(fs.readFileSync(built));
		const usesBindings = WebAssembly.Module.imports(module).some((i) => i.module === "cgull" && i.name === "call");
		const platform = usesBindings ? await localBindings() : null;
		try {
			response = await runCgi(module, request, { ...platform?.env, ...opts.env });
			response = new Response(await response.arrayBuffer(), response);
		} finally {
			await platform?.dispose();
		}
	}

	if (opts.include) {
		console.log(`HTTP ${response.status} ${response.statusText}`);
		for (const [k, v] of response.headers) console.log(`${k}: ${v}`);
		console.log();
	}
	process.stdout.write(Buffer.from(await response.arrayBuffer()));
}

// The bindings in wrangler.jsonc, as `wrangler dev` has them: local KV, D1
// and so on, kept in .wrangler/state, so cgull run and cgull dev see the
// same data. Comes with the vars too.
async function localBindings() {
	const root = projectRoot();
	let wrangler;
	try {
		const require = createRequire(path.join(root, "package.json"));
		wrangler = await import(pathToFileURL(require.resolve("wrangler")));
	} catch {
		die("this program uses bindings, and cgull run needs the project's wrangler for them (npm install)");
	}
	const configPath = ["wrangler.jsonc", "wrangler.json", "wrangler.toml"]
		.map((f) => path.join(root, f))
		.find((f) => fs.existsSync(f));
	return wrangler.getPlatformProxy({ configPath, persist: true });
}

// The native binary through the same CGI plumbing, so both behave alike.
async function runNative(bin, request, vars) {
	const shim = await import(pathToFileURL(path.join(RUNTIME, "shim.js")));
	const body = Buffer.from(await request.arrayBuffer());
	const env = { PATH: process.env.PATH, ...vars, ...shim.cgiEnv(request, body.length) };
	const r = spawnSync(bin, [], { input: body, env, maxBuffer: 1 << 30 });
	if (r.stderr.length) console.error(r.stderr.toString().trimEnd());
	if (r.status !== 0) die(`build/app exited with ${r.status ?? r.signal}`);
	return shim.parseResponse(new Uint8Array(r.stdout));
}

// --- New project -----------------------------------------------------------

function newProject(dir) {
	if (!dir) die("new needs a directory, e.g. npm create cgull my-app");
	const dest = path.resolve(dir);
	if (fs.existsSync(dest) && fs.readdirSync(dest).length) die(`${dir} isn't empty`);
	const name = path.basename(dest).toLowerCase().replace(/[^a-z0-9-]+/g, "-");
	// Until cgull is on npm, point at this checkout.
	const inNodeModules = PKG.split(path.sep).includes("node_modules");
	const dep = inNodeModules ? `^${VERSION}` : `file:${PKG}`;
	const vars = { NAME: name, CGULL_DEP: dep, DATE: new Date().toISOString().slice(0, 10) };

	const template = path.join(PKG, "template");
	for (const rel of fs.readdirSync(template, { recursive: true })) {
		const from = path.join(template, rel);
		const to = path.join(dest, rel.replace(/^_/, ".").replace(/\/_/g, "/."));
		if (fs.statSync(from).isDirectory()) {
			fs.mkdirSync(to, { recursive: true });
			continue;
		}
		const text = fs.readFileSync(from, "utf8").replace(/\{\{(\w+)\}\}/g, (_, k) => vars[k]);
		fs.mkdirSync(path.dirname(to), { recursive: true });
		fs.writeFileSync(to, text);
	}
	console.log(`Made ${dir}. Next:

  cd ${dir}
  npm install
  npx cgull run -i /      # one request, no server
  npm run dev               # http://localhost:8787
  npm run deploy`);
}

// --- Main ------------------------------------------------------------------

function wrangler(cmd, args) {
	const root = projectRoot();
	const local = path.join(root, "node_modules", ".bin", "wrangler");
	const bin = fs.existsSync(local) ? local : "wrangler";
	sh(bin, [cmd, ...args], { cwd: root });
}

const [cmd, ...args] = process.argv.slice(2);
switch (cmd) {
	case "new":
		newProject(args[0]);
		break;
	case "build": {
		const built = await build({ debug: args.includes("--debug"), native: args.includes("--native") });
		console.error(`cgull: built ${path.relative(process.cwd(), built)}`);
		break;
	}
	case "run":
		await run(args);
		break;
	case "dev":
	case "deploy":
		wrangler(cmd, args);
		break;
	case "setup":
		console.log(await setup());
		break;
	case undefined:
	case "-h":
	case "--help":
	case "help":
		process.stdout.write(USAGE);
		break;
	case "-v":
	case "--version":
		console.log(VERSION);
		break;
	default:
		die(`unknown command ${cmd}; try cgull --help`);
}
