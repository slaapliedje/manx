/*
 * tokenizer.h - the HTML tokenizer: UTF-8 in (already decoded), tags and
 * text out, fed in chunks of any size. Follows the WHATWG tokenizer where
 * it matters to rendering (tags, attributes, comments, character
 * references, raw text and RCDATA elements), simplified elsewhere.
 * <script> and <style> bodies are skipped as they stream past.
 */
#ifndef MANX_TOKENIZER_H
#define MANX_TOKENIZER_H

#include <stddef.h>

#define TOK_MAX_ATTRS	24
#define TOK_NAME_MAX	32
#ifdef MANX_BIG
#define TOK_ABUF	(64 * 1024)	/* all attribute values of one tag (a script's
					 * data: URL in src= runs to 30 KB) */
#else
#define TOK_ABUF	8192		/* all attribute values of one tag */
#endif
#define TOK_TEXT_BUF	1024
#define TOK_OTHER_MAX	64	/* a data- attribute, its name and value */
#define TOK_OBUF	512	/* all of a tag's (tags.h: ATTR_OTHERS) */
#define TOK_SVG_MAX	(128UL * 1024)

struct tok_tag {
	int tag;			/* enum tag */
	const char *name;		/* its name, lowercase ("" if too long) */
	int end;			/* end tag */
	int self_closing;
	int nattr;
	int attr[TOK_MAX_ATTRS];	/* enum attr: only kept attributes */
	const char *value[TOK_MAX_ATTRS];
};

struct tok_sink {
	void *ctx;
	void (*tag)(void *ctx, const struct tok_tag *t);
	void (*text)(void *ctx, const char *s, size_t n);
	/* the text of a <style> element (never page text); may be NULL */
	void (*style)(void *ctx, const char *s, size_t n);
	/* the text of a <script>, for a page whose scripts run; else NULL (and
	 * then the attributes for them, ATTR_RAW, aren't kept either) */
	void (*script)(void *ctx, const char *s, size_t n);
#ifdef MANX_SVG
	/* an <svg> as written, from its < to its end tag's >, after its end
	 * tag's tag(); not one past TOK_SVG_MAX; may be NULL */
	void (*svg)(void *ctx, const char *s, size_t n);
#endif
};

struct tokenizer {
	struct tok_sink sink;
	int state, raw, raw_tag;
	int reconsume;
	int prev_cr;
	/* pending text */
	char text[TOK_TEXT_BUF];
	size_t text_len;
	/* the tag being read */
	char name[TOK_NAME_MAX];
	size_t name_len;
	struct tok_tag t;
	char aname[TOK_NAME_MAX];
	size_t aname_len;
	int acur;			/* attribute being read: index, or -1 dropped */
	char abuf[TOK_ABUF];
	size_t abuf_len;
#ifdef MANX_BIG
	char obuf[TOK_OBUF];
	size_t obuf_len;
	int oat;			/* its value being read: where, or -1 */
	char rbuf[TOK_ABUF];		/* ATTR_RAW: name \001 value \002... */
	size_t rbuf_len;
	int rat;			/* where the one being read starts, or -1 */
#endif
	/* comments, markup declarations, raw-text end tags */
	int dashes, bang;
	char endbuf[TOK_NAME_MAX];
	size_t endlen;
	/* character references */
	int ret_state, in_attr;
	char ref[40];
	size_t ref_len;
#ifdef MANX_SVG
	char *svg;			/* the <svg> being read, as written */
	size_t svg_len, svg_cap;
	int svg_on, svg_nest;
#endif
};

void tok_init(struct tokenizer *t, const struct tok_sink *sink);
void tok_feed(struct tokenizer *t, const char *s, size_t n);
void tok_end(struct tokenizer *t);

/* Decode a character reference name ("amp", "#x41", ...) the way the
 * tokenizer does: the code point, or 0 if unknown (for tests). */
unsigned long tok_entity(const char *name, int semicolon);

#endif /* MANX_TOKENIZER_H */
