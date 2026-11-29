// The docs site is a cgull program too. Build it, check every page
// answers, and check Appendix A documents every name in cgull.h.

import assert from "node:assert/strict";
import { spawnSync } from "node:child_process";
import fs from "node:fs";
import path from "node:path";
import { before, test } from "node:test";
import { fileURLToPath } from "node:url";

import { runCgi } from "../runtime/shim.js";

const root = path.join(path.dirname(fileURLToPath(import.meta.url)), "..");
const docs = path.join(root, "docs");
let wasm;

const get = async (p) => {
	const res = await runCgi(wasm, new Request(new URL(p, "https://example.com")));
	return { status: res.status, headers: res.headers, text: await res.text() };
};

before(() => {
	const r = spawnSync(process.execPath, [path.join(root, "bin", "cgull.js"), "build"], {
		cwd: docs,
		encoding: "utf8",
	});
	assert.equal(r.status, 0, r.stderr);
	wasm = new WebAssembly.Module(fs.readFileSync(path.join(docs, "build", "app.wasm")));
});

test("every name in cgull.h is in Appendix A", async () => {
	const header = fs.readFileSync(path.join(root, "runtime", "cgull.h"), "utf8");
	const names = new Set([
		...header.matchAll(/\b(cg_\w+)\s*\(/g),
		...header.matchAll(/#define\s+(cg_\w+|CGULL_\w+)/g),
		...header.matchAll(/typedef\s+[^;]*?\b(cg_\w+)\s*;/g),
		...header.matchAll(/\(\*(cg_\w+)\)/g),
	].map((m) => m[1]));
	names.delete("CGULL_H");
	assert.ok(names.size > 30, `only found ${names.size} names`);
	const { text } = await get("/reference");
	const missing = [...names].filter((n) => !text.includes(`<dt id="${n}">`));
	assert.deepEqual(missing, []);
});

test("the Book doesn't fetch, so it runs without suspending", () => {
	const imports = WebAssembly.Module.imports(wasm).map((i) => i.module);
	assert.ok(!imports.includes("cgull"), imports.join(" "));
});

test("every chapter and the contents answer", async () => {
	const home = await get("/");
	assert.equal(home.status, 200);
	const links = [...new Set([...home.text.matchAll(/href="\/([a-z]+)"/g)].map((m) => m[1]))];
	assert.ok(links.length >= 10, links.join(" "));
	for (const slug of links) {
		const page = await get(`/${slug}`);
		assert.equal(page.status, 200, slug);
		assert.match(page.text, /<h1 class=chapter>/, slug);
	}
});

test("cross-links point at real entries", async () => {
	const { text } = await get("/reference");
	for (const slug of ["tutorial", "routing", "requests", "responses", "memory"]) {
		const page = await get(`/${slug}`);
		for (const [, name] of page.text.matchAll(/href="\/reference#(\w+)"/g))
			assert.ok(text.includes(`<dt id="${name}">`), `${slug} links to ${name}`);
	}
});

test("search, errata and tidy paths", async () => {
	const s = await get("/search?q=cg_set_cookie");
	assert.match(s.text, /href="\/reference#cg_set_cookie"/);
	assert.match(s.text, /5\.5 Cookies/);
	const none = await get("/search?q=" + encodeURIComponent("<zzz>"));
	assert.match(none.text, /&ldquo;&lt;zzz&gt;&rdquo;/);
	assert.equal((await get("/chapter-13")).status, 404);
	const slash = await get("/routing/");
	assert.equal(slash.status, 301);
	assert.equal(slash.headers.get("location"), "/routing");
	const www = await runCgi(wasm, new Request("https://www.cgull.org/routing?x=1"));
	assert.equal(www.status, 301);
	assert.equal(www.headers.get("location"), "https://cgull.org/routing?x=1");
});

test("/start.md is markdown for agents, and the cover copies a prompt for it", async () => {
	const md = await get("/start.md");
	assert.equal(md.status, 200);
	assert.equal(md.headers.get("content-type"), "text/markdown; charset=utf-8");
	assert.match(md.text, /^# Getting started with cgull/);
	assert.match(md.text, /npm create cgull my-app/);
	assert.match(md.text, /https:\/\/cgull\.org\/reference/);
	const home = await get("/");
	assert.match(home.text, /<button class=copy-prompt[^>]*data-prompt="Read https:\/\/cgull\.org\/start\.md and follow it/);
});
