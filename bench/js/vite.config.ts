import { execFileSync } from "node:child_process";
import fs from "node:fs";

import { cloudflare } from "@cloudflare/vite-plugin";
import { defineConfig } from "vite";

// The twin imports the Book's chapters as text, and reference.json, which
// extract-reference.mjs writes from docs/src/reference.c.
const chapters = {
	name: "chapters-as-text",
	enforce: "pre",
	buildStart() {
		execFileSync(process.execPath, ["extract-reference.mjs"]);
	},
	load(id) {
		if (/\/docs\/src\/pages\/[^/]+\.(html|md)$/.test(id))
			return `export default ${JSON.stringify(fs.readFileSync(id, "utf8"))};`;
	},
};

export default defineConfig({
	publicDir: "../../docs/public",
	plugins: [chapters, cloudflare()],
});
