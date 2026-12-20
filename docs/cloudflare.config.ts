import { defineConfig } from "cf/config";

export default defineConfig({
	worker: {
		name: "cgull-docs",
		compatibilityDate: "2026-11-29",
		// Written by cgull's Vite plugin, which compiles src/ first.
		entrypoint: "./build/worker.js",
		// www is redirected to the bare domain by the program (tidy, in main.c).
		// A pull request's preview is served at <branch>.cgull.org.
		domains: [{ hostname: "cgull.org", production: true, previews: true }, "www.cgull.org"],
		workersDev: false,
	},
});
