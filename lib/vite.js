// The cgull Vite plugin. It compiles the C program before the Cloudflare
// plugin looks for the Worker (build/worker.js), and again whenever a file
// in src/ changes while `cf dev` is running.
//
//     import { cloudflare } from "@cloudflare/vite-plugin";
//     import { cgull } from "create-cgull/vite";
//     export default defineConfig({ plugins: [cgull(), cloudflare()] });

import path from "node:path";
import { fileURLToPath, pathToFileURL } from "node:url";

import { build, CgullError } from "./build.js";

const LIB = path.dirname(fileURLToPath(import.meta.url));
const PKG = path.dirname(LIB);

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
			// cgull's own files too: its runtime, and the build, which writes
			// worker.js. Changing them (working on cgull, or updating it)
			// then takes effect without restarting cf dev.
			const own = [path.join(PKG, "runtime"), path.join(LIB, "build.js")];
			const log = server.config.logger;
			let queue = Promise.resolve();
			let builder = build;
			server.watcher.add([src, ...own]);
			server.watcher.on("all", (event, file) => {
				const ours = own.some((p) => file === p || file.startsWith(p + path.sep));
				if (!ours && !file.startsWith(src + path.sep)) return;
				queue = queue
					.then(async () => {
						// A fresh copy of build.js, if that's what changed.
						if (file === own[1]) ({ build: builder } = await import(`${pathToFileURL(file)}?t=${Date.now()}`));
						await builder({ root, debug });
					})
					.then(
						() => log.info("cgull: rebuilt", { timestamp: true }),
						// Keep serving the last good build; the compiler's own
						// messages are already on the terminal.
						(e) => log.error(`cgull: ${e?.name === "CgullError" || e instanceof CgullError ? e.message : e}`, { timestamp: true }),
					);
			});
		},
	};
}

export default cgull;
