import { defineConfig } from "cf/config";

// The JS twin of the Book, for benchmarks. Same static files as docs/.
export default defineConfig({
	worker: {
		name: "cgull-bench-js",
		compatibilityDate: "2026-11-29",
		entrypoint: "./worker.js",
		workersDev: true,
	},
});
