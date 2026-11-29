// The cworker runtime: CGI in, router, CGI out. See cworker.h.
//
// Nothing is freed. A program handles one request and exits, and on
// Workers the whole instance is thrown away afterwards.

#include "cworker.h"

#include <ctype.h>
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

struct cw_req {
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

struct cw_res {
	int status;
	pairs headers;
	char *buf;
	size_t len, cap;
};

typedef struct {
	const char *method;
	const char *pattern;
	cw_handler handler;
} route;

static route *routes;
static size_t routes_len, routes_cap;
static cw_middleware *middleware;
static size_t middleware_len, middleware_cap;
static cw_handler not_found_handler;

static void *xrealloc(void *p, size_t size) {
	p = realloc(p, size);
	if (!p) {
		fputs("cworker: out of memory\n", stderr);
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

void cw_route(const char *method, const char *pattern, cw_handler handler) {
	GROW(routes, routes_len, routes_cap);
	routes[routes_len++] = (route){method, pattern, handler};
}

void cw_use(cw_middleware fn) {
	GROW(middleware, middleware_len, middleware_cap);
	middleware[middleware_len++] = fn;
}

void cw_not_found(cw_handler handler) {
	not_found_handler = handler;
}

// Matches path against pattern, adding any :params to req->params.
static bool match(cw_req *req, const char *pattern, const char *path) {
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

const char *cw_method(cw_req *req) { return req->method; }
const char *cw_path(cw_req *req) { return req->path; }
const char *cw_param(cw_req *req, const char *name) { return pairs_get(&req->params, name); }
const char *cw_query(cw_req *req, const char *name) { return pairs_get(&req->query, name); }

const char *cw_env(const char *name) {
	return getenv(name);
}

const char *cw_header(cw_req *req, const char *name) {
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

const char *cw_cookie(cw_req *req, const char *name) {
	if (!req->cookies_parsed) {
		parse_pairs(&req->cookies, getenv("HTTP_COOKIE"), ';', false);
		req->cookies_parsed = true;
	}
	return pairs_get(&req->cookies, name);
}

const char *cw_body(cw_req *req, size_t *len) {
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

const char *cw_form(cw_req *req, const char *name) {
	if (!req->form_parsed) {
		req->form_parsed = true;
		const char *type = getenv("CONTENT_TYPE");
		const char *form = "application/x-www-form-urlencoded";
		if (type && strncasecmp(type, form, strlen(form)) == 0)
			parse_pairs(&req->form, cw_body(req, NULL), '&', true);
	}
	return pairs_get(&req->form, name);
}

// --- Response --------------------------------------------------------------

void cw_status(cw_res *res, int status) {
	res->status = status;
}

// CR or LF in a header would let a value start a header of its own.
static char *header_safe(const char *s) {
	char *d = xstrndup(s, strlen(s));
	for (char *c = d; *c; c++)
		if (*c == '\r' || *c == '\n') *c = ' ';
	return d;
}

void cw_add_header(cw_res *res, const char *name, const char *value) {
	pairs_add(&res->headers, header_safe(name), header_safe(value ? value : ""));
}

void cw_set_header(cw_res *res, const char *name, const char *value) {
	size_t kept = 0;
	for (size_t i = 0; i < res->headers.len; i++)
		if (strcasecmp(res->headers.items[i].name, name) != 0)
			res->headers.items[kept++] = res->headers.items[i];
	res->headers.len = kept;
	cw_add_header(res, name, value);
}

void cw_set_cookie(cw_res *res, const char *name, const char *value, const char *attrs) {
	cw_add_header(res, "Set-Cookie",
	              attrs && *attrs ? cw_sprintf("%s=%s; %s", name, value, attrs)
	                              : cw_sprintf("%s=%s", name, value));
}

void cw_write(cw_res *res, const void *data, size_t len) {
	if (res->len + len > res->cap) {
		while (res->len + len > res->cap) res->cap = res->cap ? res->cap * 2 : 4096;
		res->buf = xrealloc(res->buf, res->cap);
	}
	memcpy(res->buf + res->len, data, len);
	res->len += len;
}

void cw_puts(cw_res *res, const char *s) {
	cw_write(res, s, strlen(s));
}

void cw_vprintf(cw_res *res, const char *fmt, va_list ap) {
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

void cw_printf(cw_res *res, const char *fmt, ...) {
	va_list ap;
	va_start(ap, fmt);
	cw_vprintf(res, fmt, ap);
	va_end(ap);
}

static void respond(cw_res *res, int status, const char *type, const char *s) {
	cw_status(res, status);
	cw_set_header(res, "Content-Type", type);
	if (s) cw_puts(res, s);
}

void cw_text(cw_res *res, int status, const char *s) {
	respond(res, status, "text/plain; charset=utf-8", s);
}

void cw_html(cw_res *res, int status, const char *s) {
	respond(res, status, "text/html; charset=utf-8", s);
}

void cw_json(cw_res *res, int status, const char *json) {
	respond(res, status, "application/json", json);
}

void cw_redirect(cw_res *res, int status, const char *location) {
	cw_status(res, status);
	cw_set_header(res, "Location", location);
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

char *cw_esc(const char *s) {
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

char *cw_json_str(const char *s) {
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

char *cw_url_encode(const char *s) {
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

char *cw_sprintf(const char *fmt, ...) {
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

void cw_log(const char *fmt, ...) {
	va_list ap;
	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
	fputc('\n', stderr);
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

static void read_request(cw_req *req) {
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

static void default_not_found(cw_req *req, cw_res *res) {
	cw_text(res, 404, cw_sprintf("Not found: %s\n", req->path));
}

static void write_response(cw_req *req, cw_res *res) {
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

int cw_run(void) {
	static cw_req req;
	static cw_res res = {.status = 200};
	read_request(&req);

	cw_handler handler = NULL;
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
		cw_set_header(&res, "Allow", allow.s);
		cw_text(&res, 405, "Method not allowed\n");
	} else {
		res.status = 404;
		(not_found_handler ? not_found_handler : default_not_found)(&req, &res);
	}
done:
	write_response(&req, &res);
	return 0;
}
