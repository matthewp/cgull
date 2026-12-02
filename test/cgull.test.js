// Builds test/fixture with the CLI, then sends it requests, both as wasm
// through the shim and as a native CGI binary, expecting the same answers.

import assert from "node:assert/strict";
import { spawnSync } from "node:child_process";
import fs from "node:fs";
import path from "node:path";
import { before, describe, test } from "node:test";
import { fileURLToPath } from "node:url";

import { cgiEnv, configure, parseResponse, runCgi } from "../runtime/shim.js";

const here = path.dirname(fileURLToPath(import.meta.url));
const fixture = path.join(here, "fixture");
const cli = path.join(here, "..", "bin", "cgull.js");

function cgull(...args) {
	const r = spawnSync(process.execPath, [cli, ...args], { cwd: fixture, encoding: "utf8" });
	assert.equal(r.status, 0, r.stderr);
	return r;
}

let wasm;

const runners = {
	wasm: (request, vars) => runCgi(wasm, request, vars),
	native: async (request, vars) => {
		const body = Buffer.from(await request.arrayBuffer());
		const r = spawnSync(path.join(fixture, "build", "app"), [], {
			input: body,
			env: { ...vars, ...cgiEnv(request, body.length) },
			maxBuffer: 1 << 30,
		});
		if (r.status !== 0) return new Response("Internal Server Error\n", { status: 500 });
		return parseResponse(new Uint8Array(r.stdout));
	},
};

before(() => {
	cgull("build", "--native");
	cgull("build");
	wasm = new WebAssembly.Module(fs.readFileSync(path.join(fixture, "build", "app.wasm")));
});

for (const [kind, send] of Object.entries(runners)) {
	describe(kind, () => {
		const req = (p, init) => send(new Request(new URL(p, "https://example.com"), init), {});
		const text = async (p, init) => (await req(p, init)).text();

		test("root, with the default content type", async () => {
			const res = await req("/");
			assert.equal(res.status, 200);
			assert.equal(res.headers.get("content-type"), "text/html; charset=utf-8");
			assert.equal(await res.text(), "root");
		});

		test("params", async () => {
			assert.equal(await text("/users/7"), "user=7 post=-");
			assert.equal(await text("/users/7/posts/9"), "user=7 post=9");
			assert.equal(await text("/users/a%2Fb%20c"), "user=a/b c post=-");
			assert.equal((await req("/users/")).status, 404);
			assert.equal((await req("/users/7/")).status, 404);
		});

		test("wildcard", async () => {
			assert.equal(await text("/files/a/b%20c.txt"), "rest=[a/b c.txt] path=[/files/a/b c.txt]");
			assert.equal(await text("/files/"), "rest=[] path=[/files/]");
		});

		test("query", async () => {
			assert.equal(await text("/query?x=1&q=a+b%26c"), "q=a b&c missing=null");
			assert.equal(await text("/query"), "q=(null) missing=null");
		});

		test("form", async () => {
			const res = await req("/form", {
				method: "POST",
				body: new URLSearchParams({ a: "1 & 2", b: 'say "hi"\n' }),
			});
			assert.equal(res.status, 201);
			assert.equal(res.headers.get("content-type"), "application/json");
			assert.deepEqual(await res.json(), { a: "1 & 2", b: 'say "hi"\n' });
		});

		test("echo, binary and large", async () => {
			const body = new Uint8Array(1 << 20).map((_, i) => (i * 7) % 256);
			const res = await req("/echo", { method: "PUT", body, headers: { "content-type": "x/y" } });
			assert.equal(res.headers.get("content-type"), "x/y");
			assert.deepEqual(new Uint8Array(await res.arrayBuffer()), body);
		});

		test("request headers and cookies", async () => {
			const t = await text("/headers", {
				headers: { "x-thing": "yes", cookie: "other=o%20k; session=abc" },
			});
			assert.equal(t, "x-thing=yes cookie=abc other=o k");
		});

		test("response headers, cookies and header injection", async () => {
			const res = await req("/cookies?v=" + encodeURIComponent("a\r\nSet-Cookie: evil=1"));
			assert.equal(res.status, 204);
			assert.deepEqual(res.headers.getSetCookie(), ["a=1; Path=/; HttpOnly", "b=2"]);
			assert.equal(res.headers.get("x-replaced"), "new");
			assert.equal(res.headers.get("x-evil"), "a  Set-Cookie: evil=1");
		});

		test("escaping", async () => {
			const s = `<a href="x">'&'</a> é`;
			assert.equal(
				await text("/escape?s=" + encodeURIComponent(s)),
				"&lt;a href=&quot;x&quot;&gt;&#39;&amp;&#39;&lt;/a&gt; é|" +
					JSON.stringify(s) +
					"|" +
					encodeURIComponent(s).replace(/['()*!]/g, (c) => "%" + c.charCodeAt(0).toString(16).toUpperCase()),
			);
		});

		test("env vars and cflags", async () => {
			const res = await send(new Request("https://example.com/env"), { GREETING: "hi" });
			assert.equal(await res.text(), "hi 42 42");
		});

		test("methods: 405, HEAD, any", async () => {
			const res = await req("/", { method: "POST" });
			assert.equal(res.status, 405);
			assert.equal(res.headers.get("allow"), "GET");
			const head = await req("/", { method: "HEAD" });
			assert.equal(head.status, 200);
			assert.equal(await head.text(), "");
			assert.equal(await text("/any", { method: "PATCH" }), "PATCH");
		});

		test("custom 404", async () => {
			const res = await req("/nope/<x>");
			assert.equal(res.status, 404);
			assert.equal(await res.text(), "<p>no /nope/&lt;x&gt;</p>");
		});

		test("middleware", async () => {
			assert.equal((await req("/admin")).status, 401);
			assert.equal(await text("/admin", { headers: { authorization: "x" } }), "admin");
		});

		test("crashes and exits become 500s", async () => {
			assert.equal((await req("/crash")).status, 500);
			assert.equal((await req("/bail")).status, 500);
		});

		test("JSON: parse, walk, paths, text", async () => {
			const post = (body, q = "") => text("/json" + q, { method: "POST", body, headers: { "content-type": "application/json" } });
			const doc = {
				name: "Pac-Man", id: 9007199254740991, rating: 4.5, neg: -12, tiny: 1e-7, ok: true, gone: null,
				cover: { image_id: "co1abc" }, platforms: [{ name: "Arcade" }, { name: "Atari 2600" }],
				text: 'quote " backslash \\ tab\t nl\n é 🎮 \u0001',
			};
			const body = JSON.stringify(doc);
			const summary = await post(body);
			assert.match(summary, /^name="Pac-Man";id=9007199254740991;rating=4\.5;neg=-12;tiny=1e-07;ok=true;gone=null;/);
			assert.deepEqual(JSON.parse(summary.slice(summary.indexOf(" whole=") + 7)), doc);
			assert.equal(await post(body, "?path=cover.image_id"), "type=4 str=co1abc int=0 real=0 bool=0 null=0 len=0 text=\"co1abc\"");
			assert.equal(await post(body, "?path=platforms.1.name"), 'type=4 str=Atari 2600 int=0 real=0 bool=0 null=0 len=0 text="Atari 2600"');
			assert.equal(await post(body, "?path=" + encodeURIComponent("platforms[0].name")), 'type=4 str=Arcade int=0 real=0 bool=0 null=0 len=0 text="Arcade"');
			assert.equal(await post(body, "?path=platforms"), 'type=5 str=(null) int=0 real=0 bool=0 null=0 len=2 text=[{"name":"Arcade"},{"name":"Atari 2600"}]');
			assert.equal(await post(body, "?path=rating"), "type=3 str=(null) int=4 real=4.5 bool=0 null=0 len=0 text=4.5");
			assert.equal(await post(body, "?path=ok"), "type=2 str=(null) int=0 real=0 bool=1 null=0 len=0 text=true");
			assert.equal(await post(body, "?path=gone"), "type=1 str=(null) int=0 real=0 bool=0 null=1 len=0 text=null");
			assert.equal(await post(body, "?path=nope.deeper"), "type=0 str=(null) int=0 real=0 bool=0 null=1 len=0 text=null");
			assert.equal(await post(body, "?path=text"), `type=4 str=${doc.text} int=0 real=0 bool=0 null=0 len=0 text=${JSON.stringify(doc.text)}`);
			assert.equal(await post('{"a":1,"a":2}', "?path=a"), "type=3 str=(null) int=2 real=2 bool=0 null=0 len=0 text=2");
			assert.equal(await post('"\\ud83c\\udfae \\ud800"', "?path="), "type=4 str=🎮 \ufffd int=0 real=0 bool=0 null=0 len=0 text=\"🎮 \ufffd\"");
			assert.equal(await post("  [1, [], {}]  "), "-=1;-=[];-={}; whole=[1,[],{}]");
		});

		test("JSON: errors say what and where", async () => {
			const post = (body) => text("/json", { method: "POST", body, headers: { "content-type": "application/json" } });
			assert.equal(await post('{"a": 1,}'), "error: JSON: expected a key at byte 8");
			assert.equal(await post("[1 2]"), "error: JSON: expected ',' or ']' at byte 3");
			assert.equal(await post('"open'), "error: JSON: unterminated string at byte 5");
			assert.equal(await post("01"), "error: JSON: unexpected text after the value at byte 1");
			assert.equal(await post("-"), "error: JSON: bad number at byte 1");
			assert.equal(await post(""), "error: JSON: unexpected end at byte 0");
			assert.equal(await post("nul"), "error: JSON: unexpected character at byte 0");
			assert.equal(await post('"\\x"'), "error: JSON: bad escape at byte 2");
			assert.equal(await post("[".repeat(300)), "error: JSON: nested too deeply at byte 200");
		});

		test("base64, base64url, hex", async () => {
			for (const s of ["", "f", "fo", "foo", "foob", "fooba", "foobar", "?>?~ é"]) {
				const b = Buffer.from(s);
				assert.equal(await text("/encode?s=" + encodeURIComponent(s)),
					`b64=${b.toString("base64")} url=${b.toString("base64url")} hex=${b.toString("hex")} back=${s} (${b.length})`);
			}
			assert.match(await text("/encode?s=x&d=" + encodeURIComponent("Pz4_fiDDqQ")), / back=\?>\?~ é \(7\)$/);
			assert.match(await text("/encode?s=x&d=" + encodeURIComponent("not*base64")), / back=\(invalid\) \(0\)$/);
			assert.match(await text("/encode?s=x&d=Zm9vY"), / back=\(invalid\) \(0\)$/);
		});

		test("sleep", async () => {
			const start = performance.now();
			assert.equal(await text("/sleep?ms=60"), "rested");
			assert.equal(await text("/sleep?ms=40&nano=1"), "rested");
			assert.ok(performance.now() - start >= 100);
		});

		test("big responses", async () => {
			assert.equal((await text("/big?n=200000")).length, 2_000_000);
		});
	});
}

describe("pooling", () => {
	// Instances are reused, reset in between; every request should find the
	// program as if it were the first.
	let server, slow;
	before(async () => {
		const http = await import("node:http");
		server = http.createServer((req, res) => setTimeout(() => res.end("ok"), 30));
		await new Promise((r) => server.listen(0, "127.0.0.1", r));
		slow = `http://127.0.0.1:${server.address().port}/`;
	});
	// What the program found, and (with pages) how big its memory is.
	const fresh = async (q = {}, pages = false) => {
		const res = await runCgi(wasm, new Request(`https://example.com/fresh?${new URLSearchParams(q)}`));
		const text = await res.text();
		return pages ? text : text.replace(/ pages=\d+$/, "");
	};
	const clean = /^visits=1 dirty=0 left=0 heap=0x[0-9a-f]+$/;

	test("globals, the heap and the stack start over", async () => {
		const first = await fresh();
		assert.match(first, clean);
		// Memory doesn't creep: the heap starts in the same place every time
		// (for requests of the same size, as the environment is on the heap).
		for (let i = 0; i < 50; i++) assert.equal(await fresh(), first);
	});

	test("memory grown once is reused, not grown again", async () => {
		const grow = { grow: 3 << 20 };
		const first = await fresh(grow, true);
		for (let i = 0; i < 20; i++) assert.equal(await fresh(grow, true), first);
	});

	test("memory grown by one request is zeroed for the next", async () => {
		const first = await fresh();
		for (const grow of [1 << 20, 4 << 20, 1 << 20]) {
			assert.match(await fresh({ grow }), clean);
			assert.equal(await fresh(), first);
		}
	});

	test("an instance that grew big isn't kept", async () => {
		const first = await fresh();
		assert.match(await fresh({ grow: 24 << 20 }), clean);
		assert.equal(await fresh(), first);
	});

	test("after a crash or an exit", async () => {
		const first = await fresh();
		assert.equal((await runCgi(wasm, new Request("https://example.com/crash"))).status, 500);
		assert.equal((await runCgi(wasm, new Request("https://example.com/bail"))).status, 500);
		assert.equal(await fresh(), first);
	});

	test("requests in flight at once each have their own instance", async () => {
		const all = await Promise.all(Array.from({ length: 40 }, (_, i) => fresh({ wait: slow, ...(i % 5 ? {} : { grow: 1 << 20 }) })));
		for (const got of all) assert.match(got, clean);
		const again = await Promise.all(Array.from({ length: 40 }, () => fresh({ wait: slow })));
		for (const got of again) assert.match(got, clean);
	});

	test("without pooling, a new instance every time", async () => {
		configure({ pool: false });
		try {
			assert.match(await fresh(), clean);
			assert.match(await fresh(), clean);
		} finally {
			configure({ pool: true });
		}
	});

	test("sleeping requests wait side by side, each in its own instance", async () => {
		const start = performance.now();
		const naps = Array.from({ length: 10 }, () =>
			runCgi(wasm, new Request("https://example.com/sleep?ms=200")).then((r) => r.text()));
		const checks = Array.from({ length: 10 }, () => fresh());
		for (const got of await Promise.all(naps)) assert.equal(got, "rested");
		for (const got of await Promise.all(checks)) assert.match(got, clean);
		assert.ok(performance.now() - start < 1000);
	});

	test("after", () => server.close());
});

test("the wasm imports nothing but WASI and cgull's fetch", () => {
	const imports = WebAssembly.Module.imports(wasm).map((i) => `${i.module}.${i.name}`);
	for (const name of imports) assert.match(name, /^(wasi_snapshot_preview1\.|cgull\.(fetch|fetch_info|call|result)$)/);
});

describe("cg_fetch", () => {
	let server, base;
	before(async () => {
		const http = await import("node:http");
		server = http.createServer((req, res) => {
			let body = "";
			req.on("data", (c) => (body += c));
			req.on("end", () => {
				if (req.url === "/first") return res.end("second");
				if (req.url === "/second") return res.end("from the second request");
				if (req.url === "/missing") return (res.statusCode = 404), res.end("nope");
				res.setHeader("X-Echo", `${req.method} ${req.headers["x-from"]}`);
				res.end(`you sent [${body}]`);
			});
		});
		await new Promise((r) => server.listen(0, "127.0.0.1", r));
		base = `http://127.0.0.1:${server.address().port}`;
	});
	const proxy = async (q) =>
		(await runCgi(wasm, new Request(`https://example.com/proxy?${new URLSearchParams(q)}`))).text();

	test("GET, with a header sent and one read back", async () => {
		assert.equal(await proxy({ url: `${base}/x` }), "status=200 error=no echo=GET cgull len=11 body=you sent []");
	});
	test("POST with a body", async () => {
		assert.equal(await proxy({ url: `${base}/x`, method: "POST", body: "a=1" }),
			"status=200 error=no echo=POST cgull len=14 body=you sent [a=1]");
	});
	test("a 404 is a response, not an error", async () => {
		assert.equal(await proxy({ url: `${base}/missing` }), "status=404 error=no echo=- len=4 body=nope");
	});
	test("a request that fails gives status 0 and an error", async () => {
		assert.match(await proxy({ url: "http://127.0.0.1:1/" }), /^status=0 error=yes echo=- len=0 body=$/);
		assert.match(await proxy({ url: "not a url" }), /^status=0 error=yes/);
	});
	test("requests in a row", async () => {
		const res = await runCgi(wasm, new Request(`https://example.com/chain?base=${encodeURIComponent(base)}`));
		assert.equal(res.status, 200);
		assert.equal(await res.text(), "from the second request");
	});
	test("native builds say they can't", async () => {
		const res = await runners.native(new Request(`https://example.com/proxy?url=${encodeURIComponent(base)}`), {});
		assert.equal(await res.text(), "status=0 error=yes echo=- len=0 body=");
	});
	test("after", () => server.close());
});

describe("bindings", () => {
	// Stand-ins for Workers' KV and D1 (on Node's own SQLite), and a binding
	// with methods for cg_call.
	let env;
	before(async () => {
		const { DatabaseSync } = await import("node:sqlite");
		const db = new DatabaseSync(":memory:");
		const kv = new Map();
		env = {
			GREETING: "hi",
			KV: {
				async get(k, type) { assert.equal(type, "arrayBuffer"); return kv.has(k) ? kv.get(k).buffer : null; },
				async put(k, v, opts) { kv.set(k, new Uint8Array(v)); this.lastOpts = opts; },
				async delete(k) { kv.delete(k); },
				async list({ prefix } = {}) {
					return { keys: [...kv.keys()].filter((k) => !prefix || k.startsWith(prefix)).sort().map((name) => ({ name })) };
				},
			},
			DB: {
				prepare(sql) {
					let params = [];
					const stmt = {
						bind(...p) { params = p.map((v) => (v instanceof ArrayBuffer ? new Uint8Array(v) : v)); return stmt; },
						async all() {
							const s = db.prepare(sql);
							if (s.columns().length) return { results: s.all(...params), meta: { changes: 0, last_row_id: 0 } };
							const info = s.run(...params);
							return { results: [], meta: { changes: Number(info.changes), last_row_id: Number(info.lastInsertRowid) } };
						},
					};
					return stmt;
				},
			},
			FILES: (() => {
				const objects = new Map();
				const meta = (key) => {
					const o = objects.get(key);
					if (!o) return null;
					return {
						key, size: o.data.length, etag: `e${o.data.length}`, httpEtag: `"e${o.data.length}"`,
						uploaded: new Date("2026-11-29T12:00:00Z"), httpMetadata: { contentType: o.type },
						writeHttpMetadata(h) { if (o.type) h.set("content-type", o.type); },
						arrayBuffer: async () => o.data.slice().buffer,
					};
				};
				return {
					async put(k, v, opts) { objects.set(k, { data: new Uint8Array(v), type: opts?.httpMetadata?.contentType }); },
					async head(k) { return meta(k); },
					async delete(k) { objects.delete(k); },
					async list({ prefix } = {}) {
						return { objects: [...objects.keys()].filter((k) => !prefix || k.startsWith(prefix)).sort().map(meta) };
					},
					async get(k, opts) {
						const obj = meta(k);
						if (!obj) return null;
						if (opts?.onlyIf?.get?.("if-none-match") === obj.httpEtag) return obj;
						let data = objects.get(k).data;
						const m = /bytes=(\d+)-(\d+)/.exec(opts?.range?.get?.("range") ?? "");
						if (m) (data = data.slice(+m[1], +m[2] + 1)), (obj.range = { offset: +m[1], length: data.length });
						obj.body = new Blob([data]).stream();
						return obj;
					},
				};
			})(),
			SVC: {
				async add(a, b) { return { sum: a + b }; },
				nothing() {},
				fail() { throw new Error("it broke"); },
			},
		};
	});
	const req = (p, init) => runCgi(wasm, new Request(`https://example.com${p}`, init), env);
	const text = async (p, init) => (await req(p, init)).text();

	test("KV: put, get, list, delete, missing keys", async () => {
		assert.equal(await text("/kv/get?k=a"), "missing, error=(none)");
		assert.equal(await text("/kv/put?k=a&v=apple&ttl=120"), "ok");
		assert.deepEqual(env.KV.lastOpts, { expirationTtl: 120 });
		await text("/kv/put?k=b&v=banana");
		assert.equal(env.KV.lastOpts, undefined);
		assert.equal(await text("/kv/get?k=a"), "apple (5)");
		assert.equal(await text("/kv/list"), "a;b;");
		assert.equal(await text("/kv/list?prefix=b"), "b;");
		assert.equal(await text("/kv/delete?k=a"), "deleted");
		assert.equal(await text("/kv/get?k=a"), "missing, error=(none)");
	});

	test("D1: create, insert with every type, select, errors", async () => {
		assert.equal(await text("/d1/setup"), "created");
		const add = (body) => text("/d1/add", { method: "POST", body: new URLSearchParams(body) });
		assert.equal(await add({ title: "first", score: "2.5" }), "changes=1 id=1");
		assert.equal(await add({ title: "it's \"quoted\"; DROP TABLE notes" }), "changes=1 id=2");
		assert.equal(await text("/d1/list"),
			'2 rows, 4 columns: [1 first set 2.5 blob=3] [2 it\'s "quoted"; DROP TABLE notes null 0 blob=3] missing=NULL');
		assert.equal(await text("/d1/bad"), "rows=NULL error=yes");
	});

	test("cg_call: any method, JSON in and out", async () => {
		assert.equal(await text("/call?m=add&args=" + encodeURIComponent("[2,3]")), '{"sum":5}');
		assert.equal(await text("/call?m=nothing"), "null");
		assert.equal(await text("/call?m=fail"), "NULL: it broke");
		assert.equal(await text("/call?m=missing"), "NULL: SVC.missing is not a function");
	});

	test("a binding that isn't there is an error, not a crash", async () => {
		assert.match(await text("/call?b=NOPE&m=x"), /^NULL: no binding named NOPE/);
		assert.equal(await text("/env"), "hi 42 42");
	});

	test("R2: put, get, head, list, delete, missing objects", async () => {
		assert.equal(await text("/r2/get?k=a.txt"), "missing, error=(none)");
		assert.equal(await text("/r2/head?k=a.txt"), "missing, error=(none)");
		assert.equal(await text("/r2/put?k=a.txt&v=hello&type=text/plain"), "stored");
		await text("/r2/put?k=b.bin&v=xyz");
		assert.equal(await text("/r2/get?k=a.txt"), "hello (5)");
		assert.equal(await text("/r2/head?k=a.txt"),
			"a.txt size=5 type=text/plain etag=e5 uploaded=2026-11-29T12:00:00.000Z");
		assert.equal(await text("/r2/list"), "a.txt:5;b.bin:3;");
		assert.equal(await text("/r2/list?prefix=b"), "b.bin:3;");
		assert.equal(await text("/r2/delete?k=b.bin"), "deleted");
		assert.equal(await text("/r2/list"), "a.txt:5;");
	});

	test("R2: serving an object streams it, with 304s and ranges", async () => {
		const res = await req("/r2/serve?k=a.txt");
		assert.equal(res.status, 200);
		assert.equal(res.headers.get("content-type"), "text/plain");
		assert.equal(res.headers.get("etag"), '"e5"');
		assert.equal(res.headers.get("content-length"), "5");
		assert.equal(res.headers.get("x-cgull-r2-serve"), null);
		assert.equal(await res.text(), "hello");
		const cached = await req("/r2/serve?k=a.txt", { headers: { "if-none-match": '"e5"' } });
		assert.equal(cached.status, 304);
		assert.equal(await cached.text(), "");
		const part = await req("/r2/serve?k=a.txt", { headers: { range: "bytes=1-3" } });
		assert.equal(part.status, 206);
		assert.equal(part.headers.get("content-range"), "bytes 1-3/5");
		assert.equal(await part.text(), "ell");
		const missing = await req("/r2/serve?k=nope");
		assert.equal(missing.status, 404);
		assert.equal(await missing.text(), "no file, error=(none)");
	});

	test("native builds say they can't", async () => {
		const res = await runners.native(new Request("https://example.com/kv/get?k=a"), {});
		assert.equal(await res.text(), "missing, error=bindings need the WebAssembly build; native builds can't use them");
	});
});

describe("crypto", async () => {
	const nodeCrypto = await import("node:crypto");
	const get = async (p) => (await runCgi(wasm, new Request("https://example.com" + p))).text();
	const q = (o) => new URLSearchParams(o).toString();

	test("SHA-256 and HMAC-SHA256 match Node's, and the RFC 4231 vector", async () => {
		for (const a of ["", "abc", "é".repeat(100)])
			assert.equal(await get("/crypto/sha256?" + q({ a })), nodeCrypto.createHash("sha256").update(a).digest("hex"));
		assert.equal(await get("/crypto/hmac?" + q({ a: "Jefe", b: "what do ya want for nothing?" })),
			"5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843");
		assert.equal(await get("/crypto/hmac?" + q({ a: "k", b: "msg" })), nodeCrypto.createHmac("sha256", "k").update("msg").digest("hex"));
	});

	test("PBKDF2-SHA256 matches Node's, and refuses more than 100000 iterations", async () => {
		const want = (i, n) => nodeCrypto.pbkdf2Sync("password", "salt", i, n, "sha256").toString("hex");
		assert.equal(await get("/crypto/pbkdf2?" + q({ a: "password", b: "salt", i: 1, n: 32 })), want(1, 32));
		assert.equal(await get("/crypto/pbkdf2?" + q({ a: "password", b: "salt", i: 1000, n: 20 })), want(1000, 20));
		assert.equal(await get("/crypto/pbkdf2?" + q({ a: "password", b: "salt", i: 100001, n: 32 })),
			"PBKDF2: Workers allow 1 to 100000 iterations");
	});

	test("tokens, password hashes, constant-time compare", async () => {
		const [t1, diff, n] = (await get("/crypto/token")).split(" ");
		assert.match(t1, /^[A-Za-z0-9_-]{43}$/);
		assert.equal(diff, "different");
		assert.equal(n, "43");
		const [stored, right, wrong] = (await get("/crypto/password?" + q({ a: "hunter2", b: "hunter3" }))).split(" ");
		assert.match(stored, /^pbkdf2-sha256\$100000\$[A-Za-z0-9_-]{22}\$[A-Za-z0-9_-]{43}$/);
		assert.equal(right, "right=1");
		assert.equal(wrong, "wrong=0");
		// A hash made elsewhere, the same way, verifies.
		const salt = Buffer.from("0123456789abcdef");
		const hash = nodeCrypto.pbkdf2Sync("pw", salt, 100000, 32, "sha256");
		const made = `pbkdf2-sha256$100000$${salt.toString("base64url")}$${hash.toString("base64url")}`;
		assert.equal(await get("/crypto/verify?" + q({ a: "pw", b: made })), "1");
		assert.equal(await get("/crypto/verify?" + q({ a: "pw", b: made.replace("100000", "200000") })), "0");
		assert.equal(await get("/crypto/verify?" + q({ a: "pw", b: "garbage" })), "0");
		assert.equal(await get("/crypto/equal?" + q({ a: "same", b: "same" })), "1");
		assert.equal(await get("/crypto/equal?" + q({ a: "same", b: "sAme" })), "0");
	});

	test("native builds hash nothing, but random still works", async () => {
		const res = await runners.native(new Request("https://example.com/crypto/sha256?a=x"), {});
		assert.equal(await res.text(), "bindings need the WebAssembly build; native builds can't use them");
		const tok = await runners.native(new Request("https://example.com/crypto/token"), {});
		assert.match(await tok.text(), /^[A-Za-z0-9_-]{43} different 43$/);
	});
});

test("an unchanged rebuild leaves build/ alone (cf dev restarts on every write)", () => {
	const files = ["app.wasm", "worker.js", "shim.js"].map((f) => path.join(fixture, "build", f));
	const before = files.map((f) => fs.statSync(f).mtimeMs);
	cgull("build");
	assert.deepEqual(files.map((f) => fs.statSync(f).mtimeMs), before);
	assert.deepEqual(fs.readdirSync(path.join(fixture, "build")).filter((f) => f.endsWith(".tmp")), []);
});
