// Checks that the JS twin serves exactly what the C program serves, then
// times both in this Node process. Run from bench/ after `npx cgull build`
// in docs/:  node compare.mjs [iterations]
import { execFileSync } from "node:child_process";
import fs from "node:fs";
import { runCgi } from "../runtime/shim.js";

execFileSync(process.execPath, ["js/extract-reference.mjs"], { stdio: "ignore" });
const esbuild = new URL("../docs/node_modules/.bin/esbuild", import.meta.url).pathname;
execFileSync(esbuild, ["js/worker.js", "--bundle", "--format=esm", "--platform=neutral",
	"--loader:.html=text", "--loader:.md=text", "--outfile=js/dist/worker.mjs", "--log-level=warning"]);
const { handle } = await import("./js/dist/worker.mjs");
const wasm = new WebAssembly.Module(fs.readFileSync(new URL("../docs/build/app.wasm", import.meta.url)));

const pages = ["/", "/tutorial", "/cli", "/routing", "/requests", "/responses", "/memory",
	"/environment", "/bindings", "/internals", "/reference", "/index", "/start.md", "/search?q=cookie",
	"/search?q=cg_form", "/search?q=", "/search?q=%3Cnope%3E", "/chapter-13", "/a/b", "/routing/"];

const c = (p, init) => runCgi(wasm, new Request("https://cgull.org" + p, init));
const js = (p, init) => handle(new Request("https://cgull.org" + p, init));

let same = 0;
for (const p of pages) {
	const [a, b] = await Promise.all([c(p), js(p)]);
	const [ta, tb] = [await a.text(), await b.text()];
	const keys = ["content-type", "cache-control", "location"];
	const diff = a.status !== b.status || ta !== tb || keys.some((k) => a.headers.get(k) !== b.headers.get(k));
	if (!diff) { same++; continue; }
	console.log(`DIFFERENT ${p}: status ${a.status}/${b.status}`);
	for (const k of keys) if (a.headers.get(k) !== b.headers.get(k)) console.log(`  ${k}: ${a.headers.get(k)} / ${b.headers.get(k)}`);
	if (ta !== tb) {
		let i = 0; while (ta[i] === tb[i]) i++;
		console.log(`  body differs at ${i}:\n  C:  ${JSON.stringify(ta.slice(i - 40, i + 80))}\n  JS: ${JSON.stringify(tb.slice(i - 40, i + 80))}`);
	}
}
console.log(`${same}/${pages.length} pages identical (status, headers, body)\n`);

const N = +(process.argv[2] ?? 2000);
const time = async (fn, p) => {
	for (let i = 0; i < 200; i++) await (await fn(p)).arrayBuffer();
	const t = [];
	for (let i = 0; i < N; i++) { const s = performance.now(); await (await fn(p)).arrayBuffer(); t.push(performance.now() - s); }
	t.sort((x, y) => x - y);
	return [t[N >> 1], t[Math.floor(N * 0.99)]];
};
console.log("page".padEnd(20), "cgull median / p99".padEnd(24), "JS median / p99".padEnd(24), "JS is");
for (const p of ["/", "/tutorial", "/reference", "/index", "/search?q=cookie", "/start.md", "/chapter-13"]) {
	const [cm, c99] = await time(c, p);
	const [jm, j99] = await time(js, p);
	console.log(p.padEnd(20), `${cm.toFixed(3)} / ${c99.toFixed(3)} ms`.padEnd(24), `${jm.toFixed(3)} / ${j99.toFixed(3)} ms`.padEnd(24), `${(cm / jm).toFixed(1)}x faster`);
}
