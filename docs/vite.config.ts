import { cloudflare } from "@cloudflare/vite-plugin";
import { cgull } from "create-cgull/vite";
import { defineConfig } from "vite";

// public/ holds the stylesheet, fonts and _headers; everything else is the
// C program.
export default defineConfig({
	plugins: [cgull(), cloudflare()],
});
