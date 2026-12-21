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
#include <time.h>

// The cgull version as a string, e.g. "0.9.1". `cgull build` defines it.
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

// A Worker variable or secret (bindings.text or bindings.secret in
// cloudflare.config.ts), or NULL.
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

// --- Bindings --------------------------------------------------------------
//
// KV namespaces, D1 databases and other bindings declared in cloudflare.config.ts,
// named as they are there ("CACHE", "DB"). Each call waits for the answer;
// the program is suspended meanwhile. On failure a call returns NULL (or
// false) and cg_error says why; a call that succeeds clears it. None of
// this works in a native build.

// Why the last binding call failed, or NULL if it didn't.
const char *cg_error(void);

// KV. A missing key gives NULL with cg_error() NULL. ttl is in seconds,
// 0 for none (KV's minimum is 60).
const char *cg_kv_get(const char *ns, const char *key, size_t *len);
bool cg_kv_put(const char *ns, const char *key, const void *value, size_t len, long ttl);
bool cg_kv_delete(const char *ns, const char *key);

// The rows of a query, or the keys of a KV listing. Rows and columns count
// from 0; a column is named. All of these accept NULL and an out-of-range
// row or unknown column, giving NULL or 0.
typedef struct cg_rows cg_rows;

int cg_rows_count(cg_rows *r);
int cg_rows_columns(cg_rows *r);
const char *cg_rows_column(cg_rows *r, int i);
// For writes: rows changed, and the rowid of the last row inserted.
long long cg_rows_changes(cg_rows *r);
long long cg_rows_last_id(cg_rows *r);
// A value as text (numbers formatted; NULL for SQL NULL), as a number, or
// as bytes.
const char *cg_row_text(cg_rows *r, int row, const char *col);
long long cg_row_int(cg_rows *r, int row, const char *col);
double cg_row_real(cg_rows *r, int row, const char *col);
bool cg_row_null(cg_rows *r, int row, const char *col);
const void *cg_row_blob(cg_rows *r, int row, const char *col, size_t *len);

// Up to limit keys (0 for KV's default of 1000) starting with prefix
// (NULL for all), as rows with columns "name" and "expiration".
cg_rows *cg_kv_list(const char *ns, const char *prefix, int limit);

// D1. Write the SQL with ? placeholders and bind values to them in order;
// values never become part of the SQL, so there is nothing to escape.
typedef struct cg_d1 cg_d1;

cg_d1 *cg_d1_prepare(const char *db, const char *sql);
void cg_d1_bind_text(cg_d1 *q, const char *s);  // NULL binds NULL
void cg_d1_bind_int(cg_d1 *q, long long n);
void cg_d1_bind_real(cg_d1 *q, double d);
void cg_d1_bind_blob(cg_d1 *q, const void *data, size_t len);
void cg_d1_bind_null(cg_d1 *q);
// Runs it. Returns the rows (none for most writes), or NULL on error.
cg_rows *cg_d1_exec(cg_d1 *q);
// cg_d1_prepare and cg_d1_exec, for SQL with no placeholders.
cg_rows *cg_d1_query(const char *db, const char *sql);

// R2. A missing object gives NULL (or false) with cg_error() NULL.
const char *cg_r2_get(const char *bucket, const char *key, size_t *len);
// content_type may be NULL.
bool cg_r2_put(const char *bucket, const char *key, const void *data, size_t len,
               const char *content_type);
bool cg_r2_delete(const char *bucket, const char *key);
// One row with columns "key", "size", "uploaded", "etag" and
// "content_type", or NULL if it isn't there.
cg_rows *cg_r2_head(const char *bucket, const char *key);
// Up to limit objects (0 for R2's default of 1000) whose keys start with
// prefix (NULL for all), as rows with the same columns.
cg_rows *cg_r2_list(const char *bucket, const char *prefix, int limit);
// Makes the response the object itself, streamed from R2 without passing
// through the program, with its content type, length and ETag; answers
// If-None-Match with 304 and Range with 206. Returns false, leaving the
// response alone, if there is no such object.
bool cg_r2_serve(cg_res *res, const char *bucket, const char *key);

// Any other binding: calls env[binding][method](...args), where args is a
// JSON array, and returns the result as JSON ("null" for nothing). For
// Workers AI, Queues, Analytics Engine and the like.
const char *cg_call(const char *binding, const char *method, const char *args_json);

// --- JSON ------------------------------------------------------------------
//
// cg_json_parse reads JSON (RFC 8259) into a tree, which the getters walk.
// They all accept NULL, so lookups chain without checks:
//
//     cg_json_value *game = cg_json_parse(body, len);
//     const char *cover = cg_json_str_val(cg_json_path(game, "cover.image_id"));
//
// To write JSON, use cg_sprintf with cg_json_str, or cg_json_text.

typedef struct cg_json_value cg_json_value;
typedef enum {
	CG_JSON_NONE,  // a NULL cg_json: something that isn't there
	CG_JSON_NULL,
	CG_JSON_BOOL,
	CG_JSON_NUMBER,
	CG_JSON_STRING,
	CG_JSON_ARRAY,
	CG_JSON_OBJECT,
} cg_json_kind;

// NULL if s isn't valid JSON; cg_error() then says what and where.
cg_json_value *cg_json_parse(const char *s, size_t len);

cg_json_kind cg_json_type(cg_json_value *j);
// An object's member (the last, if the key repeats), or NULL.
cg_json_value *cg_json_get(cg_json_value *j, const char *key);
// An array's element, or an object's i-th value, counting from 0.
cg_json_value *cg_json_at(cg_json_value *j, int i);
// An object's i-th key.
const char *cg_json_key(cg_json_value *j, int i);
// The number of elements or members; 0 for anything else.
int cg_json_len(cg_json_value *j);
// Keys and indexes separated by dots, with [n] also allowed for indexes:
// "cover.image_id", "platforms.0.name", "platforms[0].name".
cg_json_value *cg_json_path(cg_json_value *j, const char *path);

// A string's value, decoded, or NULL if it isn't a string.
const char *cg_json_str_val(cg_json_value *j);
// A number's value (0 if it isn't a number); an integer within long long
// range is exact.
long long cg_json_int(cg_json_value *j);
double cg_json_real(cg_json_value *j);
// true only for true.
bool cg_json_bool(cg_json_value *j);
// true for null, and for a value that isn't there.
bool cg_json_null(cg_json_value *j);
// The value written back out as compact JSON; "null" for NULL.
char *cg_json_text(cg_json_value *j);

// --- Encodings -------------------------------------------------------------

char *cg_base64_encode(const void *data, size_t len);     // with + / and = padding
char *cg_base64url_encode(const void *data, size_t len);  // with - _ and no padding
// Decodes either alphabet, padded or not. NULL if s isn't base64; the
// result has a '\0' after it, and *len (if not NULL) gets its length.
void *cg_base64_decode(const char *s, size_t *len);
char *cg_hex(const void *data, size_t len);  // lower-case

// --- Crypto ----------------------------------------------------------------
//
// Random bytes come from the platform's secure source, in any build. The
// hashes go through WebCrypto, so they wait like a binding call and fail in
// a native build; they return false, with cg_error() saying why.

bool cg_random(void *buf, size_t len);
// len random bytes as base64url: a token for sessions, links and the like.
char *cg_token(size_t len);

bool cg_sha256(const void *data, size_t len, unsigned char out[32]);
bool cg_hmac_sha256(const void *key, size_t key_len, const void *data, size_t len,
                    unsigned char out[32]);
// Derives out_len bytes from a password and salt. Workers allow at most
// 100000 iterations; more fails.
bool cg_pbkdf2_sha256(const char *password, const void *salt, size_t salt_len,
                      unsigned iterations, unsigned char *out, size_t out_len);
// Compares in time that doesn't depend on where a and b differ, for
// checking MACs and tokens.
bool cg_timingsafe_equal(const void *a, const void *b, size_t len);

// A password hash to store: PBKDF2-SHA256 with 100000 iterations and a
// random salt, as "pbkdf2-sha256$100000$<salt>$<hash>". NULL on failure.
char *cg_password_hash(const char *password);
// Whether password matches a hash from cg_password_hash.
bool cg_password_verify(const char *password, const char *stored);

// --- Connections -----------------------------------------------------------
//
// A Worker can also take raw TCP connections: from Spectrum in production,
// or from the connect trigger in cloudflare.config.ts under `cf dev`. A
// cgull program answers them with a connection handler, registered with
// its routes:
//
//     static void echo(cg_conn *c) {
//         char line[256];
//         cg_conn_puts(c, "Say something.\r\n");
//         while (cg_conn_readline(c, line, sizeof line) >= 0)
//             cg_conn_printf(c, "You said: %s\r\n", line);
//     }
//
//     int main(void) {
//         cg_on_connect(echo);
//         return cg_run();
//     }
//
// The handler runs for as long as the connection is open, in an instance
// of the program of its own, and the connection closes when it returns.
// Waiting for input costs no CPU time. As with inetd, the connection is
// the program's stdin and stdout; in a native build, run it under
// tcpserver (which sets PROTO=TCP) and the handler gets the connection.
//
// Output is buffered, and sent whenever the handler reads or waits, and
// when it returns; cg_conn_flush sends it sooner.
//
// A connection lives far longer than a request, so memory matters. What
// cg_* functions return is still not to be freed, but a handler that loops
// can give it all back at once, each time round:
//
//     for (;;) {
//         size_t mark = cg_mark();
//         ... draw a screen, read a choice ...
//         cg_release(mark);
//     }

typedef struct cg_conn cg_conn;
typedef void (*cg_conn_handler)(cg_conn *c);

// Handles connections with handler. cg_run calls it when the program was
// started for a connection rather than a request.
void cg_on_connect(cg_conn_handler handler);

// Where the connection comes from and goes to, as "address:port" (IPv6
// addresses in brackets).
const char *cg_conn_remote(cg_conn *c);
const char *cg_conn_local(cg_conn *c);
// An id for the connection, unique among those open at once.
const char *cg_conn_id(cg_conn *c);

// Reads up to len bytes, waiting for at least one. Returns how many, or
// 0 once the other side has closed the connection.
long cg_conn_read(cg_conn *c, void *buf, size_t len);
// One byte (0 to 255), or -1 once the connection is closed.
int cg_conn_getc(cg_conn *c);
// A line, without its "\n" or "\r\n", into buf (NUL-terminated; longer
// lines are cut short, the rest discarded). Returns its length, or -1
// once the connection is closed.
long cg_conn_readline(cg_conn *c, char *buf, size_t cap);

void cg_conn_write(cg_conn *c, const void *data, size_t len);
void cg_conn_puts(cg_conn *c, const char *s);
void cg_conn_printf(cg_conn *c, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
void cg_conn_vprintf(cg_conn *c, const char *fmt, va_list ap);
void cg_conn_flush(cg_conn *c);

// Waits until there is input, a message (see below), or the connection
// closes, or timeout_ms passes (-1 for no limit). Returns which, as a mask
// of these, 0 for a timeout.
enum {
	CG_INPUT = 1,    // cg_conn_read won't wait
	CG_MESSAGE = 2,  // cg_message has one
	CG_CLOSED = 4,   // the other side closed it
};
int cg_conn_wait(cg_conn *c, int timeout_ms);

// A point to free back to: cg_release frees everything cg_* functions have
// returned since cg_mark gave mark (strings, rows, JSON values, fetches),
// which must not be used afterwards. Memory from your own malloc is left
// alone. Only in a connection handler; in a request, cg_release does
// nothing, as the memory goes when the request ends.
size_t cg_mark(void);
void cg_release(size_t mark);

// --- Rooms -----------------------------------------------------------------
//
// Connections in the same room can see each other and send each other
// messages. With a Durable Object named CGULL_ROOM in cloudflare.config.ts,
// every connection goes to one instance of it, so all of them share a
// room; without, the room holds only the connections that happen to share
// an isolate. A request handler can use cg_who and cg_publish too, to show
// who's connected or to tell them something, but only with CGULL_ROOM.
// None of this works in a native build.

// Messages are published on a topic, to every connection subscribed to it,
// the sender included if it's subscribed. Returns how many got it, or -1.
int cg_publish(const char *topic, const char *msg);
bool cg_subscribe(const char *topic);
bool cg_unsubscribe(const char *topic);
// The oldest message not yet taken, or NULL if there are none; *topic (if
// not NULL) gets its topic. Doesn't wait: see cg_conn_wait.
const char *cg_message(const char **topic);

// What this connection wants others to see of it in cg_who: a name, what
// it's doing. Up to the program.
bool cg_set_status(const char *status);
// The room's connections, oldest first, as rows with columns "id",
// "remote", "since" (Unix seconds) and "status".
cg_rows *cg_who(void);

// --- Cron ------------------------------------------------------------------
//
// A Worker can also run on a schedule, from a cron trigger in
// cloudflare.config.ts:
//
//     triggers: [triggers.scheduled({ schedule: "0 3 * * *" })],
//
// A cgull program handles each schedule with a handler, registered with its
// routes:
//
//     static void nightly(const char *schedule, time_t when) {
//         cg_d1_query("DB", "DELETE FROM sessions WHERE expires < unixepoch()");
//     }
//
//     int main(void) {
//         cg_cron("0 3 * * *", nightly);
//         return cg_run();
//     }
//
// cg_run calls the handler registered for the schedule that fired, written
// exactly as in the trigger, or the one registered for NULL, which takes
// any schedule. when is the time it was due, in Unix seconds. Bindings,
// fetch and cg_publish work as in a request; there's just no response.
// What the handler prints goes to the Worker's logs. The run fails (as
// Cloudflare reports it) if there's no handler for the schedule, or the
// program exits with a status other than 0.
//
// In a native build, cg_run looks for the schedule in CGULL_CRON, and the
// time in CGULL_CRON_TIME (now, if unset), so a crontab can run the same
// program.

typedef void (*cg_cron_handler)(const char *schedule, time_t when);

// Runs handler when the trigger for schedule fires; NULL for any schedule
// without a handler of its own.
void cg_cron(const char *schedule, cg_cron_handler handler);

// --- Durable Objects ---------------------------------------------------------
//
// A Durable Object is a named instance with storage of its own, which one
// request at a time can use: a counter, a lock, a rate limiter, a game.
// The program can be the Worker and its objects at once. Declare each
// class in cloudflare.config.ts, with a binding to reach it by:
//
//     exports: { Limiter: exports.durableObject({ storage: "sqlite" }) },
//     env: { LIMITER: bindings.durableObject({ exportName: "Limiter" }) },
//
// and give each its own routes in main:
//
//     int main(void) {
//         if (cg_object("Limiter")) {
//             cg_post("/next", next);
//             return cg_run();
//         }
//         cg_get("/", home);
//         return cg_run();
//     }
//
// The Worker reaches an object with cg_fetch, at do://BINDING/name/path:
// the object called name (made the first time it's asked for), which gets
// the request for /path. Each request to an object still starts the
// program afresh; what lasts is in the object's own SQLite database,
// which the D1 functions reach as CG_SELF:
//
//     cg_rows *r = cg_d1_query(CG_SELF, "SELECT n FROM counter");
//
// Those calls never wait. A request waiting on cg_fetch lets another
// request to the same object start, so keep each read and the write that
// depends on it together, with no fetch in between.

// The binding name for the object's own database, in cg_d1_prepare and
// cg_d1_query.
#define CG_SELF "@self"

// Whether the program is running as an object of this class.
bool cg_object(const char *cls);
// The object's name, as in do://BINDING/name; NULL outside an object.
const char *cg_object_name(void);

// An object can set one alarm, which runs its alarm handler at a set time,
// whether or not anyone has asked it anything. Setting another replaces
// it. Times are in milliseconds since 1970. If the handler fails (exits
// with a status other than 0, or crashes), Cloudflare runs it again, up
// to six times, with retries counting up from 0.
typedef void (*cg_alarm_handler)(int retries);
void cg_on_alarm(cg_alarm_handler handler);
bool cg_alarm_in(long long ms);
bool cg_alarm_at(long long ms);
// When the alarm is set for, 0 if it isn't, or -1 on failure.
long long cg_alarm_next(void);
bool cg_alarm_cancel(void);

#endif
