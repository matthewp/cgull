// The cgull Book again, in plain JavaScript: a line-for-line port of
// docs/src/{main,render,reference}.c, for comparing cgull with an ordinary
// Worker. It renders the same chapter files and reference data, and
// compare.mjs checks that every page comes out byte for byte the same.
//
// Like the C program, it works everything out on each request. The one
// thing computed at startup is a table of UTF-8 byte offsets per chapter,
// because the C code's page numbers count bytes and JavaScript strings
// count UTF-16 units.

import { groups as REFERENCE_GROUPS, reference as REFERENCE } from "./reference.json";
import text_bindings from "../../docs/src/pages/bindings.html";
import text_cli from "../../docs/src/pages/cli.html";
import text_connections from "../../docs/src/pages/connections.html";
import text_environment from "../../docs/src/pages/environment.html";
import text_internals from "../../docs/src/pages/internals.html";
import text_json from "../../docs/src/pages/json.html";
import text_memory from "../../docs/src/pages/memory.html";
import text_objects from "../../docs/src/pages/objects.html";
import text_performance from "../../docs/src/pages/performance.html";
import text_preface from "../../docs/src/pages/preface.html";
import text_releases from "../../docs/src/pages/releases.html";
import text_requests from "../../docs/src/pages/requests.html";
import text_responses from "../../docs/src/pages/responses.html";
import text_routing from "../../docs/src/pages/routing.html";
import text_start from "../../docs/src/pages/start.md";
import text_tutorial from "../../docs/src/pages/tutorial.html";

import pkg from "../../package.json";
const CGULL_VERSION = pkg.version;
const STYLE_VERSION = "13";
const SOURCE_URL = "https://github.com/matthewp/cgull";
const AGENT_PROMPT =
	"Read https://cgull.org/start.md and follow it to start a new cgull " +
	"app (Cloudflare Workers in C) with me.";
const DESCRIPTION =
	"cgull lets you write Cloudflare Workers in C: a router, request and " +
	"response helpers, and a command that compiles them to WebAssembly.";
const PAGE_CHARS = 2600;

const generate_reference = "reference";
const generate_index = "index";

const chapters = [
	{ slug: "tutorial", label: "1", title: "A Tutorial Introduction", html: text_tutorial },
	{ slug: "cli", label: "2", title: "The cgull Command", html: text_cli },
	{ slug: "routing", label: "3", title: "Routing", html: text_routing },
	{ slug: "requests", label: "4", title: "Requests", html: text_requests },
	{ slug: "responses", label: "5", title: "Responses", html: text_responses },
	{ slug: "memory", label: "6", title: "Strings and Memory", html: text_memory },
	{ slug: "environment", label: "7", title: "The Environment", html: text_environment },
	{ slug: "bindings", label: "8", title: "Bindings", html: text_bindings },
	{ slug: "json", label: "9", title: "JSON and Cryptography", html: text_json },
	{ slug: "connections", label: "10", title: "Connections", html: text_connections },
	{ slug: "objects", label: "11", title: "Durable Objects", html: text_objects },
	{ slug: "internals", label: "12", title: "How cgull Works", html: text_internals },
	{ slug: "reference", label: "A", title: "Reference Manual", html: null, generate: generate_reference },
	{ slug: "performance", label: "B", title: "Performance", html: text_performance },
	{ slug: "index", label: null, title: "Index", html: null, generate: generate_index },
];

// --- Byte offsets (startup) --------------------------------------------------

function utf8Offsets(s) {
	const out = new Uint32Array(s.length + 1);
	let b = 0;
	for (let i = 0; i < s.length; i++) {
		out[i] = b;
		const c = s.charCodeAt(i);
		if (c < 0x80) b += 1;
		else if (c < 0x800) b += 2;
		else if (c >= 0xd800 && c < 0xdc00) (b += 4), (out[++i] = b);
		else b += 3;
	}
	out[s.length] = b;
	return out;
}
const offsets = new Map(chapters.filter((c) => c.html).map((c) => [c.html, utf8Offsets(c.html)]));
const byteLength = (s) => utf8Offsets(s)[s.length];

// --- Strings -----------------------------------------------------------------

const ESC = { "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;", "'": "&#39;" };
const esc = (s) => (s == null ? "" : String(s).replace(/[&<>"']/g, (c) => ESC[c]));

function refFind(name) {
	for (const e of REFERENCE) if (e.name === name) return e;
	return null;
}

// --- render.c ------------------------------------------------------------------

// --- highlight.c -------------------------------------------------------------------

const isSpace = (c) => c === " " || c === "\t" || c === "\n" || c === "\r" || c === "\v" || c === "\f";
const isDigit = (c) => c >= "0" && c <= "9";
const isAlpha = (c) => (c >= "a" && c <= "z") || (c >= "A" && c <= "Z");
const isAlnum = (c) => isAlpha(c) || isDigit(c);

function detect(t) {
	const s = t.replace(/^[ \t\n\r\v\f]+/, "");
	if (s.startsWith("$ ")) return "sh";
	if (s[0] === "{" || s[0] === '"') return "json";
	if (t.includes('from "') || t.includes("bindings.") || t.includes("defineConfig")) return "ts";
	return "c";
}

function escText(t) {
	let r = "";
	for (let i = 0; i < t.length; i++) {
		if (t.startsWith("<i>", i)) (r += "<i>"), (i += 2);
		else if (t.startsWith("</i>", i)) (r += "</i>"), (i += 3);
		else {
			const c = t[i];
			r += c === "<" ? "&lt;" : c === ">" ? "&gt;" : c === "&" ? "&amp;" : c;
		}
	}
	return r;
}

const span = (cls, t) => `<span class=${cls}>${escText(t)}</span>`;

const C_KEYWORDS = new Set("if else for while do return break continue switch case default goto sizeof static const extern struct union enum typedef volatile inline true false NULL".split(" "));
const C_TYPES = new Set("void char short int long float double unsigned signed bool size_t va_list uint32_t int64_t cg_req cg_res cg_rows cg_d1 cg_fetch cg_handler cg_middleware FILE".split(" "));
const TS_KEYWORDS = new Set("import export default from const let function return true false null type with".split(" "));

function literalEnd(t, s) {
	const q = t[s++];
	for (; s < t.length && t[s] !== "\n"; s++) {
		if (t[s] === "\\" && s + 1 < t.length) s++;
		else if (t[s] === q) return s + 1;
	}
	return s;
}

function code(lang, t) {
	let out = "";
	let run = 0;
	let s = 0;
	let lineStart = true;
	const flush = () => ((out += escText(t.slice(run, s))), (run = s));
	while (s < t.length) {
		let e = s;
		if (t.startsWith("<i>", s) || t.startsWith("</i>", s)) {
			s += t[s + 1] === "/" ? 4 : 3;
			continue;
		}
		if (lang === "c" && lineStart && t[s] === "#") {
			while (e < t.length && t[e] !== "\n" && !t.startsWith("//", e)) e++;
			flush();
			out += span("pp", t.slice(s, e));
		} else if (lang !== "json" && t.startsWith("//", s)) {
			while (e < t.length && t[e] !== "\n") e++;
			flush();
			out += span("com", t.slice(s, e));
		} else if (lang !== "json" && t.startsWith("/*", s)) {
			let close = s + 2;
			while (close < t.length && !t.startsWith("*/", close)) close++;
			e = close < t.length ? close + 2 : t.length;
			flush();
			out += span("com", t.slice(s, e));
		} else if (t[s] === '"' || t[s] === "'" || (lang === "ts" && t[s] === "`")) {
			e = literalEnd(t, s);
			flush();
			out += span("str", t.slice(s, e));
		} else if (isDigit(t[s]) && (s === run || !isAlnum(t[s - 1]))) {
			while (e < t.length && (isAlnum(t[e]) || t[e] === ".")) e++;
			flush();
			out += span("num", t.slice(s, e));
		} else if (isAlpha(t[s]) || t[s] === "_") {
			while (e < t.length && (isAlnum(t[e]) || t[e] === "_")) e++;
			const word = t.slice(s, e);
			const ref = lang === "c" ? refFind(word) : null;
			const kw = lang === "ts" ? TS_KEYWORDS : lang === "c" ? C_KEYWORDS : null;
			if (ref) {
				flush();
				out += `<a class=fn href="/reference#${ref.name}">${escText(word)}</a>`;
			} else if (kw && kw.has(word)) {
				flush();
				out += span("kw", word);
			} else if (lang === "c" && C_TYPES.has(word)) {
				flush();
				out += span("ty", word);
			} else {
				s = e;
				lineStart = false;
				continue;
			}
		} else {
			if (t[s] === "\n") lineStart = true;
			else if (!isSpace(t[s])) lineStart = false;
			s++;
			continue;
		}
		s = run = e;
		lineStart = false;
	}
	flush();
	return out;
}

function shell(t) {
	let out = "";
	let s = 0;
	while (s < t.length) {
		let eol = t.indexOf("\n", s);
		if (eol < 0) eol = t.length;
		const line = t.slice(s, eol);
		if (line.startsWith("$ ")) {
			out += span("prompt", "$");
			let hash = 1;
			while (hash < line.length && !(line[hash] === "#" && line[hash - 1] === " ")) hash++;
			out += escText(line.slice(1, hash));
			if (hash < line.length) out += span("com", line.slice(hash));
		} else {
			out += escText(line);
		}
		if (eol < t.length) out += "\n";
		s = eol + 1;
	}
	return out;
}

function highlight(out, t) {
	const lang = detect(t);
	out.push(lang === "sh" ? shell(t) : code(lang, t));
}

function renderText(out, ch, html) {
	let section = 0;
	let exercise = 0;
	let run = 0;
	let s = 0;
	const flush = () => out.push(html.slice(run, s));
	while (s < html.length) {
		if (html.startsWith("<pre", s)) {
			const openEnd = html.indexOf(">", s);
			const close = html.indexOf("</pre>", s);
			if (openEnd < 0 || close < 0) break;
			flush();
			out.push(html.slice(s, openEnd + 1));
			highlight(out, html.slice(openEnd + 1, close));
			out.push("</pre>");
			s = run = close + 6;
		} else if (ch && ch.label && html.startsWith("<h2>", s)) {
			const end = html.indexOf("</h2>", s);
			if (end < 0) break;
			flush();
			section++;
			out.push(`<h2 id="s${section}"><span class=secnum>${ch.label}.${section}</span> ${html.slice(s + 4, end)}</h2>`);
			s = run = end + 5;
		} else if (ch && ch.label && html.startsWith("<p class=exercise>", s)) {
			flush();
			exercise++;
			out.push(`<p class=exercise><b>Exercise ${ch.label}-${exercise}.</b> `);
			s = run = s + "<p class=exercise>".length;
		} else if (html.startsWith("<code>", s)) {
			const name = s + 6;
			const end = html.indexOf("</code>", name);
			if (end < 0) break;
			const len = end - name;
			const bare = len > 2 && html.startsWith("()", end - 2) ? len - 2 : len;
			const e = refFind(html.slice(name, name + bare));
			if (e) {
				flush();
				out.push(`<a class=fn href="/reference#${e.name}"><code>${html.slice(name, end)}</code></a>`);
				s = run = end + 7;
			} else {
				s = end + 7;
			}
		} else {
			s++;
		}
	}
	s = html.length;
	flush();
}

// --- Sections and pages ------------------------------------------------------------

function sections(html) {
	const out = [];
	const offs = offsets.get(html);
	let s = 0;
	while (out.length < 32 && (s = html.indexOf("<h2>", s)) >= 0) {
		const end = html.indexOf("</h2>", s);
		if (end < 0) break;
		if (out.length) out.at(-1).body = html.slice(out.at(-1).bodyStart, s);
		out.push({ title: html.slice(s + 4, end), bodyStart: end + 5, body: "", offset: offs[s] });
		s = end;
	}
	if (out.length) out.at(-1).body = html.slice(out.at(-1).bodyStart);
	return out;
}

const pageOf = (ch, offset) => ch.page + Math.floor(offset / PAGE_CHARS);

function numberPages() {
	let page = 1;
	for (const ch of chapters) {
		let len = 0;
		if (ch.html) len = offsets.get(ch.html)[ch.html.length];
		else if (ch.generate === generate_reference)
			for (const r of REFERENCE) len += byteLength(r.proto) + byteLength(r.desc) + 80;
		else len = PAGE_CHARS * 3;
		if (page % 2 === 0) page++;
		ch.page = page;
		ch.pages = Math.floor(len / PAGE_CHARS) + 1;
		page += ch.pages;
	}
}

const findChapter = (slug) => chapters.find((c) => c.slug === slug) ?? null;
const chapterKind = (ch) => (!ch.label ? "" : /[0-9]/.test(ch.label[0]) ? "Chapter" : "Appendix");
const upper = (s) => s.replace(/[a-z]/g, (c) => c.toUpperCase());

// --- Layout ------------------------------------------------------------------------

function pageStart(out, title, description, bodyClass) {
	out.push(
		"<!doctype html>\n<html lang=en>\n<meta charset=utf-8>\n" +
			'<meta name=viewport content="width=device-width, initial-scale=1">\n' +
			`<title>${esc(title)}</title>\n` +
			`<meta name=description content="${esc(description)}">\n` +
			`<link rel=stylesheet href="/book.css?v=${STYLE_VERSION}">\n` +
			"<link rel=icon href=/favicon.svg>\n" +
			`<body class="${bodyClass}">\n` +
			"<nav class=bar><a class=home href=/><span class=wide>The </span>cgull<span class=wide> Book</span></a>" +
			'<span><a href="/#contents">Contents</a> <a href=/reference>Reference</a> ' +
			`<a href=/index>Index</a> <a href="${SOURCE_URL}" target=_blank>Source</a>` +
			"</span></nav>\n",
	);
}

function pageEnd(out) {
	out.push(
		"<p class=colophon>Set in Tinos and Courier Prime. Served by a C " +
			`program on Cloudflare Workers, cgull ${CGULL_VERSION} ` +
			"(<a href=/releases>release notes</a>). " +
			`<a href="${SOURCE_URL}" target=_blank>Source on GitHub</a>, ` +
			"BSD licensed.</p>\n</body>\n</html>\n",
	);
}

function chapterLink(out, ch, rel) {
	const l = rel === "prev" ? "&larr; " : "";
	const r = rel === "next" ? " &rarr;" : "";
	if (ch.label) out.push(`<a rel=${rel} href="/${ch.slug}">${l}${chapterKind(ch)} ${ch.label}. ${ch.title}${r}</a>`);
	else out.push(`<a rel=${rel} href="/${ch.slug}">${l}${ch.title}${r}</a>`);
}

function chapterPage(out, ctx, slug) {
	const ch = findChapter(slug);
	if (!ch) {
		ctx.status = 404;
		errataPage(out, ctx);
		return;
	}
	const i = chapters.indexOf(ch);
	const kind = chapterKind(ch);
	pageStart(
		out,
		ch.label ? `${kind} ${ch.label}. ${ch.title} · The cgull Book` : `${ch.title} · The cgull Book`,
		ch.label
			? `${kind} ${ch.label} of The cgull Book, the manual for cgull: ${ch.title}.`
			: "The index of The cgull Book: every function, macro and topic.",
		"chapter",
	);
	out.push("<main class=sheet>\n");
	if (ch.label)
		out.push(
			`<header class=running><span>${upper(kind)} ${ch.label}</span><span>${upper(ch.title)}</span>` +
				`<span class=folio>${ch.page}</span></header>\n` +
				`<h1 class=chapter><span class=chapnum>${upper(kind)} ${ch.label}</span>${esc(ch.title)}</h1>\n`,
		);
	else
		out.push(
			`<header class=running><span></span><span>${upper(ch.title)}</span>` +
				`<span class=folio>${ch.page}</span></header>\n<h1 class=chapter>${esc(ch.title)}</h1>\n`,
		);
	if (ch.html) renderText(out, ch, ch.html);
	else if (ch.generate === generate_reference) generateReference(out, ch);
	else generateIndex(out, ch);
	out.push("<footer class=turn>");
	if (i > 0) chapterLink(out, chapters[i - 1], "prev");
	else out.push("<a rel=prev href=/>&larr; Contents</a>");
	if (i + 1 < chapters.length) chapterLink(out, chapters[i + 1], "next");
	out.push("</footer>\n</main>\n");
	pageEnd(out);
}

// --- Cover and contents ------------------------------------------------------------

function contents(out) {
	out.push(
		"<h2 id=contents class=plain>Contents</h2>\n<ol class=toc>\n" +
			'<li class=front><a href="/#preface">Preface</a><i></i><span>ix</span></li>\n',
	);
	for (const ch of chapters) {
		if (ch.label)
			out.push(
				`<li class=ch><a href="/${ch.slug}"><span class=n>${chapterKind(ch)} ${ch.label}</span>${esc(ch.title)}</a><i></i>` +
					`<span>${ch.page}</span></li>\n`,
			);
		else out.push(`<li class=ch><a href="/${ch.slug}">${esc(ch.title)}</a><i></i><span>${ch.page}</span></li>\n`);
		if (ch.html) {
			sections(ch.html).forEach((sec, s) =>
				out.push(
					`<li class=sec><a href="/${ch.slug}#s${s + 1}">${ch.label}.${s + 1} ${sec.title}</a><i></i>` +
						`<span>${pageOf(ch, sec.offset)}</span></li>\n`,
				),
			);
		} else if (ch.generate === generate_reference) {
			REFERENCE_GROUPS.forEach((g, n) =>
				out.push(
					`<li class=sec><a href="/reference#s${n + 1}">${ch.label}.${n + 1} ${g}</a><i></i>` +
						`<span>${ch.page + Math.floor((n * ch.pages) / REFERENCE_GROUPS.length)}</span></li>\n`,
				),
			);
		}
	}
	out.push("</ol>\n");
}

function cover(out) {
	pageStart(out, "The cgull Book: Cloudflare Workers in C", DESCRIPTION, "front");
	out.push(
		"<header class=cover>\n" +
			"<h1 class=hidden>The C Gull Programming System</h1>\n" +
			'<svg class=cover-gulls viewBox="0 0 120 60" aria-hidden=true>' +
			'<path d="M4 22 Q14 10 24 22 Q34 10 44 22"/>' +
			'<path d="M62 8 Q69 0 76 8 Q83 0 90 8"/>' +
			'<path d="M84 44 Q92 35 100 44 Q108 35 116 44"/>' +
			"</svg>\n" +
			`<a class=cover-edition href=/releases>Version ${CGULL_VERSION}</a>\n` +
			"<div class=cover-the>THE</div>\n" +
			"<div class=cover-c>C</div>\n" +
			"<div class=cover-title>GULL<br>PROGRAMMING<br>SYSTEM</div>\n" +
			"<div class=cover-stamp>ANSI C<br><small>for</small><br>WASI</div>\n" +
			"<div class=cover-foot><div class=cover-authors>Write Cloudflare Workers in C</div>" +
			"<div class=cover-row><div class=cover-series>EDGE SOFTWARE SERIES</div>" +
			`<button class=copy-prompt type=button data-prompt="${esc(AGENT_PROMPT)}" ` +
			'title="Copies a prompt for your coding agent">Copy prompt</button></div></div>\n' +
			"</header>\n" +
			"<script>\n" +
			"document.querySelector('.copy-prompt').addEventListener('click', async (e) => {\n" +
			"  const b = e.currentTarget;\n" +
			"  try { await navigator.clipboard.writeText(b.dataset.prompt); }\n" +
			"  catch { window.prompt('Copy this prompt for your agent:', b.dataset.prompt); return; }\n" +
			"  b.textContent = 'Copied';\n" +
			"  setTimeout(() => { b.textContent = 'Copy prompt'; }, 2000);\n" +
			"});\n" +
			"</script>\n",
	);
	out.push("<main class=sheet>\n<h2 id=preface class=plain>Preface</h2>\n");
	renderText(out, null, text_preface);
	contents(out);
	out.push("</main>\n");
	pageEnd(out);
}

// --- reference.c -------------------------------------------------------------------

function generateReference(out, ch) {
	renderText(
		out,
		ch,
		"<p>This appendix lists every type, macro and function in " +
			"<code>&lt;cgull.h&gt;</code>, by topic. Strings the functions " +
			"return are valid until the request ends, and need not be freed " +
			"(Chapter 6). Each name also has an entry in the Index.</p>",
	);
	REFERENCE_GROUPS.forEach((group, g) => {
		out.push(`<h2 id="s${g + 1}"><span class=secnum>${ch.label}.${g + 1}</span> ${group}</h2>\n`);
		out.push("<dl class=ref>\n");
		for (const e of REFERENCE) {
			if (e.group !== group) continue;
			out.push(`<dt id="${e.name}"><code>${esc(e.proto)}</code></dt>\n<dd>`);
			renderText(out, null, e.desc);
			out.push("</dd>\n");
		}
		out.push("</dl>\n");
	});
}

// --- Index ---------------------------------------------------------------------------

const lowerAscii = (s) => s.replace(/[A-Z]/g, (c) => c.toLowerCase());
function compareEntries(x, y) {
	const n = Math.min(x.term.length, y.term.length);
	const a = lowerAscii(x.term.slice(0, n));
	const b = lowerAscii(y.term.slice(0, n));
	if (a !== b) return a < b ? -1 : 1;
	if (x.term.length !== y.term.length) return x.term.length - y.term.length;
	if (x.page !== y.page) return x.page - y.page;
	return x.href < y.href ? -1 : x.href > y.href ? 1 : 0;
}

function indexList(out, entries, letters) {
	entries.sort(compareEntries);
	let letter = "";
	out.push("<ul class=index>\n");
	for (const e of entries) {
		const first = e.term[0].toUpperCase();
		if (letters && first !== letter) {
			letter = first;
			out.push(`<li class=letter>${letter}</li>\n`);
		}
		out.push(`<li><a href="${e.href}">${e.code ? "<code>" : ""}${e.term}${e.code ? "</code>" : ""}</a>, ${e.page}</li>\n`);
	}
	out.push("</ul>\n");
}

function generateIndex(out) {
	const ref = findChapter("reference");
	const fns = REFERENCE.map((r, i) => ({
		term: r.name,
		href: `/reference#${r.name}`,
		page: ref.page + Math.floor((i * ref.pages) / REFERENCE.length),
		code: true,
	}));
	const topics = [];
	for (const c of chapters) {
		if (!c.html) continue;
		sections(c.html).forEach((sec, s) =>
			topics.push({ term: sec.title, href: `/${c.slug}#s${s + 1}`, page: pageOf(c, sec.offset), code: false }),
		);
	}
	out.push(
		"<form class=search action=/search><input name=q type=search " +
			'placeholder="Search the book" aria-label="Search the book"> ' +
			"<button>Search</button></form>\n",
	);
	out.push("<div class=index-cols><section><h2 class=plain>Functions and Macros</h2>\n");
	indexList(out, fns, false);
	out.push("</section><section><h2 class=plain>Topics</h2>\n");
	indexList(out, topics, true);
	out.push("</section></div>\n");
}

// --- Search ----------------------------------------------------------------------------

const contains = (hay, needle) => needle.length > 0 && needle.length <= hay.length && lowerAscii(hay).includes(lowerAscii(needle));

function search(out, ctx, q) {
	pageStart(out, `Search: ${q} · The cgull Book`, DESCRIPTION, "chapter");
	out.push(
		"<main class=sheet>\n<header class=running><span></span><span>SEARCH</span>" +
			"<span class=folio></span></header>\n<h1 class=chapter>Search</h1>\n" +
			`<form class=search action=/search><input name=q type=search value="${esc(q)}" ` +
			'aria-label="Search the book"> <button>Search</button></form>\n',
	);
	if (!q) {
		out.push("<p>Type a word, or a function name such as <code>cg_form</code>.</p>");
	} else {
		let found = 0;
		out.push("<ul class=results>\n");
		for (const e of REFERENCE) {
			if (!contains(e.name, q) && !contains(e.desc, q)) continue;
			found++;
			out.push(`<li><a href="/reference#${e.name}"><code>${e.name}</code></a> <span>${esc(e.group)}</span></li>\n`);
		}
		for (const c of chapters) {
			if (!c.html) continue;
			sections(c.html).forEach((sec, s) => {
				if (!contains(sec.title, q) && !contains(sec.body, q)) return;
				found++;
				out.push(
					`<li><a href="/${c.slug}#s${s + 1}">${c.label}.${s + 1} ${sec.title}</a> <span>page ${pageOf(c, sec.offset)}</span></li>\n`,
				);
			});
		}
		out.push("</ul>\n");
		if (!found)
			out.push(`<p>Nothing in the book mentions &ldquo;${esc(q)}&rdquo;. Try the <a href=/index>Index</a>.</p>\n`);
	}
	out.push("</main>\n");
	pageEnd(out);
}

// --- Release notes ---------------------------------------------------------------

function releases(out) {
	pageStart(out, "Release Notes · The cgull Book",
		"What changed in each version of cgull, which lets you write Cloudflare " +
			"Workers in C.",
		"chapter");
	out.push("<main class=sheet>\n<header class=running><span></span><span>RELEASE NOTES</span>" +
		"<span class=folio></span></header>\n<h1 class=chapter>Release Notes</h1>\n");
	renderText(out, null, text_releases);
	out.push("<footer class=turn><a rel=prev href=/>&larr; Contents</a></footer>\n</main>\n");
	pageEnd(out);
}

// --- Errors, middleware and routing ---------------------------------------------------

function errataPage(out, ctx) {
	pageStart(out, "Errata · The cgull Book", DESCRIPTION, "chapter");
	out.push(
		"<main class=sheet>\n<header class=running><span></span><span>ERRATA</span>" +
			"<span class=folio>404</span></header>\n<h1 class=chapter>Errata</h1>\n" +
			`<p>Page 404, line 1: for <code>${esc(ctx.path)}</code>, read <a href=/>the contents</a>. ` +
			"There is no such page in this book.</p>\n</main>\n",
	);
	pageEnd(out);
}

function decode(s) {
	try {
		return decodeURIComponent(s);
	} catch {
		return s;
	}
}

export function handle(request) {
	numberPages();
	const url = new URL(request.url);
	const path = decode(url.pathname);
	const headers = new Headers();

	if (url.hostname === "www.cgull.org")
		return new Response(null, { status: 301, headers: { Location: `https://cgull.org${url.pathname}${url.search}`, "Content-Type": "text/html; charset=utf-8" } });
	if (path.length > 1 && path.endsWith("/"))
		return new Response(null, { status: 301, headers: { Location: path.slice(0, -1), "Content-Type": "text/html; charset=utf-8" } });
	headers.set("Cache-Control", "public, max-age=300");

	const ctx = { status: 200, path };
	const out = [];
	const method = request.method;
	const get = method === "GET" || method === "HEAD";
	const segments = url.pathname.split("/");

	let route = null;
	if (url.pathname === "/") route = "cover";
	else if (url.pathname === "/search") route = "search";
	else if (url.pathname === "/start.md") route = "start";
	else if (url.pathname === "/releases") route = "releases";
	else if (segments.length === 2 && segments[1]) route = "chapter";

	if (route && !get) {
		headers.set("Allow", "GET");
		headers.set("Content-Type", "text/plain; charset=utf-8");
		return new Response("Method not allowed\n", { status: 405, headers });
	}
	if (route === "cover") cover(out);
	else if (route === "search") search(out, ctx, url.searchParams.get("q") ?? "");
	else if (route === "start") {
		headers.set("Content-Type", "text/markdown; charset=utf-8");
		out.push(text_start);
	} else if (route === "releases") releases(out);
	else if (route === "chapter") chapterPage(out, ctx, decode(segments[1]));
	else {
		ctx.status = 404;
		errataPage(out, ctx);
	}
	if (!headers.has("Content-Type")) headers.set("Content-Type", "text/html; charset=utf-8");
	return new Response(method === "HEAD" ? null : out.join(""), { status: ctx.status, headers });
}

export default { fetch: handle };
