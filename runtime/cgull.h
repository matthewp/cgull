// cgull: write Cloudflare Workers in C.
//
// A cgull program registers routes and calls cg_run():
//
//     static void hello(cg_req *req, cg_res *res) {
//         cg_printf(res, "<h1>Hello, %s!</h1>", cg_esc(cg_param(req, "name")));
//     }
//
//     int main(void) {
//         cg_get("/hello/:name", hello);
//         return cg_run();
//     }
//
// Every request runs in a fresh instance of the program, so memory never
// outlives a request. Allocate freely and don't bother freeing: strings
// returned by cg_* functions stay valid until the request ends.
//
// Under the hood a cgull program is a CGI program (request in environment
// variables and stdin, response on stdout), so it also builds natively and
// runs under any CGI server.

#ifndef CGULL_H
#define CGULL_H

#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>

// The cgull version as a string, e.g. "0.2.0". `cgull build` defines it.
#ifndef CGULL_VERSION
#define CGULL_VERSION "unknown"
#endif

typedef struct cg_req cg_req;
typedef struct cg_res cg_res;
typedef void (*cg_handler)(cg_req *req, cg_res *res);

// --- Routing ---------------------------------------------------------------
//
// Patterns match the path segment by segment. ":name" matches one segment
// and is read with cg_param(req, "name"); a final "*" matches the rest of
// the path (possibly empty), read with cg_param(req, "*"). Routes are tried
// in the order they were added. A HEAD request uses the GET route.

void cg_route(const char *method, const char *pattern, cg_handler handler);
#define cg_get(pattern, handler) cg_route("GET", pattern, handler)
#define cg_post(pattern, handler) cg_route("POST", pattern, handler)
#define cg_put(pattern, handler) cg_route("PUT", pattern, handler)
#define cg_patch(pattern, handler) cg_route("PATCH", pattern, handler)
#define cg_delete(pattern, handler) cg_route("DELETE", pattern, handler)
#define cg_any(pattern, handler) cg_route("*", pattern, handler)

// Runs before the route's handler. Return false to stop there (after
// writing a response, say a 401).
typedef bool (*cg_middleware)(cg_req *req, cg_res *res);
void cg_use(cg_middleware middleware);

// Replaces the default 404 page. The status is already 404 when it runs.
void cg_not_found(cg_handler handler);

// Reads the request, dispatches it and writes the response. Return its
// result from main().
int cg_run(void);

// --- Request ---------------------------------------------------------------
//
// Lookups return NULL when the thing is missing. Names are case-sensitive,
// except for headers.

const char *cg_method(cg_req *req);
const char *cg_path(cg_req *req);  // decoded, without the query string
const char *cg_param(cg_req *req, const char *name);
const char *cg_query(cg_req *req, const char *name);
const char *cg_header(cg_req *req, const char *name);
const char *cg_cookie(cg_req *req, const char *name);
// A field of an application/x-www-form-urlencoded body.
const char *cg_form(cg_req *req, const char *name);
// The raw body, NUL-terminated. len may be NULL.
const char *cg_body(cg_req *req, size_t *len);

// A Worker variable or secret (from wrangler.jsonc "vars" or
// `wrangler secret put`), or NULL.
const char *cg_env(const char *name);

// --- Response --------------------------------------------------------------
//
// The status defaults to 200 and the Content-Type to text/html. Headers can
// be set at any time before the handler returns.

void cg_status(cg_res *res, int status);
void cg_set_header(cg_res *res, const char *name, const char *value);  // replaces
void cg_add_header(cg_res *res, const char *name, const char *value);  // appends
// attrs is appended as is, e.g. "Path=/; HttpOnly; Max-Age=3600".
void cg_set_cookie(cg_res *res, const char *name, const char *value, const char *attrs);

void cg_write(cg_res *res, const void *data, size_t len);
void cg_puts(cg_res *res, const char *s);
void cg_printf(cg_res *res, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
void cg_vprintf(cg_res *res, const char *fmt, va_list ap);

// Shortcuts: set the status and Content-Type, then write s.
void cg_text(cg_res *res, int status, const char *s);
void cg_html(cg_res *res, int status, const char *s);
void cg_json(cg_res *res, int status, const char *json);
void cg_redirect(cg_res *res, int status, const char *location);

// --- Strings ---------------------------------------------------------------
//
// These return new strings that live until the request ends. NULL in gives
// "" out, so cg_esc(cg_query(req, "q")) is safe.

char *cg_esc(const char *s);       // escaped for HTML text and attributes
char *cg_json_str(const char *s);  // a quoted JSON string literal
char *cg_url_encode(const char *s);
char *cg_sprintf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

// Writes a line to the Worker's logs (stderr).
void cg_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

// --- Outgoing requests -----------------------------------------------------
//
// cg_fetch_send makes the request and waits for the whole response; the
// program is suspended meanwhile, which costs no CPU time. Redirects are
// followed. Everything lives until the request being handled ends.
//
//     cg_fetch *f = cg_fetch_get("https://api.example.com/items");
//     if (cg_fetch_status(f) == 200)
//         cg_json(res, 200, cg_fetch_body(f, NULL));
//
// Only in the WebAssembly build; in a native build cg_fetch_send fails
// with an error saying so.

typedef struct cg_fetch cg_fetch;

cg_fetch *cg_fetch_new(const char *method, const char *url);
void cg_fetch_set_header(cg_fetch *f, const char *name, const char *value);
void cg_fetch_set_body(cg_fetch *f, const void *data, size_t len);
// Sends it and waits. Returns the status, or 0 if there was no response
// (a bad URL, a network error); cg_fetch_error says why.
int cg_fetch_send(cg_fetch *f);

// After cg_fetch_send:
int cg_fetch_status(cg_fetch *f);
const char *cg_fetch_body(cg_fetch *f, size_t *len);  // NUL-terminated; "" if none
const char *cg_fetch_header(cg_fetch *f, const char *name);
const char *cg_fetch_error(cg_fetch *f);  // NULL if there was a response

// cg_fetch_new("GET", url) and cg_fetch_send, in one.
cg_fetch *cg_fetch_get(const char *url);

#endif
