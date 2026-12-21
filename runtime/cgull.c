// The cgull runtime: CGI in, router, CGI out. See cgull.h.
//
// Little is freed. A program handles one request and exits, and on
// Workers the whole instance is thrown away afterwards. (A connection
// lives longer; see "Connections".)

// For getentropy, which strict C17 hides. (cgull's build defines it too.)
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif

#include "cgull.h"

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#ifndef __wasm__
#include <poll.h>
#endif
#ifdef __APPLE__
#include <sys/random.h>
#endif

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

// --- Allocation ------------------------------------------------------------
//
// Everything the library allocates comes from xrealloc. In a request
// nothing needs freeing. A connection may last for hours, so there each
// block is also listed, in the order made, and cg_release frees those made
// since a cg_mark. Reallocating a block keeps its place in the list, so a
// buffer begun before the mark survives growing after it. The list is kept
// apart from the blocks, so they are still ordinary malloc'd memory.

static void **made;
static size_t made_len, made_cap;
static bool tracking;

static void *grow(void *p, size_t size) {
	p = realloc(p, size);
	if (!p) {
		fputs("cgull: out of memory\n", stderr);
		abort();
	}
	return p;
}

// Where p is in the list, or made_len. Recent blocks are the likeliest.
static size_t made_find(void *p) {
	for (size_t i = made_len; i-- > 0;)
		if (made[i] == p) return i;
	return made_len;
}

static void *xrealloc(void *p, size_t size) {
	if (!tracking) return grow(p, size);
	size_t i = p ? made_find(p) : made_len;
	bool fresh = !p;
	void *q = grow(p, size);
	if (i < made_len) {
		made[i] = q;
	} else if (fresh) {
		if (made_len == made_cap) {
			made_cap = made_cap ? made_cap * 2 : 256;
			made = grow(made, made_cap * sizeof *made);
		}
		made[made_len++] = q;
	}
	return q;
}

static void xfree(void *p) {
	if (!p) return;
	if (tracking) {
		size_t i = made_find(p);
		if (i < made_len) {
			memmove(made + i, made + i + 1, (made_len - i - 1) * sizeof *made);
			made_len--;
		}
	}
	free(p);
}

static const char *last_error;

size_t cg_mark(void) { return made_len; }

void cg_release(size_t mark) {
	while (made_len > mark) {
		void *p = made[--made_len];
		if (p == last_error) last_error = NULL;
		free(p);
	}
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
	xfree(head.s);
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
static int call_keep(strbuf *args, char **data, size_t *len) {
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
	} else {
		xfree(buf);
	}
	return state;
#else
	(void)args;
	last_error = "bindings need the WebAssembly build; native builds can't use them";
	return CALL_FAILED;
#endif
}

// The same, freeing args, which are no use afterwards.
static int call(strbuf *args, char **data, size_t *len) {
	int state = call_keep(args, data, len);
	xfree(args->s);
	*args = (strbuf){0};
	return state;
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

static cg_rows *rows_of(int state, char *data, size_t len) {
	if (state != CALL_DONE) return NULL;
	cg_rows *rows = rows_decode(data ? data : "", len);
	xfree(data);
	return rows;
}

static cg_rows *call_rows(strbuf *args) {
	char *data;
	size_t len;
	int state = call(args, &data, &len);
	return rows_of(state, data, len);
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
	xfree(p);
}

void cg_d1_bind_text(cg_d1 *q, const char *s) {
	if (s) bind(q, 't', s, strlen(s));
	else bind(q, 'n', NULL, 0);
}

void cg_d1_bind_int(cg_d1 *q, long long n) {
	char *s = cg_sprintf("%lld", n);
	bind(q, 'i', s, strlen(s));
	xfree(s);
}

void cg_d1_bind_real(cg_d1 *q, double d) {
	char *s = cg_sprintf("%.17g", d);
	bind(q, 'r', s, strlen(s));
	xfree(s);
}

void cg_d1_bind_blob(cg_d1 *q, const void *data, size_t len) {
	bind(q, 'b', data, data ? len : 0);
}

void cg_d1_bind_null(cg_d1 *q) {
	bind(q, 'n', NULL, 0);
}

cg_rows *cg_d1_exec(cg_d1 *q) {
	char *data;
	size_t len;
	int state = call_keep(&q->args, &data, &len);
	return rows_of(state, data, len);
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

// --- JSON ------------------------------------------------------------------

struct cg_json_value {
	cg_json_kind kind;
	bool b;
	bool is_int;
	long long ival;
	double num;
	char *str;
	size_t str_len;
	int n;
	cg_json_value **items;
	char **keys;  // objects only
};

// Deep enough for any real document, shallow enough for the 64 KB stack.
#define JSON_MAX_DEPTH 200

typedef struct {
	const char *start, *p, *end;
	int depth;
	const char *err;
} jparser;

static void jfail(jparser *j, const char *what) {
	if (!j->err) j->err = cg_sprintf("JSON: %s at byte %zu", what, (size_t)(j->p - j->start));
}

static void jspace(jparser *j) {
	while (j->p < j->end && (*j->p == ' ' || *j->p == '\t' || *j->p == '\n' || *j->p == '\r')) j->p++;
}

static cg_json_value *jnew(cg_json_kind kind) {
	cg_json_value *v = xrealloc(NULL, sizeof *v);
	*v = (cg_json_value){.kind = kind};
	return v;
}

static int jhex4(jparser *j) {
	if (j->end - j->p < 4) return -1;
	int v = 0;
	for (int i = 0; i < 4; i++) {
		int h = hexval(j->p[i]);
		if (h < 0) return -1;
		v = v * 16 + h;
	}
	j->p += 4;
	return v;
}

static void utf8(strbuf *b, unsigned cp) {
	char u[4];
	size_t n;
	if (cp < 0x80) u[0] = (char)cp, n = 1;
	else if (cp < 0x800) u[0] = (char)(0xc0 | cp >> 6), u[1] = (char)(0x80 | (cp & 0x3f)), n = 2;
	else if (cp < 0x10000)
		u[0] = (char)(0xe0 | cp >> 12), u[1] = (char)(0x80 | ((cp >> 6) & 0x3f)),
		u[2] = (char)(0x80 | (cp & 0x3f)), n = 3;
	else
		u[0] = (char)(0xf0 | cp >> 18), u[1] = (char)(0x80 | ((cp >> 12) & 0x3f)),
		u[2] = (char)(0x80 | ((cp >> 6) & 0x3f)), u[3] = (char)(0x80 | (cp & 0x3f)), n = 4;
	sb_add(b, u, n);
}

// A string, from its opening quote. Returns false (with j->err set) if bad.
static bool jstring(jparser *j, char **out, size_t *len) {
	strbuf b = {0};
	sb_add(&b, "", 0);
	j->p++;
	for (;;) {
		if (j->p >= j->end) return jfail(j, "unterminated string"), false;
		unsigned char c = (unsigned char)*j->p;
		if (c == '"') {
			j->p++;
			break;
		}
		if (c < 0x20) return jfail(j, "control character in string"), false;
		if (c != '\\') {
			const char *run = j->p;
			while (j->p < j->end && *j->p != '"' && *j->p != '\\' && (unsigned char)*j->p >= 0x20) j->p++;
			sb_add(&b, run, (size_t)(j->p - run));
			continue;
		}
		if (++j->p >= j->end) return jfail(j, "unterminated string"), false;
		char e = *j->p++;
		switch (e) {
		case '"': sb_add(&b, "\"", 1); break;
		case '\\': sb_add(&b, "\\", 1); break;
		case '/': sb_add(&b, "/", 1); break;
		case 'b': sb_add(&b, "\b", 1); break;
		case 'f': sb_add(&b, "\f", 1); break;
		case 'n': sb_add(&b, "\n", 1); break;
		case 'r': sb_add(&b, "\r", 1); break;
		case 't': sb_add(&b, "\t", 1); break;
		case 'u': {
			int cp = jhex4(j);
			if (cp < 0) return jfail(j, "bad \\u escape"), false;
			if (cp >= 0xd800 && cp < 0xdc00 && j->end - j->p >= 6 && j->p[0] == '\\' && j->p[1] == 'u') {
				const char *save = j->p;
				j->p += 2;
				int lo = jhex4(j);
				if (lo >= 0xdc00 && lo < 0xe000) cp = 0x10000 + ((cp - 0xd800) << 10) + (lo - 0xdc00);
				else j->p = save;
			}
			// A lone surrogate becomes U+FFFD, as browsers do.
			if (cp >= 0xd800 && cp < 0xe000) cp = 0xfffd;
			utf8(&b, (unsigned)cp);
			break;
		}
		default: return j->p--, jfail(j, "bad escape"), false;
		}
	}
	*out = b.s;
	*len = b.len;
	return true;
}

static cg_json_value *jnumber(jparser *j) {
	const char *s = j->p;
	bool integral = true;
	if (j->p < j->end && *j->p == '-') j->p++;
	if (j->p < j->end && *j->p == '0') j->p++;
	else if (j->p < j->end && *j->p >= '1' && *j->p <= '9')
		while (j->p < j->end && isdigit((unsigned char)*j->p)) j->p++;
	else return jfail(j, "bad number"), NULL;
	if (j->p < j->end && *j->p == '.') {
		integral = false;
		if (++j->p >= j->end || !isdigit((unsigned char)*j->p)) return jfail(j, "bad number"), NULL;
		while (j->p < j->end && isdigit((unsigned char)*j->p)) j->p++;
	}
	if (j->p < j->end && (*j->p == 'e' || *j->p == 'E')) {
		integral = false;
		j->p++;
		if (j->p < j->end && (*j->p == '+' || *j->p == '-')) j->p++;
		if (j->p >= j->end || !isdigit((unsigned char)*j->p)) return jfail(j, "bad number"), NULL;
		while (j->p < j->end && isdigit((unsigned char)*j->p)) j->p++;
	}
	char *text = xstrndup(s, (size_t)(j->p - s));
	cg_json_value *v = jnew(CG_JSON_NUMBER);
	v->num = strtod(text, NULL);
	if (integral) {
		errno = 0;
		long long n = strtoll(text, NULL, 10);
		if (errno == 0) v->is_int = true, v->ival = n;
	}
	if (!v->is_int) v->ival = v->num >= 9.2e18 ? LLONG_MAX : v->num <= -9.2e18 ? LLONG_MIN : (long long)v->num;
	return v;
}

static void jappend(cg_json_value *v, char *key, cg_json_value *item) {
	if ((v->n & (v->n - 1)) == 0) {  // grow at powers of two
		size_t cap = v->n ? (size_t)v->n * 2 : 4;
		v->items = xrealloc(v->items, cap * sizeof *v->items);
		if (v->kind == CG_JSON_OBJECT) v->keys = xrealloc(v->keys, cap * sizeof *v->keys);
	}
	if (v->kind == CG_JSON_OBJECT) v->keys[v->n] = key;
	v->items[v->n++] = item;
}

static bool jword(jparser *j, const char *w) {
	size_t n = strlen(w);
	if ((size_t)(j->end - j->p) < n || memcmp(j->p, w, n) != 0) return false;
	j->p += n;
	return true;
}

static cg_json_value *jvalue(jparser *j) {
	jspace(j);
	if (j->p >= j->end) return jfail(j, "unexpected end"), NULL;
	char c = *j->p;
	if (c == '{' || c == '[') {
		if (++j->depth > JSON_MAX_DEPTH) return jfail(j, "nested too deeply"), NULL;
		cg_json_value *v = jnew(c == '{' ? CG_JSON_OBJECT : CG_JSON_ARRAY);
		char close = c == '{' ? '}' : ']';
		j->p++;
		jspace(j);
		if (j->p < j->end && *j->p == close) {
			j->p++;
			j->depth--;
			return v;
		}
		for (;;) {
			char *key = NULL;
			size_t klen;
			if (v->kind == CG_JSON_OBJECT) {
				jspace(j);
				if (j->p >= j->end || *j->p != '"') return jfail(j, "expected a key"), NULL;
				if (!jstring(j, &key, &klen)) return NULL;
				jspace(j);
				if (j->p >= j->end || *j->p != ':') return jfail(j, "expected ':'"), NULL;
				j->p++;
			}
			cg_json_value *item = jvalue(j);
			if (!item) return NULL;
			jappend(v, key, item);
			jspace(j);
			if (j->p < j->end && *j->p == ',') {
				j->p++;
				continue;
			}
			if (j->p < j->end && *j->p == close) {
				j->p++;
				break;
			}
			return jfail(j, v->kind == CG_JSON_OBJECT ? "expected ',' or '}'" : "expected ',' or ']'"), NULL;
		}
		j->depth--;
		return v;
	}
	if (c == '"') {
		cg_json_value *v = jnew(CG_JSON_STRING);
		return jstring(j, &v->str, &v->str_len) ? v : NULL;
	}
	if (c == '-' || isdigit((unsigned char)c)) return jnumber(j);
	if (jword(j, "true") || jword(j, "false")) {
		cg_json_value *v = jnew(CG_JSON_BOOL);
		v->b = j->p[-1] == 'e' && j->p[-2] == 'u';
		return v;
	}
	if (jword(j, "null")) return jnew(CG_JSON_NULL);
	return jfail(j, "unexpected character"), NULL;
}

cg_json_value *cg_json_parse(const char *s, size_t len) {
	jparser j = {s ? s : "", s ? s : "", (s ? s : "") + (s ? len : 0), 0, NULL};
	cg_json_value *v = jvalue(&j);
	if (v) {
		jspace(&j);
		if (j.p < j.end) jfail(&j, "unexpected text after the value");
	}
	last_error = j.err;
	return j.err ? NULL : v;
}

cg_json_kind cg_json_type(cg_json_value *j) { return j ? j->kind : CG_JSON_NONE; }

int cg_json_len(cg_json_value *j) {
	return j && (j->kind == CG_JSON_ARRAY || j->kind == CG_JSON_OBJECT) ? j->n : 0;
}

cg_json_value *cg_json_at(cg_json_value *j, int i) {
	return i >= 0 && i < cg_json_len(j) ? j->items[i] : NULL;
}

const char *cg_json_key(cg_json_value *j, int i) {
	return j && j->kind == CG_JSON_OBJECT && i >= 0 && i < j->n ? j->keys[i] : NULL;
}

cg_json_value *cg_json_get(cg_json_value *j, const char *key) {
	if (!j || j->kind != CG_JSON_OBJECT || !key) return NULL;
	for (int i = j->n - 1; i >= 0; i--)
		if (strcmp(j->keys[i], key) == 0) return j->items[i];
	return NULL;
}

cg_json_value *cg_json_path(cg_json_value *j, const char *path) {
	const char *p = path ? path : "";
	while (j && *p) {
		if (*p == '.') {
			p++;
			continue;
		}
		bool bracket = *p == '[';
		if (bracket) p++;
		size_t n = strcspn(p, bracket ? "]" : ".[");
		char *seg = xstrndup(p, n);
		p += n;
		if (bracket && *p == ']') p++;
		char *end;
		long i = strtol(seg, &end, 10);
		if (j->kind == CG_JSON_ARRAY) j = *seg && !*end ? cg_json_at(j, (int)i) : NULL;
		else j = cg_json_get(j, seg);
	}
	return j;
}

const char *cg_json_str_val(cg_json_value *j) { return j && j->kind == CG_JSON_STRING ? j->str : NULL; }
long long cg_json_int(cg_json_value *j) { return j && j->kind == CG_JSON_NUMBER ? j->ival : 0; }
double cg_json_real(cg_json_value *j) { return j && j->kind == CG_JSON_NUMBER ? j->num : 0; }
bool cg_json_bool(cg_json_value *j) { return j && j->kind == CG_JSON_BOOL && j->b; }
bool cg_json_null(cg_json_value *j) { return !j || j->kind == CG_JSON_NULL; }

static void jstr_out(strbuf *b, const char *s, size_t n) {
	sb_add(b, "\"", 1);
	for (size_t i = 0; i < n; i++) {
		unsigned char c = (unsigned char)s[i];
		char esc[8];
		if (c == '"' || c == '\\') sb_add(b, "\\", 1), sb_add(b, (const char *)&s[i], 1);
		else if (c == '\n') sb_add(b, "\\n", 2);
		else if (c == '\r') sb_add(b, "\\r", 2);
		else if (c == '\t') sb_add(b, "\\t", 2);
		else if (c < 0x20) snprintf(esc, sizeof esc, "\\u%04x", c), sb_add(b, esc, 6);
		else sb_add(b, (const char *)&s[i], 1);
	}
	sb_add(b, "\"", 1);
}

static void jtext(strbuf *b, cg_json_value *j) {
	char num[32];
	switch (cg_json_type(j)) {
	case CG_JSON_NONE:
	case CG_JSON_NULL: sb_add(b, "null", 4); break;
	case CG_JSON_BOOL: j->b ? sb_add(b, "true", 4) : sb_add(b, "false", 5); break;
	case CG_JSON_NUMBER:
		if (j->is_int) snprintf(num, sizeof num, "%lld", j->ival);
		else  // the shortest form that reads back as the same number
			for (int prec = 15; prec <= 17; prec++) {
				snprintf(num, sizeof num, "%.*g", prec, j->num);
				if (strtod(num, NULL) == j->num) break;
			}
		sb_add(b, num, strlen(num));
		break;
	case CG_JSON_STRING: jstr_out(b, j->str, j->str_len); break;
	case CG_JSON_ARRAY:
	case CG_JSON_OBJECT:
		sb_add(b, j->kind == CG_JSON_ARRAY ? "[" : "{", 1);
		for (int i = 0; i < j->n; i++) {
			if (i) sb_add(b, ",", 1);
			if (j->kind == CG_JSON_OBJECT) {
				jstr_out(b, j->keys[i], strlen(j->keys[i]));
				sb_add(b, ":", 1);
			}
			jtext(b, j->items[i]);
		}
		sb_add(b, j->kind == CG_JSON_ARRAY ? "]" : "}", 1);
		break;
	}
}

char *cg_json_text(cg_json_value *j) {
	strbuf b = {0};
	sb_add(&b, "", 0);
	jtext(&b, j);
	return b.s;
}

// --- Encodings -------------------------------------------------------------

static char *b64(const void *data, size_t len, const char *alphabet, bool pad) {
	const unsigned char *d = data;
	char *out = xrealloc(NULL, (len + 2) / 3 * 4 + 1), *o = out;
	size_t i = 0;
	for (; i + 2 < len; i += 3) {
		unsigned v = (unsigned)d[i] << 16 | (unsigned)d[i + 1] << 8 | d[i + 2];
		*o++ = alphabet[v >> 18], *o++ = alphabet[(v >> 12) & 63];
		*o++ = alphabet[(v >> 6) & 63], *o++ = alphabet[v & 63];
	}
	if (i < len) {
		unsigned v = (unsigned)d[i] << 16 | (i + 1 < len ? (unsigned)d[i + 1] << 8 : 0);
		*o++ = alphabet[v >> 18], *o++ = alphabet[(v >> 12) & 63];
		if (i + 1 < len) *o++ = alphabet[(v >> 6) & 63];
		else if (pad) *o++ = '=';
		if (pad) *o++ = '=';
	}
	*o = 0;
	return out;
}

char *cg_base64_encode(const void *data, size_t len) {
	return b64(data, len, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/", true);
}

char *cg_base64url_encode(const void *data, size_t len) {
	return b64(data, len, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_", false);
}

static int b64val(char c) {
	if (c >= 'A' && c <= 'Z') return c - 'A';
	if (c >= 'a' && c <= 'z') return c - 'a' + 26;
	if (c >= '0' && c <= '9') return c - '0' + 52;
	if (c == '+' || c == '-') return 62;
	if (c == '/' || c == '_') return 63;
	return -1;
}

void *cg_base64_decode(const char *s, size_t *len) {
	if (len) *len = 0;
	if (!s) return NULL;
	size_t n = strlen(s);
	while (n && s[n - 1] == '=') n--;
	if (n % 4 == 1 || strlen(s) - n > 2) return NULL;
	unsigned char *out = xrealloc(NULL, n / 4 * 3 + 3), *o = out;
	unsigned acc = 0;
	int bits = 0;
	for (size_t i = 0; i < n; i++) {
		int v = b64val(s[i]);
		if (v < 0) return NULL;
		acc = acc << 6 | (unsigned)v;
		bits += 6;
		if (bits >= 8) {
			bits -= 8;
			*o++ = (unsigned char)(acc >> bits);
			acc &= (1u << bits) - 1;
		}
	}
	*o = 0;
	if (len) *len = (size_t)(o - out);
	return out;
}

char *cg_hex(const void *data, size_t len) {
	static const char digits[] = "0123456789abcdef";
	const unsigned char *d = data;
	char *out = xrealloc(NULL, len * 2 + 1);
	for (size_t i = 0; i < len; i++) out[2 * i] = digits[d[i] >> 4], out[2 * i + 1] = digits[d[i] & 15];
	out[len * 2] = 0;
	return out;
}

// --- Crypto ----------------------------------------------------------------

bool cg_random(void *buf, size_t len) {
	unsigned char *p = buf;
	while (len) {
		size_t n = len > 256 ? 256 : len;  // getentropy's limit
		if (getentropy(p, n) != 0) {
			last_error = "no secure random source";
			return false;
		}
		p += n;
		len -= n;
	}
	return true;
}

char *cg_token(size_t len) {
	unsigned char *buf = xrealloc(NULL, len ? len : 1);
	return cg_random(buf, len) ? cg_base64url_encode(buf, len) : NULL;
}

// A WebCrypto operation through cgull.call (see "Bindings"); the binding
// name is empty. Copies the result's first out_len bytes to out.
static bool crypto_op(strbuf *a, unsigned char *out, size_t out_len) {
	char *data;
	size_t n;
	if (call(a, &data, &n) != CALL_DONE) {
		xfree(data);
		return false;
	}
	if (n < out_len) {
		last_error = "cgull: a short result from WebCrypto";
		xfree(data);
		return false;
	}
	memcpy(out, data, out_len);
	xfree(data);
	return true;
}

bool cg_sha256(const void *data, size_t len, unsigned char out[32]) {
	strbuf a = op_start("crypto.sha256", "");
	arg_bytes(&a, data, data ? len : 0);
	return crypto_op(&a, out, 32);
}

bool cg_hmac_sha256(const void *key, size_t key_len, const void *data, size_t len,
                    unsigned char out[32]) {
	strbuf a = op_start("crypto.hmac-sha256", "");
	arg_bytes(&a, key, key ? key_len : 0);
	arg_bytes(&a, data, data ? len : 0);
	return crypto_op(&a, out, 32);
}

#define PBKDF2_MAX_ITERATIONS 100000

bool cg_pbkdf2_sha256(const char *password, const void *salt, size_t salt_len,
                      unsigned iterations, unsigned char *out, size_t out_len) {
	if (iterations < 1 || iterations > PBKDF2_MAX_ITERATIONS) {
		last_error = "PBKDF2: Workers allow 1 to 100000 iterations";
		return false;
	}
	strbuf a = op_start("crypto.pbkdf2-sha256", "");
	arg_str(&a, password);
	arg_bytes(&a, salt, salt ? salt_len : 0);
	arg_str(&a, cg_sprintf("%u", iterations));
	arg_str(&a, cg_sprintf("%zu", out_len * 8));
	return crypto_op(&a, out, out_len);
}

bool cg_timingsafe_equal(const void *a, const void *b, size_t len) {
	const volatile unsigned char *x = a, *y = b;
	unsigned char diff = 0;
	for (size_t i = 0; i < len; i++) diff |= (unsigned char)(x[i] ^ y[i]);
	return diff == 0;
}

char *cg_password_hash(const char *password) {
	unsigned char salt[16], hash[32];
	if (!cg_random(salt, sizeof salt) ||
	    !cg_pbkdf2_sha256(password, salt, sizeof salt, PBKDF2_MAX_ITERATIONS, hash, sizeof hash))
		return NULL;
	return cg_sprintf("pbkdf2-sha256$%d$%s$%s", PBKDF2_MAX_ITERATIONS,
	                  cg_base64url_encode(salt, sizeof salt), cg_base64url_encode(hash, sizeof hash));
}

bool cg_password_verify(const char *password, const char *stored) {
	const char *prefix = "pbkdf2-sha256$";
	if (!stored || strncmp(stored, prefix, strlen(prefix)) != 0) return false;
	char *end;
	unsigned long iterations = strtoul(stored + strlen(prefix), &end, 10);
	if (*end != '$') return false;
	const char *salt_b64 = end + 1, *dollar = strchr(salt_b64, '$');
	if (!dollar) return false;
	size_t salt_len, want_len;
	unsigned char *salt = cg_base64_decode(xstrndup(salt_b64, (size_t)(dollar - salt_b64)), &salt_len);
	unsigned char *want = cg_base64_decode(dollar + 1, &want_len);
	if (!salt || !want || !want_len || iterations > PBKDF2_MAX_ITERATIONS) return false;
	unsigned char *got = xrealloc(NULL, want_len);
	if (!cg_pbkdf2_sha256(password, salt, salt_len, (unsigned)iterations, got, want_len)) return false;
	return cg_timingsafe_equal(got, want, want_len);
}

// --- Connections -----------------------------------------------------------
//
// The connection is stdin and stdout, as under inetd. Input comes through a
// buffer of our own, so cg_conn_wait knows when some is already here, and
// output goes through another, written to stdout whenever the program reads
// or waits. On Workers, reading stdin suspends the program until data comes
// (see "Connections" in shim.js). Where it comes from is in the variables
// tcpserver sets (PROTO=TCP, TCPREMOTEIP and so on), which the shim sets
// too. Waiting and the room's operations go through cgull.call, like
// bindings, as "conn.*" and "room.*" operations with no binding name.

struct cg_conn {
	const char *remote, *local, *id;
	unsigned char in[4096];
	size_t in_pos, in_len;
	bool closed;
	strbuf out;
};

static cg_conn_handler conn_handler;

void cg_on_connect(cg_conn_handler handler) { conn_handler = handler; }

const char *cg_conn_remote(cg_conn *c) { return c->remote; }
const char *cg_conn_local(cg_conn *c) { return c->local; }
const char *cg_conn_id(cg_conn *c) { return c->id; }

static const char *address(const char *ip_var, const char *port_var) {
	const char *ip = getenv(ip_var), *port = getenv(port_var);
	if (!ip || !*ip) return "";
	if (!port || !*port) return ip;
	return strchr(ip, ':') ? cg_sprintf("[%s]:%s", ip, port) : cg_sprintf("%s:%s", ip, port);
}

void cg_conn_flush(cg_conn *c) {
	size_t done = 0;
	while (done < c->out.len) {
		ssize_t n = write(1, c->out.s + done, c->out.len - done);
		if (n <= 0) break;  // gone; nothing to do but drop it
		done += (size_t)n;
	}
	c->out.len = 0;
}

void cg_conn_write(cg_conn *c, const void *data, size_t len) {
	sb_add(&c->out, data, len);
	if (c->out.len >= 16384) cg_conn_flush(c);
}

void cg_conn_puts(cg_conn *c, const char *s) { cg_conn_write(c, s, strlen(s)); }

void cg_conn_vprintf(cg_conn *c, const char *fmt, va_list ap) {
	va_list ap2;
	va_copy(ap2, ap);
	int n = vsnprintf(NULL, 0, fmt, ap2);
	va_end(ap2);
	if (n < 0) return;
	char stack[512];
	char *buf = (size_t)n < sizeof stack ? stack : xrealloc(NULL, (size_t)n + 1);
	vsnprintf(buf, (size_t)n + 1, fmt, ap);
	cg_conn_write(c, buf, (size_t)n);
	if (buf != stack) xfree(buf);
}

void cg_conn_printf(cg_conn *c, const char *fmt, ...) {
	va_list ap;
	va_start(ap, fmt);
	cg_conn_vprintf(c, fmt, ap);
	va_end(ap);
}

// Waits for input, if there's none buffered. Returns false at the end.
static bool conn_fill(cg_conn *c) {
	if (c->in_pos < c->in_len) return true;
	if (c->closed) return false;
	cg_conn_flush(c);
	ssize_t n;
	do n = read(0, c->in, sizeof c->in);
	while (n < 0 && errno == EINTR);
	if (n <= 0) {
		c->closed = true;
		return false;
	}
	c->in_pos = 0;
	c->in_len = (size_t)n;
	return true;
}

long cg_conn_read(cg_conn *c, void *buf, size_t len) {
	if (!len || !conn_fill(c)) return 0;
	size_t n = c->in_len - c->in_pos;
	if (n > len) n = len;
	memcpy(buf, c->in + c->in_pos, n);
	c->in_pos += n;
	return (long)n;
}

int cg_conn_getc(cg_conn *c) {
	return conn_fill(c) ? c->in[c->in_pos++] : -1;
}

long cg_conn_readline(cg_conn *c, char *buf, size_t cap) {
	size_t n = 0;
	int ch;
	bool any = false;
	while ((ch = cg_conn_getc(c)) >= 0) {
		any = true;
		if (ch == '\n') break;
		if (n + 1 < cap) buf[n++] = (char)ch;
	}
	if (!any) return -1;
	if (n && buf[n - 1] == '\r') n--;
	if (cap) buf[n] = 0;
	return (long)n;
}

int cg_conn_wait(cg_conn *c, int timeout_ms) {
	if (c->in_pos < c->in_len) return CG_INPUT;
	if (c->closed) return CG_CLOSED;
	cg_conn_flush(c);
#ifdef __wasm__
	char ms[16];
	snprintf(ms, sizeof ms, "%d", timeout_ms);
	strbuf a = op_start("conn.wait", "");
	arg_str(&a, ms);
	char *data;
	if (call(&a, &data, NULL) != CALL_DONE) return CG_CLOSED;
	int mask = atoi(data);
	xfree(data);
#else
	struct pollfd p = {.fd = 0, .events = POLLIN};
	int r = poll(&p, 1, timeout_ms);
	int mask = r > 0 ? CG_INPUT : 0;
	if (r > 0 && (p.revents & (POLLHUP | POLLERR))) mask |= CG_CLOSED;
#endif
	if (mask & CG_CLOSED && !(mask & CG_INPUT)) c->closed = true;
	return mask;
}

// Rooms.

int cg_publish(const char *topic, const char *msg) {
	strbuf a = op_start("room.publish", "");
	arg_str(&a, topic);
	arg_str(&a, msg);
	char *data;
	if (call(&a, &data, NULL) != CALL_DONE) return -1;
	int n = atoi(data);
	xfree(data);
	return n;
}

static bool room_op(const char *op, const char *arg) {
	strbuf a = op_start(op, "");
	arg_str(&a, arg);
	return call(&a, NULL, NULL) == CALL_DONE;
}

bool cg_subscribe(const char *topic) { return room_op("room.subscribe", topic); }
bool cg_unsubscribe(const char *topic) { return room_op("room.unsubscribe", topic); }
bool cg_set_status(const char *status) { return room_op("room.status", status); }

// A message comes as two strings, as in cgull.call's arguments: the topic,
// then the message.
const char *cg_message(const char **topic) {
	if (topic) *topic = NULL;
	strbuf a = op_start("room.message", "");
	char *data;
	size_t len;
	if (call(&a, &data, &len) != CALL_DONE) return NULL;
	reader r = {data, data + len, false};
	char *t = read_str(&r, NULL);
	char *msg = read_str(&r, NULL);
	xfree(data);
	if (r.bad) return NULL;
	if (topic) *topic = t;
	return msg;
}

cg_rows *cg_who(void) {
	strbuf a = op_start("room.who", "");
	return call_rows(&a);
}

static int run_connection(void) {
	static cg_conn conn;
	conn.remote = address("TCPREMOTEIP", "TCPREMOTEPORT");
	conn.local = address("TCPLOCALIP", "TCPLOCALPORT");
	const char *id = getenv("CGULL_CONN_ID");
#ifdef __wasm__
	conn.id = id ? id : "1";
#else
	conn.id = id ? id : cg_sprintf("%ld", (long)getpid());
#endif
	// The output buffer lasts the whole connection, so it's made before
	// the list of blocks for cg_release begins.
	sb_add(&conn.out, "", 0);
	tracking = true;
	if (conn_handler) conn_handler(&conn);
	cg_conn_flush(&conn);
	return 0;
}

// --- Cron ------------------------------------------------------------------
//
// A scheduled run is the program started with CGULL_CRON set to the
// schedule that fired and CGULL_CRON_TIME to when it was due. There's no
// request and no response; stdout goes to the logs.

typedef struct {
	const char *schedule;
	cg_cron_handler handler;
} cron;
static cron *crons;
static size_t crons_len, crons_cap;

void cg_cron(const char *schedule, cg_cron_handler handler) {
	GROW(crons, crons_len, crons_cap);
	crons[crons_len++] = (cron){schedule, handler};
}

static int run_cron(const char *schedule) {
	cg_cron_handler handler = NULL;
	for (size_t i = 0; i < crons_len && !handler; i++)
		if (crons[i].schedule && strcmp(crons[i].schedule, schedule) == 0) handler = crons[i].handler;
	for (size_t i = 0; i < crons_len && !handler; i++)
		if (!crons[i].schedule) handler = crons[i].handler;
	if (!handler) {
		fprintf(stderr, "cgull: no cron handler for \"%s\"\n", schedule);
		return 1;
	}
	const char *t = getenv("CGULL_CRON_TIME");
	time_t when = t && *t ? (time_t)strtoll(t, NULL, 10) : time(NULL);
	handler(schedule, when);
	fflush(stdout);
	return 0;
}

// --- Durable Objects ---------------------------------------------------------
//
// In a Durable Object, the program runs with CGULL_OBJECT set to the
// object's class and CGULL_OBJECT_NAME to the name it was reached by. A
// request to it is an ordinary request; an alarm is a run with CGULL_ALARM
// set to how many times it has been retried. The object's own database is
// D1's operation with the binding CG_SELF, and its alarm is reached with
// "object.alarm" operations; both are answered by the shim, which has the
// object's state.

bool cg_object(const char *name) {
	const char *cls = getenv("CGULL_OBJECT");
	return cls && name && strcmp(cls, name) == 0;
}

const char *cg_object_name(void) {
	return getenv("CGULL_OBJECT") ? getenv("CGULL_OBJECT_NAME") : NULL;
}

static cg_alarm_handler alarm_handler;

void cg_on_alarm(cg_alarm_handler handler) { alarm_handler = handler; }

static bool alarm_op(const char *what, long long ms, long long *got) {
	strbuf a = op_start(what, "");
	char *n = cg_sprintf("%lld", ms);
	arg_str(&a, n);
	xfree(n);
	char *data;
	bool ok = call(&a, &data, NULL) == CALL_DONE;
	if (ok && got) *got = data ? strtoll(data, NULL, 10) : 0;
	xfree(data);
	return ok;
}

bool cg_alarm_at(long long ms) { return alarm_op("object.alarm.set", ms, NULL); }

bool cg_alarm_in(long long ms) {
	struct timespec now;
	clock_gettime(CLOCK_REALTIME, &now);
	return cg_alarm_at((long long)now.tv_sec * 1000 + now.tv_nsec / 1000000 + ms);
}

long long cg_alarm_next(void) {
	long long at;
	return alarm_op("object.alarm.get", 0, &at) ? at : -1;
}

bool cg_alarm_cancel(void) { return alarm_op("object.alarm.delete", 0, NULL); }

static int run_alarm(const char *retries) {
	if (!alarm_handler) {
		fprintf(stderr, "cgull: no alarm handler for %s\n", getenv("CGULL_OBJECT"));
		return 1;
	}
	alarm_handler(atoi(retries));
	fflush(stdout);
	return 0;
}

// --- Memory ----------------------------------------------------------------

#ifdef __wasm__
// malloc gets memory from sbrk. The C library's sbrk always grows from the
// current end of memory, which is right for an instance used once. But the
// shim reuses instances, resetting memory to how it was before the program
// first ran (see "Pooling" in shim.js), and memory can't shrink: after a
// reset, malloc would ask for more, and memory would grow on every request.
// This sbrk keeps its break in memory, so the reset rewinds it, and reuses
// memory already grown before growing more.
extern unsigned char __heap_end;
static uintptr_t brk_now;

void *sbrk(intptr_t increment) {
	if (!brk_now) brk_now = (uintptr_t)&__heap_end;
	uintptr_t old = brk_now;
	if (increment < 0) return (void *)-1;
	uintptr_t want = old + (uintptr_t)increment;
	uintptr_t have = __builtin_wasm_memory_size(0) * 65536u;
	if (want > have) {
		size_t pages = (want - have + 65535) / 65536;
		if (__builtin_wasm_memory_grow(0, pages) == (size_t)-1) {
			errno = ENOMEM;
			return (void *)-1;
		}
	}
	brk_now = want;
	return (void *)old;
}
#endif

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
	const char *proto = getenv("PROTO");
	if (proto && strcmp(proto, "TCP") == 0) return run_connection();
	const char *schedule = getenv("CGULL_CRON");
	if (schedule) return run_cron(schedule);
	const char *retries = getenv("CGULL_ALARM");
	if (retries) return run_alarm(retries);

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
