// Syntax highlighting for the book's <pre> blocks, done here rather than in
// the browser. A block's language is worked out from its text: shell if it
// starts with a "$ " prompt, JSON if it starts with { or a string,
// TypeScript if it imports or uses cf's config helpers, and C otherwise.
//
// The output is spans: kw (keywords), ty (types), str, num, com
// (comments), pp (preprocessor lines), prompt, and links for cg_* names,
// as everywhere else in the book. <i>placeholders</i> pass through.

#include <ctype.h>
#include <string.h>

#include "book.h"

typedef enum { LANG_C, LANG_TS, LANG_JSON, LANG_SH } lang;

static bool starts(const char *s, const char *end, const char *prefix) {
	size_t n = strlen(prefix);
	return (size_t)(end - s) >= n && memcmp(s, prefix, n) == 0;
}

static bool contains(const char *s, const char *end, const char *needle) {
	size_t n = strlen(needle);
	for (; (size_t)(end - s) >= n; s++)
		if (memcmp(s, needle, n) == 0) return true;
	return false;
}

static lang detect(const char *s, const char *end) {
	while (s < end && isspace((unsigned char)*s)) s++;
	if (starts(s, end, "$ ")) return LANG_SH;
	if (s < end && (*s == '{' || *s == '"')) return LANG_JSON;
	if (contains(s, end, "from \"") || contains(s, end, "bindings.") || contains(s, end, "defineConfig"))
		return LANG_TS;
	return LANG_C;
}

// Writes text escaped for HTML, letting <i> and </i> through.
static void text(cg_res *res, const char *s, const char *end) {
	const char *run = s;
	for (const char *c = s; c < end; c++) {
		if (starts(c, end, "<i>") || starts(c, end, "</i>")) {
			c += c[1] == '/' ? 3 : 2;
			continue;
		}
		const char *rep = *c == '<' ? "&lt;" : *c == '>' ? "&gt;" : *c == '&' ? "&amp;" : NULL;
		if (!rep) continue;
		cg_write(res, run, (size_t)(c - run));
		cg_puts(res, rep);
		run = c + 1;
	}
	cg_write(res, run, (size_t)(end - run));
}

static void span(cg_res *res, const char *cls, const char *s, const char *end) {
	cg_printf(res, "<span class=%s>", cls);
	text(res, s, end);
	cg_puts(res, "</span>");
}

static const char *const c_keywords[] = {
	"if", "else", "for", "while", "do", "return", "break", "continue", "switch", "case",
	"default", "goto", "sizeof", "static", "const", "extern", "struct", "union", "enum",
	"typedef", "volatile", "inline", "true", "false", "NULL", NULL,
};
static const char *const c_types[] = {
	"void", "char", "short", "int", "long", "float", "double", "unsigned", "signed", "bool",
	"size_t", "va_list", "uint32_t", "int64_t", "cg_req", "cg_res", "cg_rows", "cg_d1",
	"cg_fetch", "cg_handler", "cg_middleware", "FILE", NULL,
};
static const char *const ts_keywords[] = {
	"import", "export", "default", "from", "const", "let", "function", "return", "true",
	"false", "null", "type", "with", NULL,
};

static bool in(const char *const *words, const char *s, size_t n) {
	for (; *words; words++)
		if (strlen(*words) == n && memcmp(*words, s, n) == 0) return true;
	return false;
}

// A string or character literal from its opening quote to its close, or
// to the end of the line if it isn't closed.
static const char *literal_end(const char *s, const char *end) {
	char q = *s++;
	for (; s < end && *s != '\n'; s++) {
		if (*s == '\\' && s + 1 < end) s++;
		else if (*s == q) return s + 1;
	}
	return s;
}

static void code(cg_res *res, lang l, const char *s, const char *end) {
	const char *run = s;
	bool line_start = true;
#define FLUSH() (text(res, run, s), run = s)
	while (s < end) {
		const char *t = s;
		if (starts(s, end, "<i>") || starts(s, end, "</i>")) {
			s += s[1] == '/' ? 4 : 3;
			continue;
		}
		if (l == LANG_C && line_start && *s == '#') {
			while (t < end && *t != '\n' && !starts(t, end, "//")) t++;
			FLUSH();
			span(res, "pp", s, t);
		} else if (l != LANG_JSON && starts(s, end, "//")) {
			while (t < end && *t != '\n') t++;
			FLUSH();
			span(res, "com", s, t);
		} else if (l != LANG_JSON && starts(s, end, "/*")) {
			const char *close = s + 2;
			while (close < end && !starts(close, end, "*/")) close++;
			t = close < end ? close + 2 : end;
			FLUSH();
			span(res, "com", s, t);
		} else if (*s == '"' || *s == '\'' || (l == LANG_TS && *s == '`')) {
			t = literal_end(s, end);
			FLUSH();
			span(res, "str", s, t);
		} else if (isdigit((unsigned char)*s) && (s == run || !isalnum((unsigned char)s[-1]))) {
			while (t < end && (isalnum((unsigned char)*t) || *t == '.')) t++;
			FLUSH();
			span(res, "num", s, t);
		} else if (isalpha((unsigned char)*s) || *s == '_') {
			while (t < end && (isalnum((unsigned char)*t) || *t == '_')) t++;
			size_t n = (size_t)(t - s);
			const ref_entry *e = l == LANG_C ? ref_find(s, n) : NULL;
			const char *const *kw = l == LANG_TS ? ts_keywords : l == LANG_C ? c_keywords : NULL;
			if (e) {
				FLUSH();
				cg_printf(res, "<a class=fn href=\"/reference#%s\">", e->name);
				text(res, s, t);
				cg_puts(res, "</a>");
			} else if (kw && in(kw, s, n)) {
				FLUSH();
				span(res, "kw", s, t);
			} else if (l == LANG_C && in(c_types, s, n)) {
				FLUSH();
				span(res, "ty", s, t);
			} else {
				s = t;
				line_start = false;
				continue;
			}
		} else {
			if (*s == '\n') line_start = true;
			else if (!isspace((unsigned char)*s)) line_start = false;
			s++;
			continue;
		}
		s = run = t;
		line_start = false;
	}
	FLUSH();
#undef FLUSH
}

// Shell sessions: "$ " prompts, # comments, and the output between.
static void shell(cg_res *res, const char *s, const char *end) {
	while (s < end) {
		const char *eol = memchr(s, '\n', (size_t)(end - s));
		if (!eol) eol = end;
		if (starts(s, eol, "$ ")) {
			span(res, "prompt", s, s + 1);
			const char *hash = s + 1;
			while (hash < eol && !(hash[0] == '#' && hash[-1] == ' ')) hash++;
			text(res, s + 1, hash);
			if (hash < eol) span(res, "com", hash, eol);
		} else {
			text(res, s, eol);
		}
		if (eol < end) cg_puts(res, "\n");
		s = eol + 1;
	}
}

void highlight(cg_res *res, const char *s, size_t n) {
	const char *end = s + n;
	lang l = detect(s, end);
	if (l == LANG_SH) shell(res, s, end);
	else code(res, l, s, end);
}
