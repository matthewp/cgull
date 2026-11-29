// Appendix A: every name in cworker.h. test/docs.test.js checks that none
// is missing.

#include <string.h>

#include "book.h"

const char *const reference_groups[] = {
	"Types and Macros",
	"Routing",
	"The Request",
	"The Response",
	"Strings",
	"The Environment",
};
const size_t reference_groups_len = sizeof reference_groups / sizeof *reference_groups;

const ref_entry reference[] = {
	// --- Types and Macros
	{"cw_req", "Types and Macros", "typedef struct cw_req cw_req;",
	 "The request being handled. It is opaque: read it with the functions in "
	 "A.3. There is only ever one, and it lives until the program exits."},
	{"cw_res", "Types and Macros", "typedef struct cw_res cw_res;",
	 "The response being built. It is opaque: change it with the functions in "
	 "A.4. Nothing is sent until the handler returns; then <code>cw_run</code> "
	 "writes the whole response at once."},
	{"cw_handler", "Types and Macros",
	 "typedef void (*cw_handler)(cw_req *req, cw_res *res);",
	 "A route handler. It reads <code>req</code> and writes "
	 "<code>res</code>; when it returns, the response is sent."},
	{"cw_middleware", "Types and Macros",
	 "typedef bool (*cw_middleware)(cw_req *req, cw_res *res);",
	 "A function that runs before the handler. It returns <code>true</code> "
	 "to carry on, or <code>false</code> to stop and send whatever it has "
	 "written to <code>res</code>."},
	{"CWORKER_VERSION", "Types and Macros", "#define CWORKER_VERSION \"0.1.0\"",
	 "The cworker version, as a string literal. <code>cworker build</code> "
	 "defines it on the command line; the header defines it as "
	 "<code>\"unknown\"</code> otherwise."},

	// --- Routing
	{"cw_route", "Routing",
	 "void cw_route(const char *method, const char *pattern, cw_handler handler);",
	 "Adds a route: requests whose method is <code>method</code> and whose "
	 "path matches <code>pattern</code> go to <code>handler</code>. A method "
	 "of <code>\"*\"</code> matches every method. Routes are tried in the "
	 "order they were added, and the first match wins. Patterns are described "
	 "in Section 3.2. Both strings must outlive the request; string literals "
	 "do."},
	{"cw_get", "Routing", "void cw_get(const char *pattern, cw_handler handler);  /* macro */",
	 "<code>cw_route(\"GET\", pattern, handler)</code>. A GET route also "
	 "answers HEAD requests, without the body."},
	{"cw_post", "Routing", "void cw_post(const char *pattern, cw_handler handler);  /* macro */",
	 "<code>cw_route(\"POST\", pattern, handler)</code>."},
	{"cw_put", "Routing", "void cw_put(const char *pattern, cw_handler handler);  /* macro */",
	 "<code>cw_route(\"PUT\", pattern, handler)</code>."},
	{"cw_patch", "Routing", "void cw_patch(const char *pattern, cw_handler handler);  /* macro */",
	 "<code>cw_route(\"PATCH\", pattern, handler)</code>."},
	{"cw_delete", "Routing", "void cw_delete(const char *pattern, cw_handler handler);  /* macro */",
	 "<code>cw_route(\"DELETE\", pattern, handler)</code>."},
	{"cw_any", "Routing", "void cw_any(const char *pattern, cw_handler handler);  /* macro */",
	 "<code>cw_route(\"*\", pattern, handler)</code>: every method. Use "
	 "<code>cw_method</code> to tell them apart."},
	{"cw_use", "Routing", "void cw_use(cw_middleware middleware);",
	 "Adds middleware. Every request, including ones that will end in a 404 "
	 "or 405, passes through each middleware function in the order they were "
	 "added, before its handler. Route parameters are already set. If one "
	 "returns <code>false</code>, the rest and the handler are skipped."},
	{"cw_not_found", "Routing", "void cw_not_found(cw_handler handler);",
	 "Replaces the default 404 page, which is a line of plain text. The "
	 "status is already 404 when <code>handler</code> runs, but "
	 "<code>cw_html</code> and the other shortcuts set it again, so pass them "
	 "404."},
	{"cw_run", "Routing", "int cw_run(void);",
	 "Reads the request, runs middleware and the matching handler, and "
	 "writes the response to standard output. It returns 0; return that "
	 "from <code>main</code>. Add every route before calling it."},

	// --- The Request
	{"cw_method", "The Request", "const char *cw_method(cw_req *req);",
	 "The request method in capitals: <code>\"GET\"</code>, "
	 "<code>\"POST\"</code>, and so on."},
	{"cw_path", "The Request", "const char *cw_path(cw_req *req);",
	 "The path, percent-decoded, without the query string: "
	 "<code>\"/hello/Ada Lovelace\"</code> for "
	 "<code>/hello/Ada%20Lovelace?x=1</code>."},
	{"cw_param", "The Request", "const char *cw_param(cw_req *req, const char *name);",
	 "The value of the route parameter <code>name</code> (written "
	 "<code>:name</code> in the pattern), percent-decoded, or "
	 "<code>NULL</code> if the route has none by that name. The rest of the "
	 "path matched by a trailing <code>*</code> is <code>cw_param(req, "
	 "\"*\")</code>."},
	{"cw_query", "The Request", "const char *cw_query(cw_req *req, const char *name);",
	 "The first value of <code>name</code> in the query string, decoded "
	 "(<code>+</code> becomes a space), or <code>NULL</code> if it isn't "
	 "there. A name with no <code>=</code> gives <code>\"\"</code>."},
	{"cw_header", "The Request", "const char *cw_header(cw_req *req, const char *name);",
	 "The value of a request header, or <code>NULL</code>. The name is not "
	 "case-sensitive. Repeated headers arrive joined with "
	 "<code>\", \"</code>."},
	{"cw_cookie", "The Request", "const char *cw_cookie(cw_req *req, const char *name);",
	 "The value of the cookie <code>name</code> from the "
	 "<code>Cookie</code> header, percent-decoded, or <code>NULL</code>."},
	{"cw_form", "The Request", "const char *cw_form(cw_req *req, const char *name);",
	 "A field of an <code>application/x-www-form-urlencoded</code> body, "
	 "which is what an HTML <code>&lt;form method=post&gt;</code> sends. "
	 "Decoded like <code>cw_query</code>. <code>NULL</code> if the field is "
	 "missing or the body is of another type. It reads the body with "
	 "<code>cw_body</code>, which can still be called afterwards."},
	{"cw_body", "The Request", "const char *cw_body(cw_req *req, size_t *len);",
	 "The request body, as sent, with a <code>'\\0'</code> added after it so "
	 "text bodies can be used as strings. If <code>len</code> isn't "
	 "<code>NULL</code>, the length (without the <code>'\\0'</code>) is "
	 "stored there; use it for binary bodies, which may contain "
	 "<code>'\\0'</code>. An empty body gives <code>\"\"</code>."},

	// --- The Response
	{"cw_status", "The Response", "void cw_status(cw_res *res, int status);",
	 "Sets the status code. It starts as 200."},
	{"cw_set_header", "The Response",
	 "void cw_set_header(cw_res *res, const char *name, const char *value);",
	 "Sets a response header, replacing any of the same name (not "
	 "case-sensitive). Carriage returns and newlines in either string become "
	 "spaces, so a value can never start a header of its own. A "
	 "<code>NULL</code> value sets an empty one. If no "
	 "<code>Content-Type</code> is set, the response gets <code>text/html; "
	 "charset=utf-8</code>."},
	{"cw_add_header", "The Response",
	 "void cw_add_header(cw_res *res, const char *name, const char *value);",
	 "Like <code>cw_set_header</code>, but keeps any existing headers of the "
	 "same name."},
	{"cw_set_cookie", "The Response",
	 "void cw_set_cookie(cw_res *res, const char *name, const char *value, const char *attrs);",
	 "Adds a <code>Set-Cookie</code> header. <code>attrs</code>, if not "
	 "<code>NULL</code> or empty, follows the value as is, as in "
	 "<code>\"Path=/; HttpOnly; Max-Age=3600\"</code>. The value is not "
	 "encoded; pass it through <code>cw_url_encode</code> if it might hold "
	 "<code>;</code>, spaces or other awkward characters."},
	{"cw_write", "The Response", "void cw_write(cw_res *res, const void *data, size_t len);",
	 "Appends <code>len</code> bytes to the body. The body is kept in memory "
	 "until the handler returns."},
	{"cw_puts", "The Response", "void cw_puts(cw_res *res, const char *s);",
	 "Appends the string <code>s</code> to the body. Unlike "
	 "<code>puts</code>, it adds no newline."},
	{"cw_printf", "The Response", "void cw_printf(cw_res *res, const char *fmt, ...);",
	 "Appends formatted output to the body, with the conversions of "
	 "<code>printf</code>. The compiler checks the arguments against the "
	 "format. It does not escape anything: wrap text from the request in "
	 "<code>cw_esc</code>."},
	{"cw_vprintf", "The Response", "void cw_vprintf(cw_res *res, const char *fmt, va_list ap);",
	 "<code>cw_printf</code> with a <code>va_list</code>, for writing your "
	 "own formatting functions."},
	{"cw_text", "The Response", "void cw_text(cw_res *res, int status, const char *s);",
	 "Sets the status and <code>Content-Type: text/plain; "
	 "charset=utf-8</code>, then appends <code>s</code> (if not "
	 "<code>NULL</code>)."},
	{"cw_html", "The Response", "void cw_html(cw_res *res, int status, const char *s);",
	 "As <code>cw_text</code>, with <code>text/html; charset=utf-8</code>."},
	{"cw_json", "The Response", "void cw_json(cw_res *res, int status, const char *json);",
	 "As <code>cw_text</code>, with <code>application/json</code>. "
	 "<code>json</code> is sent as it is; build it with "
	 "<code>cw_sprintf</code> and <code>cw_json_str</code>."},
	{"cw_redirect", "The Response",
	 "void cw_redirect(cw_res *res, int status, const char *location);",
	 "Sets the status, usually 302, 303 or 307, and the <code>Location</code> "
	 "header. After a form post, use 303 so the browser follows with a "
	 "GET."},

	// --- Strings
	{"cw_esc", "Strings", "char *cw_esc(const char *s);",
	 "A copy of <code>s</code> that is safe in HTML text and in quoted "
	 "attribute values: <code>&amp;</code>, <code>&lt;</code>, "
	 "<code>&gt;</code>, <code>\"</code> and <code>'</code> are replaced by "
	 "entities. <code>NULL</code> gives <code>\"\"</code>."},
	{"cw_json_str", "Strings", "char *cw_json_str(const char *s);",
	 "<code>s</code> as a JSON string literal, quotes included: "
	 "<code>say \"hi\"</code> becomes <code>\"say \\\"hi\\\"\"</code>. Control "
	 "characters are escaped; UTF-8 passes through. <code>NULL</code> gives "
	 "<code>\"\"</code> (the two characters)."},
	{"cw_url_encode", "Strings", "char *cw_url_encode(const char *s);",
	 "<code>s</code> percent-encoded for use in a path segment or a query "
	 "value: every byte but letters, digits and <code>-_.~</code> becomes "
	 "<code>%XX</code>. <code>NULL</code> gives <code>\"\"</code>."},
	{"cw_sprintf", "Strings", "char *cw_sprintf(const char *fmt, ...);",
	 "A new string formatted as by <code>printf</code>, of whatever length "
	 "it needs."},

	// --- The Environment
	{"cw_env", "The Environment", "const char *cw_env(const char *name);",
	 "The value of a Worker variable or secret, or <code>NULL</code>. "
	 "Variables come from <code>\"vars\"</code> in "
	 "<code>wrangler.jsonc</code>, secrets from <code>wrangler secret "
	 "put</code>. Bindings such as KV namespaces are not strings and are not "
	 "visible. The CGI variables of Section 8.2 are here too."},
	{"cw_log", "The Environment", "void cw_log(const char *fmt, ...);",
	 "Writes a formatted line, with a newline added, to standard error, "
	 "which goes to the Worker's logs (<code>wrangler tail</code>, or the "
	 "terminal running <code>cworker dev</code>)."},
};
const size_t reference_len = sizeof reference / sizeof *reference;

const ref_entry *ref_find(const char *name, size_t len) {
	for (size_t i = 0; i < reference_len; i++)
		if (strlen(reference[i].name) == len && memcmp(reference[i].name, name, len) == 0)
			return &reference[i];
	return NULL;
}

void generate_reference(cw_res *res, const chapter *ch) {
	render_text(res, ch,
	            "<p>This appendix lists every type, macro and function in "
	            "<code>&lt;cworker.h&gt;</code>, by topic. Strings the functions "
	            "return are valid until the request ends, and need not be freed "
	            "(Chapter 6). Each name also has an entry in the Index.</p>");
	for (size_t g = 0; g < reference_groups_len; g++) {
		cw_printf(res, "<h2 id=\"s%zu\"><span class=secnum>%s.%zu</span> %s</h2>\n", g + 1,
		          ch->label, g + 1, reference_groups[g]);
		cw_puts(res, "<dl class=ref>\n");
		for (size_t i = 0; i < reference_len; i++) {
			const ref_entry *e = &reference[i];
			if (strcmp(e->group, reference_groups[g]) != 0) continue;
			cw_printf(res, "<dt id=\"%s\"><code>%s</code></dt>\n<dd>", e->name, cw_esc(e->proto));
			render_text(res, NULL, e->desc);
			cw_puts(res, "</dd>\n");
		}
		cw_puts(res, "</dl>\n");
	}
}
