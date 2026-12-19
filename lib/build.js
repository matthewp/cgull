// Compiling a cgull project, for the CLI and the Vite plugin.

import { spawnSync } from "node:child_process";
import { createHash } from "node:crypto";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import { fileURLToPath, pathToFileURL } from "node:url";

export const PKG = path.resolve(path.dirname(fileURLToPath(import.meta.url)), "..");
export const RUNTIME = path.join(PKG, "runtime");
export const VERSION = JSON.parse(fs.readFileSync(path.join(PKG, "package.json"), "utf8")).version;

// Errors cgull explains itself: the CLI prints the message, and the Vite
// plugin shows it in the dev server.
export class CgullError extends Error {
	name = "CgullError";
}

export function die(msg) {
	throw new CgullError(msg);
}

export function sh(cmd, args, opts = {}) {
	const r = spawnSync(cmd, args, { stdio: "inherit", ...opts });
	if (r.error) die(`couldn't run ${cmd}: ${r.error.message}`);
	if (r.status !== 0) die(`${path.basename(cmd)} failed`);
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

export async function setup() {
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

// The nearest directory, from start up, with a package.json and a src/.
export function projectRoot(start = process.cwd()) {
	let dir = start;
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

// The Durable Object class cgull writes for each of the project's own.
const objectClass = (name) => `
export class ${name} extends DurableObject {
	fetch(request) {
		return runObject(app, request, this, "${name}");
	}

	alarm(info) {
		return runAlarm(app, this, "${name}", info);
	}
}
`;

// The Durable Object classes declared in cloudflare.config.ts, but for
// CgullRoom, which is always written. cf's config is TypeScript that Node
// can load; if it won't load, the names are picked out of the text.
export async function objectClasses(root) {
	const file = path.join(root, "cloudflare.config.ts");
	if (!fs.existsSync(file)) return [];
	let names;
	try {
		const config = (await import(`${pathToFileURL(file)}?t=${Date.now()}`)).default;
		const exports = config?.worker?.exports ?? {};
		names = Object.entries(exports)
			.filter(([, e]) => e?.type === "durable-object" && (!e.state || e.state === "expecting-transfer"))
			.map(([name]) => name);
	} catch {
		const text = fs.readFileSync(file, "utf8");
		names = [...text.matchAll(/([A-Za-z_$][\w$]*)\s*:\s*exports\.durableObject\(\s*\{(?![^}]*\bstate\s*:\s*"(?:deleted|renamed|transferred)")/g)].map((m) => m[1]);
	}
	return names.filter((n) => n !== "CgullRoom" && /^[A-Za-z_$][\w$]*$/.test(n)).sort();
}

const WORKER_JS = `// Generated by cgull. Don't edit; it's rebuilt on every build.
import { DurableObject } from "cloudflare:workers";
import app from "./app.wasm";
import { inRoom, Room, runAlarm, runCgi, runConnection, runObject, runScheduled, toRoom } from "./shim.js";

export default {
	fetch(request, env) {
		return runCgi(app, request, env);
	},

	// A TCP connection. With a CGULL_ROOM Durable Object, every connection
	// goes to the one instance of it, where they share a room.
	connect(socket, env) {
		return env.CGULL_ROOM ? toRoom(env.CGULL_ROOM, socket) : runConnection(app, socket, env);
	},

	// A cron trigger.
	scheduled(controller, env) {
		return runScheduled(app, controller, env);
	},
};

export class CgullRoom extends DurableObject {
	room = new Room();

	connect(socket) {
		return inRoom(app, socket, this.env, this.room);
	}

	// For requests, which reach the room from outside it.
	who() {
		return this.room.who();
	}

	publish(topic, data) {
		return this.room.publish(topic, data);
	}
}
`;

// Compiles the project at root (by default, the one around the current
// directory). Returns the path of what it built.
export async function build({ root = projectRoot(), debug = false, native = false } = {}) {
	const src = path.join(root, "src");
	const out = path.join(root, "build");
	const files = sources(src);
	if (!files.length) die("no .c files in src/");
	fs.mkdirSync(out, { recursive: true });

	const { cflags, ldflags } = projectFlags(root);
	const common = [
		"-std=c17",
		// Strict C17 hides POSIX and BSD functions such as usleep,
		// nanosleep, getentropy and arc4random; this shows them again.
		"-D_DEFAULT_SOURCE",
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

	// Compile beside the real file, and replace it (and the JS) only if the
	// bytes changed: under `cf dev`, a rewritten build/ restarts the server,
	// whose restart builds again, so an unchanged build must not touch them.
	const sdk = await setup();
	const wasm = path.join(out, "app.wasm");
	const tmp = `${wasm}.${process.pid}.tmp`;
	try {
		sh(path.join(sdk, "bin", "clang"), [
			"--target=wasm32-wasip1",
			...common,
			// The shim reuses instances, resetting the stack pointer between
			// requests (see "Pooling" in shim.js).
			"-Wl,--export=__stack_pointer",
			"-o",
			tmp,
			...(debug ? [] : ["-Wl,--strip-all"]),
			...ldflags,
		]);
		replaceIfChanged(wasm, fs.readFileSync(tmp));
	} finally {
		fs.rmSync(tmp, { force: true });
	}
	replaceIfChanged(path.join(out, "shim.js"), fs.readFileSync(path.join(RUNTIME, "shim.js")));
	const classes = await objectClasses(root);
	replaceIfChanged(path.join(out, "worker.js"), Buffer.from(WORKER_JS + classes.map(objectClass).join("")));
	return wasm;
}

// Writes data to file unless it already holds exactly that; returns
// whether it wrote.
export function replaceIfChanged(file, data) {
	try {
		if (fs.readFileSync(file).equals(data)) return false;
	} catch {}
	fs.writeFileSync(file, data);
	return true;
}
