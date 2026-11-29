import { cloudflare } from "@cloudflare/vite-plugin";
import { cgull } from "create-cgull/vite";
import { defineConfig } from "vite";

// Files in public/ are served directly; other paths reach the C code.
export default defineConfig({
	plugins: [cgull(), cloudflare()],
});
