// The cgull runtime: CGI in, router, CGI out. See cgull.h.
//
// Nothing is freed. A program handles one request and exits, and on
// Workers the whole instance is thrown away afterwards.

#include "cgull.h"

#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

typedef struct {
	char *name;
	char *value;
} pair;

typedef struct {
	pair *items;
	size_t len, cap;
} pairs;

struct cg_req {
	const char *method;
	const char *raw_path;  // as sent, still percent-encoded
	bool path_encoded;     // false if we only had the decoded PATH_INFO
	char *path;
	pairs params;
	pairs query;
	pairs cookies;
	pairs form;
	bool cookies_parsed, form_parsed, body_read;
	char *body;
	size_t body_len;
};

struct cg_res {
	int status;
	pairs headers;
	char *buf;
	size_t len, cap;
};

typedef struct {
	const char *method;
	const char *pattern;
	cg_handler handler;
} route;

static route *routes;
static size_t routes_len, routes_cap;
static cg_middleware *middleware;
static size_t middleware_len, middleware_cap;
static cg_handler not_found_handler;

static void *xrealloc(void *p, size_t size) {
	p = realloc(p, size);
	if (!p) {
		fputs("cgull: out of memory\n", stderr);
		abort();
	}
	return p;
}

#define GROW(arr, len, cap)                                         \
	do {                                                            \
		if ((len) == (cap)) {                                       \
			(cap) = (cap) ? (cap) * 2 : 8;                          \
			(arr) = xrealloc((arr), (cap) * sizeof *(arr));         \
		}                                                           \
	} while (0)

static char *xstrndup(const char *s, size_t n) {
	char *d = xrealloc(NULL, n + 1);
	memcpy(d, s, n);
	d[n] = 0;
	return d;
}

static void pairs_add(pairs *p, char *name, char *value) {
	GROW(p->items, p->len, p->cap);
	p->items[p->len++] = (pair){name, value};
}

static const char *pairs_get(const pairs *p, const char *name) {
	for (size_t i = 0; i < p->len; i++)
		if (strcmp(p->items[i].name, name) == 0) return p->items[i].value;
	return NULL;
}

static int hexval(int c) {
	if (c >= '0' && c <= '9') return c - '0';
	if (c >= 'a' && c <= 'f') return c - 'a' + 10;
	if (c >= 'A' && c <= 'F') return c - 'A' + 10;
	return -1;
}

// Percent-decodes n bytes of s into a new string. In query strings and
// forms '+' means a space; in paths it doesn't.
static char *decode(const char *s, size_t n, bool plus_is_space) {
	char *out = xrealloc(NULL, n + 1), *o = out;
	for (size_t i = 0; i < n; i++) {
		int hi, lo;
		if (s[i] == '+' && plus_is_space) {
			*o++ = ' ';
		} else if (s[i] == '%' && i + 2 < n && (hi = hexval(s[i + 1])) >= 0 &&
		           (lo = hexval(s[i + 2])) >= 0) {
			*o++ = (char)(hi * 16 + lo);
			i += 2;
		} else {
			*o++ = s[i];
		}
	}
	*o = 0;
	return out;
}

// Splits "a=1&b=2" (or "a=1; b=2" for cookies) into decoded pairs.
static void parse_pairs(pairs *out, const char *s, char sep, bool plus_is_space) {
	while (s && *s) {
		while (*s == ' ' || *s == '\t') s++;
		const char *end = strchr(s, sep);
		size_t len = end ? (size_t)(end - s) : strlen(s);
		if (len) {
			const char *eq = memchr(s, '=', len);
			size_t nlen = eq ? (size_t)(eq - s) : len;
			const char *v = eq ? eq + 1 : s + len;
			size_t vlen = (size_t)(s + len - v);
			pairs_add(out, decode(s, nlen, plus_is_space), decode(v, vlen, plus_is_space));
		}
		s = end ? end + 1 : NULL;
	}
}

// --- Routing ---------------------------------------------------------------

void cg_route(const char *method, const char *pattern, cg_handler handler) {
	GROW(routes, routes_len, routes_cap);
	routes[routes_len++] = (route){method, pattern, handler};
}

void cg_use(cg_middleware fn) {
	GROW(middleware, middleware_len, middleware_cap);
	middleware[middleware_len++] = fn;
}

void cg_not_found(cg_handler handler) {
	not_found_handler = handler;
}

// Matches path against pattern, adding any :params to req->params.
static bool match(cg_req *req, const char *pattern, const char *path) {
	if (*pattern != '/' || *path != '/') return false;
	const char *p = pattern + 1, *s = path + 1;
	for (;;) {
		const char *pe = strchr(p, '/'), *se = strchr(s, '/');
		if (!pe) pe = p + strlen(p);
		if (!se) se = s + strlen(s);
		size_t plen = (size_t)(pe - p), slen = (size_t)(se - s);

		if (plen == 1 && *p == '*' && !*pe) {
			size_t rest = strlen(s);
			pairs_add(&req->params, xstrndup("*", 1),
			          req->path_encoded ? decode(s, rest, false) : xstrndup(s, rest));
			return true;
		}
		if (*p == ':') {
			if (!slen) return false;
			pairs_add(&req->params, xstrndup(p + 1, plen - 1),
			          req->path_encoded ? decode(s, slen, false) : xstrndup(s, slen));
		} else if (plen != slen || memcmp(p, s, plen) != 0) {
			return false;
		}
		if (!*pe || !*se) return !*pe && !*se;
		p = pe + 1;
		s = se + 1;
	}
}

static bool method_matches(const char *route_method, const char *method) {
	return strcmp(route_method, "*") == 0 || strcmp(route_method, method) == 0 ||
	       (strcmp(method, "HEAD") == 0 && strcmp(route_method, "GET") == 0);
}

// --- Request ---------------------------------------------------------------

const char *cg_method(cg_req *req) { return req->method; }
const char *cg_path(cg_req *req) { return req->path; }
const char *cg_param(cg_req *req, const char *name) { return pairs_get(&req->params, name); }
const char *cg_query(cg_req *req, const char *name) { return pairs_get(&req->query, name); }

const char *cg_env(const char *name) {
	return getenv(name);
}

const char *cg_header(cg_req *req, const char *name) {
	(void)req;
	if (strcasecmp(name, "content-type") == 0) return getenv("CONTENT_TYPE");
	if (strcasecmp(name, "content-length") == 0) return getenv("CONTENT_LENGTH");
	size_t n = strlen(name);
	char *key = xrealloc(NULL, n + 6);
	memcpy(key, "HTTP_", 5);
	for (size_t i = 0; i < n; i++)
		key[5 + i] = name[i] == '-' ? '_' : (char)toupper((unsigned char)name[i]);
	key[5 + n] = 0;
	return getenv(key);
}

const char *cg_cookie(cg_req *req, const char *name) {
	if (!req->cookies_parsed) {
		parse_pairs(&req->cookies, getenv("HTTP_COOKIE"), ';', false);
		req->cookies_parsed = true;
	}
	return pairs_get(&req->cookies, name);
}

const char *cg_body(cg_req *req, size_t *len) {
	if (!req->body_read) {
		req->body_read = true;
		const char *cl = getenv("CONTENT_LENGTH");
		size_t want = cl ? strtoull(cl, NULL, 10) : 0;
		req->body = xrealloc(NULL, want + 1);
		while (req->body_len < want) {
			size_t n = fread(req->body + req->body_len, 1, want - req->body_len, stdin);
			if (!n) break;
			req->body_len += n;
		}
		req->body[req->body_len] = 0;
	}
	if (len) *len = req->body_len;
	return req->body;
}

const char *cg_form(cg_req *req, const char *name) {
	if (!req->form_parsed) {
		req->form_parsed = true;
		const char *type = getenv("CONTENT_TYPE");
		const char *form = "application/x-www-form-urlencoded";
		if (type && strncasecmp(type, form, strlen(form)) == 0)
			parse_pairs(&req->form, cg_body(req, NULL), '&', true);
	}
	return pairs_get(&req->form, name);
}

// --- Response --------------------------------------------------------------

void cg_status(cg_res *res, int status) {
	res->status = status;
}

// CR or LF in a header would let a value start a header of its own.
static char *header_safe(const char *s) {
	char *d = xstrndup(s, strlen(s));
	for (char *c = d; *c; c++)
		if (*c == '\r' || *c == '\n') *c = ' ';
	return d;
}

void cg_add_header(cg_res *res, const char *name, const char *value) {
	pairs_add(&res->headers, header_safe(name), header_safe(value ? value : ""));
}

void cg_set_header(cg_res *res, const char *name, const char *value) {
	size_t kept = 0;
	for (size_t i = 0; i < res->headers.len; i++)
		if (strcasecmp(res->headers.items[i].name, name) != 0)
			res->headers.items[kept++] = res->headers.items[i];
	res->headers.len = kept;
	cg_add_header(res, name, value);
}

void cg_set_cookie(cg_res *res, const char *name, const char *value, const char *attrs) {
	cg_add_header(res, "Set-Cookie",
	              attrs && *attrs ? cg_sprintf("%s=%s; %s", name, value, attrs)
	                              : cg_sprintf("%s=%s", name, value));
}

void cg_write(cg_res *res, const void *data, size_t len) {
	if (res->len + len > res->cap) {
		while (res->len + len > res->cap) res->cap = res->cap ? res->cap * 2 : 4096;
		res->buf = xrealloc(res->buf, res->cap);
	}
	memcpy(res->buf + res->len, data, len);
	res->len += len;
}

void cg_puts(cg_res *res, const char *s) {
	cg_write(res, s, strlen(s));
}

void cg_vprintf(cg_res *res, const char *fmt, va_list ap) {
	va_list ap2;
	va_copy(ap2, ap);
	int n = vsnprintf(NULL, 0, fmt, ap2);
	va_end(ap2);
	if (n <= 0) return;
	if (res->len + (size_t)n + 1 > res->cap) {
		while (res->len + (size_t)n + 1 > res->cap) res->cap = res->cap ? res->cap * 2 : 4096;
		res->buf = xrealloc(res->buf, res->cap);
	}
	vsnprintf(res->buf + res->len, (size_t)n + 1, fmt, ap);
	res->len += (size_t)n;
}

void cg_printf(cg_res *res, const char *fmt, ...) {
	va_list ap;
	va_start(ap, fmt);
	cg_vprintf(res, fmt, ap);
	va_end(ap);
}

static void respond(cg_res *res, int status, const char *type, const char *s) {
	cg_status(res, status);
	cg_set_header(res, "Content-Type", type);
	if (s) cg_puts(res, s);
}

void cg_text(cg_res *res, int status, const char *s) {
	respond(res, status, "text/plain; charset=utf-8", s);
}

void cg_html(cg_res *res, int status, const char *s) {
	respond(res, status, "text/html; charset=utf-8", s);
}

void cg_json(cg_res *res, int status, const char *json) {
	respond(res, status, "application/json", json);
}

void cg_redirect(cg_res *res, int status, const char *location) {
	cg_status(res, status);
	cg_set_header(res, "Location", location);
}

// --- Strings ---------------------------------------------------------------

typedef struct {
	char *s;
	size_t len, cap;
} strbuf;

static void sb_add(strbuf *b, const char *s, size_t n) {
	if (b->len + n + 1 > b->cap) {
		while (b->len + n + 1 > b->cap) b->cap = b->cap ? b->cap * 2 : 64;
		b->s = xrealloc(b->s, b->cap);
	}
	memcpy(b->s + b->len, s, n);
	b->len += n;
	b->s[b->len] = 0;
}

char *cg_esc(const char *s) {
	strbuf b = {0};
	sb_add(&b, "", 0);
	for (; s && *s; s++) {
		switch (*s) {
		case '&': sb_add(&b, "&amp;", 5); break;
		case '<': sb_add(&b, "&lt;", 4); break;
		case '>': sb_add(&b, "&gt;", 4); break;
		case '"': sb_add(&b, "&quot;", 6); break;
		case '\'': sb_add(&b, "&#39;", 5); break;
		default: sb_add(&b, s, 1);
		}
	}
	return b.s;
}

char *cg_json_str(const char *s) {
	strbuf b = {0};
	sb_add(&b, "\"", 1);
	for (; s && *s; s++) {
		unsigned char c = (unsigned char)*s;
		char esc[8];
		switch (c) {
		case '"': sb_add(&b, "\\\"", 2); break;
		case '\\': sb_add(&b, "\\\\", 2); break;
		case '\n': sb_add(&b, "\\n", 2); break;
		case '\r': sb_add(&b, "\\r", 2); break;
		case '\t': sb_add(&b, "\\t", 2); break;
		default:
			if (c < 0x20) {
				snprintf(esc, sizeof esc, "\\u%04x", c);
				sb_add(&b, esc, 6);
			} else {
				sb_add(&b, s, 1);
			}
		}
	}
	sb_add(&b, "\"", 1);
	return b.s;
}

char *cg_url_encode(const char *s) {
	static const char hex[] = "0123456789ABCDEF";
	strbuf b = {0};
	sb_add(&b, "", 0);
	for (; s && *s; s++) {
		unsigned char c = (unsigned char)*s;
		if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
			sb_add(&b, s, 1);
		} else {
			char enc[3] = {'%', hex[c >> 4], hex[c & 15]};
			sb_add(&b, enc, 3);
		}
	}
	return b.s;
}

char *cg_sprintf(const char *fmt, ...) {
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(NULL, 0, fmt, ap);
	va_end(ap);
	char *s = xrealloc(NULL, n > 0 ? (size_t)n + 1 : 1);
	va_start(ap, fmt);
	vsnprintf(s, n > 0 ? (size_t)n + 1 : 1, fmt, ap);
	va_end(ap);
	return s;
}

void cg_log(const char *fmt, ...) {
	va_list ap;
	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
	fputc('\n', stderr);
}

// --- Outgoing requests -------------------------------------------------------
//
// The shim provides two imports. cgull.fetch takes the request (a head of
// "METHOD\nURL\nName: value\n..." and the body) and returns an id once
// the response is in; JavaScript Promise Integration suspends the program
// while it waits. cgull.fetch_info then reads the response a piece at a
// time: what is 0 for the status, 1 the body, 2 a header, 3 the error. It
// returns the piece's full length (or -1 if missing) and copies up to cap
// bytes. The linker drops both imports from programs that never call
// cg_fetch_send, and the shim then skips the suspending machinery.

struct cg_fetch {
	const char *method;
	const char *url;
	pairs headers;
	const void *body;
	size_t body_len;
	bool sent;
	int status;
	char *response;
	size_t response_len;
	char *error;
	int id;
};

#ifdef __wasm__
__attribute__((import_module("cgull"), import_name("fetch"))) int
cg__fetch(const char *head, size_t head_len, const void *body, size_t body_len);
__attribute__((import_module("cgull"), import_name("fetch_info"))) int
cg__fetch_info(int id, int what, const char *name, size_t name_len, char *buf, size_t cap);

// A piece of the response as a new string, or NULL if it's missing.
static char *fetch_piece(int id, int what, const char *name, size_t *len) {
	int n = cg__fetch_info(id, what, name, name ? strlen(name) : 0, NULL, 0);
	if (n < 0) return NULL;
	char *buf = xrealloc(NULL, (size_t)n + 1);
	cg__fetch_info(id, what, name, name ? strlen(name) : 0, buf, (size_t)n);
	buf[n] = 0;
	if (len) *len = (size_t)n;
	return buf;
}
#endif

cg_fetch *cg_fetch_new(const char *method, const char *url) {
	cg_fetch *f = xrealloc(NULL, sizeof *f);
	*f = (cg_fetch){.method = method && *method ? method : "GET", .url = url ? url : "", .id = -1};
	return f;
}

void cg_fetch_set_header(cg_fetch *f, const char *name, const char *value) {
	pairs_add(&f->headers, header_safe(name), header_safe(value ? value : ""));
}

void cg_fetch_set_body(cg_fetch *f, const void *data, size_t len) {
	f->body = data;
	f->body_len = len;
}

int cg_fetch_send(cg_fetch *f) {
	if (f->sent) return f->status;
	f->sent = true;
#ifdef __wasm__
	strbuf head = {0};
	sb_add(&head, f->method, strlen(f->method));
	sb_add(&head, "\n", 1);
	char *url = header_safe(f->url);
	sb_add(&head, url, strlen(url));
	sb_add(&head, "\n", 1);
	for (size_t i = 0; i < f->headers.len; i++) {
		pair *h = &f->headers.items[i];
		sb_add(&head, h->name, strlen(h->name));
		sb_add(&head, ": ", 2);
		sb_add(&head, h->value, strlen(h->value));
		sb_add(&head, "\n", 1);
	}
	f->id = cg__fetch(head.s, head.len, f->body, f->body_len);
	f->status = cg__fetch_info(f->id, 0, NULL, 0, NULL, 0);
	f->error = fetch_piece(f->id, 3, NULL, NULL);
	f->response = fetch_piece(f->id, 1, NULL, &f->response_len);
#else
	f->error = "cg_fetch needs the WebAssembly build; native builds can't make requests";
#endif
	if (!f->response) f->response = "";
	return f->status;
}

int cg_fetch_status(cg_fetch *f) { return f->status; }
const char *cg_fetch_error(cg_fetch *f) { return f->error; }

const char *cg_fetch_body(cg_fetch *f, size_t *len) {
	if (len) *len = f->response_len;
	return f->response ? f->response : "";
}

const char *cg_fetch_header(cg_fetch *f, const char *name) {
#ifdef __wasm__
	if (f->sent && f->id >= 0 && f->status) return fetch_piece(f->id, 2, name, NULL);
#endif
	(void)f;
	(void)name;
	return NULL;
}

cg_fetch *cg_fetch_get(const char *url) {
	cg_fetch *f = cg_fetch_new("GET", url);
	cg_fetch_send(f);
	return f;
}

// --- Bindings ------------------------------------------------------------------
//
// Like cg_fetch, but one import, cgull.call, for everything. Its argument
// is a list of byte strings, each a little-endian u32 length and the bytes:
// the operation ("kv.get", "d1", ...), the binding's name, then the
// operation's own. It returns an id once the answer is in, and
// cgull.result reads it: what 0 is the state (0 done, 1 not found, 2
// failed), 1 the data, 2 the error. As with fetch_info, it returns the full
// length and copies up to cap bytes.
//
// Rows (a D1 result, a KV listing) come as: u32 columns, u32 rows, each
// column's name, then each cell as a type byte (n null, i integer, r real,
// t text, b blob) and a string, then changes and last_row_id as two more
// cells. Every string is a u32 length and the bytes; numbers are in
// decimal.

#ifdef __wasm__
__attribute__((import_module("cgull"), import_name("call"))) int cg__call(const void *args, size_t len);
__attribute__((import_module("cgull"), import_name("result"))) int
cg__result(int id, int what, char *buf, size_t cap);
#endif

static const char *last_error;

const char *cg_error(void) { return last_error; }

static void arg_bytes(strbuf *b, const void *data, size_t len) {
	uint32_t n = (uint32_t)len;
	sb_add(b, (const char *)&n, 4);
	if (len) sb_add(b, data, len);
}

static void arg_str(strbuf *b, const char *s) {
	arg_bytes(b, s ? s : "", s ? strlen(s) : 0);
}

static strbuf op_start(const char *op, const char *binding) {
	strbuf b = {0};
	sb_add(&b, "", 0);
	arg_str(&b, op);
	arg_str(&b, binding);
	return b;
}

enum { CALL_DONE, CALL_MISSING, CALL_FAILED };

// Runs an operation. Returns its state; *data (if not NULL) gets the data,
// NUL-terminated, and *len its length.
static int call(strbuf *args, char **data, size_t *len) {
	if (data) *data = NULL;
	if (len) *len = 0;
#ifdef __wasm__
	last_error = NULL;
	int id = cg__call(args->s, args->len);
	int state = cg__result(id, 0, NULL, 0);
	int what = state == CALL_FAILED ? 2 : 1;
	int n = cg__result(id, what, NULL, 0);
	char *buf = NULL;
	if (n >= 0) {
		buf = xrealloc(NULL, (size_t)n + 1);
		cg__result(id, what, buf, (size_t)n);
		buf[n] = 0;
	}
	if (state == CALL_FAILED) {
		last_error = buf ? buf : "failed";
	} else if (data) {
		*data = buf;
		if (len) *len = n > 0 ? (size_t)n : 0;
	}
	return state;
#else
	(void)args;
	last_error = "bindings need the WebAssembly build; native builds can't use them";
	return CALL_FAILED;
#endif
}

typedef struct {
	char type;
	char *data;
	size_t len;
} cell;

struct cg_rows {
	int ncols, nrows;
	char **cols;
	cell *cells;
	long long changes, last_id;
};

typedef struct {
	const char *p, *end;
	bool bad;
} reader;

static uint32_t read_u32(reader *r) {
	uint32_t n = 0;
	if (r->end - r->p < 4) {
		r->bad = true;
		return 0;
	}
	memcpy(&n, r->p, 4);
	r->p += 4;
	return n;
}

static char *read_str(reader *r, size_t *len) {
	uint32_t n = read_u32(r);
	if ((size_t)(r->end - r->p) < n) {
		r->bad = true;
		n = 0;
	}
	char *s = xstrndup(r->bad ? "" : r->p, n);
	r->p += n;
	if (len) *len = n;
	return s;
}

static cell read_cell(reader *r) {
	cell c = {'n', NULL, 0};
	if (r->p >= r->end) {
		r->bad = true;
		return c;
	}
	c.type = *r->p++;
	c.data = read_str(r, &c.len);
	return c;
}

static cg_rows *rows_decode(const char *data, size_t len) {
	reader r = {data, data + len, false};
	cg_rows *rows = xrealloc(NULL, sizeof *rows);
	*rows = (cg_rows){0};
	rows->ncols = (int)read_u32(&r);
	rows->nrows = (int)read_u32(&r);
	if (r.bad || rows->ncols < 0 || rows->nrows < 0 || (size_t)rows->ncols * (size_t)rows->nrows > len) {
		last_error = "cgull: a malformed result from the shim";
		return NULL;
	}
	rows->cols = xrealloc(NULL, ((size_t)rows->ncols + 1) * sizeof *rows->cols);
	for (int i = 0; i < rows->ncols; i++) rows->cols[i] = read_str(&r, NULL);
	size_t n = (size_t)rows->ncols * (size_t)rows->nrows;
	rows->cells = xrealloc(NULL, (n + 1) * sizeof *rows->cells);
	for (size_t i = 0; i < n; i++) rows->cells[i] = read_cell(&r);
	cell changes = read_cell(&r), last_id = read_cell(&r);
	if (r.bad) {
		last_error = "cgull: a malformed result from the shim";
		return NULL;
	}
	rows->changes = strtoll(changes.data, NULL, 10);
	rows->last_id = strtoll(last_id.data, NULL, 10);
	return rows;
}

static cg_rows *call_rows(strbuf *args) {
	char *data;
	size_t len;
	if (call(args, &data, &len) != CALL_DONE) return NULL;
	return rows_decode(data ? data : "", len);
}

// KV.

const char *cg_kv_get(const char *ns, const char *key, size_t *len) {
	strbuf a = op_start("kv.get", ns);
	arg_str(&a, key);
	char *data;
	size_t n;
	int state = call(&a, &data, &n);
	if (len) *len = state == CALL_DONE ? n : 0;
	return state == CALL_DONE ? data : NULL;
}

bool cg_kv_put(const char *ns, const char *key, const void *value, size_t len, long ttl) {
	strbuf a = op_start("kv.put", ns);
	arg_str(&a, key);
	arg_bytes(&a, value, value ? len : 0);
	arg_str(&a, cg_sprintf("%ld", ttl));
	return call(&a, NULL, NULL) != CALL_FAILED;
}

bool cg_kv_delete(const char *ns, const char *key) {
	strbuf a = op_start("kv.delete", ns);
	arg_str(&a, key);
	return call(&a, NULL, NULL) != CALL_FAILED;
}

cg_rows *cg_kv_list(const char *ns, const char *prefix, int limit) {
	strbuf a = op_start("kv.list", ns);
	arg_str(&a, prefix);
	arg_str(&a, cg_sprintf("%d", limit));
	return call_rows(&a);
}

// Rows.

int cg_rows_count(cg_rows *r) { return r ? r->nrows : 0; }
int cg_rows_columns(cg_rows *r) { return r ? r->ncols : 0; }
long long cg_rows_changes(cg_rows *r) { return r ? r->changes : 0; }
long long cg_rows_last_id(cg_rows *r) { return r ? r->last_id : 0; }

const char *cg_rows_column(cg_rows *r, int i) {
	return r && i >= 0 && i < r->ncols ? r->cols[i] : NULL;
}

static cell *find_cell(cg_rows *r, int row, const char *col) {
	if (!r || !col || row < 0 || row >= r->nrows) return NULL;
	for (int c = 0; c < r->ncols; c++)
		if (strcmp(r->cols[c], col) == 0) return &r->cells[(size_t)row * (size_t)r->ncols + (size_t)c];
	return NULL;
}

const char *cg_row_text(cg_rows *r, int row, const char *col) {
	cell *c = find_cell(r, row, col);
	return c && c->type != 'n' ? c->data : NULL;
}

long long cg_row_int(cg_rows *r, int row, const char *col) {
	cell *c = find_cell(r, row, col);
	if (!c) return 0;
	if (c->type == 'i') return strtoll(c->data, NULL, 10);
	if (c->type == 'r' || c->type == 't') return (long long)strtod(c->data, NULL);
	return 0;
}

double cg_row_real(cg_rows *r, int row, const char *col) {
	cell *c = find_cell(r, row, col);
	return c && (c->type == 'i' || c->type == 'r' || c->type == 't') ? strtod(c->data, NULL) : 0;
}

bool cg_row_null(cg_rows *r, int row, const char *col) {
	cell *c = find_cell(r, row, col);
	return !c || c->type == 'n';
}

const void *cg_row_blob(cg_rows *r, int row, const char *col, size_t *len) {
	cell *c = find_cell(r, row, col);
	if (len) *len = c && c->type != 'n' ? c->len : 0;
	return c && c->type != 'n' ? c->data : NULL;
}

// D1.

struct cg_d1 {
	strbuf args;
};

cg_d1 *cg_d1_prepare(const char *db, const char *sql) {
	cg_d1 *q = xrealloc(NULL, sizeof *q);
	q->args = op_start("d1", db);
	arg_str(&q->args, sql);
	return q;
}

static void bind(cg_d1 *q, char type, const void *data, size_t len) {
	char *p = xrealloc(NULL, len + 1);
	p[0] = type;
	if (len) memcpy(p + 1, data, len);
	arg_bytes(&q->args, p, len + 1);
}

void cg_d1_bind_text(cg_d1 *q, const char *s) {
	if (s) bind(q, 't', s, strlen(s));
	else bind(q, 'n', NULL, 0);
}

void cg_d1_bind_int(cg_d1 *q, long long n) {
	char *s = cg_sprintf("%lld", n);
	bind(q, 'i', s, strlen(s));
}

void cg_d1_bind_real(cg_d1 *q, double d) {
	char *s = cg_sprintf("%.17g", d);
	bind(q, 'r', s, strlen(s));
}

void cg_d1_bind_blob(cg_d1 *q, const void *data, size_t len) {
	bind(q, 'b', data, data ? len : 0);
}

void cg_d1_bind_null(cg_d1 *q) {
	bind(q, 'n', NULL, 0);
}

cg_rows *cg_d1_exec(cg_d1 *q) {
	return call_rows(&q->args);
}

cg_rows *cg_d1_query(const char *db, const char *sql) {
	return cg_d1_exec(cg_d1_prepare(db, sql));
}

// R2.

const char *cg_r2_get(const char *bucket, const char *key, size_t *len) {
	strbuf a = op_start("r2.get", bucket);
	arg_str(&a, key);
	char *data;
	size_t n;
	int state = call(&a, &data, &n);
	if (len) *len = state == CALL_DONE ? n : 0;
	return state == CALL_DONE ? (data ? data : "") : NULL;
}

bool cg_r2_put(const char *bucket, const char *key, const void *data, size_t len,
               const char *content_type) {
	strbuf a = op_start("r2.put", bucket);
	arg_str(&a, key);
	arg_bytes(&a, data, data ? len : 0);
	arg_str(&a, content_type);
	return call(&a, NULL, NULL) != CALL_FAILED;
}

bool cg_r2_delete(const char *bucket, const char *key) {
	strbuf a = op_start("r2.delete", bucket);
	arg_str(&a, key);
	return call(&a, NULL, NULL) != CALL_FAILED;
}

cg_rows *cg_r2_head(const char *bucket, const char *key) {
	strbuf a = op_start("r2.head", bucket);
	arg_str(&a, key);
	return call_rows(&a);
}

cg_rows *cg_r2_list(const char *bucket, const char *prefix, int limit) {
	strbuf a = op_start("r2.list", bucket);
	arg_str(&a, prefix);
	arg_str(&a, cg_sprintf("%d", limit));
	return call_rows(&a);
}

// The shim sees this header on the response, takes it off, and streams the
// object as the body (see runCgi in shim.js). The value is JSON, so any key
// survives.
#define SERVE_HEADER "X-Cgull-R2-Serve"

bool cg_r2_serve(cg_res *res, const char *bucket, const char *key) {
	cg_rows *head = cg_r2_head(bucket, key);
	if (!cg_rows_count(head)) return false;
	cg_status(res, 200);
	const char *type = cg_row_text(head, 0, "content_type");
	cg_set_header(res, "Content-Type", type ? type : "application/octet-stream");
	cg_set_header(res, SERVE_HEADER,
	              cg_sprintf("{\"bucket\":%s,\"key\":%s}", cg_json_str(bucket), cg_json_str(key)));
	return true;
}

// Anything else.

const char *cg_call(const char *binding, const char *method, const char *args_json) {
	strbuf a = op_start("call", binding);
	arg_str(&a, method);
	arg_str(&a, args_json && *args_json ? args_json : "[]");
	char *data;
	if (call(&a, &data, NULL) == CALL_FAILED) return NULL;
	return data ? data : "null";
}

// --- Running ---------------------------------------------------------------

static const char *reason(int status) {
	switch (status) {
	case 200: return "OK";
	case 201: return "Created";
	case 204: return "No Content";
	case 301: return "Moved Permanently";
	case 302: return "Found";
	case 303: return "See Other";
	case 304: return "Not Modified";
	case 307: return "Temporary Redirect";
	case 308: return "Permanent Redirect";
	case 400: return "Bad Request";
	case 401: return "Unauthorized";
	case 403: return "Forbidden";
	case 404: return "Not Found";
	case 405: return "Method Not Allowed";
	case 409: return "Conflict";
	case 422: return "Unprocessable Content";
	case 429: return "Too Many Requests";
	case 500: return "Internal Server Error";
	case 503: return "Service Unavailable";
	default: return "";
	}
}

static void read_request(cg_req *req) {
	const char *method = getenv("REQUEST_METHOD");
	req->method = method && *method ? method : "GET";

	// REQUEST_URI keeps the path encoded, so "/a%2Fb" stays one segment.
	// Plain CGI servers may only give us the decoded PATH_INFO.
	const char *uri = getenv("REQUEST_URI");
	if (uri && *uri == '/') {
		const char *q = strchr(uri, '?');
		req->raw_path = q ? xstrndup(uri, (size_t)(q - uri)) : uri;
		req->path_encoded = true;
		req->path = decode(req->raw_path, strlen(req->raw_path), false);
	} else {
		const char *info = getenv("PATH_INFO");
		req->raw_path = info && *info ? info : "/";
		req->path = xstrndup(req->raw_path, strlen(req->raw_path));
	}
	parse_pairs(&req->query, getenv("QUERY_STRING"), '&', true);
}

static void default_not_found(cg_req *req, cg_res *res) {
	cg_text(res, 404, cg_sprintf("Not found: %s\n", req->path));
}

static void write_response(cg_req *req, cg_res *res) {
	printf("Status: %d %s\r\n", res->status, reason(res->status));
	bool typed = false;
	for (size_t i = 0; i < res->headers.len; i++) {
		pair *h = &res->headers.items[i];
		if (strcasecmp(h->name, "content-type") == 0) typed = true;
		printf("%s: %s\r\n", h->name, h->value);
	}
	if (!typed) printf("Content-Type: text/html; charset=utf-8\r\n");
	printf("\r\n");
	if (strcmp(req->method, "HEAD") != 0) fwrite(res->buf, 1, res->len, stdout);
	fflush(stdout);
}

int cg_run(void) {
	static cg_req req;
	static cg_res res = {.status = 200};
	read_request(&req);

	cg_handler handler = NULL;
	strbuf allow = {0};
	for (size_t i = 0; i < routes_len && !handler; i++) {
		req.params.len = 0;
		if (!match(&req, routes[i].pattern, req.raw_path)) continue;
		if (method_matches(routes[i].method, req.method)) {
			handler = routes[i].handler;
		} else {
			if (allow.len) sb_add(&allow, ", ", 2);
			sb_add(&allow, routes[i].method, strlen(routes[i].method));
		}
	}
	if (!handler) req.params.len = 0;

	for (size_t i = 0; i < middleware_len; i++)
		if (!middleware[i](&req, &res)) goto done;

	if (handler) {
		handler(&req, &res);
	} else if (allow.len) {
		cg_set_header(&res, "Allow", allow.s);
		cg_text(&res, 405, "Method not allowed\n");
	} else {
		res.status = 404;
		(not_found_handler ? not_found_handler : default_not_found)(&req, &res);
	}
done:
	write_response(&req, &res);
	return 0;
}
