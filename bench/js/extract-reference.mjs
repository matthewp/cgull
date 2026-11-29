// Reads Appendix A's table out of docs/src/reference.c, so the JS twin
// renders exactly the same data as the C program. Writes reference.json.
import fs from "node:fs";

const src = fs.readFileSync(new URL("../../docs/src/reference.c", import.meta.url), "utf8");

// The initializer of `const <type> <name>[] = { ... };` as nested arrays of
// strings (adjacent literals joined, C escapes decoded).
function initializer(name) {
	let i = src.indexOf(`${name}[] = {`);
	if (i < 0) throw new Error(`no ${name} in reference.c`);
	i = src.indexOf("{", i);
	const stack = [];
	let field = null;
	for (; i < src.length; i++) {
		const c = src[i];
		if (c === "/" && src[i + 1] === "/") i = src.indexOf("\n", i);
		else if (c === "{") stack.push([]);
		else if (c === "}" || c === ",") {
			if (field !== null) stack.at(-1).push(field), (field = null);
			if (c === "}") {
				const done = stack.pop();
				if (!stack.length) return done;
				stack.at(-1).push(done);
			}
		} else if (c === '"') {
			let s = "";
			for (i++; src[i] !== '"'; i++) {
				if (src[i] === "\\") {
					const e = src[++i];
					s += { n: "\n", t: "\t", "\\": "\\", '"': '"', "'": "'", 0: "\0" }[e] ?? e;
				} else s += src[i];
			}
			field = (field ?? "") + s;
		}
	}
	throw new Error(`unterminated ${name}`);
}

const reference = initializer("reference").map(([name, group, proto, desc]) => ({ name, group, proto, desc }));
const groups = initializer("reference_groups");
fs.writeFileSync(new URL("./reference.json", import.meta.url), JSON.stringify({ reference, groups }, null, "\t") + "\n");
console.log(`reference.json: ${reference.length} entries, ${groups.length} groups`);
