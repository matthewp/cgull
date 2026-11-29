import { bindings, defineConfig } from "cf/config";

export default defineConfig({
	worker: {
		name: "{{NAME}}",
		compatibilityDate: "{{DATE}}",
		// Written by cgull, whose Vite plugin compiles src/ before every
		// build and whenever it changes under `cf dev`.
		entrypoint: "./build/worker.js",
		env: {
			// Read in C with cg_env("SITE_NAME").
			SITE_NAME: bindings.text("{{NAME}}"),
		},
	},
});
