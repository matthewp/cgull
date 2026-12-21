// The cgull shim: runs a WASI (preview1) module as a CGI script, and as a
// TCP server the way inetd runs one (see "Connections"). Each request gets
// a fresh instance, with the request as environment variables and stdin;
// the response is parsed from stdout. Only the few WASI calls a
// CGI program needs are real; anything else the module imports answers
// ENOSYS.

const ESUCCESS = 0;
const EBADF = 8;
const ENOSYS = 52;
const ENOTSUP = 58;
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

// env is the Worker's env: its strings become environment variables, and
// its bindings (KV, D1, ...) are what cg_kv_*, cg_d1_* and cg_call reach.
export async function runCgi(module, request, workerEnv = {}, object = null) {
	const info = moduleInfo(module);
	const body = new Uint8Array(await request.arrayBuffer());
	const env = { ...stringVars(workerEnv), ...cgiEnv(request, body.length), ...objectVars(object) };
	const ctx = {
		object,
		environ: Object.entries(env).map(([k, v]) => encoder.encode(`${k}=${v}\0`)),
		out: { 1: [], 2: [] },
		stdin: body,
		stdinPos: 0,
		fetched: [],
		results: [],
		bindings: workerEnv,
	};
	let result;
	const slot = acquire(module, info);
	try {
		result = await runOn(slot, ctx);
	} catch (e) {
		// A trap: abort(), a failed assert(), a bad memory access. The
		// instance is thrown away, never pooled.
		console.error(`cgull: the program crashed: ${e}`);
		return new Response("Internal Server Error\n", { status: 500 });
	}
	release(info, slot);
	const { stderr, code } = result;
	if (stderr.length) console.log(new TextDecoder().decode(stderr).trimEnd());
	if (code !== 0) {
		console.error(`cgull: the program exited with status ${code}`);
		return new Response("Internal Server Error\n", { status: 500 });
	}
	const response = parseResponse(result.stdout);
	const serve = response.headers.get("x-cgull-r2-serve");
	return serve ? serveR2(request, response, workerEnv, serve) : response;
}

// A cron trigger: the program runs with CGULL_CRON set to the schedule
// that fired and CGULL_CRON_TIME to when it was due, in Unix seconds, and
// no request. What it prints goes to the logs. A crash or an exit status
// other than 0 throws, so Cloudflare counts the run as failed.
export function runScheduled(module, controller, workerEnv = {}) {
	return runEvent(module, workerEnv, {
		CGULL_CRON: controller.cron ?? "",
		CGULL_CRON_TIME: String(Math.floor((controller.scheduledTime ?? Date.now()) / 1000)),
	});
}

// A run with no request, for cron triggers and alarms: vars say why.
async function runEvent(module, workerEnv, vars, object = null) {
	const info = moduleInfo(module);
	const env = { ...stringVars(workerEnv), ...objectVars(object), ...vars };
	const ctx = {
		object,
		environ: Object.entries(env).map(([k, v]) => encoder.encode(`${k}=${v}\0`)),
		out: { 1: [], 2: [] },
		stdin: new Uint8Array(),
		stdinPos: 0,
		fetched: [],
		results: [],
		bindings: workerEnv,
	};
	let result;
	const slot = acquire(module, info);
	try {
		result = await runOn(slot, ctx);
	} catch (e) {
		throw new Error(`cgull: the program crashed: ${e}`);
	}
	release(info, slot);
	const { stdout, stderr, code } = result;
	if (stdout.length) console.log(decoder.decode(stdout).trimEnd());
	if (stderr.length) console.log(decoder.decode(stderr).trimEnd());
	if (code !== 0) throw new Error(`cgull: the program exited with status ${code}`);
}

// --- Durable Objects -----------------------------------------------------------
//
// cgull build writes a class for each Durable Object in cloudflare.config.ts,
// which hands its requests and alarms to these. The program runs as usual,
// with CGULL_OBJECT naming the class (for cg_object) and CGULL_OBJECT_NAME
// the instance. Its own SQLite database is D1's operation with the binding
// "@self" (CG_SELF), and its alarm the "object.alarm" operations; both use
// the object's state, which the run carries as ctx.object.

export function runObject(module, request, self, className) {
	return runCgi(module, request, self.env, { state: self.ctx, className });
}

export function runAlarm(module, self, className, info) {
	return runEvent(module, self.env, { CGULL_ALARM: String(info?.retryCount ?? 0) },
		{ state: self.ctx, className });
}

function objectVars(object) {
	if (!object) return {};
	const id = object.state.id;
	return { CGULL_OBJECT: object.className, CGULL_OBJECT_NAME: id.name ?? id.toString() };
}

// D1's operation on the object's own database. Its calls are synchronous.
function selfQuery(state, sql, params) {
	const db = state.storage.sql;
	const cursor = db.exec(sql, ...params);
	const rows = [...cursor.raw()];
	const cols = cursor.columnNames;
	const [changes, lastId] = db.exec("SELECT changes(), last_insert_rowid()").raw().next().value;
	return encodeRows(cols, rows, changes, lastId);
}

async function objectOp(object, op, ms) {
	const storage = object.state.storage;
	switch (op) {
		case "object.alarm.set":
			await storage.setAlarm(ms);
			return {};
		case "object.alarm.get":
			return { data: encoder.encode(String((await storage.getAlarm()) ?? 0)) };
		case "object.alarm.delete":
			await storage.deleteAlarm();
			return {};
	}
	throw new Error(`unknown operation ${op}`);
}

// cg_fetch to do://BINDING/name/path: the request goes to the object called
// name, as a request for /path.
function objectRequest(url, init, bindings) {
	const m = /^do:\/\/([^/]+)\/([^/?#]+)([^#]*)$/.exec(url);
	if (!m) throw new Error(`bad Durable Object address ${url}; it's do://BINDING/name/path`);
	const ns = bindings?.[m[1]];
	if (!ns || typeof ns.getByName !== "function")
		throw new Error(`no Durable Object binding named ${m[1]}; is it in cloudflare.config.ts?`);
	const rest = m[3].startsWith("/") ? m[3] : `/${m[3]}`;
	const stub = ns.getByName(decodeURIComponent(m[2]));
	return stub.fetch(new Request(`https://${m[1].toLowerCase()}.object${rest}`, init));
}

// cg_r2_serve: the program set this header instead of writing a body, and
// the object goes straight from R2 into the response. R2 itself handles
// If-None-Match (onlyIf) and Range.
async function serveR2(request, response, workerEnv, spec) {
	const headers = new Headers(response.headers);
	headers.delete("x-cgull-r2-serve");
	const { bucket, key } = JSON.parse(spec);
	const obj = await workerEnv[bucket].get(key, { onlyIf: request.headers, range: request.headers });
	if (!obj) return new Response("Not Found\n", { status: 404, headers: { "Content-Type": "text/plain" } });
	obj.writeHttpMetadata(headers);
	headers.set("ETag", obj.httpEtag);
	headers.set("Accept-Ranges", "bytes");
	if (!("body" in obj) || !obj.body) return new Response(null, { status: 304, headers });
	let status = 200;
	if (obj.range && request.headers.has("range")) {
		const offset = obj.range.offset ?? (obj.range.suffix != null ? obj.size - obj.range.suffix : 0);
		const length = obj.range.length ?? (obj.range.suffix ?? obj.size - offset);
		status = 206;
		headers.set("Content-Range", `bytes ${offset}-${offset + length - 1}/${obj.size}`);
		headers.set("Content-Length", String(length));
	} else {
		headers.set("Content-Length", String(obj.size));
	}
	return new Response(request.method === "HEAD" ? null : obj.body, { status, headers });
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

// One instance of the program and its imports. The imports find the
// current request's state in slot.ctx, so one instance can serve request
// after request when pooled (see acquire), each from a reset memory.
function makeSlot(module, info, { connection = false } = {}) {
	const slot = { ctx: null, memory: null, instance: null };
	const view = () => new DataView(slot.memory.buffer);
	const bytes = () => new Uint8Array(slot.memory.buffer);

	const wasi = {
		environ_sizes_get(countPtr, sizePtr) {
			view().setUint32(countPtr, slot.ctx.environ.length, true);
			view().setUint32(sizePtr, slot.ctx.environ.reduce((n, e) => n + e.length, 0), true);
			return ESUCCESS;
		},
		environ_get(ptrsPtr, bufPtr) {
			for (const [i, e] of slot.ctx.environ.entries()) {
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
			const out = slot.ctx.out;
			if (!out[fd]) return EBADF;
			const conn = slot.ctx.conn;
			let n = 0;
			for (let i = 0; i < iovsLen; i++) {
				const ptr = view().getUint32(iovs + i * 8, true);
				const len = view().getUint32(iovs + i * 8 + 4, true);
				const chunk = bytes().slice(ptr, ptr + len);
				if (conn && fd === 1) conn.send(chunk);
				else if (conn) conn.log(chunk);
				else out[fd].push(chunk);
				n += len;
			}
			view().setUint32(nwrittenPtr, n, true);
			return ESUCCESS;
		},
		fd_read(fd, iovs, iovsLen, nreadPtr) {
			if (fd !== 0) return EBADF;
			const c = slot.ctx;
			let n = 0;
			for (let i = 0; i < iovsLen && c.stdinPos < c.stdin.length; i++) {
				const ptr = view().getUint32(iovs + i * 8, true);
				const len = view().getUint32(iovs + i * 8 + 4, true);
				const chunk = c.stdin.subarray(c.stdinPos, c.stdinPos + len);
				bytes().set(chunk, ptr);
				c.stdinPos += chunk.length;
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
				const init = { method, headers, body };
				const res = url.startsWith("do://")
					? await objectRequest(url, init, slot.ctx.bindings)
					: await fetch(url, init);
				got.status = res.status;
				got.headers = res.headers;
				got.body = new Uint8Array(await res.arrayBuffer());
			} catch (e) {
				got.error = encoder.encode(String(e?.message ?? e));
			}
			slot.ctx.fetched.push(got);
			return slot.ctx.fetched.length - 1;
		},
		fetch_info(id, what, namePtr, nameLen, buf, cap) {
			const got = slot.ctx.fetched[id];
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

	// Bindings: see "Bindings" in cgull.c.
	const done = (r) => slot.ctx.results.push({ state: 0, ...r }) - 1;
	const bindingCall = async (argsPtr, argsLen) => {
		const args = readArgs(bytes().slice(argsPtr, argsPtr + argsLen));
		const text = (i) => decoder.decode(args[i] ?? new Uint8Array());
		const [op, name] = [text(0), text(1)];
		try {
			// A connection's waiting and its room: see "Connections".
			if (op.startsWith("conn.") || op.startsWith("room.")) {
				const conn = slot.ctx.conn;
				if (conn) return done(await connectionOp(conn, op, args, text));
				return done(await requestRoomOp(slot.ctx.bindings, op, args, text));
			}
			// WebCrypto, for cg_sha256 and friends; no binding involved.
			if (op.startsWith("crypto.")) {
				const subtle = crypto.subtle;
				let out;
				if (op === "crypto.sha256") {
					out = await subtle.digest("SHA-256", args[2]);
				} else if (op === "crypto.hmac-sha256") {
					const key = await subtle.importKey("raw", args[2], { name: "HMAC", hash: "SHA-256" }, false, ["sign"]);
					out = await subtle.sign("HMAC", key, args[3]);
				} else if (op === "crypto.pbkdf2-sha256") {
					const key = await subtle.importKey("raw", args[2], "PBKDF2", false, ["deriveBits"]);
					const params = { name: "PBKDF2", hash: "SHA-256", salt: args[3], iterations: Number(text(4)) };
					out = await subtle.deriveBits(params, key, Number(text(5)));
				} else {
					throw new Error(`unknown operation ${op}`);
				}
				return done({ data: new Uint8Array(out) });
			}
			// A Durable Object's own database and alarm: see "Durable Objects".
			if (op.startsWith("object.") || (op === "d1" && name === "@self")) {
				const object = slot.ctx.object;
				if (!object) throw new Error("only a Durable Object has CG_SELF and an alarm");
				if (op === "d1") return done({ data: selfQuery(object.state, text(2), args.slice(3).map(decodeParam)) });
				return done(await objectOp(object, op, Number(text(2))));
			}
			const b = slot.ctx.bindings?.[name];
			if (b == null || typeof b !== "object")
				throw new Error(`no binding named ${name}; is it in cloudflare.config.ts?`);
			switch (op) {
				case "kv.get": {
					const value = await b.get(text(2), "arrayBuffer");
					return value == null ? done({ state: 1 }) : done({ data: new Uint8Array(value) });
				}
				case "kv.put": {
					const ttl = Number(text(4));
					await b.put(text(2), args[3], ttl > 0 ? { expirationTtl: ttl } : undefined);
					return done({});
				}
				case "kv.delete":
					await b.delete(text(2));
					return done({});
				case "kv.list": {
					const limit = Number(text(3));
					const list = await b.list({ prefix: text(2) || undefined, limit: limit > 0 ? limit : undefined });
					const rows = list.keys.map((k) => [k.name, k.expiration ?? null]);
					return done({ data: encodeRows(["name", "expiration"], rows, 0, 0) });
				}
				case "d1": {
					const params = args.slice(3).map(decodeParam);
					const stmt = b.prepare(text(2));
					const res = await (params.length ? stmt.bind(...params) : stmt).all();
					const cols = res.results.length ? Object.keys(res.results[0]) : [];
					const rows = res.results.map((row) => cols.map((c) => row[c]));
					return done({ data: encodeRows(cols, rows, res.meta?.changes ?? 0, res.meta?.last_row_id ?? 0) });
				}
				case "r2.get": {
					const obj = await b.get(text(2));
					return obj == null ? done({ state: 1 }) : done({ data: new Uint8Array(await obj.arrayBuffer()) });
				}
				case "r2.head": {
					const obj = await b.head(text(2));
					return obj == null ? done({ state: 1 }) : done({ data: encodeRows(R2_COLUMNS, [r2Row(obj)], 0, 0) });
				}
				case "r2.put": {
					const type = text(4);
					await b.put(text(2), args[3], type ? { httpMetadata: { contentType: type } } : undefined);
					return done({});
				}
				case "r2.delete":
					await b.delete(text(2));
					return done({});
				case "r2.list": {
					const limit = Number(text(3));
					const list = await b.list({
						prefix: text(2) || undefined,
						limit: limit > 0 ? limit : undefined,
						include: ["httpMetadata"],
					});
					return done({ data: encodeRows(R2_COLUMNS, list.objects.map(r2Row), 0, 0) });
				}
				case "call": {
					const fn = b[text(2)];
					if (typeof fn !== "function") throw new Error(`${name}.${text(2)} is not a function`);
					const out = await fn.apply(b, JSON.parse(text(3) || "[]"));
					return done({ data: encoder.encode(JSON.stringify(out ?? null)) });
				}
				default:
					throw new Error(`unknown operation ${op}`);
			}
		} catch (e) {
			return slot.ctx.results.push({ state: 2, error: encoder.encode(String(e?.message ?? e)) }) - 1;
		}
	};
	cgull.call = bindingCall;
	cgull.result = (id, what, buf, cap) => {
		const r = slot.ctx.results[id];
		if (!r) return -1;
		if (what === 0) return r.state;
		const piece = what === 1 ? r.data : r.error;
		if (!piece) return -1;
		if (cap) bytes().set(piece.subarray(0, Math.min(cap, piece.length)), buf);
		return piece.length;
	};

	// sleep, usleep and nanosleep: the C library asks poll_oneoff to wait
	// on a clock, and the program is put aside, as for cg_fetch, until a
	// timer fires. Waiting costs no CPU time on Workers. Only clock waits
	// are supported; the program has no files or sockets to wait on.
	const pollOneoff = async (inPtr, outPtr, nsubs, neventsPtr) => {
		let wait = 0;
		for (let i = 0; i < nsubs; i++) {
			const sub = inPtr + i * 48;
			if (view().getUint8(sub + 8) !== 0) return ENOTSUP;
			let ns = view().getBigUint64(sub + 24, true);
			if (view().getUint16(sub + 40, true) & 1) {
				// An absolute time: on the clock clock_time_get gives.
				const now = BigInt(Date.now()) * 1000000n;
				ns = ns > now ? ns - now : 0n;
			}
			const ms = Number((ns + 999999n) / 1000000n);
			if (i === 0 || ms < wait) wait = ms;
		}
		// Timers may fire a little early by the clock; sleep must not.
		const until = Date.now() + wait;
		while (Date.now() < until) await new Promise((resolve) => setTimeout(resolve, until - Date.now()));
		// Every clock is reported done: one event each, no error.
		for (let i = 0; i < nsubs; i++) {
			const ev = outPtr + i * 32;
			bytes().fill(0, ev, ev + 32);
			view().setBigUint64(ev, view().getBigUint64(inPtr + i * 48, true), true);
		}
		view().setUint32(neventsPtr, nsubs, true);
		return ESUCCESS;
	};

	// A connection's stdin: waits until some input comes, or the end.
	const readConnection = async (fd, iovs, iovsLen, nreadPtr) => {
		if (fd !== 0) return EBADF;
		const conn = slot.ctx.conn;
		await conn.input();
		let n = 0;
		for (let i = 0; i < iovsLen && conn.chunks.length; i++) {
			const ptr = view().getUint32(iovs + i * 8, true);
			const len = view().getUint32(iovs + i * 8 + 4, true);
			let left = len;
			while (left && conn.chunks.length) {
				const chunk = conn.chunks[0];
				const piece = chunk.subarray(0, left);
				bytes().set(piece, ptr + (len - left));
				left -= piece.length;
				n += piece.length;
				if (piece.length === chunk.length) conn.chunks.shift();
				else conn.chunks[0] = chunk.subarray(piece.length);
			}
		}
		view().setUint32(nreadPtr, n, true);
		return ESUCCESS;
	};

	const imports = {};
	let suspends = false;
	for (const imp of WebAssembly.Module.imports(module)) {
		if (imp.kind !== "function") continue;
		const ns = (imports[imp.module] ??= {});
		if (connection && imp.module === "wasi_snapshot_preview1" && imp.name === "fd_read") {
			ns[imp.name] = new WebAssembly.Suspending(readConnection);
			suspends = true;
		} else if (imp.module === "wasi_snapshot_preview1" && imp.name === "poll_oneoff") {
			if (typeof WebAssembly.Suspending !== "function")
				throw new Error("sleep needs JavaScript Promise Integration (Workers, or Node.js 24 or later)");
			ns[imp.name] = new WebAssembly.Suspending(pollOneoff);
			suspends = true;
		} else if (imp.module === "wasi_snapshot_preview1" && wasi[imp.name]) {
			ns[imp.name] = wasi[imp.name];
		} else if (imp.module === "cgull" && cgull[imp.name]) {
			if (imp.name === "fetch" || imp.name === "call") {
				if (typeof WebAssembly.Suspending !== "function")
					throw new Error("cg_fetch and bindings need JavaScript Promise Integration (Workers, or Node.js 24 or later)");
				ns[imp.name] = new WebAssembly.Suspending(cgull[imp.name]);
				suspends = true;
			} else {
				ns[imp.name] = cgull[imp.name];
			}
		} else {
			ns[imp.name] = () => ENOSYS;
		}
	}

	slot.instance = new WebAssembly.Instance(module, imports);
	slot.memory = slot.instance.exports.memory;
	// A program that can suspend has to be started as a promise.
	slot.start = suspends ? WebAssembly.promising(slot.instance.exports._start) : slot.instance.exports._start;
	return slot;
}

async function runOn(slot, ctx) {
	slot.ctx = ctx;
	let code = 0;
	try {
		await slot.start();
	} catch (e) {
		if (!(e instanceof Exit)) throw e;
		code = e.code;
	}
	return { stdout: concat(ctx.out[1]), stderr: concat(ctx.out[2]), code };
}

// --- Pooling ---------------------------------------------------------------
//
// Making an instance costs more than most requests, so instances are
// reused. After each request, an instance is reset: memory back to a copy
// taken before the program first ran, anything it grew since zeroed (so
// nothing of one request can show through in the next), and the stack
// pointer, the program's one changing global, put back. To the program,
// every request is a fresh start, as in CGI. (The runtime's own sbrk is
// what makes the reset work for malloc; see "Memory" in cgull.c.)
//
// A request never shares an instance with another in flight: while some
// wait on fetches or bindings, the pool grows to as many as are in flight
// at once. An instance that traps is thrown away, never reused, as is one
// that grew big, so that a rare large request doesn't keep its memory.
// Programs built before pooling (no __stack_pointer export) get a new
// instance every time.

const IDLE_MAX = 16;
const MEMORY_MAX = 16 * 1024 * 1024;

let pooling = true;
// For tests: { pool: false } makes a new instance for every request.
export function configure(options = {}) {
	if ("pool" in options) pooling = !!options.pool;
}

const modules = new WeakMap();
function moduleInfo(module) {
	let info = modules.get(module);
	if (!info) {
		const exports = WebAssembly.Module.exports(module).map((e) => e.name);
		info = { poolable: exports.includes("__stack_pointer"), idle: [], snapshot: null, sp: 0 };
		modules.set(module, info);
	}
	return info;
}

function acquire(module, info) {
	if (!pooling || !info.poolable) return makeSlot(module, info);
	const slot = info.idle.pop();
	if (slot) return slot;
	const fresh = makeSlot(module, info);
	if (!info.snapshot) {
		info.snapshot = new Uint8Array(fresh.memory.buffer).slice();
		info.sp = fresh.instance.exports.__stack_pointer.value;
	}
	return fresh;
}

function release(info, slot) {
	slot.ctx = null;
	if (!pooling || !info.poolable) return;
	const mem = new Uint8Array(slot.memory.buffer);
	if (mem.length > MEMORY_MAX || info.idle.length >= IDLE_MAX) return;
	mem.set(info.snapshot);
	if (mem.length > info.snapshot.length) mem.fill(0, info.snapshot.length);
	slot.instance.exports.__stack_pointer.value = info.sp;
	info.idle.push(slot);
}

// --- Connections -----------------------------------------------------------
//
// A TCP connection runs the program once, for as long as it stays open,
// like a program under inetd: the connection is stdin and stdout, and the
// environment says where it comes from, in the variables tcpserver sets.
// Reading stdin suspends the program until input comes, as cg_fetch does,
// so a connection waiting on its caller costs no CPU time. Every
// connection gets an instance of its own, never pooled.
//
// Connections belong to a room, where they can see one another (cg_who)
// and send each other messages on topics (cg_publish, cg_subscribe). A
// room is plain memory: a Durable Object keeps one for every connection it
// takes (see the CgullRoom class the build writes), and without one, a
// connection joins its isolate's room.

export class Room {
	conns = new Map();

	// Ids are the lowest free number, like a BBS's nodes.
	join(conn) {
		let n = 1;
		while (this.conns.has(String(n))) n++;
		conn.id = String(n);
		this.conns.set(conn.id, conn);
	}

	leave(conn) {
		this.conns.delete(conn.id);
	}

	// [id, remote, since, status] for each connection, oldest first.
	who() {
		return [...this.conns.values()].map((c) => [c.id, c.remote, c.since, c.status]);
	}

	publish(topic, data) {
		let n = 0;
		for (const conn of this.conns.values()) {
			if (!conn.topics.has(topic)) continue;
			conn.inbox.push({ topic, data });
			conn.wake();
			n++;
		}
		return n;
	}
}

const isolateRoom = new Room();

// "203.0.113.7:51234" or "[2001:db8::1]:51234" into its address and port.
function splitAddress(addr = "") {
	const m = /^\[(.*)\]:(\d+)$/.exec(addr) ?? /^([^:]*):(\d+)$/.exec(addr);
	return m ? [m[1], m[2]] : [addr, ""];
}

class Connection {
	chunks = [];
	ended = false;
	inbox = [];
	topics = new Set();
	status = "";
	since = Math.floor(Date.now() / 1000);
	#waiting = null;
	#writer;
	#logLine = "";

	constructor(socket, remote, local) {
		this.remote = remote;
		this.local = local;
		this.#writer = socket.writable.getWriter();
		this.#pump(socket.readable.getReader());
	}

	async #pump(reader) {
		try {
			for (;;) {
				const { value, done } = await reader.read();
				if (done) break;
				if (value.length) this.chunks.push(value);
				this.wake();
			}
		} catch {}
		this.ended = true;
		this.wake();
	}

	wake() {
		const resolve = this.#waiting;
		this.#waiting = null;
		resolve?.();
	}

	// Resolves at the next input, message or end, or after ms (if not -1).
	#sleep(ms) {
		return new Promise((resolve) => {
			const timer = ms >= 0 ? setTimeout(() => this.wake(), ms) : null;
			this.#waiting = () => {
				clearTimeout(timer);
				resolve();
			};
		});
	}

	// Output isn't waited for as it's written (fd_write can't suspend), so
	// a program writing faster than its caller reads would pile it up here;
	// instead, its next read or wait holds it until the socket catches up.
	async #drained() {
		await this.#writer.ready.catch(() => {});
	}

	async input() {
		await this.#drained();
		while (!this.chunks.length && !this.ended) await this.#sleep(-1);
	}

	mask() {
		return (this.chunks.length || this.ended ? 1 : 0) | (this.inbox.length ? 2 : 0) | (this.ended ? 4 : 0);
	}

	async wait(ms) {
		await this.#drained();
		const until = Date.now() + ms;
		for (;;) {
			const mask = this.mask();
			if (mask) return mask;
			const left = ms < 0 ? -1 : until - Date.now();
			if (ms >= 0 && left <= 0) return 0;
			await this.#sleep(left);
		}
	}

	send(chunk) {
		this.#writer.write(chunk).catch(() => {});
	}

	// stderr, as whole lines to the log.
	log(chunk) {
		const lines = (this.#logLine + decoder.decode(chunk)).split("\n");
		this.#logLine = lines.pop();
		for (const line of lines) console.log(line);
	}

	async close() {
		if (this.#logLine) console.log(this.#logLine);
		await this.#writer.close().catch(() => {});
	}
}

async function connectionOp(conn, op, args, text) {
	const room = conn.room;
	switch (op) {
		case "conn.wait":
			return { data: encoder.encode(String(await conn.wait(Number(text(2))))) };
		case "room.publish":
			return { data: encoder.encode(String(room.publish(text(2), args[3].slice()))) };
		case "room.subscribe":
			conn.topics.add(text(2));
			return {};
		case "room.unsubscribe":
			conn.topics.delete(text(2));
			return {};
		case "room.message": {
			const m = conn.inbox.shift();
			if (!m) return { state: 1 };
			return { data: concat([lengthPrefixed(encoder.encode(m.topic)), lengthPrefixed(m.data)]) };
		}
		case "room.status":
			conn.status = text(2);
			return {};
		case "room.who":
			return { data: encodeRows(WHO_COLUMNS, room.who(), 0, 0) };
		default:
			throw new Error(`unknown operation ${op}`);
	}
}

const WHO_COLUMNS = ["id", "remote", "since", "status"];

// A request (not a connection) can look into the room and publish to it,
// if there's a CGULL_ROOM Durable Object to ask; the rest is only for
// connections.
async function requestRoomOp(bindings, op, args, text) {
	const ns = bindings?.CGULL_ROOM;
	if (op === "room.who" || op === "room.publish") {
		if (!ns) throw new Error(`${op} needs a CGULL_ROOM Durable Object for requests to reach the room`);
		const room = ns.getByName("room");
		if (op === "room.who") return { data: encodeRows(WHO_COLUMNS, await room.who(), 0, 0) };
		return { data: encoder.encode(String(await room.publish(text(2), args[3].slice()))) };
	}
	throw new Error(`${op} is only for connections`);
}

function lengthPrefixed(bytes) {
	const out = new Uint8Array(4 + bytes.length);
	new DataView(out.buffer).setUint32(0, bytes.length, true);
	out.set(bytes, 4);
	return out;
}

// With a CGULL_ROOM Durable Object, the Worker passes each connection on
// to it (toRoom), and the Durable Object runs the program (inRoom). The
// Durable Object sees only the address it was asked to connect to, so the
// Worker first sends a line saying where the connection really comes from
// and goes to; nothing else can reach the Durable Object to send one.

const PREAMBLE = "cgull-connection ";

export async function toRoom(ns, socket) {
	const { remoteAddress = "", localAddress = "" } = await socket.opened;
	const room = ns.getByName("room").connect(remoteAddress || "0.0.0.0:0");
	const writer = room.writable.getWriter();
	await writer.write(encoder.encode(PREAMBLE + JSON.stringify({ remote: remoteAddress, local: localAddress }) + "\n"));
	writer.releaseLock();
	socket.readable.pipeTo(room.writable).catch(() => {});
	await room.readable.pipeTo(socket.writable).catch(() => {});
	await Promise.allSettled([socket.close(), room.close()]);
}

export async function inRoom(module, socket, workerEnv, room) {
	const reader = socket.readable.getReader();
	let head = new Uint8Array();
	let nl;
	while ((nl = head.indexOf(10)) < 0) {
		const { value, done } = await reader.read();
		if (done || head.length > 4096) return socket.close();
		head = concat([head, value]);
	}
	const line = decoder.decode(head.subarray(0, nl));
	if (!line.startsWith(PREAMBLE)) return socket.close();
	const { remote, local } = JSON.parse(line.slice(PREAMBLE.length));
	// The rest of what came with the preamble, then the rest of the stream.
	const rest = head.subarray(nl + 1);
	const readable = new ReadableStream({
		start(c) {
			if (rest.length) c.enqueue(rest);
		},
		async pull(c) {
			const { value, done } = await reader.read();
			if (done) c.close();
			else c.enqueue(value);
		},
		cancel: (why) => reader.cancel(why),
	});
	const hop = { opened: socket.opened, readable, writable: socket.writable, close: () => socket.close() };
	return runConnection(module, hop, workerEnv, { room, remote, local });
}

// Runs the program for one connection, until it returns or traps. room is
// the Room it joins; remote and local override the socket's own addresses
// (a Durable Object only knows the address it was asked to connect to).
export async function runConnection(module, socket, workerEnv = {}, { room = isolateRoom, remote, local } = {}) {
	const opened = await socket.opened;
	const conn = new Connection(socket, remote ?? opened.remoteAddress ?? "", local ?? opened.localAddress ?? "");
	conn.room = room;
	room.join(conn);
	const [remoteIp, remotePort] = splitAddress(conn.remote);
	const [localIp, localPort] = splitAddress(conn.local);
	const env = {
		...stringVars(workerEnv),
		PROTO: "TCP",
		TCPREMOTEIP: remoteIp,
		TCPREMOTEPORT: remotePort,
		TCPLOCALIP: localIp,
		TCPLOCALPORT: localPort,
		CGULL_CONN_ID: conn.id,
	};
	const ctx = {
		environ: Object.entries(env).map(([k, v]) => encoder.encode(`${k}=${v}\0`)),
		out: { 1: [], 2: [] },
		stdin: new Uint8Array(),
		stdinPos: 0,
		fetched: [],
		results: [],
		bindings: workerEnv,
		conn,
	};
	try {
		const { code } = await runOn(makeSlot(module, moduleInfo(module), { connection: true }), ctx);
		if (code !== 0) console.error(`cgull: the program exited with status ${code}`);
	} catch (e) {
		console.error(`cgull: the program crashed: ${e}`);
	} finally {
		room.leave(conn);
		await conn.close();
		await socket.close().catch(() => {});
	}
}

const R2_COLUMNS = ["key", "size", "uploaded", "etag", "content_type"];
const r2Row = (o) => [o.key, o.size, o.uploaded?.toISOString?.() ?? null, o.etag, o.httpMetadata?.contentType ?? null];

// cgull.call's arguments: byte strings, each a little-endian u32 length
// and the bytes.
function readArgs(buf) {
	const view = new DataView(buf.buffer, buf.byteOffset, buf.byteLength);
	const out = [];
	for (let p = 0; p + 4 <= buf.length; ) {
		const n = view.getUint32(p, true);
		out.push(buf.subarray(p + 4, p + 4 + n));
		p += 4 + n;
	}
	return out;
}

// A D1 parameter: a type byte, then the value.
function decodeParam(arg) {
	const value = decoder.decode(arg.subarray(1));
	switch (String.fromCharCode(arg[0])) {
		case "n": return null;
		case "i":
		case "r": return Number(value);
		case "b": return arg.slice(1).buffer;
		default: return value;
	}
}

// Rows for C: see "Bindings" in cgull.c.
function encodeRows(cols, rows, changes, lastId) {
	const parts = [];
	const u32 = (n) => {
		const b = new Uint8Array(4);
		new DataView(b.buffer).setUint32(0, n, true);
		parts.push(b);
	};
	const str = (bytes) => (u32(bytes.length), parts.push(bytes));
	const cell = (v) => {
		let type = "t";
		let bytes;
		if (v == null) (type = "n"), (bytes = new Uint8Array());
		else if (typeof v === "number") (type = Number.isInteger(v) ? "i" : "r"), (bytes = encoder.encode(String(v)));
		else if (typeof v === "bigint") (type = "i"), (bytes = encoder.encode(String(v)));
		else if (typeof v === "boolean") (type = "i"), (bytes = encoder.encode(v ? "1" : "0"));
		else if (v instanceof ArrayBuffer) (type = "b"), (bytes = new Uint8Array(v));
		else if (ArrayBuffer.isView(v)) (type = "b"), (bytes = new Uint8Array(v.buffer, v.byteOffset, v.byteLength));
		else if (Array.isArray(v)) (type = "b"), (bytes = Uint8Array.from(v));
		else bytes = encoder.encode(typeof v === "string" ? v : JSON.stringify(v));
		parts.push(Uint8Array.of(type.charCodeAt(0)));
		str(bytes);
	};
	u32(cols.length);
	u32(rows.length);
	for (const c of cols) str(encoder.encode(c));
	for (const row of rows) for (const v of row) cell(v);
	cell(changes);
	cell(lastId);
	return concat(parts);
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
