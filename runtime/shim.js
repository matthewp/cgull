// The cgull shim: runs a WASI (preview1) module as a CGI script. Each
// request gets a fresh instance, with the request as environment variables
// and stdin; the response is parsed from stdout. Only the few WASI calls a
// CGI program needs are real; anything else the module imports answers
// ENOSYS.

const ESUCCESS = 0;
const EBADF = 8;
const ENOSYS = 52;
const ESPIPE = 70;

class Exit {
	constructor(code) {
		this.code = code;
	}
}

const encoder = new TextEncoder();
const decoder = new TextDecoder();

// Worker vars and secrets are strings; bindings (KV, D1, ...) are not.
export function stringVars(env = {}) {
	return Object.fromEntries(Object.entries(env).filter(([, v]) => typeof v === "string"));
}

export async function runCgi(module, request, vars = {}) {
	const body = new Uint8Array(await request.arrayBuffer());
	const env = { ...vars, ...cgiEnv(request, body.length) };
	let result;
	try {
		result = await run(module, env, body);
	} catch (e) {
		// A trap: abort(), a failed assert(), a bad memory access.
		console.error(`cgull: the program crashed: ${e}`);
		return new Response("Internal Server Error\n", { status: 500 });
	}
	const { stdout, stderr, code } = result;
	if (stderr.length) console.log(new TextDecoder().decode(stderr).trimEnd());
	if (code !== 0) {
		console.error(`cgull: the program exited with status ${code}`);
		return new Response("Internal Server Error\n", { status: 500 });
	}
	return parseResponse(stdout);
}

function decodePath(path) {
	try {
		return decodeURIComponent(path);
	} catch {
		return path;
	}
}

export function cgiEnv(request, contentLength) {
	const url = new URL(request.url);
	const env = {
		GATEWAY_INTERFACE: "CGI/1.1",
		SERVER_PROTOCOL: "HTTP/1.1",
		SERVER_SOFTWARE: "cgull",
		SERVER_NAME: url.hostname,
		SERVER_PORT: url.port || (url.protocol === "https:" ? "443" : "80"),
		REQUEST_METHOD: request.method,
		REQUEST_URI: url.pathname + url.search,
		SCRIPT_NAME: "",
		PATH_INFO: decodePath(url.pathname),
		QUERY_STRING: url.search.slice(1),
		REMOTE_ADDR: request.headers.get("cf-connecting-ip") ?? "",
		HTTPS: url.protocol === "https:" ? "on" : "off",
	};
	if (contentLength) env.CONTENT_LENGTH = String(contentLength);
	for (const [name, value] of request.headers) {
		const key = name.toUpperCase().replaceAll("-", "_");
		if (key === "CONTENT_TYPE") env.CONTENT_TYPE = value;
		else if (key !== "CONTENT_LENGTH") env["HTTP_" + key] = value;
	}
	return env;
}

async function run(module, env, stdin) {
	const environ = Object.entries(env).map(([k, v]) => encoder.encode(`${k}=${v}\0`));
	const out = { 1: [], 2: [] };
	let stdinPos = 0;
	let memory;
	const view = () => new DataView(memory.buffer);
	const bytes = () => new Uint8Array(memory.buffer);

	const wasi = {
		environ_sizes_get(countPtr, sizePtr) {
			view().setUint32(countPtr, environ.length, true);
			view().setUint32(sizePtr, environ.reduce((n, e) => n + e.length, 0), true);
			return ESUCCESS;
		},
		environ_get(ptrsPtr, bufPtr) {
			for (const [i, e] of environ.entries()) {
				view().setUint32(ptrsPtr + i * 4, bufPtr, true);
				bytes().set(e, bufPtr);
				bufPtr += e.length;
			}
			return ESUCCESS;
		},
		args_sizes_get(countPtr, sizePtr) {
			view().setUint32(countPtr, 0, true);
			view().setUint32(sizePtr, 0, true);
			return ESUCCESS;
		},
		args_get() {
			return ESUCCESS;
		},
		fd_write(fd, iovs, iovsLen, nwrittenPtr) {
			if (!out[fd]) return EBADF;
			let n = 0;
			for (let i = 0; i < iovsLen; i++) {
				const ptr = view().getUint32(iovs + i * 8, true);
				const len = view().getUint32(iovs + i * 8 + 4, true);
				out[fd].push(bytes().slice(ptr, ptr + len));
				n += len;
			}
			view().setUint32(nwrittenPtr, n, true);
			return ESUCCESS;
		},
		fd_read(fd, iovs, iovsLen, nreadPtr) {
			if (fd !== 0) return EBADF;
			let n = 0;
			for (let i = 0; i < iovsLen && stdinPos < stdin.length; i++) {
				const ptr = view().getUint32(iovs + i * 8, true);
				const len = view().getUint32(iovs + i * 8 + 4, true);
				const chunk = stdin.subarray(stdinPos, stdinPos + len);
				bytes().set(chunk, ptr);
				stdinPos += chunk.length;
				n += chunk.length;
			}
			view().setUint32(nreadPtr, n, true);
			return ESUCCESS;
		},
		fd_fdstat_get(fd, statPtr) {
			if (fd > 2) return EBADF;
			// A character device with every right; libc only checks the type.
			bytes().fill(0, statPtr, statPtr + 24);
			view().setUint8(statPtr, 2);
			view().setBigUint64(statPtr + 8, 0xffffffffffffffffn, true);
			view().setBigUint64(statPtr + 16, 0xffffffffffffffffn, true);
			return ESUCCESS;
		},
		fd_seek() {
			return ESPIPE;
		},
		fd_close() {
			return ESUCCESS;
		},
		fd_prestat_get() {
			return EBADF; // no preopened directories
		},
		clock_time_get(_id, _precision, timePtr) {
			view().setBigUint64(timePtr, BigInt(Date.now()) * 1000000n, true);
			return ESUCCESS;
		},
		random_get(ptr, len) {
			crypto.getRandomValues(bytes().subarray(ptr, ptr + len));
			return ESUCCESS;
		},
		proc_exit(code) {
			throw new Exit(code);
		},
	};

	// cg_fetch: see "Outgoing requests" in cgull.c.
	const fetched = [];
	const cgull = {
		fetch: async (headPtr, headLen, bodyPtr, bodyLen) => {
			const [method, url, ...lines] = decoder.decode(bytes().slice(headPtr, headPtr + headLen)).split("\n");
			const headers = new Headers();
			for (const line of lines) {
				const colon = line.indexOf(":");
				if (colon > 0) headers.append(line.slice(0, colon).trim(), line.slice(colon + 1).trim());
			}
			const body = bodyLen ? bytes().slice(bodyPtr, bodyPtr + bodyLen) : undefined;
			const got = { status: 0, headers: null, body: null, error: null };
			try {
				const res = await fetch(url, { method, headers, body });
				got.status = res.status;
				got.headers = res.headers;
				got.body = new Uint8Array(await res.arrayBuffer());
			} catch (e) {
				got.error = encoder.encode(String(e?.message ?? e));
			}
			fetched.push(got);
			return fetched.length - 1;
		},
		fetch_info(id, what, namePtr, nameLen, buf, cap) {
			const got = fetched[id];
			if (!got) return -1;
			if (what === 0) return got.status;
			let piece = what === 1 ? got.body : what === 3 ? got.error : null;
			if (what === 2) {
				const value = got.headers?.get(decoder.decode(bytes().slice(namePtr, namePtr + nameLen)));
				piece = value == null ? null : encoder.encode(value);
			}
			if (!piece) return -1;
			if (cap) bytes().set(piece.subarray(0, Math.min(cap, piece.length)), buf);
			return piece.length;
		},
	};

	const imports = {};
	let suspends = false;
	for (const imp of WebAssembly.Module.imports(module)) {
		if (imp.kind !== "function") continue;
		const ns = (imports[imp.module] ??= {});
		if (imp.module === "wasi_snapshot_preview1" && wasi[imp.name]) {
			ns[imp.name] = wasi[imp.name];
		} else if (imp.module === "cgull" && cgull[imp.name]) {
			if (imp.name === "fetch") {
				if (typeof WebAssembly.Suspending !== "function")
					throw new Error("cg_fetch needs JavaScript Promise Integration (Workers, or Node.js 24 or later)");
				ns.fetch = new WebAssembly.Suspending(cgull.fetch);
				suspends = true;
			} else {
				ns[imp.name] = cgull[imp.name];
			}
		} else {
			ns[imp.name] = () => ENOSYS;
		}
	}

	const instance = new WebAssembly.Instance(module, imports);
	memory = instance.exports.memory;
	let code = 0;
	try {
		// A program that can suspend has to be started as a promise.
		if (suspends) await WebAssembly.promising(instance.exports._start)();
		else instance.exports._start();
	} catch (e) {
		if (!(e instanceof Exit)) throw e;
		code = e.code;
	}
	return { stdout: concat(out[1]), stderr: concat(out[2]), code };
}

function concat(chunks) {
	const all = new Uint8Array(chunks.reduce((n, c) => n + c.length, 0));
	let pos = 0;
	for (const c of chunks) {
		all.set(c, pos);
		pos += c.length;
	}
	return all;
}

// Splits CGI output into headers and body. A "Status:" header sets the
// status; a Location with no Status is a redirect.
export function parseResponse(stdout) {
	let end = -1;
	let sep = 0;
	for (let i = 0; i < stdout.length; i++) {
		if (stdout[i] !== 10) continue;
		if (stdout[i + 1] === 10) { end = i; sep = 2; break; }
		if (stdout[i + 1] === 13 && stdout[i + 2] === 10) { end = i; sep = 3; break; }
	}
	if (end < 0) {
		console.error("cgull: the program wrote no header block");
		return new Response("Internal Server Error\n", { status: 500 });
	}
	const head = new TextDecoder().decode(stdout.subarray(0, end));
	const headers = new Headers();
	let status = 200;
	let statusText = "";
	for (const line of head.split(/\r?\n/)) {
		const colon = line.indexOf(":");
		if (colon < 0) continue;
		const name = line.slice(0, colon).trim();
		const value = line.slice(colon + 1).trim();
		if (name.toLowerCase() === "status") {
			status = parseInt(value, 10);
			statusText = value.replace(/^\d+\s*/, "");
		} else {
			headers.append(name, value);
		}
	}
	if (headers.has("location") && !/^status:/im.test(head)) status = 302;
	const body = stdout.subarray(end + sep);
	const nullBody = status === 204 || status === 304 || status < 200;
	return new Response(nullBody ? null : body, { status, statusText, headers });
}
