// The cgull Vite plugin. It compiles the C program before the Cloudflare
// plugin looks for the Worker (build/worker.js), and again whenever a file
// in src/ changes while `cf dev` is running.
//
//     import { cloudflare } from "@cloudflare/vite-plugin";
//     import { cgull } from "create-cgull/vite";
//     export default defineConfig({ plugins: [cgull(), cloudflare()] });

import path from "node:path";

import { build, CgullError } from "./build.js";

// project is the cgull project to compile, if it isn't Vite's own root.
export function cgull({ debug = false, project } = {}) {
	let root;
	return {
		name: "cgull",
		async config(config) {
			root = path.resolve(config.root ?? process.cwd(), project ?? ".");
			await build({ root, debug });
		},
		configureServer(server) {
			const src = path.join(root, "src");
			const log = server.config.logger;
			let queue = Promise.resolve();
			server.watcher.add(src);
			server.watcher.on("all", (event, file) => {
				if (!file.startsWith(src + path.sep)) return;
				queue = queue
					.then(() => build({ root, debug }))
					.then(
						() => log.info("cgull: rebuilt", { timestamp: true }),
						// Keep serving the last good build; the compiler's own
						// messages are already on the terminal.
						(e) => log.error(`cgull: ${e instanceof CgullError ? e.message : e}`, { timestamp: true }),
					);
			});
		},
	};
}

export default cgull;
