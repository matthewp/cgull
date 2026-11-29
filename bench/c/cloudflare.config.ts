import { defineConfig } from "cf/config";

// The Book itself (docs/), deployed like the JS twin so that the two can be
// compared: workers.dev, no custom domain.
export default defineConfig({
	worker: {
		name: "cgull-bench-c",
		compatibilityDate: "2026-11-29",
		entrypoint: "../../docs/build/worker.js",
		workersDev: true,
	},
});
