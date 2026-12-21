// Appendix A: every name in cgull.h. test/docs.test.js checks that none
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
	"Outgoing Requests",
	"Bindings",
	"KV",
	"D1 and Rows",
	"R2",
	"JSON",
	"Encodings and Crypto",
	"Connections",
	"Rooms",
	"Cron",
	"Durable Objects",
};
const size_t reference_groups_len = sizeof reference_groups / sizeof *reference_groups;

const ref_entry reference[] = {
	// --- Types and Macros
	{"cg_req", "Types and Macros", "typedef struct cg_req cg_req;",
	 "The request being handled. It is opaque: read it with the functions in "
	 "A.3. There is only ever one, and it lives until the program exits."},
	{"cg_res", "Types and Macros", "typedef struct cg_res cg_res;",
	 "The response being built. It is opaque: change it with the functions in "
	 "A.4. Nothing is sent until the handler returns; then <code>cg_run</code> "
	 "writes the whole response at once."},
	{"cg_handler", "Types and Macros",
	 "typedef void (*cg_handler)(cg_req *req, cg_res *res);",
	 "A route handler. It reads <code>req</code> and writes "
	 "<code>res</code>; when it returns, the response is sent."},
	{"cg_middleware", "Types and Macros",
	 "typedef bool (*cg_middleware)(cg_req *req, cg_res *res);",
	 "A function that runs before the handler. It returns <code>true</code> "
	 "to carry on, or <code>false</code> to stop and send whatever it has "
	 "written to <code>res</code>."},
	{"CGULL_VERSION", "Types and Macros", "#define CGULL_VERSION \"0.9.1\"",
	 "The cgull version, as a string literal. <code>cgull build</code> "
	 "defines it on the command line; the header defines it as "
	 "<code>\"unknown\"</code> otherwise."},

	// --- Routing
	{"cg_route", "Routing",
	 "void cg_route(const char *method, const char *pattern, cg_handler handler);",
	 "Adds a route: requests whose method is <code>method</code> and whose "
	 "path matches <code>pattern</code> go to <code>handler</code>. A method "
	 "of <code>\"*\"</code> matches every method. Routes are tried in the "
	 "order they were added, and the first match wins. Patterns are described "
	 "in Section 3.2. Both strings must outlive the request; string literals "
	 "do."},
	{"cg_get", "Routing", "void cg_get(const char *pattern, cg_handler handler);  /* macro */",
	 "<code>cg_route(\"GET\", pattern, handler)</code>. A GET route also "
	 "answers HEAD requests, without the body."},
	{"cg_post", "Routing", "void cg_post(const char *pattern, cg_handler handler);  /* macro */",
	 "<code>cg_route(\"POST\", pattern, handler)</code>."},
	{"cg_put", "Routing", "void cg_put(const char *pattern, cg_handler handler);  /* macro */",
	 "<code>cg_route(\"PUT\", pattern, handler)</code>."},
	{"cg_patch", "Routing", "void cg_patch(const char *pattern, cg_handler handler);  /* macro */",
	 "<code>cg_route(\"PATCH\", pattern, handler)</code>."},
	{"cg_delete", "Routing", "void cg_delete(const char *pattern, cg_handler handler);  /* macro */",
	 "<code>cg_route(\"DELETE\", pattern, handler)</code>."},
	{"cg_any", "Routing", "void cg_any(const char *pattern, cg_handler handler);  /* macro */",
	 "<code>cg_route(\"*\", pattern, handler)</code>: every method. Use "
	 "<code>cg_method</code> to tell them apart."},
	{"cg_use", "Routing", "void cg_use(cg_middleware middleware);",
	 "Adds middleware. Every request, including ones that will end in a 404 "
	 "or 405, passes through each middleware function in the order they were "
	 "added, before its handler. Route parameters are already set. If one "
	 "returns <code>false</code>, the rest and the handler are skipped."},
	{"cg_not_found", "Routing", "void cg_not_found(cg_handler handler);",
	 "Replaces the default 404 page, which is a line of plain text. The "
	 "status is already 404 when <code>handler</code> runs, but "
	 "<code>cg_html</code> and the other shortcuts set it again, so pass them "
	 "404."},
	{"cg_run", "Routing", "int cg_run(void);",
	 "Reads the request, runs middleware and the matching handler, and "
	 "writes the response to standard output. It returns 0; return that "
	 "from <code>main</code>. Add every route before calling it."},

	// --- The Request
	{"cg_method", "The Request", "const char *cg_method(cg_req *req);",
	 "The request method in capitals: <code>\"GET\"</code>, "
	 "<code>\"POST\"</code>, and so on."},
	{"cg_path", "The Request", "const char *cg_path(cg_req *req);",
	 "The path, percent-decoded, without the query string: "
	 "<code>\"/hello/Ada Lovelace\"</code> for "
	 "<code>/hello/Ada%20Lovelace?x=1</code>."},
	{"cg_param", "The Request", "const char *cg_param(cg_req *req, const char *name);",
	 "The value of the route parameter <code>name</code> (written "
	 "<code>:name</code> in the pattern), percent-decoded, or "
	 "<code>NULL</code> if the route has none by that name. The rest of the "
	 "path matched by a trailing <code>*</code> is <code>cg_param(req, "
	 "\"*\")</code>."},
	{"cg_query", "The Request", "const char *cg_query(cg_req *req, const char *name);",
	 "The first value of <code>name</code> in the query string, decoded "
	 "(<code>+</code> becomes a space), or <code>NULL</code> if it isn't "
	 "there. A name with no <code>=</code> gives <code>\"\"</code>."},
	{"cg_header", "The Request", "const char *cg_header(cg_req *req, const char *name);",
	 "The value of a request header, or <code>NULL</code>. The name is not "
	 "case-sensitive. Repeated headers arrive joined with "
	 "<code>\", \"</code>."},
	{"cg_cookie", "The Request", "const char *cg_cookie(cg_req *req, const char *name);",
	 "The value of the cookie <code>name</code> from the "
	 "<code>Cookie</code> header, percent-decoded, or <code>NULL</code>."},
	{"cg_form", "The Request", "const char *cg_form(cg_req *req, const char *name);",
	 "A field of an <code>application/x-www-form-urlencoded</code> body, "
	 "which is what an HTML <code>&lt;form method=post&gt;</code> sends. "
	 "Decoded like <code>cg_query</code>. <code>NULL</code> if the field is "
	 "missing or the body is of another type. It reads the body with "
	 "<code>cg_body</code>, which can still be called afterwards."},
	{"cg_body", "The Request", "const char *cg_body(cg_req *req, size_t *len);",
	 "The request body, as sent, with a <code>'\\0'</code> added after it so "
	 "text bodies can be used as strings. If <code>len</code> isn't "
	 "<code>NULL</code>, the length (without the <code>'\\0'</code>) is "
	 "stored there; use it for binary bodies, which may contain "
	 "<code>'\\0'</code>. An empty body gives <code>\"\"</code>."},

	// --- The Response
	{"cg_status", "The Response", "void cg_status(cg_res *res, int status);",
	 "Sets the status code. It starts as 200."},
	{"cg_set_header", "The Response",
	 "void cg_set_header(cg_res *res, const char *name, const char *value);",
	 "Sets a response header, replacing any of the same name (not "
	 "case-sensitive). Carriage returns and newlines in either string become "
	 "spaces, so a value can never start a header of its own. A "
	 "<code>NULL</code> value sets an empty one. If no "
	 "<code>Content-Type</code> is set, the response gets <code>text/html; "
	 "charset=utf-8</code>."},
	{"cg_add_header", "The Response",
	 "void cg_add_header(cg_res *res, const char *name, const char *value);",
	 "Like <code>cg_set_header</code>, but keeps any existing headers of the "
	 "same name."},
	{"cg_set_cookie", "The Response",
	 "void cg_set_cookie(cg_res *res, const char *name, const char *value, const char *attrs);",
	 "Adds a <code>Set-Cookie</code> header. <code>attrs</code>, if not "
	 "<code>NULL</code> or empty, follows the value as is, as in "
	 "<code>\"Path=/; HttpOnly; Max-Age=3600\"</code>. The value is not "
	 "encoded; pass it through <code>cg_url_encode</code> if it might hold "
	 "<code>;</code>, spaces or other awkward characters."},
	{"cg_write", "The Response", "void cg_write(cg_res *res, const void *data, size_t len);",
	 "Appends <code>len</code> bytes to the body. The body is kept in memory "
	 "until the handler returns."},
	{"cg_puts", "The Response", "void cg_puts(cg_res *res, const char *s);",
	 "Appends the string <code>s</code> to the body. Unlike "
	 "<code>puts</code>, it adds no newline."},
	{"cg_printf", "The Response", "void cg_printf(cg_res *res, const char *fmt, ...);",
	 "Appends formatted output to the body, with the conversions of "
	 "<code>printf</code>. The compiler checks the arguments against the "
	 "format. It does not escape anything: wrap text from the request in "
	 "<code>cg_esc</code>."},
	{"cg_vprintf", "The Response", "void cg_vprintf(cg_res *res, const char *fmt, va_list ap);",
	 "<code>cg_printf</code> with a <code>va_list</code>, for writing your "
	 "own formatting functions."},
	{"cg_text", "The Response", "void cg_text(cg_res *res, int status, const char *s);",
	 "Sets the status and <code>Content-Type: text/plain; "
	 "charset=utf-8</code>, then appends <code>s</code> (if not "
	 "<code>NULL</code>)."},
	{"cg_html", "The Response", "void cg_html(cg_res *res, int status, const char *s);",
	 "As <code>cg_text</code>, with <code>text/html; charset=utf-8</code>."},
	{"cg_json", "The Response", "void cg_json(cg_res *res, int status, const char *json);",
	 "As <code>cg_text</code>, with <code>application/json</code>. "
	 "<code>json</code> is sent as it is; build it with "
	 "<code>cg_sprintf</code> and <code>cg_json_str</code>."},
	{"cg_redirect", "The Response",
	 "void cg_redirect(cg_res *res, int status, const char *location);",
	 "Sets the status, usually 302, 303 or 307, and the <code>Location</code> "
	 "header. After a form post, use 303 so the browser follows with a "
	 "GET."},

	// --- Strings
	{"cg_esc", "Strings", "char *cg_esc(const char *s);",
	 "A copy of <code>s</code> that is safe in HTML text and in quoted "
	 "attribute values: <code>&amp;</code>, <code>&lt;</code>, "
	 "<code>&gt;</code>, <code>\"</code> and <code>'</code> are replaced by "
	 "entities. <code>NULL</code> gives <code>\"\"</code>."},
	{"cg_json_str", "Strings", "char *cg_json_str(const char *s);",
	 "<code>s</code> as a JSON string literal, quotes included: "
	 "<code>say \"hi\"</code> becomes <code>\"say \\\"hi\\\"\"</code>. Control "
	 "characters are escaped; UTF-8 passes through. <code>NULL</code> gives "
	 "<code>\"\"</code> (the two characters)."},
	{"cg_url_encode", "Strings", "char *cg_url_encode(const char *s);",
	 "<code>s</code> percent-encoded for use in a path segment or a query "
	 "value: every byte but letters, digits and <code>-_.~</code> becomes "
	 "<code>%XX</code>. <code>NULL</code> gives <code>\"\"</code>."},
	{"cg_sprintf", "Strings", "char *cg_sprintf(const char *fmt, ...);",
	 "A new string formatted as by <code>printf</code>, of whatever length "
	 "it needs."},

	// --- The Environment
	{"cg_env", "The Environment", "const char *cg_env(const char *name);",
	 "The value of a Worker variable or secret, or <code>NULL</code>: one "
	 "declared with <code>bindings.text</code> or <code>bindings.secret</code> "
	 "in <code>cloudflare.config.ts</code> (Section 7.1). Bindings such as KV "
	 "namespaces are not strings and are not visible. The CGI variables of "
	 "Section 12.2 are here too."},
	{"cg_log", "The Environment", "void cg_log(const char *fmt, ...);",
	 "Writes a formatted line, with a newline added, to standard error, "
	 "which goes to the Worker's logs: the terminal running <code>cf "
	 "dev</code>, or Workers Logs for a deployed Worker (Section 7.2)."},

	// --- Outgoing Requests
	{"cg_fetch", "Outgoing Requests", "typedef struct cg_fetch cg_fetch;",
	 "An outgoing HTTP request and, once sent, its response. It is opaque, "
	 "and lives until the request being handled ends. Chapter 7 shows it in "
	 "use."},
	{"cg_fetch_new", "Outgoing Requests",
	 "cg_fetch *cg_fetch_new(const char *method, const char *url);",
	 "Starts a request. <code>method</code> is <code>\"GET\"</code>, "
	 "<code>\"POST\"</code> and so on; <code>NULL</code> means GET. Nothing "
	 "is sent until <code>cg_fetch_send</code>. A <code>url</code> of the form "
	 "<code>do://BINDING/name/path</code> goes to the Durable Object called "
	 "<code>name</code> (Chapter 11)."},
	{"cg_fetch_set_header", "Outgoing Requests",
	 "void cg_fetch_set_header(cg_fetch *f, const char *name, const char *value);",
	 "Adds a request header. As with <code>cg_set_header</code>, carriage "
	 "returns and newlines become spaces."},
	{"cg_fetch_set_body", "Outgoing Requests",
	 "void cg_fetch_set_body(cg_fetch *f, const void *data, size_t len);",
	 "Sets the request body. The data is not copied, so it must last until "
	 "<code>cg_fetch_send</code>. Set a <code>Content-Type</code> header to "
	 "say what it is. GET and HEAD requests can't have one; sending one fails "
	 "with an error."},
	{"cg_fetch_send", "Outgoing Requests", "int cg_fetch_send(cg_fetch *f);",
	 "Sends the request and waits for the whole response, following "
	 "redirects. Returns the status, or 0 if there was no response: a "
	 "malformed URL, a host that doesn't answer, a refused connection. The "
	 "program is suspended while it waits, which uses no CPU time. Calling it "
	 "again returns the same status without sending again. In a native build "
	 "it always returns 0, with an error saying why."},
	{"cg_fetch_status", "Outgoing Requests", "int cg_fetch_status(cg_fetch *f);",
	 "The response's status, as <code>cg_fetch_send</code> returned it. A 404 "
	 "or 500 is a response like any other."},
	{"cg_fetch_body", "Outgoing Requests",
	 "const char *cg_fetch_body(cg_fetch *f, size_t *len);",
	 "The response body, with a <code>'\\0'</code> added after it, as for "
	 "<code>cg_body</code>; <code>\"\"</code> if there was none. The length "
	 "is stored in <code>len</code> if it isn't <code>NULL</code>."},
	{"cg_fetch_header", "Outgoing Requests",
	 "const char *cg_fetch_header(cg_fetch *f, const char *name);",
	 "A response header, or <code>NULL</code>. The name is not "
	 "case-sensitive."},
	{"cg_fetch_error", "Outgoing Requests", "const char *cg_fetch_error(cg_fetch *f);",
	 "Why there was no response, or <code>NULL</code> if there was one. "
	 "Meant for logs, not for visitors."},
	{"cg_fetch_get", "Outgoing Requests", "cg_fetch *cg_fetch_get(const char *url);",
	 "<code>cg_fetch_new(\"GET\", url)</code> and <code>cg_fetch_send</code> "
	 "in one. Check the result with <code>cg_fetch_status</code>."},

	// --- Bindings
	{"cg_error", "Bindings", "const char *cg_error(void);",
	 "Why the last binding call failed, or <code>NULL</code> if it succeeded. Every binding call sets it, so read it straight after the call. A <code>cg_kv_get</code> of a missing key leaves it <code>NULL</code>. Meant for logs."},
	{"cg_call", "Bindings", "const char *cg_call(const char *binding, const char *method, const char *args_json);",
	 "Calls <code>env[binding][method](...)</code> with the arguments in <code>args_json</code>, a JSON array (<code>NULL</code> for none), waits for the result, and returns it as JSON: <code>\"null\"</code> if it returned nothing. <code>NULL</code> on failure, with <code>cg_error</code> saying why. For Workers AI, Queues and other bindings without functions of their own; see Section 8.6."},

	// --- KV
	{"cg_kv_get", "KV", "const char *cg_kv_get(const char *ns, const char *key, size_t *len);",
	 "The value of <code>key</code> in the KV namespace bound as <code>ns</code>, with a <code>'\\0'</code> after it, and its length in <code>len</code> if that isn't <code>NULL</code>. <code>NULL</code> if the key isn't there (and then <code>cg_error</code> is <code>NULL</code>) or the call failed."},
	{"cg_kv_put", "KV", "bool cg_kv_put(const char *ns, const char *key, const void *value, size_t len, long ttl);",
	 "Stores <code>len</code> bytes under <code>key</code>. With a <code>ttl</code> above 0, KV forgets the key that many seconds later; KV's shortest is 60. Returns <code>false</code> on failure."},
	{"cg_kv_delete", "KV", "bool cg_kv_delete(const char *ns, const char *key);",
	 "Removes <code>key</code>. Removing a key that isn't there succeeds."},
	{"cg_kv_list", "KV", "cg_rows *cg_kv_list(const char *ns, const char *prefix, int limit);",
	 "Up to <code>limit</code> keys (0 for KV's default, 1000) beginning with <code>prefix</code> (<code>NULL</code> for any), in order, as rows with the columns <code>\"name\"</code> and <code>\"expiration\"</code> (a Unix time, or NULL). Only the first page; <code>NULL</code> on failure."},

	// --- D1 and Rows
	{"cg_d1", "D1 and Rows", "typedef struct cg_d1 cg_d1;",
	 "A prepared D1 query, collecting the values bound to it."},
	{"cg_d1_prepare", "D1 and Rows", "cg_d1 *cg_d1_prepare(const char *db, const char *sql);",
	 "Starts a query on the D1 database bound as <code>db</code>. Write <code>?</code> in <code>sql</code> for each value, and bind them in order with the functions below. Nothing is sent until <code>cg_d1_exec</code>."},
	{"cg_d1_bind_text", "D1 and Rows", "void cg_d1_bind_text(cg_d1 *q, const char *s);",
	 "Binds the next <code>?</code> to a string; <code>NULL</code> binds NULL. The string is never part of the SQL, so it needs no escaping."},
	{"cg_d1_bind_int", "D1 and Rows", "void cg_d1_bind_int(cg_d1 *q, long long n);",
	 "Binds the next <code>?</code> to an integer."},
	{"cg_d1_bind_real", "D1 and Rows", "void cg_d1_bind_real(cg_d1 *q, double d);",
	 "Binds the next <code>?</code> to a floating-point number."},
	{"cg_d1_bind_blob", "D1 and Rows", "void cg_d1_bind_blob(cg_d1 *q, const void *data, size_t len);",
	 "Binds the next <code>?</code> to <code>len</code> bytes."},
	{"cg_d1_bind_null", "D1 and Rows", "void cg_d1_bind_null(cg_d1 *q);",
	 "Binds the next <code>?</code> to NULL."},
	{"cg_d1_exec", "D1 and Rows", "cg_rows *cg_d1_exec(cg_d1 *q);",
	 "Runs the query and waits for the result: the rows it selected (none, for most writes), with <code>cg_rows_changes</code> and <code>cg_rows_last_id</code> for writes. <code>NULL</code> on failure, such as a mistake in the SQL, with <code>cg_error</code> saying why."},
	{"cg_d1_query", "D1 and Rows", "cg_rows *cg_d1_query(const char *db, const char *sql);",
	 "<code>cg_d1_prepare</code> and <code>cg_d1_exec</code>, for SQL with nothing to bind."},
	{"cg_rows", "D1 and Rows", "typedef struct cg_rows cg_rows;",
	 "The result of a query or a KV listing: rows of named columns. Every function that reads it accepts <code>NULL</code>, so a failed query reads as no rows."},
	{"cg_rows_count", "D1 and Rows", "int cg_rows_count(cg_rows *r);",
	 "The number of rows. Rows are numbered from 0."},
	{"cg_rows_columns", "D1 and Rows", "int cg_rows_columns(cg_rows *r);",
	 "The number of columns. D1 gives none when no rows were selected."},
	{"cg_rows_column", "D1 and Rows", "const char *cg_rows_column(cg_rows *r, int i);",
	 "The name of column <code>i</code>, counting from 0, or <code>NULL</code>."},
	{"cg_rows_changes", "D1 and Rows", "long long cg_rows_changes(cg_rows *r);",
	 "For a write, the number of rows it changed."},
	{"cg_rows_last_id", "D1 and Rows", "long long cg_rows_last_id(cg_rows *r);",
	 "For an insert, the rowid of the last row inserted."},
	{"cg_row_text", "D1 and Rows", "const char *cg_row_text(cg_rows *r, int row, const char *col);",
	 "The value in column <code>col</code> of row <code>row</code> as text, with numbers written out; <code>NULL</code> for SQL NULL, a missing row or an unknown column."},
	{"cg_row_int", "D1 and Rows", "long long cg_row_int(cg_rows *r, int row, const char *col);",
	 "The value as an integer; 0 for NULL, text that isn't a number, or a missing value."},
	{"cg_row_real", "D1 and Rows", "double cg_row_real(cg_rows *r, int row, const char *col);",
	 "The value as a <code>double</code>; 0 when <code>cg_row_int</code> would give 0."},
	{"cg_row_null", "D1 and Rows", "bool cg_row_null(cg_rows *r, int row, const char *col);",
	 "Whether the value is NULL, or missing."},
	{"cg_row_blob", "D1 and Rows", "const void *cg_row_blob(cg_rows *r, int row, const char *col, size_t *len);",
	 "The value's bytes, and their number in <code>len</code>: for BLOB columns, which may contain <code>'\\0'</code>. <code>NULL</code> for NULL."},

	// --- R2
	{"cg_r2_get", "R2", "const char *cg_r2_get(const char *bucket, const char *key, size_t *len);",
	 "The contents of the object <code>key</code> in the R2 bucket bound as <code>bucket</code>, read into memory, with a <code>'\\0'</code> after it and its length in <code>len</code>. <code>NULL</code> if there is no such object (with <code>cg_error</code> <code>NULL</code>) or the call failed. To send an object to a visitor, <code>cg_r2_serve</code> is better."},
	{"cg_r2_put", "R2", "bool cg_r2_put(const char *bucket, const char *key, const void *data, size_t len, const char *content_type);",
	 "Stores <code>len</code> bytes as the object <code>key</code>, replacing any already there, with <code>content_type</code> kept for when it is served (<code>NULL</code> for none). <code>false</code> on failure."},
	{"cg_r2_delete", "R2", "bool cg_r2_delete(const char *bucket, const char *key);",
	 "Removes the object. Removing one that isn't there succeeds."},
	{"cg_r2_head", "R2", "cg_rows *cg_r2_head(const char *bucket, const char *key);",
	 "The object's details without its contents: one row with the columns <code>\"key\"</code>, <code>\"size\"</code> (bytes), <code>\"uploaded\"</code> (an ISO 8601 time), <code>\"etag\"</code> and <code>\"content_type\"</code>. <code>NULL</code> if there is no such object."},
	{"cg_r2_list", "R2", "cg_rows *cg_r2_list(const char *bucket, const char *prefix, int limit);",
	 "Up to <code>limit</code> objects (0 for R2's default, 1000) whose keys begin with <code>prefix</code> (<code>NULL</code> for any), in key order, as rows with the columns of <code>cg_r2_head</code>. Only the first page; <code>NULL</code> on failure."},
	{"cg_r2_serve", "R2", "bool cg_r2_serve(cg_res *res, const char *bucket, const char *key);",
	 "Makes the response the object itself: status 200, its content type, length and ETag, and its contents streamed from R2 by the shim, never passing through the program. Answers <code>If-None-Match</code> with 304 and <code>Range</code> with 206. Other headers set on <code>res</code> are kept. Returns <code>false</code>, changing nothing, if there is no such object."},

	// --- JSON
	{"cg_json_value", "JSON", "typedef struct cg_json_value cg_json_value;",
	 "A JSON value in a parsed document: an object, array, string, number, boolean or null. It is opaque; read it with the functions below, all of which accept <code>NULL</code> for a value that isn't there. It lasts until the request ends."},
	{"cg_json_kind", "JSON", "typedef enum { CG_JSON_NONE, CG_JSON_NULL, CG_JSON_BOOL, CG_JSON_NUMBER, CG_JSON_STRING, CG_JSON_ARRAY, CG_JSON_OBJECT } cg_json_kind;",
	 "What <code>cg_json_type</code> returns. <code>CG_JSON_NONE</code> is for a <code>NULL</code> value: one that isn't there."},
	{"cg_json_parse", "JSON", "cg_json_value *cg_json_parse(const char *s, size_t len);",
	 "Parses <code>len</code> bytes of JSON (RFC 8259) into a tree. <code>NULL</code> if they aren't one valid JSON value, with <code>cg_error</code> saying what was wrong and at which byte. Arrays and objects may nest 200 deep."},
	{"cg_json_type", "JSON", "cg_json_kind cg_json_type(cg_json_value *j);",
	 "What kind of value <code>j</code> is."},
	{"cg_json_get", "JSON", "cg_json_value *cg_json_get(cg_json_value *j, const char *key);",
	 "The member of object <code>j</code> named <code>key</code> (the last one, if the key repeats), or <code>NULL</code>."},
	{"cg_json_at", "JSON", "cg_json_value *cg_json_at(cg_json_value *j, int i);",
	 "Element <code>i</code> of array <code>j</code>, counting from 0, or the <code>i</code>-th value of an object; <code>NULL</code> if there is none."},
	{"cg_json_key", "JSON", "const char *cg_json_key(cg_json_value *j, int i);",
	 "The <code>i</code>-th key of object <code>j</code>, in the order written, or <code>NULL</code>."},
	{"cg_json_len", "JSON", "int cg_json_len(cg_json_value *j);",
	 "The number of elements in an array or members in an object; 0 for anything else."},
	{"cg_json_path", "JSON", "cg_json_value *cg_json_path(cg_json_value *j, const char *path);",
	 "Follows a path of keys and indexes separated by dots, such as <code>\"cover.image_id\"</code> or <code>\"platforms.0.name\"</code>; an index may also be written <code>[0]</code>. <code>NULL</code> if any step isn't there."},
	{"cg_json_str_val", "JSON", "const char *cg_json_str_val(cg_json_value *j);",
	 "A string's value, decoded to UTF-8, or <code>NULL</code> if <code>j</code> isn't a string."},
	{"cg_json_int", "JSON", "long long cg_json_int(cg_json_value *j);",
	 "A number's value as an integer: exact for integers that fit, truncated otherwise. 0 if <code>j</code> isn't a number."},
	{"cg_json_real", "JSON", "double cg_json_real(cg_json_value *j);",
	 "A number's value as a <code>double</code>; 0 if <code>j</code> isn't a number."},
	{"cg_json_bool", "JSON", "bool cg_json_bool(cg_json_value *j);",
	 "<code>true</code> only if <code>j</code> is <code>true</code>."},
	{"cg_json_null", "JSON", "bool cg_json_null(cg_json_value *j);",
	 "<code>true</code> if <code>j</code> is <code>null</code> or isn't there."},
	{"cg_json_text", "JSON", "char *cg_json_text(cg_json_value *j);",
	 "<code>j</code> written as compact JSON, numbers in their shortest exact form; <code>\"null\"</code> for <code>NULL</code>."},

	// --- Encodings and Crypto
	{"cg_base64_encode", "Encodings and Crypto", "char *cg_base64_encode(const void *data, size_t len);",
	 "<code>len</code> bytes as standard base64, with <code>+</code>, <code>/</code> and <code>=</code> padding."},
	{"cg_base64url_encode", "Encodings and Crypto", "char *cg_base64url_encode(const void *data, size_t len);",
	 "<code>len</code> bytes as URL-safe base64, with <code>-</code> and <code>_</code> and no padding, safe in URLs, cookies and file names."},
	{"cg_base64_decode", "Encodings and Crypto", "void *cg_base64_decode(const char *s, size_t *len);",
	 "Decodes base64 in either alphabet, padded or not. Returns the bytes, with a <code>'\\0'</code> after them, and stores their number in <code>len</code>; <code>NULL</code> if <code>s</code> isn't base64."},
	{"cg_hex", "Encodings and Crypto", "char *cg_hex(const void *data, size_t len);",
	 "<code>len</code> bytes as lower-case hexadecimal, two digits each."},
	{"cg_random", "Encodings and Crypto", "bool cg_random(void *buf, size_t len);",
	 "Fills <code>buf</code> with <code>len</code> random bytes from the platform's secure source. Works in every build."},
	{"cg_token", "Encodings and Crypto", "char *cg_token(size_t len);",
	 "<code>len</code> random bytes as base64url: an unguessable token. 32 bytes suit sessions and one-time links."},
	{"cg_sha256", "Encodings and Crypto", "bool cg_sha256(const void *data, size_t len, unsigned char out[32]);",
	 "Writes the SHA-256 hash of <code>len</code> bytes to <code>out</code>, using WebCrypto. Waits like a binding call; <code>false</code>, with <code>cg_error</code> saying why, on failure or in a native build."},
	{"cg_hmac_sha256", "Encodings and Crypto", "bool cg_hmac_sha256(const void *key, size_t key_len, const void *data, size_t len, unsigned char out[32]);",
	 "Writes the HMAC-SHA256 of <code>data</code> under <code>key</code> to <code>out</code>, using WebCrypto, as for <code>cg_sha256</code>. Compare MACs with <code>cg_timingsafe_equal</code>."},
	{"cg_pbkdf2_sha256", "Encodings and Crypto", "bool cg_pbkdf2_sha256(const char *password, const void *salt, size_t salt_len, unsigned iterations, unsigned char *out, size_t out_len);",
	 "Derives <code>out_len</code> bytes from a password and salt with PBKDF2-SHA256, using WebCrypto. Workers allow 1 to 100000 iterations, and so does this; outside that it returns <code>false</code>. For storing passwords, <code>cg_password_hash</code> does the rest."},
	{"cg_timingsafe_equal", "Encodings and Crypto", "bool cg_timingsafe_equal(const void *a, const void *b, size_t len);",
	 "Whether <code>len</code> bytes at <code>a</code> and <code>b</code> are the same, taking the same time wherever they differ. Use it, not <code>memcmp</code>, to check MACs and tokens."},
	{"cg_password_hash", "Encodings and Crypto", "char *cg_password_hash(const char *password);",
	 "A hash of <code>password</code> to store: PBKDF2-SHA256, 100000 iterations, a random 16-byte salt, written <code>pbkdf2-sha256$100000$<i>salt</i>$<i>hash</i></code> with base64url. <code>NULL</code> on failure."},
	{"cg_password_verify", "Encodings and Crypto", "bool cg_password_verify(const char *password, const char *stored);",
	 "Whether <code>password</code> matches <code>stored</code>, a hash from <code>cg_password_hash</code>, comparing in constant time. <code>false</code> for anything that isn't such a hash."},
	// --- Connections
	{"cg_conn", "Connections", "typedef struct cg_conn cg_conn;",
	 "An open TCP connection, which the handler given to <code>cg_on_connect</code> gets. It is opaque, and lives as long as the connection does."},
	{"cg_conn_handler", "Connections", "typedef void (*cg_conn_handler)(cg_conn *c);",
	 "A connection handler. It runs for as long as the connection is open, and the connection closes when it returns."},
	{"cg_on_connect", "Connections", "void cg_on_connect(cg_conn_handler handler);",
	 "Handles TCP connections with <code>handler</code>. Call it in <code>main</code> beside the routes; <code>cg_run</code> calls the handler when the program was started for a connection (<code>PROTO=TCP</code>, as tcpserver sets it) rather than a request. Each connection gets an instance of the program of its own, so globals belong to one connection."},
	{"cg_conn_remote", "Connections", "const char *cg_conn_remote(cg_conn *c);",
	 "Where the connection comes from, as <code>203.0.113.7:51234</code>, or <code>[2001:db8::1]:51234</code> for IPv6."},
	{"cg_conn_local", "Connections", "const char *cg_conn_local(cg_conn *c);",
	 "The address and port the connection came in on, written like <code>cg_conn_remote</code>."},
	{"cg_conn_id", "Connections", "const char *cg_conn_id(cg_conn *c);",
	 "The connection's id in its room: the lowest number not taken by another open connection, as a BBS numbers its nodes."},
	{"cg_conn_read", "Connections", "long cg_conn_read(cg_conn *c, void *buf, size_t len);",
	 "Reads up to <code>len</code> bytes into <code>buf</code>, waiting for at least one, and returns how many; <code>0</code> once the other side has closed the connection. Waiting costs no CPU time."},
	{"cg_conn_getc", "Connections", "int cg_conn_getc(cg_conn *c);",
	 "One byte, as 0 to 255, waiting for it if need be; <code>-1</code> once the connection is closed."},
	{"cg_conn_readline", "Connections", "long cg_conn_readline(cg_conn *c, char *buf, size_t cap);",
	 "Reads a line into <code>buf</code>, without its <code>\\n</code> or <code>\\r\\n</code>, NUL-terminated, and returns its length. A line longer than <code>cap - 1</code> is cut short and the rest discarded. <code>-1</code> once the connection is closed."},
	{"cg_conn_write", "Connections", "void cg_conn_write(cg_conn *c, const void *data, size_t len);",
	 "Writes <code>len</code> bytes. Output is buffered, and sent when the handler reads, waits or returns, or calls <code>cg_conn_flush</code>."},
	{"cg_conn_puts", "Connections", "void cg_conn_puts(cg_conn *c, const char *s);",
	 "Writes a string, adding nothing to it."},
	{"cg_conn_printf", "Connections", "void cg_conn_printf(cg_conn *c, const char *fmt, ...);",
	 "Writes formatted output, as <code>printf</code> does."},
	{"cg_conn_vprintf", "Connections", "void cg_conn_vprintf(cg_conn *c, const char *fmt, va_list ap);",
	 "<code>cg_conn_printf</code> with a <code>va_list</code>."},
	{"cg_conn_flush", "Connections", "void cg_conn_flush(cg_conn *c);",
	 "Sends whatever output is buffered, now."},
	{"cg_conn_wait", "Connections", "int cg_conn_wait(cg_conn *c, int timeout_ms);",
	 "Waits until there is input, a message for <code>cg_message</code>, or the other side closes, or <code>timeout_ms</code> passes (<code>-1</code> for no limit). Returns which, as a mask of <code>CG_INPUT</code>, <code>CG_MESSAGE</code> and <code>CG_CLOSED</code>; <code>0</code> after a timeout. It's how a handler waits on its caller and the room at once."},
	{"cg_mark", "Connections", "size_t cg_mark(void);",
	 "Marks a point for <code>cg_release</code> to free back to. In a connection handler that loops, take a mark at the top of the loop and release it at the bottom, and memory stays level however long the connection lasts."},
	{"cg_release", "Connections", "void cg_release(size_t mark);",
	 "Frees everything <code>cg_</code> functions have returned since <code>cg_mark</code> gave <code>mark</code>: strings, rows, JSON values, fetches. None of it may be used afterwards; keep what you need in memory of your own. Your own <code>malloc</code>s are left alone. In a request handler it does nothing, since a request's memory goes when it ends."},
	// --- Rooms
	{"cg_publish", "Rooms", "int cg_publish(const char *topic, const char *msg);",
	 "Sends <code>msg</code> to every connection in the room subscribed to <code>topic</code>, the sender included if it is. Returns how many got it, or <code>-1</code> on failure. A request handler can publish too, given a <code>CGULL_ROOM</code> Durable Object."},
	{"cg_subscribe", "Rooms", "bool cg_subscribe(const char *topic);",
	 "Subscribes this connection to <code>topic</code>. Messages wait for <code>cg_message</code>."},
	{"cg_unsubscribe", "Rooms", "bool cg_unsubscribe(const char *topic);",
	 "Stops messages on <code>topic</code>. Those already received stay."},
	{"cg_message", "Rooms", "const char *cg_message(const char **topic);",
	 "The oldest message not yet taken, or <code>NULL</code> if there are none; <code>*topic</code>, if <code>topic</code> isn't <code>NULL</code>, gets its topic. It doesn't wait: <code>cg_conn_wait</code> does."},
	{"cg_set_status", "Rooms", "bool cg_set_status(const char *status);",
	 "What this connection shows the room in <code>cg_who</code>'s <code>status</code> column: a name, what it's doing. Up to the program; it starts empty."},
	{"cg_who", "Rooms", "cg_rows *cg_who(void);",
	 "The room's connections, oldest first, as rows with columns <code>id</code>, <code>remote</code>, <code>since</code> (Unix seconds) and <code>status</code>. A request handler can ask too, given a <code>CGULL_ROOM</code> Durable Object."},
	// --- Cron
	{"cg_cron_handler", "Cron", "typedef void (*cg_cron_handler)(const char *schedule, time_t when);",
	 "A cron handler. It gets the schedule that fired, as written in the trigger, and the time the run was due, in Unix seconds."},
	{"cg_cron", "Cron", "void cg_cron(const char *schedule, cg_cron_handler handler);",
	 "Runs <code>handler</code> when the cron trigger for <code>schedule</code> fires; <code>schedule</code> must match the trigger's exactly. With <code>NULL</code>, the handler takes any schedule that has none of its own. Call it in <code>main</code> beside the routes; <code>cg_run</code> calls the handler when the program was started by a trigger (<code>CGULL_CRON</code> set) rather than a request. The run fails if no handler matches, or the program exits with a status other than <code>0</code>."},
	// --- Durable Objects
	{"CG_SELF", "Durable Objects", "#define CG_SELF \"@self\"",
	 "The binding name for a Durable Object's own SQLite database, to give <code>cg_d1_prepare</code> and <code>cg_d1_query</code> in place of a D1 binding. Its queries never wait. Outside an object, they fail."},
	{"cg_object", "Durable Objects", "bool cg_object(const char *cls);",
	 "Whether the program is running as a Durable Object of class <code>cls</code>, as declared under <code>exports</code> in <code>cloudflare.config.ts</code>. Call it in <code>main</code> to register the object's routes, and its alarm handler, instead of the Worker's. Always false in a native build."},
	{"cg_object_name", "Durable Objects", "const char *cg_object_name(void);",
	 "The object's name, the one it was reached by in <code>do://BINDING/name/path</code>; <code>NULL</code> outside an object."},
	{"cg_alarm_handler", "Durable Objects", "typedef void (*cg_alarm_handler)(int retries);",
	 "An alarm handler. <code>retries</code> is 0 the first time, and counts up each time Cloudflare runs it again after a failure."},
	{"cg_on_alarm", "Durable Objects", "void cg_on_alarm(cg_alarm_handler handler);",
	 "Runs <code>handler</code> when the object's alarm rings. It has no request or response; what it prints goes to the logs. If it crashes or the program exits with a status other than 0, the alarm is retried, up to six times."},
	{"cg_alarm_in", "Durable Objects", "bool cg_alarm_in(long long ms);",
	 "Sets the object's alarm for <code>ms</code> milliseconds from now, replacing any already set. False on failure, or outside an object."},
	{"cg_alarm_at", "Durable Objects", "bool cg_alarm_at(long long ms);",
	 "Sets the object's alarm for a time in milliseconds since 1970, replacing any already set."},
	{"cg_alarm_next", "Durable Objects", "long long cg_alarm_next(void);",
	 "When the alarm is set for, in milliseconds since 1970; <code>0</code> if it isn't set, <code>-1</code> on failure or outside an object."},
	{"cg_alarm_cancel", "Durable Objects", "bool cg_alarm_cancel(void);",
	 "Clears the object's alarm."},
};
const size_t reference_len = sizeof reference / sizeof *reference;

const ref_entry *ref_find(const char *name, size_t len) {
	for (size_t i = 0; i < reference_len; i++)
		if (strlen(reference[i].name) == len && memcmp(reference[i].name, name, len) == 0)
			return &reference[i];
	return NULL;
}

void generate_reference(cg_res *res, const chapter *ch) {
	render_text(res, ch,
	            "<p>This appendix lists every type, macro and function in "
	            "<code>&lt;cgull.h&gt;</code>, by topic. Strings the functions "
	            "return are valid until the request ends, and need not be freed "
	            "(Chapter 6). Each name also has an entry in the Index.</p>");
	for (size_t g = 0; g < reference_groups_len; g++) {
		cg_printf(res, "<h2 id=\"s%zu\"><span class=secnum>%s.%zu</span> %s</h2>\n", g + 1,
		          ch->label, g + 1, reference_groups[g]);
		cg_puts(res, "<dl class=ref>\n");
		for (size_t i = 0; i < reference_len; i++) {
			const ref_entry *e = &reference[i];
			if (strcmp(e->group, reference_groups[g]) != 0) continue;
			cg_printf(res, "<dt id=\"%s\"><code>%s</code></dt>\n<dd>", e->name, cg_esc(e->proto));
			render_text(res, NULL, e->desc);
			cg_puts(res, "</dd>\n");
		}
		cg_puts(res, "</dl>\n");
	}
}
