// Sends the same requests to two deployed Workers at once, checks that
// they answer alike, and reports time to first byte. Then cpu.mjs reads
// what Cloudflare measured.
//   node load.mjs <url A> <url B> [requests per page]
import { createHash } from "node:crypto";

const [a, b, perPage = "300"] = process.argv.slice(2);
if (!a || !b) {
	console.error("usage: node load.mjs <url A> <url B> [requests per page]");
	process.exit(1);
}
const pages = ["/", "/tutorial", "/reference", "/index", "/search?q=cookie", "/start.md", "/chapter-13"];
const INFLIGHT = 8; // per Worker

const hash = (buf) => createHash("sha256").update(new Uint8Array(buf)).digest("hex");

// Every page once each way first: they must match (status, type, body).
for (const p of pages) {
	const [ra, rb] = await Promise.all([fetch(a + p), fetch(b + p)]);
	const [ba, bb] = await Promise.all([ra.arrayBuffer(), rb.arrayBuffer()]);
	if (ra.status !== rb.status || ra.headers.get("content-type") !== rb.headers.get("content-type") || hash(ba) !== hash(bb)) {
		console.error(`${p} differs: ${ra.status} vs ${rb.status}`);
		process.exit(1);
	}
}
console.log(`all ${pages.length} pages identical`);

async function run(base) {
	const queue = pages.flatMap((p) => Array(+perPage).fill(p)).sort(() => Math.random() - 0.5);
	const ttfb = [];
	const bad = {};
	await Promise.all(Array.from({ length: INFLIGHT }, async () => {
		for (let p; (p = queue.pop()); ) {
			const start = performance.now();
			let status;
			try {
				const res = await fetch(base + p);
				const t = performance.now() - start;
				await res.arrayBuffer();
				status = res.status;
				if (status === (p === "/chapter-13" ? 404 : 200)) {
					ttfb.push(t);
					continue;
				}
			} catch (e) {
				status = e.cause?.code ?? e.message;
			}
			bad[status] = (bad[status] ?? 0) + 1;
		}
	}));
	ttfb.sort((x, y) => x - y);
	const q = (f) => ttfb[Math.floor(ttfb.length * f)].toFixed(1);
	const errors = Object.entries(bad).map(([k, n]) => `${n} x ${k}`).join(", ") || "none";
	return `${ttfb.length} good, bad: ${errors}; time to first byte median ${q(0.5)} ms, p90 ${q(0.9)} ms`;
}

const since = new Date().toISOString();
const [ra, rb] = await Promise.all([run(a), run(b)]);
console.log(`${a}: ${ra}\n${b}: ${rb}`);
console.log(`\nstarted ${since}; in a few minutes, run:\n  node cpu.mjs ${since} <worker A> <worker B>`);
