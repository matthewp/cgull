// Turns the book's text into a page. The text is plain HTML with a few
// conventions, so the chapters stay easy to write:
//
//   <h2>Title</h2>        becomes a numbered section, "3.2 Title"
//   <p class=exercise>    gets "Exercise 3-1." in front
//   <code>cg_get</code>   links to cg_get in Appendix A
//   <pre>...</pre>        is escaped and highlighted here (highlight.c),
//                         so code is written as code (but <i> still
//                         marks a placeholder)

#include <string.h>

#include "book.h"

static bool starts(const char *s, const char *prefix) {
	return strncmp(s, prefix, strlen(prefix)) == 0;
}

void render_text(cg_res *res, const chapter *ch, const char *html) {
	int section = 0, exercise = 0;
	const char *run = html;
	const char *s = html;
#define FLUSH() (cg_write(res, run, (size_t)(s - run)))

	while (*s) {
		// Everything this looks for starts with '<'; skip to the next one.
		if (*s != '<') {
			const char *lt = strchr(s, '<');
			s = lt ? lt : s + strlen(s);
			continue;
		}
		if (starts(s, "<pre")) {
			const char *open_end = strchr(s, '>');
			const char *close = strstr(s, "</pre>");
			if (!open_end || !close) break;
			FLUSH();
			cg_write(res, s, (size_t)(open_end + 1 - s));
			highlight(res, open_end + 1, (size_t)(close - open_end - 1));
			cg_puts(res, "</pre>");
			s = run = close + 6;
		} else if (ch && ch->label && starts(s, "<h2>")) {
			const char *end = strstr(s, "</h2>");
			if (!end) break;
			FLUSH();
			section++;
			cg_printf(res, "<h2 id=\"s%d\"><span class=secnum>%s.%d</span> %.*s</h2>", section,
			          ch->label, section, (int)(end - s - 4), s + 4);
			s = run = end + 5;
		} else if (ch && ch->label && starts(s, "<p class=exercise>")) {
			FLUSH();
			exercise++;
			cg_printf(res, "<p class=exercise><b>Exercise %s-%d.</b> ", ch->label, exercise);
			s = run = s + strlen("<p class=exercise>");
		} else if (starts(s, "<code>")) {
			const char *name = s + 6;
			const char *end = strstr(name, "</code>");
			if (!end) break;
			size_t len = (size_t)(end - name);
			size_t bare = len > 2 && starts(end - 2, "()") ? len - 2 : len;
			const ref_entry *e = ref_find(name, bare);
			if (e) {
				FLUSH();
				cg_printf(res, "<a class=fn href=\"/reference#%s\"><code>%.*s</code></a>", e->name,
				          (int)len, name);
				s = run = end + 7;
			} else {
				s = end + 7;
			}
		} else {
			s++;
		}
	}
	s += strlen(s);
	FLUSH();
#undef FLUSH
}
