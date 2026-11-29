// The book: chapters, the reference table, and the renderer.

#ifndef BOOK_H
#define BOOK_H

#include <cworker.h>
#include <stddef.h>

// One entry in Appendix A. desc is HTML; <code>cw_x</code> in it becomes a
// link to cw_x's entry, like everywhere else in the book.
typedef struct {
	const char *name;
	const char *group;
	const char *proto;
	const char *desc;
} ref_entry;

extern const ref_entry reference[];
extern const size_t reference_len;
extern const char *const reference_groups[];
extern const size_t reference_groups_len;

const ref_entry *ref_find(const char *name, size_t len);

typedef struct chapter chapter;
struct chapter {
	const char *slug;   // served at /<slug>
	const char *label;  // "1" or "A"; NULL for unnumbered pages
	const char *title;
	const char *html;   // the text, or NULL when generate writes it
	void (*generate)(cw_res *res, const chapter *ch);
	int page;           // first page number, worked out at startup
	int pages;
};

// Writes a page of the book: text in the fragment conventions (numbered
// <h2>s, exercises, linked <code>cw_*</code>, <pre> escaped for you).
void render_text(cw_res *res, const chapter *ch, const char *html);

void generate_reference(cw_res *res, const chapter *ch);
void generate_index(cw_res *res, const chapter *ch);

#endif
