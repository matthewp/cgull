// cworker: write Cloudflare Workers in C.
//
// A cworker program registers routes and calls cw_run():
//
//     static void hello(cw_req *req, cw_res *res) {
//         cw_printf(res, "<h1>Hello, %s!</h1>", cw_esc(cw_param(req, "name")));
//     }
//
//     int main(void) {
//         cw_get("/hello/:name", hello);
//         return cw_run();
//     }
//
// Every request runs in a fresh instance of the program, so memory never
// outlives a request. Allocate freely and don't bother freeing: strings
// returned by cw_* functions stay valid until the request ends.
//
// Under the hood a cworker program is a CGI program (request in environment
// variables and stdin, response on stdout), so it also builds natively and
// runs under any CGI server.

#ifndef CWORKER_H
#define CWORKER_H

#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>

// The cworker version as a string, e.g. "0.1.0". `cworker build` defines it.
#ifndef CWORKER_VERSION
#define CWORKER_VERSION "unknown"
#endif

typedef struct cw_req cw_req;
typedef struct cw_res cw_res;
typedef void (*cw_handler)(cw_req *req, cw_res *res);

// --- Routing ---------------------------------------------------------------
//
// Patterns match the path segment by segment. ":name" matches one segment
// and is read with cw_param(req, "name"); a final "*" matches the rest of
// the path (possibly empty), read with cw_param(req, "*"). Routes are tried
// in the order they were added. A HEAD request uses the GET route.

void cw_route(const char *method, const char *pattern, cw_handler handler);
#define cw_get(pattern, handler) cw_route("GET", pattern, handler)
#define cw_post(pattern, handler) cw_route("POST", pattern, handler)
#define cw_put(pattern, handler) cw_route("PUT", pattern, handler)
#define cw_patch(pattern, handler) cw_route("PATCH", pattern, handler)
#define cw_delete(pattern, handler) cw_route("DELETE", pattern, handler)
#define cw_any(pattern, handler) cw_route("*", pattern, handler)

// Runs before the route's handler. Return false to stop there (after
// writing a response, say a 401).
typedef bool (*cw_middleware)(cw_req *req, cw_res *res);
void cw_use(cw_middleware middleware);

// Replaces the default 404 page. The status is already 404 when it runs.
void cw_not_found(cw_handler handler);

// Reads the request, dispatches it and writes the response. Return its
// result from main().
int cw_run(void);

// --- Request ---------------------------------------------------------------
//
// Lookups return NULL when the thing is missing. Names are case-sensitive,
// except for headers.

const char *cw_method(cw_req *req);
const char *cw_path(cw_req *req);  // decoded, without the query string
const char *cw_param(cw_req *req, const char *name);
const char *cw_query(cw_req *req, const char *name);
const char *cw_header(cw_req *req, const char *name);
const char *cw_cookie(cw_req *req, const char *name);
// A field of an application/x-www-form-urlencoded body.
const char *cw_form(cw_req *req, const char *name);
// The raw body, NUL-terminated. len may be NULL.
const char *cw_body(cw_req *req, size_t *len);

// A Worker variable or secret (from wrangler.jsonc "vars" or
// `wrangler secret put`), or NULL.
const char *cw_env(const char *name);

// --- Response --------------------------------------------------------------
//
// The status defaults to 200 and the Content-Type to text/html. Headers can
// be set at any time before the handler returns.

void cw_status(cw_res *res, int status);
void cw_set_header(cw_res *res, const char *name, const char *value);  // replaces
void cw_add_header(cw_res *res, const char *name, const char *value);  // appends
// attrs is appended as is, e.g. "Path=/; HttpOnly; Max-Age=3600".
void cw_set_cookie(cw_res *res, const char *name, const char *value, const char *attrs);

void cw_write(cw_res *res, const void *data, size_t len);
void cw_puts(cw_res *res, const char *s);
void cw_printf(cw_res *res, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
void cw_vprintf(cw_res *res, const char *fmt, va_list ap);

// Shortcuts: set the status and Content-Type, then write s.
void cw_text(cw_res *res, int status, const char *s);
void cw_html(cw_res *res, int status, const char *s);
void cw_json(cw_res *res, int status, const char *json);
void cw_redirect(cw_res *res, int status, const char *location);

// --- Strings ---------------------------------------------------------------
//
// These return new strings that live until the request ends. NULL in gives
// "" out, so cw_esc(cw_query(req, "q")) is safe.

char *cw_esc(const char *s);       // escaped for HTML text and attributes
char *cw_json_str(const char *s);  // a quoted JSON string literal
char *cw_url_encode(const char *s);
char *cw_sprintf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

// Writes a line to the Worker's logs (stderr).
void cw_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

#endif
