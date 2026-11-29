// Builds test/fixture with the CLI, then sends it requests, both as wasm
// through the shim and as a native CGI binary, expecting the same answers.

import assert from "node:assert/strict";
import { spawnSync } from "node:child_process";
import fs from "node:fs";
import path from "node:path";
import { before, describe, test } from "node:test";
import { fileURLToPath } from "node:url";

import { cgiEnv, parseResponse, runCgi } from "../runtime/shim.js";

const here = path.dirname(fileURLToPath(import.meta.url));
const fixture = path.join(here, "fixture");
const cli = path.join(here, "..", "bin", "cworker.js");

function cworker(...args) {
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
	cworker("build", "--native");
	cworker("build");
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

		test("big responses", async () => {
			assert.equal((await text("/big?n=200000")).length, 2_000_000);
		});
	});
}

test("instances don't share memory", async () => {
	const a = await runCgi(wasm, new Request("https://example.com/users/1"));
	const b = await runCgi(wasm, new Request("https://example.com/users/2"));
	assert.equal(await a.text(), "user=1 post=-");
	assert.equal(await b.text(), "user=2 post=-");
});

test("the wasm imports nothing but the shim's WASI calls", () => {
	const imports = WebAssembly.Module.imports(wasm).map((i) => `${i.module}.${i.name}`);
	for (const name of imports) assert.match(name, /^wasi_snapshot_preview1\./);
});
