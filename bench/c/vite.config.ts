import { cloudflare } from "@cloudflare/vite-plugin";
import { cgull } from "create-cgull/vite";
import { defineConfig } from "vite";

export default defineConfig({
	publicDir: "../../docs/public",
	plugins: [cgull({ project: "../../docs" }), cloudflare()],
});
