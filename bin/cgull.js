#!/usr/bin/env node
// The cgull CLI: builds a C project into a Cloudflare Worker.

import { spawnSync } from "node:child_process";
import fs from "node:fs";
import path from "node:path";
import { pathToFileURL } from "node:url";

import { build, CgullError, die, PKG, projectRoot, RUNTIME, setup, sh, VERSION } from "../lib/build.js";
import { localBindings, localVars } from "../lib/local.js";

const USAGE = `cgull ${VERSION}: Cloudflare Workers in C

Usage:
  cgull new <dir>            Make a new project (or: npm create cgull <dir>)
  cgull build [--debug]      Compile src/**/*.c to build/ (app.wasm + worker.js)
  cgull build --native       Compile a native CGI binary, build/app
  cgull run [options] <path>
                             Build, then run one request and print the response
  cgull run --cron <schedule>
                             Build, then run the cron handler for schedule
      -X, --method <method>    GET by default (POST with -d)
      -H, --header 'Name: v'   Add a request header (repeatable)
      -d, --data <body>        Request body (@file reads a file), sent as a
                               form unless -H gives a Content-Type
      -e, --env NAME=value     Set a Worker var (repeatable)
      -i, --include            Print the status and headers too
      --native                 Run build/app instead of the wasm
      --cron <schedule>        Fire a cron trigger instead of sending a request
  cgull dev [args]           cf dev
  cgull deploy [args]        cf deploy
  cgull setup                Download wasi-sdk if it isn't there yet

Compiler flags can go in package.json: "cgull": { "cflags": [...], "ldflags": [...] }.
wasi-sdk is looked for in $WASI_SDK_PATH, then ~/.cache/wasi-sdk.
`;

// --- Running one request ---------------------------------------------------

function parseRunArgs(args) {
	const opts = { method: null, headers: [], data: null, env: {}, include: false, native: false, debug: false, cron: null };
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
		else if (a === "--cron") opts.cron = next();
		else if (a.startsWith("-")) die(`unknown option ${a}`);
		else target = a;
	}
	if (opts.cron != null) {
		if (target) die("run takes a path or --cron, not both");
		return opts;
	}
	if (!target) die("run needs a path, e.g. cgull run /hello");
	opts.url = new URL(target, "http://localhost:5173/").href;
	if (opts.data?.startsWith("@")) opts.data = fs.readFileSync(opts.data.slice(1));
	opts.method ??= opts.data == null ? "GET" : "POST";
	return opts;
}

async function run(args) {
	const opts = parseRunArgs(args);
	const built = await build({ debug: opts.debug, native: opts.native });
	if (opts.cron != null) return runCron(built, opts);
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
		response = await runNative(built, request, { ...(await localVars(projectRoot())), ...opts.env });
	} else {
		const { runCgi } = await import(pathToFileURL(path.join(path.dirname(built), "shim.js")));
		const module = new WebAssembly.Module(fs.readFileSync(built));
		const usesBindings = WebAssembly.Module.imports(module).some((i) => i.module === "cgull" && i.name === "call");
		const root = projectRoot();
		const vars = await localVars(root);
		const platform = usesBindings ? await localBindings(root) : null;
		try {
			response = await runCgi(module, request, { ...vars, ...platform?.env, ...opts.env });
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

// The native binary through the same CGI plumbing, so both behave alike.
// --cron: what a cron trigger would do, with the same variables and local
// bindings as a request. The handler's output is printed as it is logged.
async function runCron(built, opts) {
	const root = projectRoot();
	const vars = { ...(await localVars(root)), ...opts.env };
	if (opts.native) {
		const time = String(Math.floor(Date.now() / 1000));
		const env = { PATH: process.env.PATH, ...vars, CGULL_CRON: opts.cron, CGULL_CRON_TIME: time };
		const r = spawnSync(built, [], { env, stdio: "inherit" });
		if (r.status !== 0) die(`build/app exited with ${r.status ?? r.signal}`);
		return;
	}
	const { runScheduled } = await import(pathToFileURL(path.join(path.dirname(built), "shim.js")));
	const module = new WebAssembly.Module(fs.readFileSync(built));
	const usesBindings = WebAssembly.Module.imports(module).some((i) => i.module === "cgull" && i.name === "call");
	const platform = usesBindings ? await localBindings(root) : null;
	try {
		await runScheduled(module, { cron: opts.cron, scheduledTime: Date.now() }, { ...vars, ...platform?.env, ...opts.env });
	} catch (e) {
		die(e.message.replace(/^cgull: /, ""));
	} finally {
		await platform?.dispose();
	}
}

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
  npm run dev               # cf dev
  npm run deploy`);
}

// --- Main ------------------------------------------------------------------

function cf(cmd, args) {
	const root = projectRoot();
	const local = path.join(root, "node_modules", ".bin", "cf");
	const r = spawnSync(fs.existsSync(local) ? local : "cf", [cmd, ...args], { cwd: root, stdio: "inherit" });
	if (r.error) die(`couldn't run cf: ${r.error.message}`);
	process.exitCode = r.status ?? 1;
}

const [cmd, ...args] = process.argv.slice(2);
try {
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
		cf(cmd, args);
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
} catch (e) {
	if (!(e instanceof CgullError)) throw e;
	console.error(`cgull: ${e.message}`);
	process.exit(1);
}
