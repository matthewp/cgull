// Local stand-ins for a project's bindings, for `cgull run`: the KV
// namespaces, D1 databases, R2 buckets and variables declared in
// cloudflare.config.ts, kept in .cloudflare/state like `cf dev` keeps them,
// so the two see the same data. Uses the project's own copies of the
// Cloudflare config loader and Miniflare.

import fs from "node:fs";
import path from "node:path";
import { pathToFileURL } from "node:url";

import { die } from "./build.js";

// Imports a package as installed in the project (or a workspace above it).
async function importFrom(root, name) {
	for (let dir = root; ; dir = path.dirname(dir)) {
		const pkgDir = path.join(dir, "node_modules", name);
		const pkgFile = path.join(pkgDir, "package.json");
		if (fs.existsSync(pkgFile)) {
			const pkg = JSON.parse(fs.readFileSync(pkgFile, "utf8"));
			const e = pkg.exports?.["."] ?? pkg.exports;
			const entry = typeof e === "string" ? e : (e?.import ?? e?.default ?? pkg.module ?? pkg.main);
			return import(pathToFileURL(path.join(pkgDir, typeof entry === "string" ? entry : entry.default)));
		}
		if (path.dirname(dir) === dir) die(`cgull run needs ${name} for bindings; run npm install`);
	}
}

// KEY=value lines, as in .dev.vars and .env; later files win.
function readVarFiles(root) {
	const vars = {};
	const devVars = path.join(root, ".dev.vars");
	const files = fs.existsSync(devVars) ? [devVars] : [".env", ".env.local"].map((f) => path.join(root, f));
	for (const file of files) {
		if (!fs.existsSync(file)) continue;
		for (const line of fs.readFileSync(file, "utf8").split("\n")) {
			const m = /^\s*(?:export\s+)?([A-Za-z_][A-Za-z0-9_]*)\s*=\s*(.*?)\s*$/.exec(line);
			if (m) vars[m[1]] = m[2].replace(/^(["'])(.*)\1$/, "$2");
		}
	}
	return vars;
}

async function loadWorker(root) {
	const configPath = path.join(root, "cloudflare.config.ts");
	if (!fs.existsSync(configPath)) return null;
	const { loadAndParseConfig } = await importFrom(root, "@cloudflare/config");
	const { result } = await loadAndParseConfig(configPath, { mode: "development", isPreview: false });
	if (!result.success) die(`cloudflare.config.ts: ${result.error?.message ?? "invalid"}`);
	return result.data.worker;
}

// The Worker's variables and secrets, as cf dev has them: bindings.text
// values from cloudflare.config.ts, overridden by .dev.vars or .env. Empty
// if the project has no config (or no installed dependencies yet).
export async function localVars(root) {
	let worker;
	try {
		worker = await loadWorker(root);
	} catch {
		return {};
	}
	const fileVars = readVarFiles(root);
	const vars = {};
	for (const [name, b] of Object.entries(worker?.env ?? {})) {
		if (b?.type === "text") vars[name] = fileVars[name] ?? b.value;
		else if (b?.type === "secret" && name in fileVars) vars[name] = fileVars[name];
	}
	return vars;
}

export async function localBindings(root) {
	const worker = await loadWorker(root);
	if (!worker) die("cgull run needs cloudflare.config.ts for bindings");
	const { Miniflare } = await importFrom(root, "miniflare");

	// The bindings as cloudflare.config.ts declares them, which is the form
	// Miniflare takes too, so local storage is shared with `cf dev`.
	// Variables and secrets can come from .dev.vars or .env, as for cf dev.
	const fileVars = readVarFiles(root);
	const env = {};
	for (const [name, b] of Object.entries(worker.env ?? {})) {
		if (b?.type === "text") env[name] = { type: "text", value: fileVars[name] ?? b.value };
		else if (b?.type === "secret") {
			if (name in fileVars) env[name] = { type: "text", value: fileVars[name] };
		} else if (b) env[name] = b;
	}

	const mf = new Miniflare({
		resourcePersistencePath: path.join(root, ".cloudflare", "state", "v3"),
		workers: [
			{
				config: {
					name: worker.name,
					compatibilityDate: worker.compatibilityDate,
					env,
					manifest: {
						mainModule: "index.js",
						modules: {
							"index.js": {
								type: "esm",
								contents: "export default { fetch() { return new Response(null, { status: 404 }); } };",
							},
						},
					},
				},
				dev: { rootPath: root },
			},
		],
	});
	return { env: await mf.getBindings(), dispose: () => mf.dispose() };
}
