// The cgull Book, served by cgull. The chapters are HTML in pages/,
// built into the program with C23's #embed; this file lays them out as a
// book: a cover, contents with page numbers, running heads, an index.

#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "book.h"

static const char text_preface[] = {
#embed "pages/preface.html"
	, 0};
// Served as is at /start.md, for coding agents.
static const char text_start[] = {
#embed "pages/start.md"
	, 0};
static const char text_tutorial[] = {
#embed "pages/tutorial.html"
	, 0};
static const char text_cli[] = {
#embed "pages/cli.html"
	, 0};
static const char text_routing[] = {
#embed "pages/routing.html"
	, 0};
static const char text_requests[] = {
#embed "pages/requests.html"
	, 0};
static const char text_responses[] = {
#embed "pages/responses.html"
	, 0};
static const char text_memory[] = {
#embed "pages/memory.html"
	, 0};
static const char text_environment[] = {
#embed "pages/environment.html"
	, 0};
static const char text_bindings[] = {
#embed "pages/bindings.html"
	, 0};
static const char text_json[] = {
#embed "pages/json.html"
	, 0};
static const char text_connections[] = {
#embed "pages/connections.html"
	, 0};
static const char text_objects[] = {
#embed "pages/objects.html"
	, 0};
static const char text_internals[] = {
#embed "pages/internals.html"
	, 0};
static const char text_performance[] = {
#embed "pages/performance.html"
	, 0};
// Not a chapter: served at /releases, outside the book's numbering.
static const char text_releases[] = {
#embed "pages/releases.html"
	, 0};

static chapter chapters[] = {
	{"tutorial", "1", "A Tutorial Introduction", text_tutorial, NULL, 0, 0},
	{"cli", "2", "The cgull Command", text_cli, NULL, 0, 0},
	{"routing", "3", "Routing", text_routing, NULL, 0, 0},
	{"requests", "4", "Requests", text_requests, NULL, 0, 0},
	{"responses", "5", "Responses", text_responses, NULL, 0, 0},
	{"memory", "6", "Strings and Memory", text_memory, NULL, 0, 0},
	{"environment", "7", "The Environment", text_environment, NULL, 0, 0},
	{"bindings", "8", "Bindings", text_bindings, NULL, 0, 0},
	{"json", "9", "JSON and Cryptography", text_json, NULL, 0, 0},
	{"connections", "10", "Connections", text_connections, NULL, 0, 0},
	{"objects", "11", "Durable Objects", text_objects, NULL, 0, 0},
	{"internals", "12", "How cgull Works", text_internals, NULL, 0, 0},
	{"reference", "A", "Reference Manual", NULL, generate_reference, 0, 0},
	{"performance", "B", "Performance", text_performance, NULL, 0, 0},
	{"index", NULL, "Index", NULL, generate_index, 0, 0},
};
#define NCHAPTERS (sizeof chapters / sizeof *chapters)

#define SOURCE_URL "https://github.com/matthewp/cgull"

// What "Copy prompt" on the cover puts on the clipboard.
#define AGENT_PROMPT                                                       \
	"Read https://cgull.org/start.md and follow it to start a new cgull " \
	"app (Cloudflare Workers in C) with me."

// Bump when public/book.css changes, so browsers fetch the new one.
#define STYLE_VERSION "13"

// Roughly what a page of the printed book held.
#define PAGE_CHARS 2600

// --- Sections --------------------------------------------------------------

typedef struct {
	const char *title;
	int title_len;
	const char *body;  // the text up to the next section
	size_t body_len;
	size_t offset;     // from the start of the chapter, for page numbers
} section;

// Finds the <h2> sections of a chapter's text. Returns how many, up to max.
static size_t sections(const char *html, section *out, size_t max) {
	size_t n = 0;
	const char *s = html;
	while (n < max && (s = strstr(s, "<h2>"))) {
		const char *end = strstr(s, "</h2>");
		if (!end) break;
		out[n] = (section){s + 4, (int)(end - s - 4), end + 5, 0, (size_t)(s - html)};
		if (n) out[n - 1].body_len = (size_t)(s - out[n - 1].body);
		n++;
		s = end;
	}
	if (n) out[n - 1].body_len = strlen(out[n - 1].body);
	return n;
}

static int page_of(const chapter *ch, size_t offset) {
	return ch->page + (int)(offset / PAGE_CHARS);
}

static void number_pages(void) {
	int page = 1;
	for (size_t i = 0; i < NCHAPTERS; i++) {
		chapter *ch = &chapters[i];
		size_t len = 0;
		if (ch->html) {
			len = strlen(ch->html);
		} else if (ch->generate == generate_reference) {
			for (size_t r = 0; r < reference_len; r++)
				len += strlen(reference[r].proto) + strlen(reference[r].desc) + 80;
		} else {
			len = PAGE_CHARS * 3;
		}
		// Chapters start on a right-hand (odd) page, as in a printed book.
		if (page % 2 == 0) page++;
		ch->page = page;
		ch->pages = (int)(len / PAGE_CHARS) + 1;
		page += ch->pages;
	}
}

static chapter *find_chapter(const char *slug) {
	for (size_t i = 0; i < NCHAPTERS; i++)
		if (strcmp(chapters[i].slug, slug) == 0) return &chapters[i];
	return NULL;
}

static const char *chapter_kind(const chapter *ch) {
	if (!ch->label) return "";
	return isdigit((unsigned char)ch->label[0]) ? "Chapter" : "Appendix";
}

static char *upper(const char *s) {
	char *u = cg_sprintf("%s", s);
	for (char *c = u; *c; c++) *c = (char)toupper((unsigned char)*c);
	return u;
}

static void errata_page(cg_req *req, cg_res *res);

// --- Layout ----------------------------------------------------------------

#define DESCRIPTION                                                        \
	"cgull lets you write Cloudflare Workers in C: a router, request and "  \
	"response helpers, and a command that compiles them to WebAssembly."

static void page_start(cg_res *res, const char *title, const char *description,
                       const char *body_class) {
	cg_printf(res,
	          "<!doctype html>\n<html lang=en>\n<meta charset=utf-8>\n"
	          "<meta name=viewport content=\"width=device-width, initial-scale=1\">\n"
	          "<title>%s</title>\n"
	          "<meta name=description content=\"%s\">\n"
	          "<link rel=stylesheet href=\"/book.css?v=" STYLE_VERSION "\">\n"
	          "<link rel=icon href=/favicon.svg>\n"
	          "<body class=\"%s\">\n"
	          "<nav class=bar><a class=home href=/><span class=wide>The </span>cgull<span class=wide> Book</span></a>"
	          "<span><a href=\"/#contents\">Contents</a> <a href=/reference>Reference</a> "
	          "<a href=/index>Index</a> <a href=\"" SOURCE_URL "\" target=_blank>Source</a>"
	          "</span></nav>\n",
	          cg_esc(title), cg_esc(description), body_class);
}

static void page_end(cg_res *res) {
	cg_printf(res,
	          "<p class=colophon>Set in Tinos and Courier Prime. Served by a C "
	          "program on Cloudflare Workers, cgull %s "
	          "(<a href=/releases>release notes</a>). "
	          "<a href=\"" SOURCE_URL "\" target=_blank>Source on GitHub</a>, "
	          "BSD licensed.</p>\n</body>\n</html>\n",
	          CGULL_VERSION);
}

static void chapter_link(cg_res *res, const chapter *ch, const char *rel) {
	const char *arrow_l = strcmp(rel, "prev") == 0 ? "&larr; " : "";
	const char *arrow_r = strcmp(rel, "next") == 0 ? " &rarr;" : "";
	if (ch->label)
		cg_printf(res, "<a rel=%s href=\"/%s\">%s%s %s. %s%s</a>", rel, ch->slug, arrow_l,
		          chapter_kind(ch), ch->label, ch->title, arrow_r);
	else
		cg_printf(res, "<a rel=%s href=\"/%s\">%s%s%s</a>", rel, ch->slug, arrow_l, ch->title,
		          arrow_r);
}

static void chapter_page(cg_req *req, cg_res *res) {
	chapter *ch = find_chapter(cg_param(req, "chapter"));
	if (!ch) {
		cg_status(res, 404);
		errata_page(req, res);
		return;
	}
	size_t i = (size_t)(ch - chapters);
	const char *kind = chapter_kind(ch);

	page_start(res,
	           ch->label ? cg_sprintf("%s %s. %s · The cgull Book", kind, ch->label, ch->title)
	                     : cg_sprintf("%s · The cgull Book", ch->title),
	           ch->label ? cg_sprintf("%s %s of The cgull Book, the manual for cgull: %s.", kind,
	                                  ch->label, ch->title)
	                     : "The index of The cgull Book: every function, macro and topic.",
	           "chapter");
	cg_puts(res, "<main class=sheet>\n");
	if (ch->label)
		cg_printf(res,
		          "<header class=running><span>%s %s</span><span>%s</span>"
		          "<span class=folio>%d</span></header>\n"
		          "<h1 class=chapter><span class=chapnum>%s %s</span>%s</h1>\n",
		          upper(kind), ch->label, upper(ch->title), ch->page, upper(kind), ch->label,
		          cg_esc(ch->title));
	else
		cg_printf(res,
		          "<header class=running><span></span><span>%s</span>"
		          "<span class=folio>%d</span></header>\n<h1 class=chapter>%s</h1>\n",
		          upper(ch->title), ch->page, cg_esc(ch->title));

	if (ch->html)
		render_text(res, ch, ch->html);
	else
		ch->generate(res, ch);

	cg_puts(res, "<footer class=turn>");
	if (i > 0) chapter_link(res, &chapters[i - 1], "prev");
	else cg_puts(res, "<a rel=prev href=/>&larr; Contents</a>");
	if (i + 1 < NCHAPTERS) chapter_link(res, &chapters[i + 1], "next");
	cg_puts(res, "</footer>\n</main>\n");
	page_end(res);
}

// --- The cover and contents --------------------------------------------------

static void contents(cg_res *res) {
	cg_puts(res, "<h2 id=contents class=plain>Contents</h2>\n<ol class=toc>\n"
	             "<li class=front><a href=\"/#preface\">Preface</a><i></i><span>ix</span></li>\n");
	for (size_t i = 0; i < NCHAPTERS; i++) {
		chapter *ch = &chapters[i];
		if (ch->label)
			cg_printf(res,
			          "<li class=ch><a href=\"/%s\"><span class=n>%s %s</span>%s</a><i></i>"
			          "<span>%d</span></li>\n",
			          ch->slug, chapter_kind(ch), ch->label, cg_esc(ch->title), ch->page);
		else
			cg_printf(res, "<li class=ch><a href=\"/%s\">%s</a><i></i><span>%d</span></li>\n",
			          ch->slug, cg_esc(ch->title), ch->page);

		if (ch->html) {
			section secs[32];
			size_t n = sections(ch->html, secs, 32);
			for (size_t s = 0; s < n; s++)
				cg_printf(res,
				          "<li class=sec><a href=\"/%s#s%zu\">%s.%zu %.*s</a><i></i>"
				          "<span>%d</span></li>\n",
				          ch->slug, s + 1, ch->label, s + 1, secs[s].title_len, secs[s].title,
				          page_of(ch, secs[s].offset));
		} else if (ch->generate == generate_reference) {
			for (size_t g = 0; g < reference_groups_len; g++)
				cg_printf(res, "<li class=sec><a href=\"/reference#s%zu\">%s.%zu %s</a><i></i>"
				               "<span>%d</span></li>\n",
				          g + 1, ch->label, g + 1, reference_groups[g],
				          ch->page + (int)(g * (size_t)ch->pages / reference_groups_len));
		}
	}
	cg_puts(res, "</ol>\n");
}

static void cover(cg_req *req, cg_res *res) {
	page_start(res, "The cgull Book: Cloudflare Workers in C", DESCRIPTION, "front");
	cg_printf(res,
	          "<header class=cover>\n"
	          "<h1 class=hidden>The C Gull Programming System</h1>\n"
	          "<svg class=cover-gulls viewBox=\"0 0 120 60\" aria-hidden=true>"
	          "<path d=\"M4 22 Q14 10 24 22 Q34 10 44 22\"/>"
	          "<path d=\"M62 8 Q69 0 76 8 Q83 0 90 8\"/>"
	          "<path d=\"M84 44 Q92 35 100 44 Q108 35 116 44\"/>"
	          "</svg>\n"
	          "<a class=cover-edition href=/releases>Version %s</a>\n"
	          "<div class=cover-the>THE</div>\n"
	          "<div class=cover-c>C</div>\n"
	          "<div class=cover-title>GULL<br>PROGRAMMING<br>SYSTEM</div>\n"
	          "<div class=cover-stamp>ANSI C<br><small>for</small><br>WASI</div>\n"
	          "<div class=cover-foot><div class=cover-authors>Write Cloudflare Workers in C</div>"
	          "<div class=cover-row><div class=cover-series>EDGE SOFTWARE SERIES</div>"
	          "<button class=copy-prompt type=button data-prompt=\"%s\" "
	          "title=\"Copies a prompt for your coding agent\">Copy prompt</button></div></div>\n"
	          "</header>\n"
	          "<script>\n"
	          "document.querySelector('.copy-prompt').addEventListener('click', async (e) => {\n"
	          "  const b = e.currentTarget;\n"
	          "  try { await navigator.clipboard.writeText(b.dataset.prompt); }\n"
	          "  catch { window.prompt('Copy this prompt for your agent:', b.dataset.prompt); return; }\n"
	          "  b.textContent = 'Copied';\n"
	          "  setTimeout(() => { b.textContent = 'Copy prompt'; }, 2000);\n"
	          "});\n"
	          "</script>\n",
	          CGULL_VERSION, cg_esc(AGENT_PROMPT));
	cg_puts(res, "<main class=sheet>\n<h2 id=preface class=plain>Preface</h2>\n");
	render_text(res, NULL, text_preface);
	contents(res);
	cg_puts(res, "</main>\n");
	page_end(res);
}

// --- The index -----------------------------------------------------------------

typedef struct {
	const char *term;
	int term_len;
	char *href;
	int page;
	bool code;
} index_entry;

static int compare_entries(const void *a, const void *b) {
	const index_entry *x = a, *y = b;
	int n = x->term_len < y->term_len ? x->term_len : y->term_len;
	int c = strncasecmp(x->term, y->term, (size_t)n);
	if (c) return c;
	if (x->term_len != y->term_len) return x->term_len - y->term_len;
	// The same term twice (two sections called "Cookies"): in page order.
	return x->page != y->page ? x->page - y->page : strcmp(x->href, y->href);
}

static void index_list(cg_res *res, index_entry *entries, size_t n, bool letters) {
	qsort(entries, n, sizeof *entries, compare_entries);
	char letter = 0;
	cg_puts(res, "<ul class=index>\n");
	for (size_t i = 0; i < n; i++) {
		index_entry *e = &entries[i];
		char first = (char)toupper((unsigned char)e->term[0]);
		if (letters && first != letter) {
			letter = first;
			cg_printf(res, "<li class=letter>%c</li>\n", letter);
		}
		cg_printf(res, "<li><a href=\"%s\">%s%.*s%s</a>, %d</li>\n", e->href,
		          e->code ? "<code>" : "", e->term_len, e->term, e->code ? "</code>" : "",
		          e->page);
	}
	cg_puts(res, "</ul>\n");
}

void generate_index(cg_res *res, const chapter *ch) {
	chapter *ref = find_chapter("reference");
	index_entry *fns = calloc(reference_len, sizeof *fns);
	for (size_t i = 0; i < reference_len; i++)
		fns[i] = (index_entry){reference[i].name, (int)strlen(reference[i].name),
		                       cg_sprintf("/reference#%s", reference[i].name),
		                       ref->page + (int)(i * (size_t)ref->pages / reference_len), true};

	index_entry *topics = calloc(NCHAPTERS * 32, sizeof *topics);
	size_t ntopics = 0;
	for (size_t c = 0; c < NCHAPTERS; c++) {
		if (!chapters[c].html) continue;
		section secs[32];
		size_t n = sections(chapters[c].html, secs, 32);
		for (size_t s = 0; s < n; s++)
			topics[ntopics++] = (index_entry){secs[s].title, secs[s].title_len,
			                                  cg_sprintf("/%s#s%zu", chapters[c].slug, s + 1),
			                                  page_of(&chapters[c], secs[s].offset), false};
	}

	cg_puts(res, "<form class=search action=/search><input name=q type=search "
	             "placeholder=\"Search the book\" aria-label=\"Search the book\"> "
	             "<button>Search</button></form>\n");
	cg_puts(res, "<div class=index-cols><section><h2 class=plain>Functions and Macros</h2>\n");
	index_list(res, fns, reference_len, false);
	cg_puts(res, "</section><section><h2 class=plain>Topics</h2>\n");
	index_list(res, topics, ntopics, true);
	cg_puts(res, "</section></div>\n");
}

// --- Search ----------------------------------------------------------------

static bool contains(const char *hay, size_t hay_len, const char *needle) {
	size_t n = strlen(needle);
	if (!n || n > hay_len) return false;
	int first = tolower((unsigned char)needle[0]);
	for (size_t i = 0; i + n <= hay_len; i++)
		if (tolower((unsigned char)hay[i]) == first && strncasecmp(hay + i, needle, n) == 0)
			return true;
	return false;
}

static void search(cg_req *req, cg_res *res) {
	const char *q = cg_query(req, "q");
	if (!q) q = "";
	page_start(res, cg_sprintf("Search: %s · The cgull Book", q), DESCRIPTION, "chapter");
	cg_printf(res,
	          "<main class=sheet>\n<header class=running><span></span><span>SEARCH</span>"
	          "<span class=folio></span></header>\n<h1 class=chapter>Search</h1>\n"
	          "<form class=search action=/search><input name=q type=search value=\"%s\" "
	          "aria-label=\"Search the book\"> <button>Search</button></form>\n",
	          cg_esc(q));
	if (!*q) {
		cg_puts(res, "<p>Type a word, or a function name such as <code>cg_form</code>.</p>");
	} else {
		int found = 0;
		cg_puts(res, "<ul class=results>\n");
		for (size_t i = 0; i < reference_len; i++) {
			const ref_entry *e = &reference[i];
			if (!contains(e->name, strlen(e->name), q) && !contains(e->desc, strlen(e->desc), q))
				continue;
			found++;
			cg_printf(res, "<li><a href=\"/reference#%s\"><code>%s</code></a> <span>%s</span></li>\n",
			          e->name, e->name, cg_esc(e->group));
		}
		for (size_t c = 0; c < NCHAPTERS; c++) {
			if (!chapters[c].html) continue;
			section secs[32];
			size_t n = sections(chapters[c].html, secs, 32);
			for (size_t s = 0; s < n; s++) {
				if (!contains(secs[s].title, (size_t)secs[s].title_len, q) &&
				    !contains(secs[s].body, secs[s].body_len, q))
					continue;
				found++;
				cg_printf(res, "<li><a href=\"/%s#s%zu\">%s.%zu %.*s</a> <span>page %d</span></li>\n",
				          chapters[c].slug, s + 1, chapters[c].label, s + 1, secs[s].title_len,
				          secs[s].title, page_of(&chapters[c], secs[s].offset));
			}
		}
		cg_puts(res, "</ul>\n");
		if (!found)
			cg_printf(res, "<p>Nothing in the book mentions &ldquo;%s&rdquo;. Try the "
			               "<a href=/index>Index</a>.</p>\n",
			          cg_esc(q));
	}
	cg_puts(res, "</main>\n");
	page_end(res);
}

// --- For agents ---------------------------------------------------------------

static void start_md(cg_req *req, cg_res *res) {
	cg_set_header(res, "Content-Type", "text/markdown; charset=utf-8");
	cg_puts(res, text_start);
}

// --- Release notes -----------------------------------------------------------

static void releases(cg_req *req, cg_res *res) {
	page_start(res, "Release Notes · The cgull Book",
	           "What changed in each version of cgull, which lets you write Cloudflare "
	           "Workers in C.",
	           "chapter");
	cg_puts(res, "<main class=sheet>\n<header class=running><span></span><span>RELEASE NOTES</span>"
	             "<span class=folio></span></header>\n<h1 class=chapter>Release Notes</h1>\n");
	render_text(res, NULL, text_releases);
	cg_puts(res, "<footer class=turn><a rel=prev href=/>&larr; Contents</a></footer>\n</main>\n");
	page_end(res);
}

// --- Errors and middleware ---------------------------------------------------

static void errata_page(cg_req *req, cg_res *res) {
	page_start(res, "Errata · The cgull Book", DESCRIPTION, "chapter");
	cg_printf(res,
	          "<main class=sheet>\n<header class=running><span></span><span>ERRATA</span>"
	          "<span class=folio>404</span></header>\n<h1 class=chapter>Errata</h1>\n"
	          "<p>Page 404, line 1: for <code>%s</code>, read <a href=/>the contents</a>. "
	          "There is no such page in this book.</p>\n</main>\n",
	          cg_esc(cg_path(req)));
	page_end(res);
}

static void not_found(cg_req *req, cg_res *res) {
	cg_status(res, 404);
	errata_page(req, res);
}

// Sends www.cgull.org to cgull.org, drops a trailing slash, so /routing/
// and /routing are one page, and lets browsers and Cloudflare's cache keep
// pages for a while.
static bool tidy(cg_req *req, cg_res *res) {
	const char *host = cg_env("SERVER_NAME");
	if (host && strcmp(host, "www.cgull.org") == 0) {
		const char *uri = cg_env("REQUEST_URI");
		cg_redirect(res, 301, cg_sprintf("https://cgull.org%s", uri ? uri : "/"));
		return false;
	}
	const char *path = cg_path(req);
	size_t len = strlen(path);
	if (len > 1 && path[len - 1] == '/') {
		cg_redirect(res, 301, cg_sprintf("%.*s", (int)(len - 1), path));
		return false;
	}
	cg_set_header(res, "Cache-Control", "public, max-age=300");
	return true;
}

int main(void) {
	number_pages();
	cg_use(tidy);
	cg_get("/", cover);
	cg_get("/search", search);
	cg_get("/start.md", start_md);  // before /:chapter, which would take it
	cg_get("/releases", releases);
	cg_get("/:chapter", chapter_page);
	cg_not_found(not_found);
	return cg_run();
}
