/*
 * tree.h - build a document from tokens: the tolerant core of HTML5 tree
 * construction (implied html/head/body, implied end tags, scopes, void
 * elements), without the parts that cost more than they give on a 68030
 * (the adoption agency algorithm, foster parenting, template contents).
 */
#ifndef MANX_TREE_H
#define MANX_TREE_H

#include "doc.h"
#include "tokenizer.h"

#define TREE_MAX_DEPTH	160
#define TREE_FMT_MAX	16		/* formatting elements remembered */
#define TAG_COUNT_MAX	256		/* tags are unsigned char */

struct tree {
	struct doc *d;
	nodeid html, head, body;
	int head_done;			/* past </head> or body content */
	nodeid stack[TREE_MAX_DEPTH];
	unsigned char stag[TREE_MAX_DEPTH];
	int depth;
	unsigned short nopen[TAG_COUNT_MAX];	/* open elements per tag */
	int overflow;			/* elements past TREE_MAX_DEPTH */
	int skip_tag, skip_nest;	/* inside a dropped subtree */
	int skip_html;			/* ... in HTML in it (<foreignObject>,
					 * <mtext>...): that ends nothing */
#ifdef MANX_SVG
	nodeid svg;			/* the <svg> being read */
#endif
	int pre_newline;		/* just opened <pre>/<textarea>/<listing> */
	int line_start;			/* last text ended a line or with a space */
	int in_pre;
	char base_href[512];		/* the first <base href> */
	char meta_charset[40];		/* <meta charset> / http-equiv */
	char meta_refresh[600];		/* the first <meta http-equiv=refresh>'s content */
	int in_style;			/* reading a <style> into d->sheet */
	/* HTML5's active formatting elements (<b>, <a>, <font>...): one a
	 * block closed is opened again for the text after it. A marker
	 * (tag 0) is a cell's or caption's start: they don't reach in. */
	struct {
		nodeid node;
		unsigned char tag, open;
	} fmt[TREE_FMT_MAX];
	int nfmt;
	int fmt_closed;			/* entries whose element was closed */
	nodeid frameset;		/* the page is frames: its outer <frameset> */
	int frameset_done;		/* ... and that has ended */
	int no_frameset;		/* the body has content: a <frameset>
					 * is too late (HTML5's frameset-ok) */
};

void tree_init(struct tree *b, struct doc *d);
/* ... building under node root (a frame's document into its shadow root,
 * html/frame.h) instead of the document's root: its <html> goes there */
void tree_init_in(struct tree *b, struct doc *d, nodeid root);

/* the tokenizer's sink functions */
void tree_tag(void *ctx, const struct tok_tag *t);
void tree_text(void *ctx, const char *s, size_t n);
void tree_script(void *ctx, const char *s, size_t n);
void tree_style(void *ctx, const char *s, size_t n);
#ifdef MANX_SVG
void tree_svg(void *ctx, const char *s, size_t n);
#endif

/* End of input: nothing more to close explicitly. */
void tree_end(struct tree *b);

#endif /* MANX_TREE_H */
