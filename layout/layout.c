/*
 * layout.c - block/inline flow onto a text grid, or onto a screen with
 * proportional fonts.
 *
 * One walk over the tree. Text goes straight into page.text in the
 * screen's character set; a line is a range of that text plus an
 * indent, so when a word doesn't fit, only the line boundary moves (the
 * word's bytes stay where they are). Spans record where the attributes
 * or the link (and, with metrics, the face) change.
 *
 * Widths are measured through struct lmetrics when there is one, and
 * otherwise in terminal columns: every width below starts as a column
 * count, which text_w() keeps or replaces by what the metrics say.
 */
#include <stdio.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include "os.h"
#include "tags.h"
#include "utf8.h"
#include "css.h"
#include "layout.h"

#define MAX_DEPTH	200
#define MAX_LISTS	16

/* a containing block: its padding box, its top dy below line's top */
struct cbox {
	unsigned long line;
	long dy, h;
	int x, w;
};

/* a block's own look, which each of its lines is as tall as at least (CSS's
 * strut): kept only where a CSS line-height is in effect */
struct strut {
	unsigned char on, attr, face;
	short fsz, cfsz;
	struct css_len lh;
};

struct saved {
	unsigned char attr, pre, tag, list;
	unsigned char display, margin, face, nomarker;
	unsigned char fg, align;
	short fsz, cfsz;
	struct css_len lh;
	unsigned long para_mark, para_line;	/* <p>: where it began */
	unsigned short link;
	short indent;
	unsigned long link_mark;	/* text_len when the link began */
	unsigned char cell;
	unsigned long cell_mark;
	/* a CSS box (with metrics): its reserved lboxes (index + 1; 0: not
	 * a box), its first line, the width it narrowed, what's owed below */
	unsigned long box;
	unsigned char boxk;		/* 0: no box; 1: one drawn; 2: margins only */
	unsigned long box_line;
	int box_width;
	int box_in_b, box_m_b;		/* border and padding, margin (NO_MB:
					 * the block's own blank lines) below */
	long box_minh;			/* height: at least (0: none) */
	long box_maxh;			/* ... at most (-1: none) */
	int box_clip;			/* overflow: hidden - 1 + its bottom
					 * padding (0: what overflows shows) */
	int box_rin;			/* L->rin before it */
	int box_cut;			/* the float cut from the width then */
	unsigned char cb;		/* positioned: absolute ones' containing
					 * block (1: a block's box, 2: an
					 * inline's, where it starts) */
	int cb_prev;			/* L->cb_top before it */
	struct cbox *cb_in;		/* 2: where (from L->cbs) */
	unsigned char after;		/* it has an ::after (CSS) */
	unsigned char nowrap;		/* L->nowrap before it */
	unsigned char ellip;		/* L->ellip before it */
	unsigned char family;		/* L->family before it */
	unsigned char bare;		/* a <button> seen as one without [ ] */
	struct strut strut;		/* L->strut before it */
};

/* an absolutely positioned (or fixed) element, its containing block not
 * ended yet: where it would have been (its static position), and the look
 * of what's around it there */
struct pend {
	nodeid node;
	int cb;				/* its containing block's depth in st[],
					 * -1: the page's */
	unsigned long line;		/* static position: that line's top */
	int x;
	unsigned char fixed;
	unsigned char attr, face, fg, nomarker;
	unsigned char family;		/* L->family */
	short fsz, cfsz;
	struct css_len lh;
};



struct list {
	unsigned char ordered, type;	/* type: '1', 'a', 'A', 'i', 'I' */
	long counter;
};

#define NO_MB	(-32767)		/* no margin said below */

struct lay {
	struct page *p;
	struct page *root;		/* the top page (its bgimgs) */
	const struct doc *d;
	const struct forms *fs;
	const struct lmetrics *m;	/* NULL: terminal columns */
	int em;				/* an indent column, in units */
	int base_w;			/* the width it was laid out at */
	int rin;			/* the open boxes' right sides (padding,
					 * border, margin) beside the text */
	struct css_len lh;		/* the line height (with metrics; u
					 * CSS_U_NONE: the font's own) */
	struct strut strut;		/* the block's (with metrics) */
	int fsz;			/* the font's size, tenths of a unit (with
					 * metrics): the text's em */
	int cfsz;			/* ... as CSS says it, tenths of a CSS
					 * pixel: the em of lengths (fonts are
					 * drawn 3/4 of it, lengths as they are) */
	int face;			/* LF_* */
	int family;			/* a web font's family (css_text.family), 0: none */
	nodeid cur;			/* the element whose text is put (its spans'),
					 * noted when hov: the sheet shows or hides
					 * by :hover, with metrics */
	int hov;
	int width;
	int vw;				/* the window's width for @media: pixels,
					 * or a terminal's columns at 8 pixels
					 * (a grid cell's layout has the page's) */
	unsigned long max_lines;
	int stop;
	/* the line being built */
	int line_open;
	unsigned long line_off, line_span;
	int line_indent;
	int line_a, line_d;		/* its tallest ascent and descent */
	int col;			/* columns used, indent included */
	/* flow state */
	int indent;
	int pend_space;			/* spaces owed before the next word */
	int pend_lines;			/* blank lines owed before the next line */
	int blank_run;			/* blank lines just emitted */
	int in_word;
	unsigned long word_off, word_span;
	int word_col;
	int attr, pre;
	int fg;				/* the text's colour: page palette, 0: none */
	int align;			/* CSS_TA_*, 0: left */
	unsigned short link;
	unsigned long link_mark;
	/* inside a table cell: blocks break the line only between
	 * contents of the cell, so that a row stays one line */
	int cell;
	unsigned long cell_mark;	/* text_len when the cell began */
	int pct_deep;			/* said_height's, in itself */
	nodeid nobox;			/* a flex or grid item laid out on a page
					 * of its own: its box is drawn around
					 * the page, not here */
	nodeid fg_pending;		/* a flex container or grid entered: its
					 * items are laid out in place of its
					 * children (walk) */
	int cell_break;			/* 1 + margin of a break owed */
	long heading_line;		/* the last h1-h3 */
	char marker[16];		/* a list item's marker, not yet shown */
	int marker_w;
	int nomarker;			/* list-style: none here */
	struct list lists[MAX_LISTS];
	int nlists;
	int oom;
	int small;			/* a grid cell's page: start its arrays small */
	unsigned short asc;		/* a grid cell's line in a band: its own
					 * baseline (struct lspan) */
	int at_width;			/* a cell at its column's width: lines centre */
	int aligned;			/* a cell had lines to centre or put right */
	int gdepth;			/* the grids this is in a cell of */
	int in_box;			/* CSS boxes open: their indents count */
	/* a float the text flows beside (with metrics): its lines go one
	 * at the start of each line of text, at their own height */
	struct fitem *fl;		/* NULL: none */
	int fl_right;			/* on the right */
	int fl_cut;			/* L->width is this much narrower for it */
	int fl_edge;			/* a left one: where text may start */
	int fl_cx;			/* its content's left (units) */
	unsigned long fl_ln;		/* its next line */
	long fl_next;			/* ... where that goes, below its top */
	long fl_y;			/* the next line of text's top, likewise */
	long fl_bottom;			/* its margin box's bottom, likewise */
	unsigned long fl_seen;		/* page lines counted into fl_y */
	long fl_over;			/* the open line's float line reaches so far
					 * below the line's top */
	int fl_inline;			/* the open line holds a float's line */
	int fl_line_x;			/* ... which is where the line starts */
	int fl_line_end;		/* ... and where the float's line ends */
	int fl_level;			/* the boxes open when it started */
	unsigned long fl_box;		/* its boxes: p->boxes[fl_box...] */
	long fl_top;			/* its content's top, below its own */
	int fl_narrow;			/* it leaves too little room for text:
					 * text goes below it (boxes beside) */
	int fl_flushing;		/* (float_flush at work) */
	unsigned long fl_line0;		/* the line it started on */
	int kind;			/* the boxes added now: LBOX_* */
	/* the open line's inline boxes (a picture's padding, border...):
	 * p->boxes[box...], their top `above` the baseline once it's known */
	struct ibox {
		unsigned long box;
		int n;
		long above;
	} ibox[8];
	int nibox;
	int in_frame;			/* frames (<iframe> hosts) entered: their
					 * documents' roots aren't the page's */
	int html_bg;			/* the root (or the body) had a
					 * background: the page's */
	int body_bg;			/* ... the body */
	struct saved *top_pend[8];	/* boxes open with nothing above their
					 * content (no border, no padding) and
					 * nothing in them yet: a margin next
					 * moves their top down (it collapses
					 * through) */
	int ntop_pend;
	/* positioned elements (with metrics) */
	int measure;			/* (a cell's: see struct gcell) */
	int sizing;			/* laid out to find a table's column
					 * widths (or inside one that is): a
					 * table's width="50%" isn't yet known */
	int pct_wide;			/* ... and such a table was in it */
	int nowrap;			/* white-space: nowrap */
	int ellip;			/* ... and overflow: hidden with text-overflow:
					 * ellipsis: what doesn't fit the line ends
					 * in a mark instead of wrapping */
	int full;			/* the line is full and so marked: text is
					 * dropped until it ends */
	int right_measured;		/* a right float was put left to measure */
	int layers_ok;			/* laid out as layers here (not in a
					 * grid's cell or a float: in the flow) */
	int cb_top;			/* the innermost containing block's depth
					 * in st[], -1: the page */
	struct pend *pend;		/* absolute ones waiting for theirs' end */
	int npend, pend_cap;
	struct cbox cbs[16];		/* inline containing blocks open */
	int ncbs;
	long gap;			/* (with metrics) the margins' height just
					 * above: blank lines and margin spacers
					 * since the last line of anything else */
	long mneg;			/* ... the most negative of those margins */
	long cut;			/* ... what it took off those lines */
	unsigned long gap_from;		/* ... the first of those lines */
	struct saved st[MAX_DEPTH];	/* (last: written before read, never
					 * cleared) */
};

/* --- storage --------------------------------------------------------- */

static size_t used(const struct page *p)
{
	size_t n = p->layers_cap * sizeof(struct llayer);
	unsigned long i;

	for (i = 0; i < p->nlayers; i++)
		n += used(&p->layers[i].pg);
	return n + p->text_cap + p->lines_cap * sizeof(struct lline)
		+ p->heights_cap * sizeof(struct lheight)
		+ p->spans_cap * sizeof(struct lspan)
		+ p->links_cap * sizeof(struct llink)
		+ p->anchors_cap * sizeof(struct lanchor)
		+ p->images_cap * sizeof(struct limage)
		+ p->boxes_cap * sizeof(struct lbox);
}

/* grow *arr (of *cap elements of size sz) to hold need; 0 or -1 */
static int grow(struct lay *L, void **arr, unsigned long *cap,
	unsigned long need, size_t sz, unsigned long first)
{
	unsigned long n;
	void *q;

	if (need <= *cap)
		return 0;
	if (L->oom)
		return -1;
	if (L->small && first > 16)
		first = sz == 1 ? 256 : 16;	/* (a cell: little in it) */
	n = *cap ? *cap : first;
	while (n < need)
		n += n / 2 + 16;
	if (used(L->p) + (n - *cap) * sz > L->p->byte_cap) {
		/* one more try at exactly what's needed */
		n = need + 64;
		if (used(L->p) + (n - *cap) * sz > L->p->byte_cap) {
			L->oom = 1;
			L->p->truncated = 1;
			L->stop = 1;
			return -1;
		}
	}
	q = xrealloc(*arr, n * sz);
	if (q == NULL) {
		L->oom = 1;
		L->p->truncated = 1;
		L->stop = 1;
		return -1;
	}
	*arr = q;
	*cap = n;
	return 0;
}

#define GROW(L, arr, cap, need, first) \
	grow(L, (void **)&(L)->p->arr, &(L)->p->cap, need, \
		sizeof(*(L)->p->arr), first)

/* --- measuring ---------------------------------------------------------- */

/* how wide n bytes of text are in the current look: cols on a terminal */
static int text_w(const struct lay *L, const char *s, int n, int cols)
{
	return L->m ? L->m->width(L->m->ctx, L->attr, L->face | L->family << 8, s, n) : cols;
}

static int space_w(const struct lay *L)
{
	return text_w(L, " ", 1, 1);
}

static long rdiv(long n, long d);

/* how tall a line of text in a look is, and its ascent (*a) */
static int look_height(const struct lay *L, int attr, int face, struct css_len l,
	int fsz, int cfsz, int *a)
{
	int h = L->m->height(L->m->ctx, attr, face, a);

	if (l.u == CSS_U_EM || l.u == CSS_U_PCT || l.u == CSS_U_PX) {
		/* CSS's line height: the difference half above, half below */
		long lh = l.u == CSS_U_EM ? (long)l.v * fsz / 100
			: l.u == CSS_U_PCT ? (long)l.v * cfsz / 100
			: rdiv(l.v, 10);

		if (lh < 1)
			lh = 1;
		*a += (int)(lh - h) / 2;
		h = (int)lh;
		if (*a < 0)
			*a = 0;
	}
	return h;
}

/* the open line is as tall as the current look, at least (and as its
 * block's strut) */
static void note_height(struct lay *L)
{
	int h, a;

	if (L->m == NULL)
		return;
	h = look_height(L, L->attr, L->face | L->family << 8, L->lh, L->fsz, L->cfsz, &a);
	if (a > L->line_a)
		L->line_a = a;
	if (h - a > L->line_d)
		L->line_d = h - a;
	if (L->strut.on) {
		h = look_height(L, L->strut.attr, L->strut.face, L->strut.lh,
			L->strut.fsz, L->strut.cfsz, &a);
		if (a > L->line_a)
			L->line_a = a;
		if (h - a > L->line_d)
			L->line_d = h - a;
	}
}

/* the look now is a block's: its strut (only where CSS says a line height) */
static void set_strut(struct lay *L)
{
	L->strut.on = L->m && L->lh.u != CSS_U_NONE && L->lh.u != CSS_U_AUTO;
	L->strut.attr = (unsigned char)L->attr;
	L->strut.face = (unsigned char)L->face;
	L->strut.fsz = (short)L->fsz;
	L->strut.cfsz = (short)L->cfsz;
	L->strut.lh = L->lh;
}

/* a line's height and ascent: its own, or (blank) the plain look's */
static int line_height(const struct lay *L, int content, int *ascent)
{
	int h;

	if (L->m == NULL) {
		*ascent = 0;
		return 1;
	}
	if (content && L->line_a + L->line_d > 0) {
		*ascent = L->line_a;
		return L->line_a + L->line_d;
	}
	h = L->m->height(L->m->ctx, 0, 0, ascent);
	return h;
}

static int put_bytes(struct lay *L, const char *s, size_t n)
{
	struct page *p = L->p;

	if (p->text_len + n > p->text_cap
		&& GROW(L, text, text_cap, p->text_len + n, 4096) < 0)
		return -1;
	if (n <= 16) {
		/* short copies inline: a libc call costs more on a 68030 */
		char *d = p->text + p->text_len;
		size_t i;

		for (i = 0; i < n; i++)
			d[i] = s[i];
	} else
		memcpy(p->text + p->text_len, s, n);
	p->text_len += n;
	return 0;
}

/* attr/link/colour (and with metrics, the face) from here on */
static void set_span(struct lay *L)
{
	struct page *p = L->p;
	struct lspan *s;
	unsigned char face = (unsigned char)(L->m ? L->face : 0);
	unsigned short asc = L->m ? L->asc : 0;
	nodeid node = L->cur;
	unsigned char fam = (unsigned char)(L->m ? L->family : 0);

	if (p->nspans) {
		s = &p->spans[p->nspans - 1];
		if (s->attr == L->attr && s->link == L->link && s->face == face
			&& s->color == L->fg && s->asc == asc && s->node == node
			&& s->family == fam)
			return;
		if (s->off == p->text_len) {
			/* nothing shown with the last one: replace it */
			s->attr = (unsigned char)L->attr;
			s->link = L->link;
			s->face = face;
			s->color = (unsigned char)L->fg;
			s->asc = asc;
			s->node = node;
			s->family = fam;
			if (p->nspans >= 2 && s[-1].attr == s->attr
				&& s[-1].link == s->link && s[-1].face == s->face
				&& s[-1].color == s->color && s[-1].asc == s->asc
				&& s[-1].node == s->node && s[-1].family == s->family) {
				unsigned long last = --p->nspans - 1, k;

				/* what was taken as the gone one's number is the
				 * one before's: the open line's, the word's, blank
				 * lines' (else a later span takes the number, and
				 * a line seems to start with it) */
				if (L->line_span > last)
					L->line_span = last;
				if (L->word_span > last)
					L->word_span = last;
				for (k = p->nlines; k > 0 && p->lines[k - 1].span > last; k--)
					p->lines[k - 1].span = last;
			}
			return;
		}
	}
	if (GROW(L, spans, spans_cap, p->nspans + 1, 256) < 0)
		return;
	s = &p->spans[p->nspans++];
	s->off = p->text_len;
	s->attr = (unsigned char)L->attr;
	s->link = L->link;
	s->face = face;
	s->color = (unsigned char)L->fg;
	s->asc = asc;
	s->node = node;
	s->family = fam;
}

/* the page's palette index of colour rgb (added if new); 0 when there is
 * no room: the screen's own colour */
static int page_color(struct page *p, unsigned long rgb)
{
	int i;

	for (i = p->npalette - 1; i >= 0; i--)
		if (p->palette[i] == rgb)
			return i + 1;
	if (p->npalette == LAYOUT_MAX_COLORS)
		return 0;
	if (p->palette == NULL
		&& (p->palette = xmalloc(LAYOUT_MAX_COLORS * sizeof *p->palette)) == NULL)
		return 0;
	p->palette[p->npalette++] = rgb;
	return p->npalette;
}

static unsigned long cur_span(const struct lay *L)
{
	return L->p->nspans ? L->p->nspans - 1 : 0;
}

/* --- lines ----------------------------------------------------------- */

/* the line that content placed now lands on: the open one, or the next,
 * after the blank lines a margin still owes */
static unsigned long here_line(const struct lay *L)
{
	const struct page *p = L->p;

	if (L->line_open || p->nlines == 0)
		return p->nlines;
	return p->nlines + (unsigned long)(L->pend_lines > L->blank_run ?
		L->pend_lines - L->blank_run : 0);
}

static void push_line(struct lay *L, unsigned long off, unsigned long len,
	int indent, unsigned long span, int content)
{
	struct page *p = L->p;
	struct lline *ln;
	int a, h;

	if (GROW(L, lines, lines_cap, p->nlines + 1, 256) < 0)
		return;
	if (L->m && GROW(L, heights, heights_cap, p->nlines + 1, 256) < 0)
		return;
	if (L->m) {
		h = line_height(L, content, &a);
		p->heights[p->nlines].height = (unsigned short)h;
		p->heights[p->nlines].ascent = (unsigned short)a;
		p->heights[p->nlines].over = 0;
		if (L->fl_over > h) {
			/* a float's line on it reaches below */
			long o = L->fl_over - h;

			if (o > 0xFFFF)
				o = 0xFFFF;
			p->heights[p->nlines].over = (unsigned short)o;
			if (o > p->max_over)
				p->max_over = (int)o;
		}
		L->fl_over = 0;
		/* (margins next to each other collapse: see margin()) */
		if (content) {
			L->gap = 0;
			L->mneg = 0;
			L->cut = 0;
			L->gap_from = p->nlines + 1;
			L->ntop_pend = 0;
		} else
			L->gap += h;
	}
	ln = &p->lines[p->nlines++];
	ln->off = off;
	ln->len = (unsigned short)(len > 0xFFFF ? 0xFFFF : len);
	ln->indent = (unsigned short)(indent < 0 ? 0 : indent);
	ln->span = span;
	if (L->max_lines && p->nlines >= L->max_lines) {
		L->stop = 1;
		p->partial = 1;
	}
}

/* end the open line at byte end (trailing spaces dropped): where the text
 * ends (end_line) or where the word that moved down begins (make_room) */
static void close_line_at(struct lay *L, unsigned long end)
{
	struct page *p = L->p;
	const char *t = p->text;
	int endcol = end == p->text_len ? L->col : L->word_col;
	int indent = L->fl_inline ? L->fl_line_x : L->line_indent;

	if (!L->pre)
		while (end > L->line_off && t[end - 1] == ' ') {
			end--;
			endcol -= space_w(L);
		}
	/* (a float's line, no text beside it: as wide as the float's) */
	if (L->fl_inline && endcol <= L->line_indent)
		endcol = L->fl_line_end;
	/* centred or to the right (not a table row's line of cells; a grid
	 * cell's only at its column's width: measured, it would seem as wide
	 * as it was let be - it says it has some, to be laid again) */
	if (L->align >= CSS_TA_CENTER && !L->pre && !L->cell && L->small
		&& !L->at_width && end > L->line_off)
		L->aligned = 1;
	if (L->align >= CSS_TA_CENTER && !L->pre && !L->cell && !L->fl_inline
		&& (!L->small || L->at_width)
		&& end > L->line_off && endcol < L->width) {
		int shift = L->width - endcol;
		unsigned long k;

		if (L->align == CSS_TA_CENTER)
			shift /= 2;
		indent += shift;
		{
			int i, k;

			for (i = 0; i < L->nibox; i++)
				for (k = 0; k < L->ibox[i].n; k++)
					p->boxes[L->ibox[i].box + k].x += shift;
		}
		/* (its links start further along too) */
		for (k = p->nlinks; k > 0 && p->links[k - 1].line >= p->nlines; k--)
			if (p->links[k - 1].line == p->nlines)
				p->links[k - 1].col = (unsigned short)(p->links[k - 1].col + shift);
	}
	push_line(L, L->line_off, end - L->line_off, indent, L->line_span, 1);
	if (L->nibox && p->heights && p->nlines) {
		/* (its inline boxes: by its baseline) */
		long a = p->heights[p->nlines - 1].ascent;
		int i, k;

		for (i = 0; i < L->nibox; i++)
			for (k = 0; k < L->ibox[i].n && L->ibox[i].box + k < p->nboxes; k++) {
				p->boxes[L->ibox[i].box + k].line = p->nlines - 1;
				p->boxes[L->ibox[i].box + k].dy += a - L->ibox[i].above;
			}
	}
	L->nibox = 0;
	/* (how wide this needs: its text, and the right sides of the boxes
	 * it is in) */
	if (L->m && end > L->line_off) {
		int need = endcol + L->rin;

		if (need > p->need_w)
			p->need_w = need;
	}
	L->line_open = 0;
	L->blank_run = 0;
	L->fl_inline = 0;
}

static void end_line(struct lay *L)
{
	if (L->line_open)
		close_line_at(L, L->p->text_len);
	L->in_word = 0;
	L->pend_space = 0;
	L->full = 0;
}

static int fl_place(struct lay *L, int *ind);
static void go_to(struct lay *L, int x);
static void float_flush(struct lay *L);

/* a spacer line h units high (with metrics) */
static void push_spacer(struct lay *L, long h)
{
	struct page *p = L->p;

	push_line(L, p->text_len, 0, 0, cur_span(L), 0);
	if (p->heights && p->nlines) {
		p->heights[p->nlines - 1].height = (unsigned short)(h > 0xFFFF ? 0xFFFF : h);
		p->heights[p->nlines - 1].ascent = 0;
	}
}

/*
 * The blank lines owed (never at the top). With metrics they collapse
 * with the margin just above, as CSS's margins do: only as much as they
 * add to it.
 */
static void blank_lines(struct lay *L)
{
	if (L->p->nlines == 0 || L->blank_run >= L->pend_lines)
		return;
	if (L->m && L->gap > 0) {
		int a;
		long want = (long)L->pend_lines * L->m->height(L->m->ctx, 0, 0, &a);
		long gap = L->gap;

		if (want > gap) {
			push_spacer(L, want - gap);
			L->gap = want;
		}
		L->blank_run = L->pend_lines;
		return;
	}
	while (L->blank_run < L->pend_lines) {
		push_line(L, L->p->text_len, 0, 0, cur_span(L), 0);
		L->blank_run++;
	}
}

/* the boxes waiting for their content: their top is below this line */
static void move_tops(struct lay *L)
{
	struct page *p = L->p;
	int i, k;

	for (i = 0; i < L->ntop_pend; i++) {
		struct saved *sv = L->top_pend[i];

		sv->box_line = p->nlines;
		for (k = 0; k < 5 && sv->box && sv->box - 1 + k < p->nboxes; k++)
			p->boxes[sv->box - 1 + k].line = p->nlines;
	}
}

/* the margins just above, with a negative one among them: the tallest
 * less the most negative (none, at most), the lines since the last of
 * anything else made that much shorter */
static void margin_cut(struct lay *L)
{
	struct page *p = L->p;
	long want = L->gap + L->mneg, extra;
	unsigned long k;

	if (want < 0)
		want = 0;
	extra = L->gap - L->cut - want;
	for (k = p->nlines; extra > 0 && k > L->gap_from && p->heights; k--) {
		struct lheight *ht = &p->heights[k - 1];
		long t = ht->height < extra ? ht->height : extra;

		if (p->lines[k - 1].len || ht->ascent)
			break;		/* (only spacers: no text) */
		ht->height = (unsigned short)(ht->height - t);
		extra -= t;
		L->cut += t;
	}
}

/* a margin h units high: as CSS's, collapsing with those next to it (and
 * the blank lines owed) - the gap is the tallest of them, not their sum
 * (with a negative one: less it) */
static void margin(struct lay *L, long h)
{
	long want, gap;

	if (L->m == NULL)
		return;
	end_line(L);
	want = h > 0 ? h : 0;
	if (h < L->mneg)
		L->mneg = h;
	if (L->p->nlines && L->pend_lines > L->blank_run) {
		int a;
		long b = (long)(L->pend_lines - L->blank_run)
			* L->m->height(L->m->ctx, 0, 0, &a) + L->gap;

		if (b > want)
			want = b;
	}
	L->pend_lines = 0;
	gap = L->gap;
	if (want > gap) {
		push_spacer(L, want - gap);
		L->gap = want;
		move_tops(L);
	}
	if (L->mneg < 0)
		margin_cut(L);
}

static void open_line(struct lay *L)
{
	int ind = L->indent;

	/* (text beside a float too wide for it: below it instead) */
	if (L->fl && L->fl_narrow && !L->fl_flushing)
		float_flush(L);

	/* the blank lines a block's margin asked for (never at the top);
	 * beside a float, each with its line */
	if (L->p->nlines && !L->fl)
		blank_lines(L);
	if (L->p->nlines) {
		while (L->blank_run < L->pend_lines) {
			if (L->fl) {
				int pend = L->pend_lines, br = L->blank_run;

				L->pend_lines = 0;
				open_line(L);
				end_line(L);
				L->pend_lines = pend;
				L->blank_run = br + 1;
				continue;
			}
			push_line(L, L->p->text_len, 0, 0, cur_span(L), 0);
			L->blank_run++;
		}
	}
	L->pend_lines = 0;
	if (ind > L->width / 2 && !L->in_box && !L->fl)
		ind = L->width / 2;
	L->line_open = 1;
	L->line_off = L->p->text_len;
	L->line_span = cur_span(L);
	L->line_a = L->line_d = 0;
	L->in_word = 0;
	L->pend_space = 0;
	if (L->fl && fl_place(L, &ind)) {
		/* (the float's line is on it: the text starts at ind) */
		if (L->marker_w) {
			int a = L->attr, f = L->face, mw;
			unsigned short k = L->link;

			L->attr = 0;
			L->face = 0;
			L->link = 0;
			mw = text_w(L, L->marker, L->marker_w, L->marker_w);
			go_to(L, ind - mw > 0 ? ind - mw : 0);
			L->attr = 0;
			L->face = 0;
			L->link = 0;
			set_span(L);
			put_bytes(L, L->marker, (size_t)L->marker_w);
			note_height(L);
			L->col += mw;
			L->attr = a;
			L->face = f;
			L->link = k;
			L->marker_w = 0;
		}
		L->fl_line_end = L->col;
		go_to(L, ind);
		L->line_indent = ind;	/* (the text's start; the line's is
					 * the float's) */
		return;
	}
	if (L->marker_w) {
		int a = L->attr, f = L->face, mw;
		unsigned short k = L->link;

		/* the marker hangs left of the item's text, plain */
		L->attr = 0;
		L->face = 0;
		L->link = 0;
		mw = text_w(L, L->marker, L->marker_w, L->marker_w);
		L->line_indent = ind - mw;
		if (L->line_indent < 0)
			L->line_indent = 0;
		set_span(L);
		L->line_span = cur_span(L);
		put_bytes(L, L->marker, (size_t)L->marker_w);
		note_height(L);
		L->attr = a;
		L->face = f;
		L->link = k;
		set_span(L);
		L->col = L->line_indent + mw;
		L->marker_w = 0;
	} else {
		L->line_indent = ind;
		L->col = ind;
	}
}

/* a block starts or ends: margin blank lines before what follows */
static void block_break(struct lay *L, int margin)
{
	if (L->cell && L->line_open) {
		/* nothing of this cell yet: stay on the row's line; else
		 * break if more of the cell follows */
		if (L->p->text_len > L->cell_mark && margin + 1 > L->cell_break)
			L->cell_break = margin + 1;
		return;
	}
	if (L->marker_w && !L->line_open) {
		/* a list item that starts with a block: its marker alone */
		open_line(L);
	}
	end_line(L);
	if (margin > L->pend_lines)
		L->pend_lines = margin;
}

/* --- text ------------------------------------------------------------ */

/* is span a plainer (no link, fewer attributes) than span b? */
static int plainer(const struct lspan *a, const struct lspan *b)
{
	int na = 0, nb = 0, i;

	if (!a->link != !b->link)
		return !a->link;
	for (i = 0; i < 8; i++) {
		na += (a->attr >> i) & 1;
		nb += (b->attr >> i) & 1;
	}
	return na < nb;
}

/* before content of w columns: a cell's owed break, the line, the space
 * owed before it (or a line break instead, when it won't fit) */
static void cut_line(struct lay *L);

static void settle(struct lay *L, int w)
{
	if (L->cell_break) {
		int m = L->cell_break - 1;

		L->cell_break = 0;
		end_line(L);
		if (m > L->pend_lines)
			L->pend_lines = m;
	}
	if (!L->line_open)
		open_line(L);
	if (L->pend_space) {
		int sw = space_w(L);

		if (L->col + L->pend_space * sw + w > L->width
			&& L->col > L->line_indent) {
			if (L->ellip) {
				L->pend_space = 0;
				cut_line(L);
				return;
			}
			end_line(L);
			open_line(L);
		} else {
			static const char sp[] = "        ";
			int k = L->pend_space > 8 ? 8 : L->pend_space;
			struct page *p = L->p;

			put_bytes(L, sp, (size_t)k);
			L->col += k * sw;
			/* between two spans the space takes the plainer one's
			 * look: no underline running into a link or out of it */
			if (p->nspans >= 2
				&& p->spans[p->nspans - 1].off == p->text_len - (unsigned long)k
				&& p->spans[p->nspans - 1].off > L->line_off
				&& !(p->spans[p->nspans - 2].face & LF_IMAGE)
				&& plainer(&p->spans[p->nspans - 2],
				&p->spans[p->nspans - 1]))
				p->spans[p->nspans - 1].off += (unsigned long)k;
		}
		L->pend_space = 0;
	}
	if (!L->in_word) {
		L->in_word = 1;
		L->word_off = L->p->text_len;
		L->word_col = L->col;
		L->word_span = cur_span(L);
	}
}

/* w more columns don't fit: move the word begun so far to a new line,
 * or break it there (a word longer than a line, preformatted text) */
/* beside a float: the word moves down written again, after the float's
 * line on the next line (its bytes can't stay where they are) */
static void refit_word(struct lay *L)
{
	struct page *p = L->p;
	unsigned long woff = L->word_off, n = p->text_len - woff, k0, j;
	int wcols = L->col - L->word_col, ns, a = L->attr, f = L->face, fg = L->fg;
	unsigned short link = L->link, asc = L->asc;
	char *bytes;
	struct lspan *sv;

	k0 = layout_span_at(p, L->word_span, woff);
	ns = (int)(p->nspans - k0);
	bytes = xmalloc(n + 1);
	sv = xmalloc((size_t)(ns > 0 ? ns : 1) * sizeof *sv);
	if (bytes == NULL || sv == NULL) {
		xfree(bytes);
		xfree(sv);
		return;
	}
	memcpy(bytes, p->text + woff, n);
	for (j = 0; j < (unsigned long)ns; j++) {
		sv[j] = p->spans[k0 + j];
		sv[j].off = sv[j].off > woff ? sv[j].off - woff : 0;
	}
	/* the line ends before the word; the word's bytes and spans go */
	p->text_len = woff;
	p->nspans = p->spans[k0].off < woff ? k0 + 1 : k0;
	if (p->nspans == 0)
		p->nspans = 1;		/* (the first span stays, empty) */
	L->col = L->word_col;
	end_line(L);
	open_line(L);
	L->word_off = p->text_len;
	L->word_col = L->col;
	for (j = 0; j < (unsigned long)ns; j++) {
		unsigned long e = j + 1 < (unsigned long)ns ? sv[j + 1].off : n;

		L->attr = sv[j].attr;
		L->link = sv[j].link;
		L->face = sv[j].face;
		L->fg = sv[j].color;
		L->asc = sv[j].asc;
		set_span(L);
		if (j == 0)
			L->word_span = cur_span(L);
		if (e > sv[j].off)
			put_bytes(L, bytes + sv[j].off, e - sv[j].off);
	}
	L->attr = a;
	L->face = f;
	L->fg = fg;
	L->link = link;
	L->asc = asc;
	set_span(L);
	L->col += wcols;
	L->in_word = 1;
	note_height(L);
	xfree(bytes);
	xfree(sv);
}

/*
 * The line is full (text-overflow: ellipsis): what's at its end goes
 * until the mark fits, the mark is put, and the rest of the line's text
 * is dropped.
 */
static void cut_line(struct lay *L)
{
	struct page *p = L->p;
	int utf = p->cs == TCS_UTF8;
	const char *e = utf ? "\xe2\x80\xa6" : "...";
	int en = utf ? 3 : 3, ew = text_w(L, e, en, utf ? 1 : 3);

	for (;;) {
		unsigned long k = p->text_len;
		const char *q;
		unsigned long cp;
		int cw = 1;

		if (k <= L->line_off)
			break;
		k--;
		if (utf)
			while (k > L->line_off && ((unsigned char)p->text[k] & 0xC0) == 0x80)
				k--;
		q = p->text + k;
		cp = utf ? utf8_get(&q) : (unsigned char)p->text[k];
		/* (a space before the mark goes too) */
		if (L->col + ew <= L->width && cp != ' ' && cp != 0xA0)
			break;
		if (utf)
			cw = ucs_width(cp);
		L->col -= text_w(L, p->text + k, (int)(p->text_len - k), cw);
		p->text_len = k;
		while (p->nspans > 0 && p->spans[p->nspans - 1].off > p->text_len
			&& (unsigned long)(p->nspans - 1) > L->line_span)
			p->nspans--;
	}
	set_span(L);
	put_bytes(L, e, (size_t)en);
	L->col += ew;
	note_height(L);
	L->full = 1;
	L->in_word = 0;
	L->pend_space = 0;
}

static void make_room(struct lay *L, int w)
{
	if (!L->pre && L->word_col > L->line_indent && L->fl) {
		refit_word(L);
		return;
	}
	if (!L->pre && L->word_col > L->line_indent) {
		/* move the word down: the line ends where it began */
		int wcols = L->col - L->word_col;

		close_line_at(L, L->word_off);
		L->line_open = 1;
		L->line_off = L->word_off;
		L->line_span = L->word_span;
		L->line_a = L->line_d = 0;
		note_height(L);
		L->line_indent = L->indent > L->width / 2 ?
			L->width / 2 : L->indent;
		L->col = L->line_indent + wcols;
		L->word_col = L->line_indent;
	}
	if (L->col + w > L->width && L->col > L->line_indent) {
		end_line(L);
		open_line(L);
		L->in_word = 1;
		L->word_off = L->p->text_len;
		L->word_col = L->col;
		L->word_span = cur_span(L);
	}
}

/* one character of w columns (units), n bytes */
static void put_char(struct lay *L, const char *b, int n, int w)
{
	if (L->full)
		return;
	settle(L, w);
	if (L->full)
		return;
	if (L->col + w > L->width) {
		if (L->ellip && L->col > L->line_indent) {
			cut_line(L);
			return;
		}
		make_room(L, w);
	}
	put_bytes(L, b, (size_t)n);
	note_height(L);
	L->col += w;
}

/*
 * n bytes of w columns with no break allowed inside (a word, or a piece
 * of one): placed as a unit. Only a piece longer than a line (or
 * preformatted text that overflows) goes character by character.
 */
static void put_run(struct lay *L, const char *b, int n, int w)
{
	if (L->full)
		return;
	if (L->cell_break || !L->line_open || L->pend_space || !L->in_word)
		settle(L, w);
	if (L->full)
		return;
	if (L->col + w > L->width) {
		if (L->ellip && L->col > L->line_indent) {
			cut_line(L);
			return;
		}
		if (L->pre || w > L->width - L->line_indent) {
			const char *e = b + n;

			while (b < e && !L->stop) {
				int k = 1, cw = 1;

				if (L->p->cs == TCS_UTF8 && (unsigned char)*b >= 0x80) {
					const char *q = b;
					unsigned long cp = utf8_get(&q);

					k = (int)(q - b);
					cw = ucs_width(cp);
				}
				put_char(L, b, k, text_w(L, b, k, cw));
				b += k;
			}
			return;
		}
		make_room(L, w);
	}
	put_bytes(L, b, (size_t)n);
	note_height(L);
	L->col += w;
}

static void put_text(struct lay *L, const char *s)
{
	enum term_cs cs = L->p->cs;

	while (*s && !L->stop) {
		unsigned char c = (unsigned char)*s;
		char b[8];
		int n, w;

		if (c == ' ' || c == '\n' || c == '\t' || c == '\r') {
			s++;
			if (!L->pre && L->nowrap && L->in_word && L->line_open
				&& L->m && cs == TCS_UTF8) {
				const char *q = s;

				/* (a no-break space, but for one at the end) */
				while (*q == ' ' || *q == '\n' || *q == '\t' || *q == '\r')
					q++;
				if (*q) {
					s = q;
					n = utf8_put(b, 0xA0);
					put_run(L, b, n, text_w(L, b, n, 1));
					continue;
				}
			}
			if (!L->pre) {
				if (L->line_open)
					L->pend_space = 1;
				L->in_word = 0;
				continue;
			}
			if (c == '\n') {
				if (!L->line_open)
					open_line(L);
				end_line(L);
			} else if (c == '\t') {
				int to, sw = space_w(L), tab = 8 * sw;

				if (!L->line_open)
					open_line(L);
				to = L->line_indent
					+ ((L->col - L->line_indent) / tab + 1) * tab;
				/* (only spaces that fit: one that wrapped would
				 * start the line again, short of the stop) */
				while (L->col < to && L->col + sw <= L->width)
					put_char(L, " ", 1, sw);
			} else if (c == ' ')
				put_char(L, " ", 1, space_w(L));
			continue;
		}
		if (c < 0x80) {
			const char *r = s;

			/* a run of plain characters: one piece of a word */
			while ((unsigned char)*s > ' ' && (unsigned char)*s < 0x7F)
				s++;
			if (s == r) {
				s++;		/* a control character */
				continue;
			}
			put_run(L, r, (int)(s - r), text_w(L, r, (int)(s - r),
				(int)(s - r)));
			continue;
		}
		{
			unsigned long cp = utf8_get(&s);

			if (cs == TCS_UTF8) {
				w = ucs_width(cp);
				if (w == 0 && !L->line_open)
					continue;
				n = utf8_put(b, cp);
			} else {
				n = translit(cp, cs == TCS_LATIN1, b);
				w = n;
				if (n == 0)
					continue;
			}
			if (cp >= 0x80 && cp <= 0x9F)
				continue;
			put_run(L, b, n, text_w(L, b, n, w));
		}
	}
}

/* text with its own attributes, e.g. a form field's rendering */
static void put_marked(struct lay *L, const char *s, int attr)
{
	int a = L->attr;

	L->attr |= attr;
	set_span(L);
	put_text(L, s);
	L->attr = a;
	set_span(L);
}

/* --- lists ----------------------------------------------------------- */

/* an attribute's number: leading white space, sign, digits */
static long atol_safe(const char *s)
{
	long n = 0;
	int neg = 0;

	while (*s == ' ')
		s++;
	if (*s == '-' || *s == '+')
		neg = *s++ == '-';
	while (*s >= '0' && *s <= '9' && n < 100000000L)
		n = n * 10 + (*s++ - '0');
	return neg ? -n : n;
}

static void roman(long n, int upper, char *out)
{
	static const char *const lo[] = { "m", "cm", "d", "cd", "c", "xc",
		"l", "xl", "x", "ix", "v", "iv", "i" };
	static const int val[] = { 1000, 900, 500, 400, 100, 90, 50, 40,
		10, 9, 5, 4, 1 };
	int i;

	*out = '\0';
	if (n <= 0 || n >= 4000) {
		sprintf(out, "%ld", n);
		return;
	}
	for (i = 0; i < 13; i++)
		while (n >= val[i]) {
			const char *q;

			for (q = lo[i]; *q; q++)
				*out++ = upper ? (char)(*q - 32) : *q;
			n -= val[i];
		}
	*out = '\0';
}

static void make_marker(struct lay *L, nodeid li)
{
	struct list *ls = L->nlists ? &L->lists[L->nlists - 1] : NULL;
	const char *v;
	char num[24];

	if (ls == NULL || !ls->ordered) {
		static const char bullets[] = "*+o-";
		int depth = ls ? L->nlists - 1 : 0;

		L->marker[0] = bullets[depth % 4];
		L->marker[1] = ' ';
		L->marker[2] = '\0';
		L->marker_w = L->nomarker ? 0 : 2;	/* (list-style: none) */
		return;
	}
	if ((v = doc_attr(L->d, li, ATTR_VALUE)) != NULL)
		ls->counter = atol_safe(v);
	switch (ls->type) {
	case 'a':
	case 'A':
		if (ls->counter >= 1 && ls->counter <= 26) {
			num[0] = (char)((ls->type == 'a' ? 'a' : 'A')
				+ ls->counter - 1);
			num[1] = '\0';
		} else
			sprintf(num, "%ld", ls->counter);
		break;
	case 'i':
	case 'I':
		roman(ls->counter, ls->type == 'I', num);
		break;
	default:
		sprintf(num, "%ld", ls->counter);
	}
	ls->counter++;
	if (strlen(num) > 12)
		num[12] = '\0';
	sprintf(L->marker, "%s. ", num);
	L->marker_w = (int)strlen(L->marker);
	if (L->nomarker)
		L->marker_w = 0;	/* (list-style: none; still counted) */
}

static void list_begin(struct lay *L, nodeid id, int tag)
{
	struct list *ls;
	const char *v;

	if (L->nlists == MAX_LISTS)
		return;
	ls = &L->lists[L->nlists++];
	ls->ordered = tag == TAG_OL;
	ls->type = '1';
	ls->counter = 1;
	if (ls->ordered) {
		if ((v = doc_attr(L->d, id, ATTR_TYPE)) != NULL
			&& strchr("aAiI", v[0]) && v[0])
			ls->type = (unsigned char)v[0];
		if ((v = doc_attr(L->d, id, ATTR_START)) != NULL)
			ls->counter = atol_safe(v);
	}
}

/* --- elements with their own rendering -------------------------------- */

/* the first text inside id, white space trimmed, at most max bytes */
static void inner_text(const struct doc *d, nodeid id, char *out, size_t max)
{
	nodeid c;
	size_t n = 0;

	out[0] = '\0';
	for (c = d->nodes[id].first; c; c = d->nodes[c].next)
		if (d->nodes[c].type == NODE_TEXT) {
			const char *t = doc_text(d, c);

			while (*t == ' ' || *t == '\n' || *t == '\t')
				t++;
			while (*t && n + 1 < max)
				out[n++] = *t++;
			break;
		}
	while (n && (out[n - 1] == ' ' || out[n - 1] == '\n'))
		n--;
	out[n] = '\0';
}

/* a link for a form field, so that it can be selected (Phase 4 edits) */
static void field_begin(struct lay *L, nodeid id)
{
	struct page *p = L->p;
	struct llink *k;

	if (GROW(L, links, links_cap, p->nlinks + 1, 64) < 0)
		return;
	k = &p->links[p->nlinks++];
	k->node = id;
	k->kind = LK_FIELD;
	k->pad = 0;
	k->line = here_line(L);
	k->col = (unsigned short)L->col;
	L->link = (unsigned short)p->nlinks;
}

static void render_field(struct lay *L, nodeid id, const char *s)
{
	unsigned short k = L->link;

	/* a field inside a link stays part of that link */
	if (!k)
		field_begin(L, id);
	put_marked(L, s, SA_FIELD);
	L->link = k;
	set_span(L);
}

static void render_input(struct lay *L, nodeid id)
{
	const struct doc *d = L->d;
	const struct field *f = L->fs ? forms_field(L->fs, id) : NULL;
	const char *type = doc_attr(d, id, ATTR_TYPE);
	const char *val = doc_attr(d, id, ATTR_VALUE);
	char buf[80];
	int size, i, n, checked = doc_attr(d, id, ATTR_CHECKED) != NULL;

	if (f) {
		checked = f->checked;
		if (f->type == FT_TEXT || f->type == FT_PASSWORD)
			val = f->value;
	}
	if (type == NULL)
		type = "text";
	if (strcmp(type, "hidden") == 0)
		return;
	/* (with fonts one word, which the screen draws as a box) */
	if (strcmp(type, "checkbox") == 0) {
		render_field(L, id, checked ? "[x]" : L->m ? "[_]" : "[ ]");
		return;
	}
	if (strcmp(type, "radio") == 0) {
		render_field(L, id, checked ? "(*)" : L->m ? "(_)" : "( )");
		return;
	}
	if (strcmp(type, "submit") == 0 || strcmp(type, "button") == 0
		|| strcmp(type, "reset") == 0 || strcmp(type, "image") == 0) {
		if (val == NULL || !*val)
			val = strcmp(type, "reset") == 0 ? "Reset"
				: strcmp(type, "image") == 0
				&& doc_attr(d, id, ATTR_ALT) ?
				doc_attr(d, id, ATTR_ALT) : "Submit";
		n = snprintf(buf, sizeof buf, "[%.60s]", val);
		(void)n;
		render_field(L, id, buf);
		return;
	}
	if (strcmp(type, "file") == 0) {
		render_field(L, id, "[file...]");
		return;
	}
	/* text-like: a box of size= columns showing the value */
	size = doc_attr(d, id, ATTR_SIZE) ?
		(int)atol_safe(doc_attr(d, id, ATTR_SIZE)) : 20;
	if (size < 4)
		size = 4;
	if (size > 30)
		size = 30;
	if (size > L->width / L->em - 4)
		size = L->width / L->em - 4;
	if ((val == NULL || !*val) && !f) {
		val = doc_attr(d, id, ATTR_PLACEHOLDER);
		if (val == NULL)
			val = "";
	} else if (val == NULL)
		val = "";
	buf[0] = '[';
	n = 1;
	if (strcmp(type, "password") == 0) {
		int cols = 0;

		for (i = 0; val[i] && cols < size; i++)
			if (((unsigned char)val[i] & 0xC0) != 0x80) {
				buf[n++] = '*';	/* one per character */
				cols++;
			}
		size -= cols;
		size += 1;
	} else {
		/* whole characters only */
		const char *v = val;
		int cols = 0;

		while (*v && cols < size && n < (int)sizeof buf - 8) {
			const char *c0 = v;

			(void)utf8_get(&v);
			memcpy(buf + n, c0, (size_t)(v - c0));
			n += (int)(v - c0);
			cols++;
		}
		size -= cols;
		size += 1;
	}
	while (size-- > 1 && n < (int)sizeof buf - 2)
		buf[n++] = '_';
	buf[n++] = ']';
	buf[n] = '\0';
	/* the box itself mustn't wrap at its underscores: no spaces in it */
	render_field(L, id, buf);
}

static void render_select(struct lay *L, nodeid id)
{
	const struct doc *d = L->d;
	const struct field *f = L->fs ? forms_field(L->fs, id) : NULL;
	nodeid c, g, first = 0, sel = 0;
	char txt[48], buf[64];

	if (f) {
		snprintf(buf, sizeof buf, "[%.44s v]", forms_text(L->fs, f));
		render_field(L, id, buf);
		return;
	}
	for (c = d->nodes[id].first; c && !sel; c = d->nodes[c].next) {
		const struct node *n = &d->nodes[c];

		if (n->type != NODE_ELEM)
			continue;
		if (n->tag == TAG_OPTION) {
			if (!first)
				first = c;
			if (doc_attr(d, c, ATTR_SELECTED))
				sel = c;
		} else if (n->tag == TAG_OPTGROUP)
			for (g = n->first; g && !sel; g = d->nodes[g].next)
				if (d->nodes[g].type == NODE_ELEM
					&& d->nodes[g].tag == TAG_OPTION) {
					if (!first)
						first = g;
					if (doc_attr(d, g, ATTR_SELECTED))
						sel = g;
				}
	}
	if (!sel)
		sel = first;
	txt[0] = '\0';
	if (sel) {
		inner_text(d, sel, txt, sizeof txt);
		if (!txt[0] && doc_attr(d, sel, ATTR_LABEL))
			snprintf(txt, sizeof txt, "%s",
				doc_attr(d, sel, ATTR_LABEL));
	}
	snprintf(buf, sizeof buf, "[%s v]", txt);
	render_field(L, id, buf);
}

static void render_textarea(struct lay *L, nodeid id)
{
	const struct field *f = L->fs ? forms_field(L->fs, id) : NULL;
	char txt[40], buf[56];
	size_t i;

	if (f) {
		/* whole characters of its start */
		const char *v = forms_text(L->fs, f), *q = v;

		while (*q && q - v < (long)sizeof txt - 5)
			(void)utf8_get(&q);
		snprintf(txt, sizeof txt, "%.*s", (int)(q - v), v);
	} else
		inner_text(L->d, id, txt, sizeof txt);
	for (i = 0; txt[i]; i++)
		if (txt[i] == '\n' || txt[i] == '\t')
			txt[i] = ' ';
	snprintf(buf, sizeof buf, "[%s___]", txt);
	render_field(L, id, buf);
}

/* the last path segment of a URL, for a link with nothing to show */
/* a width or height attribute in units ("120", "120px"; "50%" of pct),
 * or 0 */
static long dim(const struct lay *L, const char *v, long pct)
{
	long n = 0;

	if (v == NULL)
		return 0;
	while (*v == ' ')
		v++;
	while (*v >= '0' && *v <= '9' && n < 100000)
		n = n * 10 + (*v++ - '0');
	if (*v == '.')
		while (*++v >= '0' && *v <= '9')
			;
	if (*v == '%')
		return pct > 0 ? pct * n / 100 : 0;
	(void)L;
	return n;
}

/*
 * An <img> as itself, when its size is known: from width and height, or
 * from one of them and the image's own proportions, or its own size; no
 * wider than the line, in proportion. A break is allowed on either side,
 * as around any image. 0, or -1 when its size isn't known (yet).
 */
static void box_sides(const struct lay *L, const struct css_box *b, int of,
	int *m, int *bw, int *pd);
static int has_pic(const struct css_box *b);
static unsigned short bg_pic(struct lay *L, const struct css_box *b, const int *bw);
static unsigned long side_rgb(const struct lay *L, const struct css_box *b, int i);
static void add_box(struct lay *L, unsigned long line, long dy, int x, int w,
	long h, unsigned long bg, int border, unsigned long border_rgb, unsigned bgi);

static int box_in(const struct lay *L, const struct css_box *b, int of, int vert);
static int box_units(const struct lay *L, struct css_len l, int of);
#ifdef MANX_SVG
/* a colour the sheet says (0x1000000: that it does; see image.h) */
static unsigned long svg_color(unsigned long c, unsigned long fg)
{
	return c == CSS_BG_NONE ? c : 0x1000000UL | (c == CSS_BG_CURRENT ? fg : c);
}
#endif

/* a length an <img> or <svg> is said to have: -1, none (auto, or a % of
 * what isn't known) */
static long img_len(const struct lay *L, struct css_len l, long of)
{
	long v;

	if (l.u == CSS_U_AUTO || (l.u == CSS_U_PCT && of < 0))
		return -1;
	v = box_units(L, l, of < 0 ? 0 : (int)of);
	return v < 0 ? 0 : v;
}

/*
 * The size picture id is shown at, by CSS: its width and height, else what
 * its attributes say; what neither says in proportion to the other, or its
 * own; then as max- and min-width and -height have it, in proportion where
 * neither side was said. 1; 0: it is nothing wide or high; -1: not known
 * (yet). *soft: its width is a % of a width still being found, and then it
 * is its own for now, and none too narrow for it.
 */
static int image_dims(struct lay *L, nodeid id, const struct css_box *cb, long avail,
	long *wp, long *hp, int *soft)
{
	int svg = 0, iw = 0, ih = 0;
	long aw, ah, w, h, rw, rh, maxw = -1, maxh = -1, minw = 0, minh = 0;
	long pct = L->sizing || L->measure ? -1 : avail > 0 ? avail : 1;
	const char *wv = doc_attr(L->d, id, ATTR_WIDTH), *hv = doc_attr(L->d, id, ATTR_HEIGHT);
	struct css_len l;

	aw = dim(L, wv, pct);
	ah = dim(L, hv, 0);
#ifdef MANX_SVG
	if ((svg = L->d->nodes[id].tag == TAG_SVG) != 0) {
		/* (its attributes are CSS's lengths: 1em...) */
		if (wv && css_parse_len(wv, strlen(wv), &l))
			aw = img_len(L, l, pct);
		if (hv && css_parse_len(hv, strlen(hv), &l))
			ah = img_len(L, l, -1);
	}
#endif
	if (wv && strchr(wv, '%'))
		*soft = pct < 0;
	if (aw <= 0)
		aw = -1;
	if (ah <= 0)
		ah = -1;
	w = aw;
	h = ah;
	if (cb) {
		if (cb->set & CSS_B_W) {
			w = img_len(L, cb->w, pct);
			*soft = cb->w.u == CSS_U_PCT && pct < 0;
		}
		if (cb->set & CSS_B_H)
			h = img_len(L, cb->h, -1);
		if (cb->set & CSS_B_MAXW) {
			maxw = img_len(L, cb->maxw, pct);
			if (cb->maxw.u == CSS_U_PCT && pct < 0)
				*soft = 1;
		}
		if (cb->set & CSS_B_MAXH)
			maxh = img_len(L, cb->maxh, -1);
		if ((cb->set & CSS_B_MINW) && (minw = img_len(L, cb->minw, pct)) < 0)
			minw = 0;
		if ((cb->set & CSS_B_MINH) && (minh = img_len(L, cb->minh, -1)) < 0)
			minh = 0;
		if (box_in(L, cb, (int)avail, 0) || box_in(L, cb, (int)avail, 1)) {
			/* (box-sizing: border-box; what an attribute says is its
			 * own size) */
			int iw = box_in(L, cb, (int)avail, 0), ih = box_in(L, cb, (int)avail, 1);

			if ((cb->set & CSS_B_W) && w > 0)
				w = w > iw ? w - iw : 0;
			if ((cb->set & CSS_B_H) && h > 0)
				h = h > ih ? h - ih : 0;
			if (maxw > 0)
				maxw = maxw > iw ? maxw - iw : 0;
			if (maxh > 0)
				maxh = maxh > ih ? maxh - ih : 0;
			minw = minw > iw ? minw - iw : 0;
			minh = minh > ih ? minh - ih : 0;
		}
	}
	if (*soft)
		L->pct_wide = 1;	/* (laid again when it is known) */
	if (w == 0 || h == 0 || (maxw == 0 && minw == 0) || (maxh == 0 && minh == 0))
		return 0;

	/* its proportions: its own, or until they are known its attributes' */
	if (L->m->image(L->m->image_ctx, id, &iw, &ih) && iw > 0 && ih > 0) {
		rw = iw;
		rh = ih;
	} else {
		rw = aw;
		rh = ah;
	}
	(void)svg;
	if (w < 0 && h < 0) {
		if (rw <= 0 || rh <= 0)
			return -1;
		w = rw;
		h = rh;
		if (maxw >= 0 && w > maxw) {
			h = (h * maxw + w / 2) / w;
			w = maxw;
		}
		if (maxh >= 0 && h > maxh) {
			w = (w * maxh + h / 2) / h;
			h = maxh;
		}
		if (w < minw) {
			h = w > 0 ? (h * minw + w / 2) / w : h;
			w = minw;
		}
		if (h < minh) {
			w = h > 0 ? (w * minh + h / 2) / h : w;
			h = minh;
		}
	} else if (w < 0) {
		if (rw <= 0 || rh <= 0)
			return -1;
		if (maxh >= 0 && h > maxh)
			h = maxh;
		if (h < minh)
			h = minh;
		w = (rw * h + rh / 2) / rh;
	} else if (h < 0) {
		if (rw <= 0 || rh <= 0)
			return -1;
		if (maxw >= 0 && w > maxw)
			w = maxw;
		if (w < minw)
			w = minw;
		h = (rh * w + rw / 2) / rw;
	}
	if (maxw >= 0 && w > maxw)
		w = maxw;
	if (w < minw)
		w = minw;
	if (maxh >= 0 && h > maxh)
		h = maxh;
	if (h < minh)
		h = minh;
	*wp = w;
	*hp = h;
	return 1;
}

/* the same word, in capitals or not? */
static int nc_eq(const char *a, const char *b)
{
	while (*a && (*a | 32) == *b) {
		a++;
		b++;
	}
	return *a == '\0' && *b == '\0';
}

/* how far above the baseline picture id sits, h high with what is around it
 * (vertical-align, or align= as browsers have it; below it: negative) */
static int image_up(const struct lay *L, nodeid id, const struct css_box *cb, int h)
{
	const char *al;
	int va = CSS_VA_BASELINE, a, d;

	if (cb && (cb->set2 & CSS_B2_VA))
		va = cb->valign;
	else if ((al = doc_attr(L->d, id, ATTR_ALIGN)) != NULL) {
		if (nc_eq(al, "middle"))
			return -h / 2;
		if (nc_eq(al, "absmiddle") || nc_eq(al, "center"))
			va = CSS_VA_MIDDLE;
		else if (nc_eq(al, "top") || nc_eq(al, "texttop"))
			va = CSS_VA_TOP;
		else if (nc_eq(al, "absbottom"))
			va = CSS_VA_BOTTOM;
	}
	if (va == CSS_VA_BASELINE)
		return 0;
	d = L->m->height(L->m->ctx, L->attr, L->face | L->family << 8, &a);
	d -= a;
	switch (va) {
	case CSS_VA_MIDDLE:		/* (half an x above the baseline) */
		return a * 3 / 10 - h / 2;
	case CSS_VA_TOP: case CSS_VA_TTOP:
		return a - h;
	case CSS_VA_BOTTOM: case CSS_VA_TBOTTOM:
		return -d;
	case CSS_VA_SUB:
		return -(a / 5);
	case CSS_VA_SUPER:
		return a / 3;
	case CSS_VA_LEN:
		return box_units(L, cb->va, a + d);
	}
	return 0;
}

static int put_image(struct lay *L, nodeid id, const struct css_box *cb)
{
	struct page *p = L->p;
	long avail = L->width - L->indent, w, h;
	int m[4], bw[4], pd[4], left = 0, right = 0, i, x0;
	int face = L->face, soft = 0, cover = 0, r, under, up;
	unsigned long k;
	char b[LAYOUT_IMG_BYTES];

	if (L->m->image(L->m->image_ctx, id, &i, &x0) && (i <= 0 || x0 <= 0))
		return 0;	/* known to be nothing (a blocked host): no box, no alt text */
	if ((r = image_dims(L, id, cb, avail, &w, &h, &soft)) <= 0)
		return r;		/* (0: as wide or high as nothing) */
	if (avail < 1)
		avail = 1;
	cover = cb && (cb->set2 & CSS_B2_OFIT) ? cb->ofit : 0;
	if (w > avail) {
		if (cover != CSS_OF_COVER)
			h = (h * avail + w / 2) / w;
		w = avail;
	}
	if (w < 1)
		w = 1;
	if (h < 1)
		h = 1;
	if (h > 8192)
		h = 8192;
	for (i = 0; i < 4; i++)
		m[i] = bw[i] = pd[i] = 0;
	if (cb && (cb->set || cb->set2))
		box_sides(L, cb, (int)avail, m, bw, pd);
	if (cover == CSS_OF_CONTAIN || cover == CSS_OF_DOWN || cover == CSS_OF_NONE) {
		/* the whole picture in the middle of its box: what is left
		 * beside it as if padding (none: as if scale-down) */
		int iw = 0, ih = 0;

		if (L->m->image(L->m->image_ctx, id, &iw, &ih) && iw > 0 && ih > 0) {
			long pw = w, ph = ((long)ih * w + iw / 2) / iw;

			if (ph > h) {
				ph = h;
				pw = ((long)iw * h + ih / 2) / ih;
			}
			if (cover != CSS_OF_CONTAIN && pw > iw) {
				pw = iw;
				ph = ih;
			}
			if (pw < 1)
				pw = 1;
			if (ph < 1)
				ph = 1;
			if (pw < w) {
				pd[3] += (int)(w - pw) / 2;
				pd[1] += (int)(w - pw + 1) / 2;
				w = pw;
			}
			if (ph < h) {
				pd[0] += (int)(h - ph) / 2;
				pd[2] += (int)(h - ph + 1) / 2;
				h = ph;
			}
		}
	}
	if (p->nimages >= LAYOUT_MAX_IMAGES
		|| GROW(L, images, images_cap, p->nimages + 1, 16) < 0)
		return -1;
	k = p->nimages++;
	p->images[k].node = id;
	p->images[k].w = (unsigned short)w;
	p->images[k].h = (unsigned short)h;
	p->images[k].soft = (unsigned char)soft;
	p->images[k].cover = cover == CSS_OF_COVER;
#ifdef MANX_SVG
	p->images[k].fg = L->fg && p->palette ? p->palette[L->fg - 1] : 0;
	p->images[k].fill = !cb || !(cb->set & CSS_B_FILL) ? 0
		: svg_color(cb->fill, p->images[k].fg);
	p->images[k].stroke = !cb || !(cb->set & CSS_B_STROKE) ? 0
		: svg_color(cb->stroke, p->images[k].fg);
	p->images[k].stroke_w = cb && (cb->set2 & CSS_B2_SW) ? (short)cb->sw.v : 0;
#endif
	b[0] = '\001';
	b[1] = (char)(2 + k / 900);
	b[2] = (char)(2 + k / 30 % 30);
	b[3] = (char)(2 + k % 30);

	/* (CSS: its padding, border and margin beside it) */
	if (cb && (cb->set || cb->set2)) {
		left = m[3] + bw[3] + pd[3];
		right = pd[1] + bw[1] + m[1];
		if (left < 0)
			left = 0;
		if (right < 0)
			right = 0;
	}
	L->in_word = 0;
	settle(L, (int)w + left + right);
	if (L->col + w + left + right > L->width)
		make_room(L, (int)w + left + right);
	x0 = L->col + (m[3] > 0 ? m[3] : 0);
	if (left)
		go_to(L, L->col + left);
	p->images[k].line = p->nlines;	/* (the open line's number) */
	L->face = face | LF_IMAGE;
	set_span(L);
	put_bytes(L, b, sizeof b);
	L->face = face;
	set_span(L);
	L->col += (int)w;
	if (right)
		go_to(L, L->col + right);
	under = pd[2] + bw[2] + (m[2] > 0 ? m[2] : 0);
	h += pd[0] + bw[0] + under + (m[0] > 0 ? m[0] : 0);
	up = image_up(L, id, cb, (int)h);
	p->images[k].lift = (short)(under + up);
	if (h + up > L->line_a)
		L->line_a = (int)(h + up);
	if (-up > L->line_d)
		L->line_d = -up;
	if (cb && L->nibox < 8 && (((cb->set & CSS_B_BG) && cb->bg != CSS_BG_NONE)
		|| has_pic(cb) || bw[0] + bw[1] + bw[2] + bw[3] > 0)
		&& GROW(L, boxes, boxes_cap, p->nboxes + 5, 16) == 0) {
		/* its background and border: under it, placed by the baseline
		 * when the line ends */
		struct ibox *ib = &L->ibox[L->nibox++];
		long bh = h - (m[2] > 0 ? m[2] : 0) - (m[0] > 0 ? m[0] : 0);
		int bwid = bw[3] + pd[3] + (int)p->images[k].w + pd[1] + bw[1];

		ib->box = p->nboxes;
		ib->n = 0;
		ib->above = bh + (m[2] > 0 ? m[2] : 0) + up;
		L->kind = LBOX_INLINE;
		add_box(L, p->nlines, 0, x0, bwid, bh,
			(cb->set & CSS_B_BG) && cb->bg != CSS_BG_NONE ? cb->bg : LBOX_NONE,
			0, 0, bg_pic(L, cb, bw));
		for (i = 0; i < 4; i++)
			if (bw[i])
				add_box(L, p->nlines, i == 2 ? bh - bw[2] : 0,
					i == 1 ? x0 + bwid - bw[1] : x0,
					i == 1 || i == 3 ? bw[i] : bwid, i == 0 || i == 2 ? bw[i] : bh,
					side_rgb(L, cb, i), 0, 0, 0);
		L->kind = LBOX_BLOCK;
		ib->n = (int)(p->nboxes - ib->box);
		if (ib->n == 0)
			L->nibox--;
	}
	L->in_word = 0;
	return 0;
}

static void url_name(const char *href, char *out, size_t max)
{
	const char *e = href + strcspn(href, "?#"), *b = e;
	size_t n;

	while (b > href && b[-1] == '/')
		b--;
	e = b;
	while (b > href && b[-1] != '/')
		b--;
	n = (size_t)(e - b);
	if (n == 0 || (b > href && b[-1] == '/' && b - 2 >= href
		&& b[-2] == '/')) {
		/* "http://host/" : the host */
		snprintf(out, max, "%s", "link");
		if (n && (size_t)(e - b) < max) {
			memcpy(out, b, n);
			out[n] = '\0';
		}
		return;
	}
	if (n >= max)
		n = max - 1;
	memcpy(out, b, n);
	out[n] = '\0';
}

/* --- the walk --------------------------------------------------------- */

static void add_anchor(struct lay *L, nodeid id, unsigned long line)
{
	struct page *p = L->p;

	if (GROW(L, anchors, anchors_cap, p->nanchors + 1, 64) < 0)
		return;
	p->anchors[p->nanchors].node = id;
	p->anchors[p->nanchors].line = line;
	p->nanchors++;
}

/* the attributes enter() looks at, in one pass (doc_attr per attribute
 * costs a scan and a libc strlen each) */
struct eattr {
	const char *hidden, *style, *id, *name, *href, *cls, *align;
};

static void scan_attrs(const struct doc *d, nodeid id, struct eattr *a)
{
	const unsigned char *p = d->attr + d->nodes[id].data;
	const unsigned char *e = d->attr + d->attr_len;

	a->hidden = a->style = a->id = a->name = a->href = a->cls = a->align = NULL;
	while (p < e && *p) {
		const char *v = (const char *)p + ATTR_HDR;

		switch (*p) {
		case ATTR_HIDDEN: a->hidden = v; break;
		case ATTR_STYLE: a->style = v; break;
		case ATTR_ID: a->id = v; break;
		case ATTR_NAME: a->name = v; break;
		case ATTR_HREF: a->href = v; break;
		case ATTR_CLASS: a->cls = v; break;
		case ATTR_ALIGN: a->align = v; break;
		}
		p = ATTR_NEXT(p);
	}
}

static void walk(struct lay *L, nodeid root, int depth);
static int grid_table(struct lay *L, nodeid id);

/* how an element's text looks, from its style sheet and style="" (ct)
 * over the built-in style s: weight, italics, underline, colour,
 * alignment (also <center> and align=, which the sheet overrides) */
/* the face's size class nearest a size in tenths of a unit */
static int size_class(int fsz)
{
	static const int px[8] = LF_SIZE_PX;
	int k, best = 3, d = 1 << 30;

	for (k = 1; k < 8; k++) {
		int e = px[k] * 10 - fsz;

		if (e < 0)
			e = -e;
		if (e < d) {
			d = e;
			best = k;
		}
	}
	return LF_SIZE(best);
}

/* the element's font size: a heading's own (tag; 0: none), then what CSS
 * says (ct), the parent's being L's - set before its box is, whose ems
 * are of it */
static void font_look(struct lay *L, int tag_face, const struct css_text *ct)
{
	int pc = L->cfsz;

	/* a heading's level replaces the one outside; the rest add up */
	if (tag_face & LF_HMASK) {
		/* (as tall as the screen's heading fonts: 18, 14, 12) */
		static const short hsz[4] = { 120, 180, 140, 120 };
		int h = tag_face & LF_HMASK;

		L->face = (L->face & ~LF_HMASK) | h;
		if (L->m && (L->face & LF_SMASK)) {
			/* in text the page sized: as much bigger than it */
			L->fsz = L->fsz * hsz[h] / 120;
			L->cfsz = L->cfsz * hsz[h] / 120;
			L->face = (L->face & ~LF_SMASK) | size_class(L->fsz);
		} else if (L->m) {
			L->fsz = hsz[h];
			L->cfsz = hsz[h] * 4 / 3;
		}
	}
	if (L->m && ct->fsize.u == CSS_U_PX) {
		/* a size in CSS pixels: the browsers' usual 16 is the
		 * screen's 12 */
		L->cfsz = ct->fsize.v;
		L->fsz = ct->fsize.v * 3 / 4;
		L->face = (L->face & ~LF_SMASK) | size_class(L->fsz);
	} else if (L->m && ct->fsize.u == CSS_U_EM) {
		/* (of the parent's size: not of a heading's own; drawn 3/4
		 * of it, as a size in pixels is - not of the parent's drawn
		 * size, which may have been made bigger to be read) */
		L->cfsz = (int)((long)pc * ct->fsize.v / 10);
		L->fsz = L->cfsz * 3 / 4;
		L->face = (L->face & ~LF_SMASK) | size_class(L->fsz);
	}
	if (L->cfsz < 10)
		L->cfsz = 10;
	else if (L->cfsz > 9600)
		L->cfsz = 9600;
	/* (no smaller than 10 pixels: less can't be read in the screen's
	 * fonts - browsers have a least size too) */
	if (L->fsz < 100) {
		L->fsz = 100;
		if (L->face & LF_SMASK)
			L->face = (L->face & ~LF_SMASK) | size_class(L->fsz);
	} else if (L->fsz > 480)
		L->fsz = 480;
}

static void text_look(struct lay *L, int tag, const struct style *s,
	const struct css_text *ct, const char *align)
{
	if (ct->weight == CSS_FW_BOLD)
		L->attr |= SA_BOLD;
	else if (ct->weight == CSS_FW_NORMAL)
		L->attr &= ~SA_BOLD;
	if (ct->style == CSS_FS_ITALIC) {
		L->face |= LF_ITALIC;
		if (L->m == NULL)
			L->attr |= SA_UNDER;	/* (a terminal's italics) */
	} else if (ct->style == CSS_FS_NORMAL) {
		L->face &= ~LF_ITALIC;
		if (L->m == NULL && (s->face & LF_ITALIC))
			L->attr &= ~SA_UNDER;
	}
	if (ct->deco == CSS_TD_UNDER)
		L->attr |= SA_UNDER;
	else if (ct->deco == CSS_TD_NONE)
		L->attr &= ~SA_UNDER;
	/* (a web font's family; a generic one alone: the face's own) */
	if (ct->family == CSS_FAM_GENERIC)
		L->family = 0;
	else if (ct->family)
		L->family = ct->family;
	if (ct->fg & CSS_RGB_SET)
		L->fg = page_color(L->p, ct->fg & 0xFFFFFFUL);
	else if (ct->fg & CSS_RGB_DEFAULT)
		L->fg = 0;
	/* alignment is a block's; a table starts at the left again (as in
	 * browsers' quirks mode: pages built of tables inside <center> keep
	 * their cells' text left), and its align= places the table, not
	 * its text */
	if (s->display == D_INLINE)
		return;
	if (tag == TAG_TABLE) {
		L->align = 0;
		align = NULL;
	}
	if (tag == TAG_CENTER)
		L->align = CSS_TA_CENTER;
	if (align) {
		if (align[0] == 'c' || align[0] == 'C')
			L->align = CSS_TA_CENTER;
		else if (align[0] == 'r' || align[0] == 'R')
			L->align = CSS_TA_RIGHT;
		else if (align[0] == 'l' || align[0] == 'L' || align[0] == 'j' || align[0] == 'J')
			L->align = CSS_TA_LEFT;
	}
	if (ct->align)
		L->align = ct->align;
}

/* --- CSS boxes (with metrics) ------------------------------------------ */

static int dark(unsigned long rgb);
static int all_blank(const char *s);
static void float_flush(struct lay *L);
static void clear_floats(struct lay *L, const struct css_box *b);
static int css_table(struct lay *L, nodeid id, int depth, const struct css_box *b);
static int fg_items(struct lay *L, nodeid id, int depth);
static int tiny_box(const struct lay *L, const struct css_box *b);
static int box_w(const struct lay *L, const struct css_box *b, struct css_len l, int of);
struct fitem;
static void emit_pend(struct lay *L, int cb, const struct cbox *c);
static int positioned(struct lay *L, nodeid id, const struct css_box *b,
	int block);

static int el_box(struct lay *L, nodeid id, const struct eattr *ea, struct css_box *b);

/* el_box, for what a flex or grid item's box is even on its own page */
static int own_box(struct lay *L, nodeid id, const struct eattr *ea, struct css_box *b)
{
	nodeid was = L->nobox;
	int r;

	L->nobox = 0;
	r = el_box(L, id, ea, b);
	L->nobox = was;
	return r;
}

/* the height of element id's content if its styles say it (-1: they don't): what
 * a height in % in it is of */
static long said_height(struct lay *L, nodeid id)
{
	struct css_box b;
	struct eattr ea;
	long h = -1;
	int i, m[4], bw[4], pd[4];

	if (id == 0 || L->d->nodes[id].type != NODE_ELEM || L->d->nodes[id].tag == TAG_BODY
		|| L->d->nodes[id].tag == TAG_HTML || L->pct_deep > 8)
		return -1;
	L->pct_deep++;
	scan_attrs(L->d, id, &ea);
	if (own_box(L, id, &ea, &b) && (b.set & CSS_B_H) && b.h.u != CSS_U_AUTO
		&& b.h.u != CSS_U_PCT) {
		h = box_units(L, b.h, 0);
		if (b.border_box) {
			box_sides(L, &b, L->width, m, bw, pd);
			for (i = 0; i < 4; i += 2)
				h -= bw[i] + pd[i];
		}
		if (h < 0)
			h = 0;
	}
	L->pct_deep--;
	return h;
}

/* b's heights in %, in pixels where that is known */
static void pct_heights(struct lay *L, nodeid id, struct css_box *b)
{
	struct css_len *l[3];
	long h;
	int i, n = 0;

	if ((b->set & CSS_B_H) && b->h.u == CSS_U_PCT)
		l[n++] = &b->h;
	if ((b->set & CSS_B_MAXH) && b->maxh.u == CSS_U_PCT)
		l[n++] = &b->maxh;
	if ((b->set & CSS_B_MINH) && b->minh.u == CSS_U_PCT)
		l[n++] = &b->minh;
	if (n == 0 || (h = said_height(L, L->d->nodes[id].parent)) < 0)
		return;
	for (i = 0; i < n; i++) {
		long v = h * l[i]->v / 100;	/* (tenths of a % of h, in tenths) */

		l[i]->v = (short)(v > 32000 ? 32000 : v < 0 ? 0 : v);
		l[i]->u = CSS_U_PX;
	}
}

/* what the sheet and style="" say of element id's box (only where boxes
 * are drawn): 1 if anything */
static int el_box(struct lay *L, nodeid id, const struct eattr *ea,
	struct css_box *b)
{
	memset(b, 0, sizeof *b);
	if (L->m == NULL || !css_boxes)
		return 0;
	if (L->d->nodes[id].tag == TAG_BODY) {
		/* <body bgcolor= background=>: as CSS, below any it has */
		const char *v = doc_attr(L->d, id, ATTR_BGCOLOR);

		if (css_attr_color(v, &b->bg))
			b->set |= CSS_B_BG;
		if ((v = doc_attr(L->d, id, ATTR_BACKGROUND)) != NULL && *v) {
			b->bgsrc = v;
			b->bgsrc_n = (unsigned short)strlen(v);
			b->bgpos[0].u = b->bgpos[1].u = CSS_U_PCT;
			b->set2 |= CSS_B2_BGI;
		}
	}
	if (L->d->sheet) {
		/* (css_style first: it remembers whether to ask at all) */
		css_style(L->d->sheet, L->d, id, ea->id, ea->cls, L->vw, NULL);
		css_box(L->d->sheet, L->d, id, ea->id, ea->cls, L->vw, b);
	}
	if (ea->style)
		css_inline_box(ea->style, b);
	if ((b->set2 & CSS_B2_MASK) && has_pic(b))
		b->set &= ~CSS_B_BG;	/* (its colour only in the picture's shape) */
	if ((b->set & (CSS_B_H | CSS_B_MAXH | CSS_B_MINH)) && L->d->nodes[id].tag != TAG_BODY)
		pct_heights(L, id, b);
	if (id == L->nobox) {
		/* (a flex or grid item on its own page: its box is the item's,
		 * drawn around the page; what it is stays) */
		int pic = L->d->nodes[id].tag == TAG_IMG || L->d->nodes[id].tag == TAG_SVG;

		if (L->d->nodes[id].tag == TAG_IMG && (b->set & CSS_B_H) && b->h.u != CSS_U_PCT
			&& (b->set & CSS_B_W) && b->w.u == CSS_U_PCT) {
			/* (a picture as high as said, as wide as its item) */
			b->w.v = 1000;
			b->set &= CSS_B_DISP | CSS_B_LH | CSS_B_W | CSS_B_H;
			b->set2 &= CSS_B2_WS | CSS_B2_OFIT;
		} else if (pic && (((b->set & CSS_B_H) && b->h.u != CSS_U_PCT)
			|| ((b->set & CSS_B_W) && b->w.u != CSS_U_PCT && b->w.u != CSS_U_AUTO))) {
			/* (a picture as high or as wide as said, the other side in
			 * proportion, image_dims; a % of the item's width isn't known
			 * here) */
			b->set &= CSS_B_DISP | CSS_B_LH | CSS_B_W | CSS_B_H | CSS_B_MAXW
				| CSS_B_MAXH | CSS_B_MINW | CSS_B_MINH;
			if ((b->set & CSS_B_W) && b->w.u == CSS_U_PCT)
				b->set &= ~CSS_B_W;
			if ((b->set & CSS_B_MAXW) && b->maxw.u == CSS_U_PCT)
				b->set &= ~CSS_B_MAXW;
			if ((b->set & CSS_B_MINW) && b->minw.u == CSS_U_PCT)
				b->set &= ~CSS_B_MINW;
			b->set2 &= CSS_B2_WS | CSS_B2_OFIT;
		} else {
			b->set &= CSS_B_DISP | CSS_B_LH;
			b->set2 &= CSS_B2_WS;
		}
	}
	return b->set != 0 || b->set2 != 0 || b->set3 != 0;
}

/* n/d to the nearest (d > 0) */
static long rdiv(long n, long d)
{
	return n >= 0 ? (n + d / 2) / d : -((-n + d / 2) / d);
}

/* a CSS length in units (of: what a % is of) */
static int box_units(const struct lay *L, struct css_len l, int of)
{
	long v;

	switch (l.u) {
	case CSS_U_PX:
		v = rdiv(l.v, 10);
		break;
	case CSS_U_EM:
		v = rdiv((long)l.v * L->cfsz, 100);
		break;
	case CSS_U_PCT:
		/* rounded: Acid1's 10.638% of 470 is 50, not 49 */
		v = rdiv((long)l.v * of, 1000);
		break;
	default:
		return 0;
	}
	return v < -4000 ? -4000 : v > 8000 ? 8000 : (int)v;
}

/* is the box's border on side i drawn (a style, solid...)? */
static int side_drawn(const struct css_box *b, int i)
{
	return (b->set2 & CSS_B2_BS(i)) && b->bstyle[i];
}

/* the colour of the box's border on side i, 0xRRGGBB or LBOX_NONE */
static unsigned long side_rgb(const struct lay *L, const struct css_box *b,
	int i)
{
	unsigned long c = (b->set2 & CSS_B2_BC(i)) ? b->bcolor[i] : CSS_BG_CURRENT;

	if (c == CSS_BG_NONE)
		return LBOX_NONE;
	if (c == CSS_BG_CURRENT)
		return L->fg && L->p->palette ? L->p->palette[L->fg - 1] : 0;
	return c;
}

/* each side's border colour, top right bottom left */
static void side_rgbs(const struct lay *L, const struct css_box *b,
	unsigned long *bc)
{
	int i;

	for (i = 0; i < 4; i++)
		bc[i] = side_rgb(L, b, i);
}

/* the box's sides, in units: margins, borders (0 when not drawn),
 * padding; of: the width a % is of */
static void box_sides(const struct lay *L, const struct css_box *b, int of,
	int *m, int *bw, int *pd)
{
	struct css_len medium;
	int i;

	medium.v = 30;
	medium.u = CSS_U_PX;
	for (i = 0; i < 4; i++) {
		m[i] = b->set & CSS_B_M(i) ? box_units(L, b->m[i], of) : 0;
		pd[i] = b->set & CSS_B_P(i) ? box_units(L, b->p[i], of) : 0;
		/* (no width said: medium) */
		bw[i] = !side_drawn(b, i) ? 0 : box_units(L,
			(b->set & CSS_B_BW(i)) ? b->bw[i] : medium, of);
		if (pd[i] < 0)
			pd[i] = 0;
		if (bw[i] < 0)
			bw[i] = 0;
		/* (a thin one is a unit wide, never none) */
		if (bw[i] == 0 && side_drawn(b, i) && (b->set & CSS_B_BW(i)) && b->bw[i].v > 0)
			bw[i] = 1;
	}
}

/* a box's border sides t, r, b, l (bw[4] wide: top right bottom left),
 * where one meets another's colour: cut on the diagonal there */
static void mitre(struct lbox *t, struct lbox *r, struct lbox *b, struct lbox *l,
	const int *bw)
{
	struct lbox *s[4];
	int i;

	s[0] = t;
	s[1] = r;
	s[2] = b;
	s[3] = l;
	for (i = 0; i < 4; i++) {
		/* (its neighbours: left and right of a top or bottom, top and
		 * bottom of a side) */
		int n0 = i % 2 ? 0 : 3, n1 = i % 2 ? 2 : 1;

		if (bw[i] <= 0 || s[i]->w <= 0)
			continue;
		if ((bw[n0] > 0 && s[n0]->bg != s[i]->bg) || (bw[n1] > 0 && s[n1]->bg != s[i]->bg)) {
			s[i]->side = (unsigned char)(i + 1);
			s[i]->cut[0] = (unsigned short)(bw[n0] > 0 ? bw[n0] : 0);
			s[i]->cut[1] = (unsigned short)(bw[n1] > 0 ? bw[n1] : 0);
		}
	}
}

/* does box b have a background picture? */
static int has_pic(const struct css_box *b)
{
	return (b->set2 & CSS_B2_BGI) && b->bgsrc && b->bgsrc_n;
}

/* n bytes at s, a copy (NULL: none, or no memory) */
static char *dup_n(const char *s, size_t n)
{
	char *r;

	if (s == NULL || (r = xmalloc(n + 1)) == NULL)
		return NULL;
	memcpy(r, s, n);
	r[n] = '\0';
	return r;
}

/* box b's background picture, its border bw[4] wide (NULL: none), into
 * the top page's: its lbox.bgi, or 0 */
static unsigned short bg_pic(struct lay *L, const struct css_box *b, const int *bw)
{
	struct page *r = L->root;
	struct lbgimg g, *q;
	unsigned long i;
	int k;

	if (L->m == NULL || !has_pic(b) || r->nbgimgs >= LAYOUT_MAX_BGIMGS)
		return 0;
	memset(&g, 0, sizeof g);
	for (k = 0; k < 2; k++) {
		if (b->bgpos[k].u == CSS_U_PCT || b->bgpos[k].u == CSS_U_NONE) {
			g.pct[k] = 1;
			g.pos[k] = b->bgpos[k].v;
		} else
			g.pos[k] = box_units(L, b->bgpos[k], 0);
	}
	g.rep = b->bgrep;
	g.fixed = b->bgfixed;
	for (k = 0; k < 4; k++)
		g.in[k] = (unsigned short)(bw ? bw[k] : 0);
	g.ent = -1;
	/* (the same as one just before: that one, as a list's items have) */
	for (i = r->nbgimgs; i > 0 && i + 16 > r->nbgimgs; i--) {
		q = &r->bgimgs[i - 1];
		if (memcmp(q->pos, g.pos, sizeof g.pos) == 0
			&& memcmp(q->pct, g.pct, sizeof g.pct) == 0 && q->rep == g.rep
			&& q->fixed == g.fixed && memcmp(q->in, g.in, sizeof g.in) == 0
			&& strlen(q->src) == b->bgsrc_n
			&& memcmp(q->src, b->bgsrc, b->bgsrc_n) == 0
			&& (q->base == NULL) == (b->bgbase == NULL)
			&& (q->base == NULL || strcmp(q->base, b->bgbase) == 0))
			return (unsigned short)i;
	}
	if (r->nbgimgs == r->bgimgs_cap) {
		unsigned long c = r->bgimgs_cap ? r->bgimgs_cap * 2 : 16;

		if ((q = xrealloc(r->bgimgs, c * sizeof *q)) == NULL)
			return 0;
		r->bgimgs = q;
		r->bgimgs_cap = c;
	}
	if ((g.src = dup_n(b->bgsrc, b->bgsrc_n)) == NULL)
		return 0;
	if (b->bgbase && (g.base = dup_n(b->bgbase, strlen(b->bgbase))) == NULL) {
		xfree(g.src);
		return 0;
	}
	r->bgimgs[r->nbgimgs++] = g;
	return (unsigned short)r->nbgimgs;
}

/* does the box show (a background, a border, padding, a size)? */
static int box_shows(const struct css_box *b)
{
	int i;

	if (((b->set & CSS_B_BG) && b->bg != CSS_BG_NONE) || has_pic(b))
		return 1;
	for (i = 0; i < 4; i++) {
		if (side_drawn(b, i) && (!(b->set & CSS_B_BW(i)) || b->bw[i].v > 0))
			return 1;
		if ((b->set & CSS_B_P(i)) && b->p[i].v > 0)
			return 1;
	}
	return ((b->set & CSS_B_W) && b->w.u != CSS_U_AUTO)
		|| ((b->set & CSS_B_H) && b->h.u != CSS_U_AUTO)
		|| ((b->set & CSS_B_MINW) && b->minw.u != CSS_U_AUTO)
		|| ((b->set & CSS_B_MAXW) && b->maxw.u != CSS_U_AUTO)
		|| ((b->set & CSS_B_MINH) && b->minh.u != CSS_U_AUTO);
}

/* how much of a width (or a height: vert) a box says is its padding's and
 * border's: with box-sizing: border-box, all they take */
static int box_in(const struct lay *L, const struct css_box *b, int of, int vert)
{
	int m[4], bw[4], pd[4];

	if (!(b->set2 & CSS_B2_SZ) || !b->border_box)
		return 0;
	box_sides(L, b, of, m, bw, pd);
	return vert ? pd[0] + pd[2] + bw[0] + bw[2] : pd[1] + pd[3] + bw[1] + bw[3];
}

/* width l (its width, min-width...) of box b, as its content's */
static int box_w(const struct lay *L, const struct css_box *b, struct css_len l, int of)
{
	int w = box_units(L, l, of) - box_in(L, b, of, 0);

	return w > 0 ? w : 0;
}

/* a width (its content's) as max-width, then min-width, have it (of: what
 * a % is of) */
static int clamp_w(const struct lay *L, const struct css_box *b, int of, int w)
{
	int k;

	if ((b->set & CSS_B_MAXW) && b->maxw.u != CSS_U_AUTO
		&& w > (k = box_w(L, b, b->maxw, of)))
		w = k;
	if ((b->set & CSS_B_MINW) && b->minw.u != CSS_U_AUTO
		&& w < (k = box_w(L, b, b->minw, of)))
		w = k;
	return w;
}

/* how tall a box's content is at least: its height, as max-height and
 * min-height have it (0: as tall as what's in it; a % of a height
 * not known: none) */
static long box_min_h(const struct lay *L, const struct css_box *b)
{
	long h = 0, k;

	if ((b->set & CSS_B_H) && b->h.u != CSS_U_AUTO)
		h = box_units(L, b->h, 0);
	if ((b->set & CSS_B_MAXH) && b->maxh.u != CSS_U_AUTO
		&& b->maxh.u != CSS_U_PCT && h > (k = box_units(L, b->maxh, 0)))
		h = k;
	if ((b->set & CSS_B_MINH) && b->minh.u != CSS_U_AUTO
		&& h < (k = box_units(L, b->minh, 0)))
		h = k;
	if (h > 0)
		h -= box_in(L, b, L->width, 1);
	return h > 0 ? h : 0;
}

/* how tall a box's content is at most (-1: as tall as what's in it): its
 * height, else its max-height, min-height winning (a % of a height not
 * known: none) */
static long box_max_h(const struct lay *L, const struct css_box *b)
{
	long h = -1, k;

	if ((b->set & CSS_B_H) && b->h.u != CSS_U_AUTO && b->h.u != CSS_U_PCT)
		h = box_units(L, b->h, 0);
	if ((b->set & CSS_B_MAXH) && b->maxh.u != CSS_U_AUTO
		&& b->maxh.u != CSS_U_PCT && (h < 0 || h > (k = box_units(L, b->maxh, 0))))
		h = box_units(L, b->maxh, 0);
	if (h >= 0 && (b->set & CSS_B_MINH) && b->minh.u != CSS_U_AUTO
		&& b->minh.u != CSS_U_PCT && h < (k = box_units(L, b->minh, 0)))
		h = k;
	if (h < 0)
		return -1;
	h -= box_in(L, b, L->width, 1);
	return h < 0 ? 0 : h;
}

/* the blank lines owed, made now (a box's edge must be where they end) */
static void flush_blank(struct lay *L)
{
	end_line(L);
	blank_lines(L);
	L->pend_lines = 0;
}

/* an empty line exactly h units high */
static void vspace(struct lay *L, int h)
{
	if (h <= 0 || L->m == NULL)
		return;
	flush_blank(L);
	push_spacer(L, h);
	L->gap = 0;			/* (a border, padding: margins don't
					 * collapse through it) */
	L->mneg = 0;
	L->cut = 0;
	L->gap_from = L->p->nlines;
	L->ntop_pend = 0;
}

/* how tall lines from..nlines are, in units */
static long lines_h(const struct lay *L, unsigned long from)
{
	long h = 0;
	unsigned long k;

	if (L->p->heights == NULL)
		return 0;
	for (k = from; k < L->p->nlines; k++)
		h += L->p->heights[k].height;
	return h;
}

/* do lines from on of page p hold text to read (not only spaces, no-break
 * spaces, images)? */
static int lines_read(const struct page *p, unsigned long from)
{
	unsigned long k, i;

	for (k = from; k < p->nlines; k++) {
		const unsigned char *t = (const unsigned char *)p->text + p->lines[k].off;

		for (i = 0; i < p->lines[k].len; i++) {
			if (t[i] <= ' ' || (t[i] == 0xA0 && p->cs != TCS_UTF8))
				continue;
			if (t[i] == 0xC2 && p->cs == TCS_UTF8 && i + 1 < p->lines[k].len
				&& t[i + 1] == 0xA0) {
				i++;
				continue;
			}
			return 1;
		}
	}
	return 0;
}

/* what lines from on of page p have wholly below y (units below line
 * from's top) isn't shown: pictures (spacers as wide instead), boxes */
static void clip_below(struct page *p, unsigned long from, long y)
{
	unsigned long k, b;
	long t = 0;

	if (p->heights == NULL)
		return;
	for (k = from; k < p->nlines; k++) {
		const struct lline *l = &p->lines[k];
		char *s = p->text + l->off;
		unsigned i;

		for (i = 0; i + LAYOUT_IMG_BYTES <= l->len; i++) {
			long n;

			if (s[i] != '\001' || (n = layout_image(p, s + i)) < 0)
				continue;
			if (t + p->heights[k].ascent - p->images[n].h - p->images[n].lift >= y) {
				int w = p->images[n].w;

				s[i] = '\002';
				s[i + 1] = (char)(2 + w / 900 % 30);
				s[i + 2] = (char)(2 + w / 30 % 30);
				s[i + 3] = (char)(2 + w % 30);
			}
			i += LAYOUT_IMG_BYTES - 1;
		}
		for (b = 0; b < p->nboxes; b++)
			if (p->boxes[b].line == k && t + p->boxes[b].dy >= y)
				p->boxes[b].w = 0;
		t += p->heights[k].height;
	}
}

/*
 * Lines from on of page p to take h units (they take more): those below
 * that run over what follows instead (CSS's overflow: visible), drawn
 * where they were - their tops move up, their baselines, boxes and layers
 * down as much, and the line they hang from reaches as far below.
 */
static void overflow_to(struct page *p, unsigned long from, long h)
{
	unsigned long k, b;
	long t = 0, nt = 0;

	if (p->heights == NULL)
		return;
	for (k = from; k < p->nlines; k++) {
		struct lheight *ht = &p->heights[k];
		long next = t + ht->height, nnext = next < h ? next : h, off, reach;

		if (nnext < nt)
			nnext = nt;
		off = t - nt;
		if (off > 0 || nnext - nt < ht->height) {
			reach = t + ht->height + ht->over - nnext;
			ht->ascent = (unsigned short)(ht->ascent + off > 0xFFFF ? 0xFFFF
				: ht->ascent + off);
			ht->height = (unsigned short)(nnext - nt);
			ht->over = (unsigned short)(reach > 0xFFFF ? 0xFFFF : reach < 0 ? 0 : reach);
			if (ht->over > p->max_over)
				p->max_over = ht->over;
			for (b = 0; b < p->nboxes; b++)
				if (p->boxes[b].line == k)
					p->boxes[b].dy += off;
			for (b = 0; b < p->nlayers; b++)
				if (p->layers[b].line == k)
					p->layers[b].dy += off;
		}
		t = next;
		nt = nnext;
	}
	xfree(p->tops);
	p->tops = NULL;
}

/* a block with a CSS box starts: its margin above, its box (reserved now,
 * filled at the end: drawn before what's in it), its border and padding;
 * the lines inside go in by its left side, no wider than it */
static void box_open(struct lay *L, struct saved *sv, const struct css_box *b,
	int draw)
{
	struct page *p = L->p;
	int m[4], bw[4], pd[4], of = L->width - L->indent, x, w, i;
	int sides, said, cw, k, right;
	unsigned long first;

	box_sides(L, b, of, m, bw, pd);
	if (b->set & CSS_B_M(0))
		margin(L, m[0]);
	flush_blank(L);
	/* (negative margins either side: wider, the page's width at most) */
	x = L->indent + m[3];
	if (x < 0)
		x = 0;
	right = L->width - m[1];
	if (m[1] < 0 && right > L->base_w)
		right = L->base_w > L->width ? L->base_w : L->width;
	sides = pd[1] + pd[3] + bw[1] + bw[3];
	/* (a % of a width that is only being looked for says nothing yet) */
	said = (b->set & CSS_B_W) && b->w.u != CSS_U_AUTO
		&& !(L->sizing && b->w.u == CSS_U_PCT);
	cw = said ? box_w(L, b, b->w, of) : right - x - sides;
	k = clamp_w(L, b, of, cw);
	if (k > cw)
		said = 1;		/* (min-width: as wide as it says) */
	w = k + sides;
	/* margin: auto either side, narrower than the room: in the middle */
	if (k != cw || said) {
		if ((b->set & CSS_B_M(1)) && (b->set & CSS_B_M(3))
			&& b->m[1].u == CSS_U_AUTO && b->m[3].u == CSS_U_AUTO && w < of)
			x = L->indent + (of - w) / 2;
	}
	if (w > (right > L->width ? right : L->width) - x)
		w = (right > L->width ? right : L->width) - x;
	if (w < 1)
		w = 1;
	sv->boxk = draw ? 1 : 2;
	sv->box = 0;
	sv->box_rin = L->rin;
	/* (a box as wide as it says: its page needs that) */
	if (said && L->m
		&& x + w + m[1] > p->need_w)
		p->need_w = x + w + m[1];
	L->rin += (m[1] > 0 ? m[1] : 0) + (draw ? bw[1] + pd[1] : 0);
	sv->box_width = L->width;
	sv->box_cut = L->fl_cut;
	sv->box_m_b = b->set & CSS_B_M(2) ? m[2] : NO_MB;
	/* (no room for its boxes: margins only) */
	if (draw && GROW(L, boxes, boxes_cap, p->nboxes + 5, 16) < 0) {
		draw = 0;
		sv->boxk = 2;
	}
	if (!draw) {
		/* margins only: the lines go in by them */
		sv->box_line = p->nlines;
		sv->box_in_b = 0;
		sv->box_minh = 0;
		sv->box_maxh = -1;
		sv->box_clip = 0;
		L->indent = x;
		L->width = x + w;
		if (L->width < L->indent + L->em)
			L->width = L->indent + L->em;
		L->in_box++;
		return;
	}
	/* the background, then each side's border: filled in at the end */
	first = p->nboxes;
	for (i = 0; i < 5; i++) {
		struct lbox *lb = &p->boxes[p->nboxes++];

		memset(lb, 0, sizeof *lb);
		lb->kind = (unsigned char)L->kind;
		lb->line = p->nlines;
		lb->bg = LBOX_NONE;
		lb->border_rgb = LBOX_NONE;
	}
	p->boxes[first].x = x;
	p->boxes[first].w = w;
	if ((b->set & CSS_B_BG) && b->bg != CSS_BG_NONE) {
		p->boxes[first].bg = b->bg;
		if (dark(b->bg))
			L->attr |= SA_ONDARK;
	}
	p->boxes[first].bgi = bg_pic(L, b, bw);
	/* (sides: top, right, bottom, left; their heights come later) */
	for (i = 0; i < 4; i++) {
		struct lbox *lb = &p->boxes[first + 1 + i];

		if (bw[i] == 0)
			continue;
		lb->bg = side_rgb(L, b, i);
		lb->x = i == 1 ? x + w - bw[1] : x;
		lb->w = i == 1 || i == 3 ? bw[i] : w;
		lb->h = i == 0 || i == 2 ? bw[i] : 0;
	}
	mitre(&p->boxes[first + 1], &p->boxes[first + 2], &p->boxes[first + 3],
		&p->boxes[first + 4], bw);
	sv->box = first + 1;
	sv->box_line = p->nlines;
	sv->box_in_b = bw[2] + pd[2];
	sv->box_minh = box_min_h(L, b);
	sv->box_maxh = box_max_h(L, b);
	sv->box_clip = (b->set2 & CSS_B2_OVF) && b->clip ? 1 + pd[2] : 0;
	vspace(L, bw[0] + pd[0]);
	sv->box_minh += bw[0] + pd[0];
	if (sv->box_maxh >= 0)
		sv->box_maxh += bw[0] + pd[0];
	if (bw[0] + pd[0] == 0 && L->ntop_pend < 8)
		L->top_pend[L->ntop_pend++] = sv;
	L->indent = x + bw[3] + pd[3];
	L->width = x + w - bw[1] - pd[1];
	if (L->width < L->indent + L->em)
		L->width = L->indent + L->em;
	L->in_box++;
}

/* ... and ends: its height known, its boxes filled */
static void box_close(struct lay *L, const struct saved *sv)
{
	struct page *p = L->p;
	struct lbox *lb;
	long h;
	int i;

	if (L->fl && L->fl_level >= L->in_box)
		float_flush(L);		/* (a float in it stays in it) */
	if (sv->boxk == 2) {
		end_line(L);
		L->rin = sv->box_rin;
		L->width = sv->box_width + sv->box_cut - L->fl_cut;
		L->in_box--;
		if (sv->box_m_b != NO_MB)
			margin(L, sv->box_m_b);
		return;
	}
	for (i = 0; i < L->ntop_pend; i++)
		if (L->top_pend[i] == sv) {
			L->ntop_pend = i;	/* (it and those inside it) */
			break;
		}
	flush_blank(L);
	h = lines_h(L, sv->box_line);
	/* (margins at its end, no border or padding below them: they
	 * collapse through its bottom, outside it) */
	if (sv->box_in_b == 0 && L->gap - L->cut > 0 && L->gap - L->cut <= h)
		h -= L->gap - L->cut;
	if (h < sv->box_minh) {
		vspace(L, (int)(sv->box_minh - h));
		h = sv->box_minh;
	}
	/* taller than it says: what's below that overflows it (only what has
	 * nothing to read: text pushes on, as readable as it was) */
	if (sv->box_maxh >= 0 && h > sv->box_maxh && !lines_read(p, sv->box_line)) {
		/* (overflow: hidden - what's wholly below its padding isn't
		 * shown) */
		if (sv->box_clip)
			clip_below(p, sv->box_line, sv->box_maxh + sv->box_clip - 1);
		overflow_to(p, sv->box_line, sv->box_maxh);
		h = sv->box_maxh;
	}
	lb = &p->boxes[sv->box - 1];
	if (sv->box_in_b) {
		int in_b = sv->box_in_b;

		/* ending with floats, and nothing of its own to show: its
		 * bottom padding is beside them, not below (CSS1: it is
		 * no taller than its text; Acid1's dl) */
		if (p->heights && p->nlines && p->gap_line == p->nlines
			&& lb->bg == LBOX_NONE && lb->bgi == 0 && lb[1].w == 0 && lb[2].w == 0
			&& lb[3].w == 0 && lb[4].w == 0)
			in_b = in_b > p->heights[p->nlines - 1].height
				? in_b - p->heights[p->nlines - 1].height : 0;
		if (in_b)
			vspace(L, in_b);
		h = lines_h(L, sv->box_line);
	}
	lb->h = h;
	for (i = 0; i < 4; i++) {
		struct lbox *sd = &lb[1 + i];

		if (sd->w == 0)
			continue;
		if (i == 1 || i == 3)
			sd->h = h;
		else if (i == 2)
			sd->dy = h - sd->h;
	}
	/* (a float beside it may have ended meanwhile) */
	L->width = sv->box_width + sv->box_cut - L->fl_cut;
	L->rin = sv->box_rin;
	L->in_box--;
	if (sv->cb) {
		/* absolute ones in it: by its padding box, its height known */
		struct cbox c;

		c.line = lb->line;
		c.dy = lb->dy + lb[1].h;
		c.x = lb->x + lb[4].w;
		c.w = lb->w - lb[4].w - lb[2].w;
		c.h = h - lb[1].h - lb[3].h;
		L->cb_top = sv->cb_prev;
		emit_pend(L, (int)(sv - L->st), &c);
	}
	if (sv->box_m_b != NO_MB)
		margin(L, sv->box_m_b);
}

/* text s without the private use area's characters (an icon font's
 * pictures, nothing in the screen's fonts), into out (n bytes) */
static void no_icons(const char *s, char *out, size_t n)
{
	size_t o = 0;

	while (*s && o + 1 < n) {
		const unsigned char *u = (const unsigned char *)s;

		/* U+E000..U+F8FF: EE 80 80 .. EF A3 BF */
		if ((u[0] == 0xEE || (u[0] == 0xEF && u[1] >= 0x80 && u[1] <= 0xA3))
			&& u[1] && u[2]) {
			s += 3;
			continue;
		}
		out[o++] = *s++;
	}
	out[o] = '\0';
}

/* element id's ::before (which: 1) or ::after (2), laid out where it goes
 * (its saved state: the element's children's, at depth + 1) */
static void pseudo_el(struct lay *L, nodeid id, int depth, int which)
{
	char buf[256], text[256];
	struct css_text ct;
	struct css_box bx;
	struct style s;
	struct saved *sv;
	int a = L->attr, f = L->face, fg = L->fg, fsz = L->fsz, cfsz = L->cfsz;
	int ind = L->indent, block, boxed = 0;

	if (depth + 1 >= MAX_DEPTH || L->d->sheet == NULL)
		return;
	memset(&bx, 0, sizeof bx);
	if (!css_pseudo(L->d->sheet, L->d, id, doc_attr(L->d, id, ATTR_ID),
		doc_attr(L->d, id, ATTR_CLASS), L->vw, which, &ct, &bx, buf, sizeof buf))
		return;
	/* (one placed apart, absolute or fixed: a decoration, not text) */
	if ((bx.set & CSS_B_POS) && (bx.pos == CSS_PO_ABSOLUTE || bx.pos == CSS_PO_FIXED))
		return;
	no_icons(buf, text, sizeof text);
	if ((bx.set & CSS_B_CLEAR) && bx.clr != CSS_CL_NONE)
		float_flush(L);		/* (a "clearfix") */
	block = (bx.set & CSS_B_DISP) && (bx.disp == CSS_DI_BLOCK
		|| bx.disp == CSS_DI_LIST_ITEM);
	if (block && L->m && !L->cell && !L->pre)
		boxed = box_shows(&bx) ? 1 : (bx.set & (CSS_B_M(0) | CSS_B_M(1)
			| CSS_B_M(2) | CSS_B_M(3))) ? 2 : 0;
	if (!*text && !boxed)
		return;
	sv = &L->st[depth + 1];
	sv->box = 0;
	sv->boxk = 0;
	sv->cb = 0;
	if (block)
		block_break(L, 0);
	style_for(TAG_SPAN, NULL, NULL, NULL, &s);
	s.display = block ? D_BLOCK : D_INLINE;
	font_look(L, 0, &ct);
	if (boxed) {
		if (ct.fg & CSS_RGB_SET)
			L->fg = page_color(L->p, ct.fg & 0xFFFFFFUL);
		else if (ct.fg & CSS_RGB_DEFAULT)
			L->fg = 0;
		box_open(L, sv, &bx, boxed == 1);
	}
	text_look(L, TAG_SPAN, &s, &ct, NULL);
	if (L->hov)
		L->cur = id;		/* (its ::before's text: the element's) */
	set_span(L);
	put_text(L, text);
	L->attr = a;
	L->face = f;
	L->fg = fg;
	L->fsz = fsz;
	L->cfsz = cfsz;
	if (sv->boxk)
		box_close(L, sv);
	L->indent = ind;
	if (block)
		block_break(L, 0);
	set_span(L);
}

/* enter element id at depth: 1 when its children are to be laid out */
/* is there text or a picture under node n, but for what is under `not'?
 * (*left: how many nodes more to look at) */
static int shows_more(const struct doc *d, nodeid n, nodeid not, int *left)
{
	nodeid k;

	for (k = doc_flat_first(d, n); k; k = doc_flat_next(d, k)) {
		const struct node *nd = &d->nodes[k];

		if (k == not)
			continue;
		if (--*left < 0)
			return 0;
		if (nd->type == NODE_TEXT ? !all_blank(doc_text(d, k)) : nd->type == NODE_ELEM
			&& (nd->tag == TAG_IMG || nd->tag == TAG_SVG
				|| shows_more(d, k, not, left)))
			return 1;
	}
	return 0;
}

/* is there a picture under node n? */
static int has_picture(const struct doc *d, nodeid n, int *left)
{
	nodeid k;

	for (k = doc_flat_first(d, n); k; k = doc_flat_next(d, k))
		if (d->nodes[k].type == NODE_ELEM && --*left >= 0
			&& (d->nodes[k].tag == TAG_IMG || d->nodes[k].tag == TAG_SVG
				|| has_picture(d, k, left)))
			return 1;
	return 0;
}

/* is <button> id (its box: b) seen to be one, a picture in it or a border
 * or a background of its own? (else it is put in brackets) */
static int button_bare(struct lay *L, nodeid id, const struct css_box *b)
{
	int i, left = 64;
	struct css_box own;
	struct eattr ea;

	if (L->m == NULL || L->m->image == NULL)
		return 0;
	if (has_picture(L->d, id, &left))
		return 1;
	left = 64;
	if (L->nobox == id) {
		/* (an item in a row or a grid: drawn there) */
		scan_attrs(L->d, id, &ea);
		if (own_box(L, id, &ea, &own))
			b = &own;
	}
	if (!b->set || !shows_more(L->d, id, 0, &left))
		return 0;
	if ((b->set & CSS_B_BG) && b->bg != CSS_BG_NONE)
		return 1;
	for (i = 0; i < 4; i++)
		if (!side_drawn(b, i) || !(b->set & CSS_B_BW(i))
			|| b->bcolor[i] == CSS_BG_NONE)
			return 0;
	return 1;
}

/*
 * Text "visually hidden" (a box 1 pixel wide) is there for screen readers:
 * not shown where pictures are, but for the name of a link or a button that
 * shows nothing else Manx draws (an icon font's letter, a style sheet's
 * picture).
 */
static int tiny_unseen(const struct lay *L, nodeid id)
{
	const struct doc *d = L->d;
	nodeid k = id;
	int up, left = 64;

	if (L->m == NULL || L->m->image == NULL)
		return 0;
	for (up = 0; k && up < 6; up++, k = d->nodes[k].parent)
		if (d->nodes[k].type == NODE_ELEM && (d->nodes[k].tag == TAG_A
			|| d->nodes[k].tag == TAG_BUTTON || d->nodes[k].tag == TAG_LABEL
			|| d->nodes[k].tag == TAG_SUMMARY))
			return k == id || shows_more(d, k, id, &left);
	return 1;
}

/* what is in element id from here on is a link, if it makes one: an <a href>, a
 * <details>'s summary, what a script listens for clicks on */
static void el_link(struct lay *L, nodeid id, const char *href)
{
	const struct node *n = &L->d->nodes[id];
	int kind = LK_CLICK;
	struct llink *k;

	if (n->tag == TAG_A && href)
		kind = LK_HREF;
	else if (L->link || n->tag == TAG_BUTTON || n->tag == TAG_FORM
		|| (!(n->flags & NF_CLICK)
		&& !(n->tag == TAG_SUMMARY && doc_fold_of(L->d, id))))
		return;
	if (GROW(L, links, links_cap, L->p->nlinks + 1, 64) != 0)
		return;
	k = &L->p->links[L->p->nlinks++];
	k->node = id;
	k->kind = (unsigned char)kind;
	k->pad = 0;
	k->line = here_line(L);
	k->col = (unsigned short)L->col;
	L->link = (unsigned short)L->p->nlinks;
	if (kind == LK_HREF)
		L->link_mark = L->p->text_len;
}

/* a URL as a label: its host and path, without the scheme, query or
 * fragment (name: its file name alone, if it has one); what fits in buf */
static void url_label(const char *v, int name, char *buf, size_t n)
{
	const char *p = strstr(v, "://"), *e;
	size_t k;

	p = p ? p + 3 : v;
	while (*p == '/' && p[1] == '/')
		p++;
	e = p + strcspn(p, "?#");
	if (name) {
		const char *q = e;

		while (q > p && q[-1] == '/')
			q--;
		e = q;
		while (q > p && q[-1] != '/')
			q--;
		if (q < e)
			p = q;
	}
	k = (size_t)(e - p);
	if (k == 0) {
		p = v;
		k = strcspn(v, "?#");
	}
	if (k >= n)
		k = n - 1;
	memcpy(buf, p, k);
	buf[k] = '\0';
}

/* a source that can't be followed: nothing of it, or a page's own */
static int no_source(const char *v)
{
	return v == NULL || *v == '\0' || strncmp(v, "about:", 6) == 0
		|| strncmp(v, "javascript:", 11) == 0 || strncmp(v, "blob:", 5) == 0
		|| strncmp(v, "data:", 5) == 0;
}

/* the label, as a link to node's source (its src=) */
static void src_link(struct lay *L, nodeid node, const char *label)
{
	unsigned short was = L->link;
	struct llink *k;

	if (GROW(L, links, links_cap, L->p->nlinks + 1, 64) != 0) {
		put_text(L, label);
		return;
	}
	k = &L->p->links[L->p->nlinks++];
	k->node = node;
	k->kind = LK_HREF;
	k->pad = 0;
	k->line = here_line(L);
	k->col = (unsigned short)L->col;
	L->link = (unsigned short)L->p->nlinks;
	set_span(L);
	put_text(L, label);
	L->link = was;
	set_span(L);
}

/* <video>, <audio>: their sources (src=, <source src=>) as links, so the
 * file can be saved or handed to a player; then what's in them, their
 * fallback. <embed>: its source */
static void media_links(struct lay *L, nodeid id, const char *what)
{
	const struct doc *d = L->d;
	const char *v = doc_attr(d, id, ATTR_SRC);
	char lab[64];
	int any = 0;
	nodeid c;

	if (!no_source(v)) {
		put_text(L, "[");
		put_text(L, what);
		put_text(L, ": ");
		url_label(v, 1, lab, sizeof lab);
		src_link(L, id, lab);
		any = 1;
	}
	for (c = d->nodes[id].first; c; c = d->nodes[c].next) {
		if (d->nodes[c].type != NODE_ELEM || d->nodes[c].tag != TAG_SOURCE
			|| no_source(v = doc_attr(d, c, ATTR_SRC)))
			continue;
		if (any)
			put_text(L, ", ");
		else {
			put_text(L, "[");
			put_text(L, what);
			put_text(L, ": ");
		}
		url_label(v, 1, lab, sizeof lab);
		src_link(L, c, lab);
		any = 1;
	}
	if (any) {
		put_text(L, "]");
		L->pend_space = 1;	/* (then its fallback, apart) */
		L->in_word = 0;
	}
}

/* an <iframe>'s box with its document in it: its width= and height=
 * where the sheets say nothing (the height the least it is), a border
 * of a pixel where none is said (as browsers draw one) */
static void frame_box(struct lay *L, nodeid id, struct css_box *b)
{
	const char *wv = doc_attr(L->d, id, ATTR_WIDTH), *hv = doc_attr(L->d, id, ATTR_HEIGHT);
	long v;
	int i;

	if (!(b->set & CSS_B_W) && wv && (v = dim(L, wv, 1000)) > 0) {
		b->w.u = strchr(wv, '%') ? CSS_U_PCT : CSS_U_PX;
		b->w.v = (short)(v > 3000 ? 30000 : v * 10);
		b->set |= CSS_B_W;
	}
	if ((b->set & CSS_B_H) && b->h.u != CSS_U_PCT && b->h.u != CSS_U_AUTO
		&& !(b->set & CSS_B_MINH)) {
		/* (its height is the least of it: what's in it isn't scrolled
		 * in it, the page is) */
		b->minh = b->h;
		b->set = (b->set & ~CSS_B_H) | CSS_B_MINH;
	} else if (!(b->set & (CSS_B_H | CSS_B_MINH)) && hv && (v = dim(L, hv, 0)) > 0) {
		b->minh.u = CSS_U_PX;
		b->minh.v = (short)(v > 3000 ? 30000 : v * 10);
		b->set |= CSS_B_MINH;
	}
	for (i = 0; i < 4; i++)
		if (!(b->set & CSS_B_BW(i)) && !(b->set2 & CSS_B2_BS(i))) {
			b->bstyle[i] = 1;
			b->bw[i].u = CSS_U_PX;
			b->bw[i].v = 10;
			b->bcolor[i] = CSS_BG_CURRENT;
			b->set |= CSS_B_BW(i);
			b->set2 |= CSS_B2_BS(i) | CSS_B2_BC(i);
		}
}

static int enter(struct lay *L, nodeid id, int depth)
{
	const struct doc *d = L->d;
	const struct node *n = &d->nodes[id];
	struct style s;
	struct saved *sv;
	struct eattr ea;
	struct css_text ct;
	struct css_box bx;
	const char *v;
	int tag = n->tag, cssf = 0, boxed, lh_new, pos_cb = 0;

	if (tag == TAG_NOSCRIPT && d->scripts)
		return 0;
	if (n->data)
		scan_attrs(d, id, &ea);
	else
		ea.hidden = ea.style = ea.id = ea.name = ea.href = ea.cls = ea.align = NULL;
	if (tag == TAG_DIALOG)
		ea.hidden = doc_hidden(d, id);
	style_for(tag, ea.hidden, ea.style, ea.id, &s);
	memset(&ct, 0, sizeof ct);
	/* the page's style sheet */
	if (s.display != D_NONE && L->d->sheet) {
		cssf = css_style(L->d->sheet, L->d, id, ea.id, ea.cls, L->vw, &ct);
		if ((cssf & CSS_HIDDEN) && !css_inline_shows(ea.style))
			s.display = D_NONE;
	}
	if (s.display == D_NONE)
		return 0;
	if (ea.style)
		css_inline_text(L->d->sheet, ea.style, &ct);
	boxed = 0;
	bx.set = bx.set2 = 0;
	if (L->m && !L->small && !L->in_frame
		&& (tag == TAG_HTML || (tag == TAG_BODY && !L->html_bg))
		&& el_box(L, id, &ea, &bx)
		&& (((bx.set & CSS_B_BG) && bx.bg != CSS_BG_NONE) || has_pic(&bx))) {
		/* the root's background (else the body's) is the page's */
		if ((bx.set & CSS_B_BG) && bx.bg != CSS_BG_NONE) {
			L->p->page_bg = bx.bg;
			if (dark(bx.bg))
				L->attr |= SA_ONDARK;
		}
		L->p->page_bgi = bg_pic(L, &bx, NULL);
		L->html_bg = 1;
		L->body_bg = tag == TAG_BODY;
	}
	if (L->m && tag != TAG_HTML && tag != TAG_TABLE && n->type == NODE_ELEM
		&& el_box(L, id, &ea, &bx)) {
		/* text "visually hidden" shows as the text it is: not its box
		 * (1 pixel wide, a letter a line) */
		if ((bx.set & CSS_B_POS) && (bx.pos == CSS_PO_ABSOLUTE
			|| bx.pos == CSS_PO_FIXED) && tiny_box(L, &bx)) {
			if (tiny_unseen(L, id))
				return 0;
			bx.set &= CSS_B_BG | CSS_B_DISP | CSS_B_LH;
			bx.set2 = 0;
		}
		if (tag == TAG_BODY && L->body_bg && !L->in_frame) {
			bx.set &= ~CSS_B_BG;	/* (the page's: not its box's too) */
			bx.set2 &= ~CSS_B2_BGI;
		}
		/* (a table's, a row's, a flex or grid container's: a block; a
		 * cell's: what it was; display: contents: no box, its content
		 * as if it weren't there) */
		if ((bx.set & CSS_B_DISP) && bx.disp == CSS_DI_CONTENTS) {
			bx.set &= CSS_B_DISP | CSS_B_LH;
			bx.set2 = 0;
		}
		if ((bx.set & CSS_B_DISP) && bx.disp != CSS_DI_TABLE_CELL)
			s.display = bx.disp == CSS_DI_BLOCK || bx.disp == CSS_DI_TABLE
				|| bx.disp == CSS_DI_TABLE_ROW || bx.disp == CSS_DI_FLEX
				|| bx.disp == CSS_DI_GRID || bx.disp == CSS_DI_INLINE_FLEX
				|| bx.disp == CSS_DI_INLINE_GRID ? D_BLOCK
				: bx.disp == CSS_DI_LIST_ITEM ? D_LIST_ITEM : D_INLINE;
		boxed = (s.display == D_BLOCK || s.display == D_LIST_ITEM)
			&& !L->cell && !L->pre && box_shows(&bx);
		/* a block that only has margins: they say where it is */
		if (!boxed && (s.display == D_BLOCK || s.display == D_LIST_ITEM)
			&& !L->cell && !L->pre && tag != TAG_BODY
			&& (bx.set & (CSS_B_M(0) | CSS_B_M(1) | CSS_B_M(2) | CSS_B_M(3))))
			boxed = 2;
		if ((bx.set & CSS_B_CLEAR) && bx.clr != CSS_CL_NONE)
			clear_floats(L, &bx);
		/* (its margins say where it is: no blank lines of its own) */
		if (boxed && (bx.set & (CSS_B_M(0) | CSS_B_M(2))))
			s.margin = 0;
	}
	lh_new = (bx.set & CSS_B_LH) != 0;
	/* positioned (where there are layers): absolute and fixed ones wait
	 * for their containing block's end, one moved (relative, with top,
	 * left...) is a layer over the room it keeps; any other (a block) is
	 * the containing block of absolute ones in it (sticky: one that
	 * moves only as the page scrolls past it: here, where it is) */
	if (L->layers_ok && (bx.set & CSS_B_POS) && bx.pos != CSS_PO_STATIC
		&& !L->pre && !L->cell && tag != TAG_BODY && depth < MAX_DEPTH - 1) {
		int block = s.display == D_BLOCK || s.display == D_LIST_ITEM;

		if (positioned(L, id, &bx, block))
			return 0;
		if (block) {
			pos_cb = 1;
			boxed = 1;
		}
	}

	/* a frame with its document in it (NF_HOST: html/frame.h): a block
	 * as wide as it says, at least as high, with a border; its document
	 * where its children would be (the flat tree) */
	if (tag == TAG_IFRAME && (n->flags & NF_HOST)) {
		s.display = D_BLOCK;
		s.margin = 0;
		if (L->m && !L->pre && !L->cell && !pos_cb) {
			frame_box(L, id, &bx);
			boxed = box_shows(&bx);
		}
	}
	/* a CSS table: a row of cells */
	if (L->m && (bx.set & CSS_B_DISP) && bx.disp == CSS_DI_TABLE && tag != TAG_TABLE
		&& css_table(L, id, depth, &bx))
		return 0;
	/* a flex container, a grid: a block, its items in rows or in cells
	 * in place of its children (walk: fg_items) */
	if (L->m && (bx.set & CSS_B_DISP) && tag != TAG_TABLE && !L->pre && !L->cell
		&& (bx.disp == CSS_DI_FLEX || bx.disp == CSS_DI_INLINE_FLEX
		|| bx.disp == CSS_DI_GRID || bx.disp == CSS_DI_INLINE_GRID))
		L->fg_pending = id;

	/* leaves with a rendering of their own */
	switch (tag) {
	case TAG_TABLE:
		if (grid_table(L, id))
			return 0;		/* laid out as a grid */
		break;
	case TAG_BR:
		if (!L->line_open)
			open_line(L);
		end_line(L);
		return 0;
	case TAG_HR: {
		int i, n, dw;

		block_break(L, 0);
		/* in a table cell that's a break owed: make it (a line opened
		 * over the open one would lose what is on it) */
		if (L->cell_break) {
			int m = L->cell_break - 1;

			L->cell_break = 0;
			end_line(L);
			if (m > L->pend_lines)
				L->pend_lines = m;
		}
		if (!L->line_open)
			open_line(L);
		dw = text_w(L, "-", 1, 1);
		n = (L->width - L->col) / (dw > 0 ? dw : 1);
		L->attr |= SA_RULE;
		set_span(L);
		for (i = 0; i < n; i++)
			put_bytes(L, "-", 1);
		note_height(L);
		L->col += n * dw;
		L->attr &= ~SA_RULE;
		set_span(L);
		end_line(L);
		return 0;
	}
	case TAG_OBJECT:
		/* a picture: as an <img> (once its size is known); else what's
		 * in it, its fallback */
		if (L->m && L->m->image && doc_object_image(d, id) && put_image(L, id, &bx) == 0)
			return 0;
		break;
#ifdef MANX_SVG
	case TAG_CANVAS: {
		/* what a script drew (nothing yet: nothing) */
		int w, h;

		if (L->m && L->m->image && L->m->image(L->m->image_ctx, id, &w, &h))
			put_image(L, id, &bx);
		return 0;
	}
	case TAG_SVG:
		if (L->m && L->m->image && doc_attr(d, id, ATTR_SRC)) {
			/* (with its own colour and font size: 1em) */
			int at = L->attr, f = L->face, fg = L->fg, fsz = L->fsz, cfsz = L->cfsz;

			font_look(L, 0, &ct);
			text_look(L, tag, &s, &ct, NULL);
			put_image(L, id, &bx);
			L->attr = at;
			L->face = f;
			L->fg = fg;
			L->fsz = fsz;
			L->cfsz = cfsz;
			set_span(L);
		}
		return 0;
#endif
	case TAG_IMG:
	case TAG_IMAGE:
		if (L->m && L->m->image && put_image(L, id, &bx) == 0)
			return 0;
		v = doc_attr(d, id, ATTR_ALT);
		if (v && *v) {
			char buf[128];

			snprintf(buf, sizeof buf, "[%s]", v);
			put_text(L, buf);
		}
		return 0;
	case TAG_INPUT:
		render_input(L, id);
		return 0;
	case TAG_SELECT:
		render_select(L, id);
		return 0;
	case TAG_TEXTAREA:
		render_textarea(L, id);
		return 0;
	case TAG_IFRAME: {
		/* a box with its source as a link, labelled by its title or
		 * its host and path: an embedded player or comment system
		 * can at least be followed (its document, once it is in,
		 * takes the link's place: above) */
		const char *t = doc_attr(d, id, ATTR_TITLE);
		char lab[64];

		if (n->flags & NF_HOST)
			break;
		v = doc_attr(d, id, ATTR_SRC);
		if (no_source(v) && doc_attr(d, id, ATTR_SRCDOC) == NULL)
			return 0;	/* (srcdoc=: its document comes without a fetch) */
		if (t && *t)
			snprintf(lab, sizeof lab, "%s", t);
		else if (!no_source(v))
			url_label(v, 0, lab, sizeof lab);
		else
			snprintf(lab, sizeof lab, "inline");
		put_text(L, "[frame: ");
		src_link(L, id, lab);
		put_text(L, "]");
		/* (the spaces around an element with no text collapse to the
		 * one before it: one after too) */
		L->pend_space = 1;
		L->in_word = 0;
		return 0;
	}
	case TAG_VIDEO:
		media_links(L, id, "video");
		break;
	case TAG_AUDIO:
		media_links(L, id, "audio");
		break;
	case TAG_EMBED:
		media_links(L, id, "embed");
		return 0;
	case TAG_FRAME:
		if ((v = doc_attr(d, id, ATTR_SRC)) != NULL) {
			block_break(L, 0);
			if (GROW(L, links, links_cap, L->p->nlinks + 1, 64) == 0) {
				struct llink *k = &L->p->links[L->p->nlinks++];

				k->node = id;
				k->kind = LK_HREF;
				k->pad = 0;
				k->line = L->p->nlines;
				k->col = (unsigned short)L->indent;
				L->link = (unsigned short)L->p->nlinks;
				set_span(L);
				put_text(L, "[frame: ");
				put_text(L, doc_attr(d, id, ATTR_NAME) ?
					doc_attr(d, id, ATTR_NAME) : v);
				put_text(L, "]");
				L->link = 0;
				set_span(L);
			}
			block_break(L, 0);
		}
		return 0;
	default:
		break;
	}
	if (n->type != NODE_ELEM || depth >= MAX_DEPTH)
		return 0;

	sv = &L->st[depth];
	sv->attr = (unsigned char)L->attr;
	sv->pre = (unsigned char)L->pre;
	sv->link = L->link;
	sv->indent = (short)L->indent;
	sv->tag = (unsigned char)tag;
	sv->list = 0;
	sv->link_mark = L->link_mark;
	sv->cell = (unsigned char)L->cell;
	sv->cell_mark = L->cell_mark;
	sv->display = s.display;
	sv->margin = s.margin;
	sv->face = (unsigned char)L->face;
	sv->family = (unsigned char)L->family;
	sv->nomarker = (unsigned char)L->nomarker;
	sv->fg = (unsigned char)L->fg;
	sv->align = (unsigned char)L->align;
	sv->nowrap = (unsigned char)L->nowrap;
	sv->ellip = (unsigned char)L->ellip;
	if (tag == TAG_NOBR)
		L->nowrap = 1;
	if (bx.set2 & CSS_B2_WS)
		L->nowrap = bx.nowrap;
	/* (text-overflow: ellipsis with overflow: hidden, on one line) */
	if (bx.set2 & CSS_B2_TO)
		L->ellip = bx.ellipsis && (bx.set2 & CSS_B2_OVF) && bx.clip;
	if (!L->nowrap)
		L->ellip = 0;
	sv->fsz = (short)L->fsz;
	sv->cfsz = (short)L->cfsz;
	sv->lh = L->lh;
	sv->strut = L->strut;
	sv->box = 0;
	sv->boxk = 0;
	sv->cb = 0;
	/* list-style: inherited, the element's own style="" last */
	if (ea.style && css_inline_list(ea.style))
		cssf = (cssf & ~(CSS_NO_MARKER | CSS_MARKER)) | css_inline_list(ea.style);
	if (cssf & CSS_NO_MARKER)
		L->nomarker = 1;
	else if (cssf & CSS_MARKER)
		L->nomarker = 0;

	switch (s.display) {
	case D_BLOCK:
		/* a list item's first block (<li><p>): on the marker's line,
		 * no margin above; a list in it puts the marker alone */
		if (L->marker_w && !L->line_open && !L->cell
			&& tag != TAG_UL && tag != TAG_OL && tag != TAG_DL
			&& tag != TAG_MENU && tag != TAG_DIR)
			break;
		block_break(L, s.margin > 0 && L->nlists
			&& (tag == TAG_UL || tag == TAG_OL) ? 0 : s.margin);
		break;
	case D_LIST_ITEM:
		block_break(L, 0);
		make_marker(L, id);
		break;
	case D_TABLE_ROW:
		L->cell = 0;
		L->cell_break = 0;
		block_break(L, 0);
		break;
	case D_TABLE_CELL:
		if (L->line_open && L->col > L->line_indent)
			L->pend_space = 2;
		L->in_word = 0;
		L->cell = 1;
		L->cell_mark = L->p->text_len;
		L->cell_break = 0;
		break;
	default:
		break;
	}
	if (s.display == D_BLOCK && tag == TAG_TABLE)
		L->cell = 0;		/* a table in a cell: its own rows */
	if (tag == TAG_IFRAME && (n->flags & NF_HOST)) {
		/* (its document starts as a page does: the screen's colour) */
		L->fg = 0;
		L->in_frame++;
	}
	font_look(L, s.face, &ct);
	if (boxed) {
		/* (its border's currentcolor is its own colour: now) */
		if (ct.fg & CSS_RGB_SET)
			L->fg = page_color(L->p, ct.fg & 0xFFFFFFUL);
		else if (ct.fg & CSS_RGB_DEFAULT)
			L->fg = 0;
		box_open(L, sv, &bx, boxed == 1);
	}
	if (pos_cb && sv->boxk == 1 && sv->box) {
		sv->cb = 1;
		sv->cb_prev = L->cb_top;
		L->cb_top = depth;
	} else if (L->layers_ok && (bx.set & CSS_B_POS) && bx.pos != CSS_PO_STATIC
		&& !pos_cb && L->ncbs < 16) {
		/* an inline one: by where it starts, as wide and tall as it
		 * says (else as what's around it) */
		struct cbox *c = &L->cbs[L->ncbs++];

		c->line = here_line(L);
		c->dy = 0;
		c->x = L->line_open ? L->col : L->indent;
		c->w = (bx.set & CSS_B_W) && bx.w.u != CSS_U_AUTO
			? box_w(L, &bx, bx.w, L->width - L->indent) : L->width - c->x;
		c->h = (bx.set & CSS_B_H) && bx.h.u != CSS_U_AUTO
			&& bx.h.u != CSS_U_PCT ? box_units(L, bx.h, 0) : 0;
		sv->cb = 2;
		sv->cb_in = c;
		sv->cb_prev = L->cb_top;
		L->cb_top = depth;
	}
	/* (after the break: where the element's content will start; a box's
	 * where its border does) */
	if (ea.id || (tag == TAG_A && ea.name))
		add_anchor(L, id, sv->boxk == 1 && sv->box ? sv->box_line : here_line(L));
	if (tag == TAG_MAIN && L->p->main_line < 0)
		L->p->main_line = (long)here_line(L);
	if (tag == TAG_H1 || tag == TAG_H2 || tag == TAG_H3)
		L->heading_line = (long)here_line(L);
	if (tag == TAG_P) {
		sv->para_mark = L->p->text_len;
		sv->para_line = here_line(L);
	}
	if (s.indent && L->m && L->nomarker && (tag == TAG_UL || tag == TAG_OL)) {
		/* (a list's indentation is its padding: one it is given is in its
		 * box; while it has markers, there is room for them) */
		struct css_box own = bx;

		if (L->nobox == id) {		/* (its item has it) */
			own_box(L, id, &ea, &own);
		}
		if (own.set & CSS_B_P(3))
			s.indent = 0;
	}
	L->indent += s.indent * L->em;
	if (s.pre)
		L->pre = 1;
	L->face |= s.face & (LF_MONO | LF_ITALIC);
	if (tag == TAG_UL || tag == TAG_OL || tag == TAG_MENU || tag == TAG_DIR) {
		list_begin(L, id, tag);
		sv->list = 1;
	}
	L->attr |= ct.weight == CSS_FW_AS_IS ? s.attr & ~SA_BOLD : s.attr;
	/* <font color=> (a sheet's colour, in text_look, beats it) */
	if (tag == TAG_FONT) {
		unsigned long rgb;

		if (css_attr_color(doc_attr(L->d, id, ATTR_COLOR), &rgb))
			L->fg = page_color(L->p, rgb);
	}
	text_look(L, tag, &s, &ct, ea.align);
	if (lh_new) {
		L->lh = bx.lh;
		if (bx.lh.u == CSS_U_AUTO)
			L->lh.u = CSS_U_NONE;	/* (normal: the font's) */
	}
	if (s.display != D_INLINE)
		set_strut(L);
	el_link(L, id, ea.href);
	if (tag == TAG_Q)
		put_text(L, "\"");
	/* (its mark: a list item's, so styles may take it away) */
	if (tag == TAG_SUMMARY && !(cssf & CSS_NO_MARKER) && (!(bx.set & CSS_B_DISP)
		|| bx.disp == CSS_DI_LIST_ITEM) && doc_fold_of(d, id))
		put_text(L, doc_open(d, n->parent) ? "- " : "+ ");
	if (tag == TAG_BUTTON) {
		if (!L->link)
			field_begin(L, id);
		L->attr |= SA_FIELD;
		set_span(L);
		sv->bare = button_bare(L, id, &bx);
		if (!sv->bare)
			put_text(L, "[");
	}
	set_span(L);
	sv->after = (cssf & CSS_AFTER) != 0;
	if (cssf & CSS_BEFORE)
		pseudo_el(L, id, depth, 1);
	return 1;
}

static void leave(struct lay *L, nodeid id, int depth)
{
	const struct doc *d = L->d;
	const struct saved *sv;
	struct style s;
	int tag = d->nodes[id].tag;

	if (depth >= MAX_DEPTH)
		return;
	sv = &L->st[depth];
	s.display = sv->display;
	s.margin = sv->margin;
	if (tag == TAG_IFRAME && (d->nodes[id].flags & NF_HOST) && L->in_frame)
		L->in_frame--;
	if (sv->after)
		pseudo_el(L, id, depth, 2);
	if (tag == TAG_Q)
		put_text(L, "\"");
	if (tag == TAG_BUTTON && !sv->bare)
		put_text(L, "]");
	/* the first real paragraph (after <main>, if there is one): where
	 * the reading starts; its heading if that's just above */
	if (tag == TAG_P && L->p->content_line < 0
		&& L->p->text_len - sv->para_mark >= 80
		&& (L->p->main_line < 0 || (long)sv->para_line >= L->p->main_line)) {
		long ln = (long)sv->para_line;

		if (L->heading_line >= 0 && ln - L->heading_line <= 12
			&& L->heading_line >= L->p->main_line)
			ln = L->heading_line;
		L->p->content_line = ln;
	}
	if (tag == TAG_A && L->link && L->link != sv->link) {
		/* the link had no text: show something to select (not for
		 * the parser's empty copy of a link left open) */
		if (L->p->text_len == L->link_mark && (d->nodes[id].flags & NF_COPY)) {
			/* nothing to select either */
			if (L->p->nlinks == L->link)
				L->p->nlinks--;
		} else if (L->p->text_len == L->link_mark) {
			char name[40], buf[48];
			const char *h = doc_attr(d, id, ATTR_HREF);

			url_name(h ? h : "", name, sizeof name);
			snprintf(buf, sizeof buf, "[%s]", name);
			put_text(L, buf);
		}
	}
	/* a block's last line is its own: aligned as it was */
	if (L->align != sv->align && !L->cell && s.display != D_INLINE
		&& s.display != D_TABLE_CELL)
		end_line(L);
	L->attr = sv->attr;
	L->pre = sv->pre;
	L->face = sv->face;
	L->family = sv->family;
	L->fsz = sv->fsz;
	L->cfsz = sv->cfsz;
	L->lh = sv->lh;
	L->strut = sv->strut;
	L->fg = sv->fg;
	L->align = sv->align;
	L->nowrap = sv->nowrap;
	L->ellip = sv->ellip;
	L->link = sv->link;
	L->link_mark = sv->link_mark;
	L->indent = sv->indent;
	L->cell = sv->cell;
	L->cell_mark = sv->cell_mark;
	L->nomarker = sv->nomarker;
	if (s.display == D_TABLE_CELL || tag == TAG_TABLE)
		L->cell_break = 0;
	if (sv->list && L->nlists)
		L->nlists--;
	if (sv->boxk)
		box_close(L, sv);
	if (sv->cb == 2) {
		/* (absolute ones in an inline one) */
		struct cbox c = *sv->cb_in;

		L->ncbs--;
		L->cb_top = sv->cb_prev;
		emit_pend(L, depth, &c);
	}
	switch (s.display) {
	case D_BLOCK:
		block_break(L, s.margin > 0 && L->nlists
			&& (tag == TAG_UL || tag == TAG_OL) ? 0 : s.margin);
		break;
	case D_LIST_ITEM:
	case D_TABLE_ROW:
		block_break(L, 0);
		break;
	case D_TABLE_CELL:
		L->in_word = 0;
		break;
	default:
		break;
	}
	if (s.display == D_LIST_ITEM)
		L->marker_w = 0;	/* an empty item: no marker left over */
	set_span(L);
}

/* the children of root (and theirs...), laid out from depth on */
static nodeid float_run(struct lay *L, nodeid id);

static void walk(struct lay *L, nodeid root, int depth)
{
	const struct doc *d = L->d;
	nodeid id, last;

	/* (the flat tree, doc.h: a shadow root's content is its host's) */
	if (d->nodes[root].type == NODE_ELEM && d->nodes[root].tag == TAG_SHADOW
		&& d->nodes[root].parent)
		root = d->nodes[root].parent;
	id = doc_flat_first(d, root);
	/* (root a flex container or grid just entered: its items) */
	if (L->fg_pending == root) {
		L->fg_pending = 0;
		if (fg_items(L, root, depth))
			return;
	}
	while (id && !L->stop) {
		const struct node *n = &d->nodes[id];
		int descend = 0;

		if (d->nodes[n->parent].tag == TAG_DETAILS && doc_folded(d, id))
			;
		else if (n->type == NODE_TEXT) {
			if (L->hov && L->cur != n->parent) {
				L->cur = n->parent;
				set_span(L);	/* (the pointer: whose text) */
			}
			put_text(L, doc_text(d, id));
		}
		else if (n->type == NODE_ELEM && L->m && css_boxes
			&& (last = float_run(L, id)) != 0)
			id = last;		/* (floats: laid out as rows) */
		else if (n->type == NODE_ELEM)
			descend = enter(L, id, depth);
		if (L->stop)
			break;
		if (descend && L->fg_pending == id) {
			L->fg_pending = 0;
			if (fg_items(L, id, depth + 1)) {
				leave(L, id, depth);
				descend = 0;
			}
		}
		if (descend) {
			/* (the flat tree: a shadow root's content for its host's,
			 * a slot's for what is put in it, doc.h) */
			nodeid k = doc_flat_first(d, id);

			if (k) {
				depth++;
				id = k;
				continue;
			}
		}
		if (descend)
			leave(L, id, depth);
		while (id && !doc_flat_next(d, id)) {
			id = doc_flat_parent(d, id);
			if (id == root || id <= 1) {
				id = 0;
				break;
			}
			depth--;
			leave(L, id, depth);
		}
		if (id)
			id = doc_flat_next(d, id);
	}
}

/* --- tables as grids --------------------------------------------------- */

/*
 * A table of data is laid out as a grid, its columns side by side; one
 * that frames a page (a sidebar beside the content, a table inside a
 * cell, big cells) stays linear, a row a line, as it reads better on a
 * narrow screen. Each cell is laid out on its own, as a block, into a
 * page of its own: once as wide as the table may be, which gives its
 * widest line and (from its words) its narrowest, then, if its column is
 * narrower, again at that width. The rows are then put together a line
 * at a time, each cell's line at its column; between columns, spaces on
 * a terminal, a spacer of the exact width with proportional fonts.
 */
#define GRID_MAX_COLS	32
#define GRID_MAX_CELLS	2048
#define GRID_CELL_TEXT	800		/* a cell with more text frames a page */
#define GRID_CELL_LINES	20		/* ... or more lines, or a table */
/* A table framing a page (a column of links beside the news, say) is laid
 * out as a grid only where there is room for it: at least FRAME_MIN_EM
 * wide (em: a terminal's column, or a "0" in a window), with its main
 * text at least FRAME_COL_EM and the other columns FRAME_SIDE_EM (or as
 * wide as they need). Narrower, its cells go one after another. */
#define FRAME_MIN_EM	96
#define FRAME_COL_EM	40
#define FRAME_SIDE_EM	12
#define FRAME_WORD_EM	30		/* a longer word (a URL) is broken there */
#define FRAME_MEASURE	40		/* lines a framing cell is measured by */
#ifdef MANX_BIG
#define GRID_DEPTH	10		/* grids in grids' cells, so deep */
#define FLOAT_DEPTH	16		/* floats in layers' or floats' pages */
#else
#define GRID_DEPTH	3
#define FLOAT_DEPTH	6
#endif

struct gcell {
	nodeid node;
	int r, c, rs, cs;		/* its row and column, and spans */
	int minw, maxw;
	int minw_cap;			/* minw, words no wider than FRAME_WORD_EM */
	int rule;			/* an <hr> in it: laid again at its width */
	int aligned;			/* lines to centre or put right: laid again */
	int at_width;			/* laid at its width (lines centred as asked) */
	int laid_w;			/* the width pg was laid out at */
	int frame;			/* it frames a page (see FRAME_MIN_EM) */
	int measure;			/* laid out to measure: right floats go
					 * left (their width is what counts) */
	int sizing;			/* laid out for its column's width */
	int pct_wide;			/* ... a table width="50%" in it then:
					 * laid again at the column's width */
	int whole;			/* a flex or grid item: the node itself
					 * (entered and left), not a cell's
					 * content; a run of text as it is */
	struct page pg;
	int *lmap;			/* its links' numbers in the page, -1 */
	unsigned long bg;		/* its background (or its row's), LBOX_NONE */
	unsigned short bgi;		/* ... its picture (lbox.bgi), 0 */
	unsigned long box_i;		/* its page's boxes taken into the grid's */
};

struct grid {
	struct gcell *cell;
	int ncells, nrows, ncols;
	short *slot;			/* nrows x ncols: the cell there, -1 */
	int w[GRID_MAX_COLS], x[GRID_MAX_COLS];
	int *row_h, *row_at;		/* each row's lines, and its first */
	int frame;			/* a cell frames a page */
};

/* is element id not shown at all (hidden, display:none, a sheet)? */
static int el_hidden(struct lay *L, nodeid id)
{
	struct eattr ea;
	struct style s;

	scan_attrs(L->d, id, &ea);
	if (L->d->nodes[id].tag == TAG_DIALOG)
		ea.hidden = doc_hidden(L->d, id);
	style_for(L->d->nodes[id].tag, ea.hidden, ea.style, ea.id, &s);
	if (s.display != D_NONE && L->d->sheet
		&& (css_display(L->d->sheet, L->d, id, ea.id, ea.cls, L->vw) & CSS_HIDDEN)
		&& !css_inline_shows(ea.style))
		s.display = D_NONE;
	return s.display == D_NONE;
}

/* the text bytes in the subtree of id; *table: 1 if a table is in it */
static long subtree_text(const struct doc *d, nodeid id, int *table)
{
	nodeid n = doc_flat_first(d, id), k;
	long total = 0;

	while (n) {
		const struct node *nd = &d->nodes[n];

		if (nd->type == NODE_TEXT)
			total += (long)strlen(doc_text(d, n));
		else if (nd->type == NODE_ELEM && nd->tag == TAG_TABLE)
			*table = 1;
		if (nd->type == NODE_ELEM && (k = doc_flat_first(d, n)) != 0) {
			n = k;
			continue;
		}
		while (n && !doc_flat_next(d, n)) {
			n = doc_flat_parent(d, n);
			if (n == id)
				return total;
		}
		if (n)
			n = doc_flat_next(d, n);
	}
	return total;
}

static int attr_num(const struct doc *d, nodeid id, int attr, int lo, int hi)
{
	const char *v = doc_attr(d, id, attr);
	long n = 0;

	if (v == NULL)
		return lo;
	while (*v == ' ')
		v++;
	while (*v >= '0' && *v <= '9' && n < 100000)
		n = n * 10 + (*v++ - '0');
	return n < lo ? lo : n > hi ? hi : (int)n;
}

static void grid_free(struct grid *g);

/* room in *taken (rows of GRID_MAX_COLS: the cell there, -1) for need rows */
static int grow_taken(short **taken, int *rows_cap, int need)
{
	int nc, k;
	short *q;

	if (need <= *rows_cap)
		return 0;
	nc = need * 2 + 16;
	if ((q = xrealloc(*taken, (size_t)nc * GRID_MAX_COLS * sizeof *q)) == NULL)
		return -1;
	for (k = *rows_cap * GRID_MAX_COLS; k < nc * GRID_MAX_COLS; k++)
		q[k] = -1;
	*taken = q;
	*rows_cap = nc;
	return 0;
}

/* is there room here for a table framing a page (avail: its width)? */
static int frame_room(const struct lay *L, int avail)
{
	return avail >= FRAME_MIN_EM * L->em;
}

/* the table's cells, where they sit: 0, or -1 when it isn't a grid (avail:
 * the width it would have) */
/* does table id have a look of its own: a border, or a background on it,
 * a row or a cell (not those of a table inside)? In fonts such a table is
 * a grid even of one column: its box is drawn */
static int decorated(const struct doc *d, nodeid id)
{
	const char *b = doc_attr(d, id, ATTR_BORDER);
	nodeid n;

	if (b && (*b == '\0' || (*b >= '1' && *b <= '9')))
		return 1;
	for (n = id; n; ) {
		const struct node *nd = &d->nodes[n];

		if (nd->type == NODE_ELEM && (doc_attr(d, n, ATTR_BGCOLOR)
			|| (doc_attr(d, n, ATTR_STYLE)
			&& strstr(doc_attr(d, n, ATTR_STYLE), "background"))))
			return 1;
		/* on through the table, not into a table inside it */
		if (doc_flat_first(d, n) && (n == id || nd->tag != TAG_TABLE))
			n = doc_flat_first(d, n);
		else {
			while (n != id && !doc_flat_next(d, n))
				n = doc_flat_parent(d, n);
			if (n == id)
				break;
			n = doc_flat_next(d, n);
		}
	}
	return 0;
}

static int grid_build(struct lay *L, nodeid table, struct grid *g, int avail)
{
	const struct doc *d = L->d;
	nodeid kids[256];
	int nkids = 0, i, r = 0, cap = 0, rows_cap = 0;
	nodeid n;
	short *taken = NULL;		/* rows x GRID_MAX_COLS while placing */

	memset(g, 0, sizeof *g);
	/* the rows: the table's own, and those of its sections */
	for (n = doc_flat_first(d, table); n && nkids < 256; n = doc_flat_next(d, n)) {
		const struct node *nd = &d->nodes[n];

		if (nd->type != NODE_ELEM)
			continue;
		if (nd->tag == TAG_THEAD || nd->tag == TAG_TBODY || nd->tag == TAG_TFOOT) {
			nodeid m;

			if (el_hidden(L, n))
				continue;
			for (m = doc_flat_first(d, n); m && nkids < 256; m = doc_flat_next(d, m))
				if (d->nodes[m].type == NODE_ELEM && d->nodes[m].tag == TAG_TR)
					kids[nkids++] = m;
		} else if (nd->tag == TAG_TR)
			kids[nkids++] = n;
	}
	if (nkids == 256 && n)
		return -1;			/* (a long table: as it was) */
	for (i = 0; i < nkids; i++) {
		nodeid tr = kids[i], c;
		int col = 0;

		if (el_hidden(L, tr))
			continue;
		if (grow_taken(&taken, &rows_cap, r + 1) < 0)
			goto linear;
		for (c = doc_flat_first(d, tr); c; c = doc_flat_next(d, c)) {
			const struct node *cd = &d->nodes[c];
			struct gcell *gc;
			int rs, cs, k, j, nested = 0, frame = 0;
			long text;

			if (cd->type != NODE_ELEM || (cd->tag != TAG_TD && cd->tag != TAG_TH))
				continue;
			if (el_hidden(L, c))
				continue;
			/* a cell framing a page: a grid only where there is room
			 * (a box round a little table - a sidebar's - is drawn
			 * anywhere) */
			if ((text = subtree_text(d, c, &nested)) > GRID_CELL_TEXT || nested) {
				if (frame_room(L, avail))
					frame = 1;
				else if (text > GRID_CELL_TEXT || L->m == NULL
					|| !decorated(d, table))
					goto linear;
			}
			cs = attr_num(d, c, ATTR_COLSPAN, 1, GRID_MAX_COLS);
			rs = attr_num(d, c, ATTR_ROWSPAN, 1, 64);
			if (grow_taken(&taken, &rows_cap, r + rs) < 0)
				goto linear;
			/* the next column free in this row (rows above may
			 * reach down into it) */
			while (col < GRID_MAX_COLS && taken[r * GRID_MAX_COLS + col] >= 0)
				col++;
			if (col + cs > GRID_MAX_COLS)
				goto linear;
			if (g->ncells == GRID_MAX_CELLS)
				goto linear;
			if (g->ncells == cap) {
				int nc = cap ? cap * 2 : 32;
				struct gcell *q = xrealloc(g->cell, (size_t)nc * sizeof *q);

				if (q == NULL)
					goto linear;
				g->cell = q;
				cap = nc;
			}
			gc = &g->cell[g->ncells];
			memset(gc, 0, sizeof *gc);
			gc->node = c;
			gc->frame = frame;
			if (frame)
				g->frame = 1;
			gc->r = r;
			gc->c = col;
			gc->rs = rs;
			gc->cs = cs;
			for (k = r; k < r + rs; k++)
				for (j = col; j < col + cs; j++)
					taken[k * GRID_MAX_COLS + j] = (short)g->ncells;
			g->ncells++;
			col += cs;
			if (col > g->ncols)
				g->ncols = col;
		}
		r++;
	}
	g->nrows = r;
	for (i = 0; i < g->ncells; i++)	/* (a rowspan past the last row) */
		if (g->cell[i].r + g->cell[i].rs > g->nrows)
			g->cell[i].rs = g->nrows - g->cell[i].r;
	if ((g->ncols < 2 && !(g->ncols == 1 && L->m && decorated(L->d, table)))
		|| g->nrows == 0)
		goto linear;
	g->slot = xmalloc((size_t)g->nrows * (size_t)g->ncols * sizeof *g->slot);
	g->row_h = xmalloc((size_t)g->nrows * sizeof *g->row_h);
	g->row_at = xmalloc(((size_t)g->nrows + 1) * sizeof *g->row_at);
	if (!g->slot || !g->row_h || !g->row_at)
		goto linear;
	for (r = 0; r < g->nrows; r++)
		for (i = 0; i < g->ncols; i++)
			g->slot[r * g->ncols + i] = taken[r * GRID_MAX_COLS + i];
	xfree(taken);
	return 0;
linear:
	xfree(taken);
	grid_free(g);
	return -1;
}

static void grid_free(struct grid *g)
{
	int i;

	for (i = 0; i < g->ncells; i++) {
		layout_free(&g->cell[i].pg);
		xfree(g->cell[i].lmap);
	}
	xfree(g->cell);
	xfree(g->slot);
	xfree(g->row_h);
	xfree(g->row_at);
	memset(g, 0, sizeof *g);
}

/* how wide n bytes of page tp are in a span's look */
static int seg_w(const struct lay *L, const struct page *tp, int attr, int face,
	const char *s, int n)
{
	int w = 0;

	if (face & LF_IMAGE)
		return layout_images_w(tp, s, n);
	if (L->m)
		return L->m->width(L->m->ctx, attr, face, s, n);
	if (tp->cs != TCS_UTF8)
		return n;
	{
		const char *e = s + n;

		while (s < e) {
			if ((unsigned char)*s < 0x80) {
				s++;
				w++;
			} else
				w += ucs_width(utf8_get(&s));
		}
	}
	return w;
}

/* are n bytes at s of a run of face LF_IMAGE only spacers (no picture)? */
static int only_spacers(const struct page *tp, const char *s, int n)
{
	for (; n >= LAYOUT_IMG_BYTES; s += LAYOUT_IMG_BYTES, n -= LAYOUT_IMG_BYTES)
		if (layout_image(tp, s) >= 0)
			return 0;
	return 1;
}

/* how narrow the pictures n bytes at s stand for may be laid out: those a %
 * of the width as nothing */
static int images_min_w(const struct page *p, const char *s, int n)
{
	int w = layout_images_w(p, s, n);

	for (; n >= LAYOUT_IMG_BYTES; s += LAYOUT_IMG_BYTES, n -= LAYOUT_IMG_BYTES) {
		long k = layout_image(p, s);

		if (k >= 0 && p->images[k].soft)
			w -= p->images[k].w;
	}
	return w;
}

/*
 * Line ln of page tp: its width (indent included) into *w, and its widest
 * piece that can't be broken (a word, a field, a picture) into *word.
 */
static void line_widths(const struct lay *L, const struct page *tp, unsigned long ln,
	int *w, int *word)
{
	const struct lline *l = &tp->lines[ln];
	unsigned long off = l->off, end = l->off + l->len, s = l->span;
	int run = 0, reach = 0;

	*w = l->len ? l->indent : 0;	/* (an empty line: nothing to show) */
	*word = 0;
	while (off < end) {
		unsigned long next = end, a;
		const struct lspan *sp;

		s = layout_span_at(tp, s, off);
		sp = &tp->spans[s];
		if (s + 1 < tp->nspans && tp->spans[s + 1].off < end)
			next = tp->spans[s + 1].off;
		if (sp->attr & SA_RULE) {	/* (as wide as it is let be) */
			off = next;
			continue;
		}
		*w += seg_w(L, tp, sp->attr, sp->face | sp->family << 8, tp->text + off, (int)(next - off));
		/* (where content ends: not a spacer to where text would go) */
		if (*w > reach && !((sp->face & LF_IMAGE)
			&& only_spacers(tp, tp->text + off, (int)(next - off))))
			reach = *w;
		if ((sp->face & LF_IMAGE) && only_spacers(tp, tp->text + off, (int)(next - off))) {
			/* a spacer (to a float's, an item's, a cell's place): the
			 * word before it ends, the next is on its own */
			if (l->indent + run > *word)
				*word = l->indent + run;
			run = 0;
		} else if (sp->face & LF_IMAGE)
			run += images_min_w(tp, tp->text + off, (int)(next - off));
		else if (sp->attr & SA_FIELD)
			run += seg_w(L, tp, sp->attr, sp->face | sp->family << 8, tp->text + off,
				(int)(next - off));
		else
			for (a = off; a < next; ) {
				unsigned long b = a;

				while (b < next && tp->text[b] != ' ')
					b++;
				run += seg_w(L, tp, sp->attr, sp->face | sp->family << 8, tp->text + a, (int)(b - a));
				if (b < next) {	/* a space: the word ends */
					if (l->indent + run > *word)
						*word = l->indent + run;
					run = 0;
					b++;
				}
				a = b;
			}
		off = next;
	}
	if (l->indent + run > *word)
		*word = l->indent + run;
	*w = reach;			/* (back from a float's line, too) */
}

/* does a box of page p sit on line ln (or begin there)? */
static int line_has_box(const struct page *p, unsigned long ln)
{
	unsigned long i;

	for (i = p->nboxes; i-- > 0; )
		if (p->boxes[i].line == ln && (p->boxes[i].h > 0 || p->boxes[i].bg != LBOX_NONE))
			return 1;
	return 0;
}

/* lay cell gc out into its page, width wide, as a block's content, with
 * S (a struct lay of the grid's, reused for each cell); max_lines: stop
 * there (0: all of it); pad: NULL, or the page is a layer (positioned
 * elements in it are its layers), its content this far inside its
 * padding box (top, right, bottom, left) */
static int lay_cell(struct lay *L, struct lay *S, struct gcell *gc, int width,
	unsigned long max_lines, int at_width, const int *pad)
{
	struct page *pg = &gc->pg;
	size_t have = used(L->p), room = L->p->byte_cap > have ? L->p->byte_cap - have : 0;
	struct style s;

	layout_free(pg);
	pg->min_w = 0;
	pg->d = L->d;
	pg->width = width;
	pg->cs = L->p->cs;
	pg->byte_cap = room;
	pg->main_line = -1;
	pg->content_line = -1;
	gc->laid_w = width;
	gc->at_width = at_width;
	gc->aligned = 0;
	if (room < 4096)
		return -1;
	/* (all but the saved-state stack, written before it's read: on a
	 * 68030 clearing it for every cell costs) */
	memset(S, 0, offsetof(struct lay, st));
	S->small = 1;
	S->gdepth = L->gdepth + 1;
	S->layers_ok = pad != NULL;
	S->measure = gc->measure;
	S->sizing = gc->sizing || L->sizing;
	S->cb_top = -1;
	S->max_lines = max_lines;
	S->at_width = at_width;
	S->p = pg;
	S->root = L->root;
	S->d = L->d;
	S->fs = L->fs;
	S->m = L->m;
	S->em = L->em;
	S->fsz = L->fsz;
	S->cfsz = L->cfsz;
	S->lh = L->lh;
	S->width = width;
	S->base_w = width;
	S->vw = L->vw;
	S->face = L->face;
	S->family = L->family;
	S->nomarker = L->nomarker;
	S->heading_line = -1;
	style_of(L->d, gc->node, &s);	/* (a <th>: bold) */
	S->attr = L->attr | s.attr;
	/* (a float's own look: a heading's face, italics...; in fonts a
	 * heading is its size, not an underline) */
	S->face |= s.face & (LF_MONO | LF_ITALIC);
	/* (quirks-style, as the pages this matters for are: a table doesn't
	 * take the alignment around it - a cell's is its own, or its row's) */
	S->align = 0;
	S->nowrap = L->nowrap;
	if (L->fg && L->p->palette)
		S->fg = page_color(pg, L->p->palette[L->fg - 1]);
	if (gc->whole) {
		/* a flex or grid item: the node itself, as it would be in the
		 * flow (its box drawn around this page by the caller), a run of
		 * text as it is */
		S->align = L->align;
		S->link = L->link;
		S->nobox = gc->node;
		set_strut(S);
		set_span(S);
		if (L->d->nodes[gc->node].type == NODE_TEXT)
			put_text(S, doc_text(L->d, gc->node));
		else if (enter(S, gc->node, 0)) {
			walk(S, gc->node, 1);
			leave(S, gc->node, 0);
		}
		end_line(S);
		float_flush(S);
		/* (no blank lines at its end: a line of boxes only, a run of
		 * floats or of items, is not blank) */
		while (pg->nlines && pg->lines[pg->nlines - 1].len == 0
			&& !(pg->heights && pg->heights[pg->nlines - 1].ascent == 0)
			&& !line_has_box(pg, pg->nlines - 1))
			pg->nlines--;
		xfree(S->pend);
		S->pend = NULL;
		S->npend = S->pend_cap = 0;
		gc->aligned = S->aligned;
		gc->pct_wide = S->pct_wide;
		return pg->truncated ? -1 : 0;
	}
	{
		/* the cell's own look: its sheet, style="", align= (or its row's) */
		struct css_text ct;
		const char *st = doc_attr(L->d, gc->node, ATTR_STYLE);
		const char *al = doc_attr(L->d, gc->node, ATTR_ALIGN);
		nodeid row = L->d->nodes[gc->node].parent;

		memset(&ct, 0, sizeof ct);
		if (L->d->sheet)
			css_style(L->d->sheet, L->d, gc->node, doc_attr(L->d, gc->node, ATTR_ID),
				doc_attr(L->d, gc->node, ATTR_CLASS), L->vw, &ct);
		if (st)
			css_inline_text(L->d->sheet, st, &ct);
		s.display = D_BLOCK;		/* (its lines are its own) */
		if (L->m && (s.face & LF_HMASK)) {
			/* a heading's size, unless the sheet says one (an em
			 * of its own is of the size around it) */
			static const short hsz[4] = { 120, 180, 140, 120 };

			S->face = (S->face & ~LF_HMASK) | (s.face & LF_HMASK);
			if (ct.fsize.u == CSS_U_NONE) {
				S->fsz = hsz[s.face & LF_HMASK];
				S->cfsz = S->fsz * 4 / 3;
			}
		}
		if (al == NULL && row && L->d->nodes[row].tag == TAG_TR)
			al = doc_attr(L->d, row, ATTR_ALIGN);
		font_look(S, 0, &ct);
		text_look(S, L->d->nodes[gc->node].tag, &s, &ct, al);
	}
	set_strut(S);
	set_span(S);
	if (doc_attr(L->d, gc->node, ATTR_ID))
		add_anchor(S, gc->node, here_line(S));	/* (the cell's own id) */
	if (css_boxes && L->d->nodes[gc->node].type == NODE_ELEM) {
		/* (a float, a layer that is a flex container or grid: its
		 * items, as walk has them) */
		struct css_box cb;
		struct eattr ea;

		scan_attrs(L->d, gc->node, &ea);
		if (el_box(S, gc->node, &ea, &cb) && (cb.set & CSS_B_DISP)
			&& (cb.disp == CSS_DI_FLEX || cb.disp == CSS_DI_INLINE_FLEX
			|| cb.disp == CSS_DI_GRID || cb.disp == CSS_DI_INLINE_GRID))
			S->fg_pending = gc->node;
	}
	if (pad && L->d->nodes[gc->node].type == NODE_ELEM) {
		/* (a layer that is itself a link) */
		if (L->d->nodes[gc->node].tag == TAG_BUTTON && !S->link)
			field_begin(S, gc->node);
		else
			el_link(S, gc->node, doc_attr(L->d, gc->node, ATTR_HREF));
		set_span(S);
	}
	walk(S, gc->node, 0);
	end_line(S);
	float_flush(S);
	/* (no blank lines at its end; a box's spacer stays: its height is
	 * the box's, and its ascent 0. A layer keeps all: as a block of its
	 * own, it's as tall as its floats' rows too) */
	while (!pad && pg->nlines && pg->lines[pg->nlines - 1].len == 0
		&& !(pg->heights && pg->heights[pg->nlines - 1].ascent == 0)
		&& !line_has_box(pg, pg->nlines - 1))
		pg->nlines--;
	if (pad) {
		/* (absolute ones in it: by its padding box) */
		struct cbox c;

		c.line = 0;
		c.dy = -pad[0];
		c.x = -pad[3];
		c.w = width + pad[1] + pad[3];
		c.h = lines_h(S, 0) + pad[0] + pad[2];
		emit_pend(S, -2, &c);
	}
	xfree(S->pend);
	S->pend = NULL;
	S->npend = S->pend_cap = 0;
	gc->aligned = S->aligned;
	gc->pct_wide = S->pct_wide;
	if (S->pct_wide && L->sizing)
		L->pct_wide = 1;
	return pg->truncated ? -1 : 0;
}

/* the columns' share of extra units beyond their widths w: those a cell
 * gives a % width, in proportion to it; else the auto ones (fixed 0) in
 * proportion to theirs; else all of them */
static void grid_spread(struct grid *g, const int *fixed, const int *pct, int extra)
{
	long sum = 0;
	int c, n = 0, auto_ = 0, some_pct = 0, left = extra, last = -1;

	for (c = 0; c < g->ncols; c++) {
		if (pct[c])
			some_pct = 1;
		if (!fixed[c])
			auto_ = 1;
	}
#define SPREAD_TO(c) (some_pct ? pct[c] > 0 : !auto_ || !fixed[c])
	for (c = 0; c < g->ncols; c++)
		if (SPREAD_TO(c)) {
			sum += some_pct ? pct[c] : g->w[c];
			n++;
		}
	for (c = 0; c < g->ncols; c++) {
		int k;

		if (!SPREAD_TO(c))
			continue;
		k = sum > 0 ? (int)((long)extra * (some_pct ? pct[c] : g->w[c]) / sum)
			: extra / n;
		g->w[c] += k;
		left -= k;
		if (sum == 0 || g->w[c] > 0 || some_pct)
			last = c;
	}
#undef SPREAD_TO
	if (last >= 0)
		g->w[last] += left;	/* (what rounding left) */
}

/* the cells' widths, the columns' (or -1: they don't fit); want: the
 * columns' and their gaps' width the table's width= asks (0: as wide as
 * they would be) */
static int grid_widths(struct lay *L, struct lay *S, struct grid *g, int avail, int gap,
	int want)
{
	int cmin[GRID_MAX_COLS], cmax[GRID_MAX_COLS], fixed[GRID_MAX_COLS];
	int pct[GRID_MAX_COLS], i, c, rc, smin = 0, smax = 0;

	for (c = 0; c < g->ncols; c++)
		cmin[c] = cmax[c] = fixed[c] = pct[c] = 0;
	/* single columns first, then what spans need beyond them */
	for (i = 0; i < g->ncells; i++) {
		struct gcell *gc = &g->cell[i];
		unsigned long ln;

		/* (a cell framing a page is measured by its first lines: the
		 * widest is all of avail, the longest word no wider than
		 * FRAME_WORD_EM; laying all of it out twice costs a 68030) */
		gc->sizing = 1;
		rc = lay_cell(L, S, gc, avail, gc->frame ? FRAME_MEASURE : 0, 0, NULL);
		gc->sizing = 0;
		if (rc < 0)
			return -1;
		if (gc->pg.nlines > GRID_CELL_LINES) {
			if (!frame_room(L, avail))
				return -1;	/* (a page's frame, no room for it) */
			gc->frame = g->frame = 1;
		}
		gc->minw = gc->maxw = gc->minw_cap = gc->rule = 0;
		for (ln = 0; ln < gc->pg.nspans; ln++)
			if (gc->pg.spans[ln].attr & SA_RULE)
				gc->rule = 1;
		if (gc->pg.need_w > gc->maxw)
			gc->maxw = gc->pg.need_w;
		if (gc->pg.min_w > gc->maxw)
			gc->maxw = gc->pg.min_w;
		for (ln = 0; ln < gc->pg.nlines; ln++) {
			int w, word;

			line_widths(L, &gc->pg, ln, &w, &word);
			if (w > gc->maxw)
				gc->maxw = w;
			if (word > gc->minw)
				gc->minw = word;
			if (word > FRAME_WORD_EM * L->em)
				word = FRAME_WORD_EM * L->em;
			if (word > gc->minw_cap)
				gc->minw_cap = word;
		}
		if (gc->pg.min_w > gc->minw)
			gc->minw = gc->pg.min_w;
		if (gc->pg.min_w > gc->minw_cap)
			gc->minw_cap = gc->pg.min_w;
	}
	/* (a page's frame breaks its longest words rather than not fit:
	 * the layout breaks a word longer than its line) */
	for (i = 0; i < g->ncells; i++) {
		struct gcell *gc = &g->cell[i];

		if (g->frame)
			gc->minw = gc->minw_cap;
		if (gc->cs == 1) {
			const char *wv = doc_attr(L->d, gc->node, ATTR_WIDTH);
			int cw = 0;

			if (gc->minw > cmin[gc->c])
				cmin[gc->c] = gc->minw;
			if (gc->maxw > cmax[gc->c])
				cmax[gc->c] = gc->maxw;
			/* its width=: units; a % is a share of what the
			 * table's width= leaves */
			if (wv && strchr(wv, '%')) {
				int k = (int)dim(L, wv, 1000);

				if (k > pct[gc->c])
					pct[gc->c] = k;
			} else if (wv)
				cw = (int)dim(L, wv, 0);
			if (cw > avail)
				cw = avail;
			if (cw > fixed[gc->c])
				fixed[gc->c] = cw;
		}
	}
	/* a column a cell says the width of: that wide, if its words fit */
	for (c = 0; c < g->ncols; c++)
		if (fixed[c])
			cmax[c] = fixed[c] > cmin[c] ? fixed[c] : cmin[c];
	for (i = 0; i < g->ncells; i++) {
		struct gcell *gc = &g->cell[i];
		int have_min = (gc->cs - 1) * gap, have_max = have_min, extra;

		if (gc->cs == 1)
			continue;
		for (c = gc->c; c < gc->c + gc->cs; c++) {
			have_min += cmin[c];
			have_max += cmax[c];
		}
		if ((extra = gc->minw - have_min) > 0)
			for (c = gc->c; c < gc->c + gc->cs; c++)
				cmin[c] += extra / gc->cs + (c - gc->c < extra % gc->cs);
		if ((extra = gc->maxw - have_max) > 0)
			for (c = gc->c; c < gc->c + gc->cs; c++)
				cmax[c] += extra / gc->cs + (c - gc->c < extra % gc->cs);
	}
	for (c = 0; c < g->ncols; c++) {
		if (cmax[c] < cmin[c])
			cmax[c] = cmin[c];
		smin += cmin[c];
		smax += cmax[c];
	}
	avail -= (g->ncols - 1) * gap;
	if (smin > avail)
		return -1;
	/* all at their widest if they fit; else each its narrowest and a
	 * share of what is left, as much as it would take more */
	for (c = 0; c < g->ncols; c++)
		g->w[c] = smax <= avail ? cmax[c] : cmin[c] + (smax > smin ?
			(int)((long)(cmax[c] - cmin[c]) * (avail - smin) / (smax - smin)) : 0);
	/* a page's frame: its narrow columns (a sidebar of links, gutters) at
	 * their widest, the others sharing the rest so */
	if (g->frame && smax > avail) {
		int side = FRAME_SIDE_EM * L->em, fix = 0, rmin = 0, rmax = 0;

		for (c = 0; c < g->ncols; c++)
			if (cmax[c] <= side)
				fix += cmax[c];
			else {
				rmin += cmin[c];
				rmax += cmax[c];
			}
		if (rmax > rmin && fix + rmin <= avail)
			for (c = 0; c < g->ncols; c++)
				g->w[c] = cmax[c] <= side ? cmax[c] : cmin[c]
					+ (int)((long)(cmax[c] - cmin[c])
					* (avail - fix - rmin) / (rmax - rmin));
	}
	/* as wide as the table's width= says: the rest to the columns */
	if (want > 0) {
		int sum = 0, ngap = 0, psum = 0, room, np_min = 0, np_max = 0, pw;

		if (want > avail + (g->ncols - 1) * gap)
			want = avail + (g->ncols - 1) * gap;
		for (c = 0; c < g->ncols; c++) {
			sum += g->w[c];
			ngap += c > 0 && g->w[c - 1] > 0;
			psum += pct[c];
			if (!pct[c]) {
				np_min += cmin[c];
				np_max += cmax[c];
			}
		}
		room = want - ngap * gap;
		if (psum && room > smin) {
			/* columns with a %, theirs first (as browsers): the
			 * others as wide as they would be in what is left,
			 * down to their narrowest */
			if (psum > 1000)
				psum = 1000;
			pw = (int)((long)room * psum / 1000);
			if (pw > room - np_min)
				pw = room - np_min;
			for (c = 0; c < g->ncols; c++)
				if (!pct[c])
					g->w[c] = np_max <= room - pw ? cmax[c] : cmin[c]
						+ (np_max > np_min ? (int)((long)(cmax[c]
						- cmin[c]) * (room - pw - np_min)
						/ (np_max - np_min)) : 0);
			for (c = 0, sum = 0; c < g->ncols; c++)
				if (pct[c])
					g->w[c] = cmin[c];
				else
					sum += g->w[c];
			for (c = 0; c < g->ncols; c++)
				sum += pct[c] ? g->w[c] : 0;
		}
		if (room > sum)
			grid_spread(g, fixed, pct, room - sum);
	}
	for (c = 0; c < g->ncols; c++)
		g->x[c] = c ? g->x[c - 1] + g->w[c - 1]
			+ (g->w[c - 1] ? gap : 0) : 0;	/* (none after nothing) */
	/* a page's frame only if it reads well: the framing cell wanting
	 * the most room (the page's main text, beside its sidebars) wide
	 * enough or as wide as it would be, no column squeezed */
	if (g->frame) {
		const struct gcell *main = NULL;
		int w;

		for (i = 0; i < g->ncells; i++)
			if (g->cell[i].frame && (!main || g->cell[i].maxw > main->maxw))
				main = &g->cell[i];
		w = g->x[main->c + main->cs - 1] + g->w[main->c + main->cs - 1]
			- g->x[main->c];
		if (w < FRAME_COL_EM * L->em && w < main->maxw)
			return -1;
		for (c = 0; c < g->ncols; c++)	/* (wider ones than the side's) */
			if (g->w[c] < FRAME_SIDE_EM * L->em && cmax[c] > FRAME_SIDE_EM * L->em)
				return -1;
	}
	return 0;
}

/* the gap up to x: spaces, or with proportional fonts a spacer that wide */
static void pad_to(struct lay *L, int x)
{
	int n = x - L->col;

	if (n <= 0)
		return;
	L->attr = 0;
	L->link = 0;
	L->fg = 0;
	L->asc = 0;
	if (L->m) {
		char b[LAYOUT_IMG_BYTES];

		L->face = LF_IMAGE;
		set_span(L);
		b[0] = '\002';
		b[1] = (char)(2 + n / 900 % 30);
		b[2] = (char)(2 + n / 30 % 30);
		b[3] = (char)(2 + n % 30);
		put_bytes(L, b, sizeof b);
	} else {
		static const char sp[] = "                ";

		L->face = 0;
		set_span(L);
		while (n > 0) {
			int k = n > 16 ? 16 : n;

			put_bytes(L, sp, (size_t)k);
			n -= k;
		}
	}
	L->col = x;
}

/* to x on the open line, forward or back (with metrics: a spacer that
 * goes back, so that a float's line and the text beside it share a line) */
static void go_to(struct lay *L, int x)
{
	int n = L->col - x;
	int a = L->attr, f = L->face, fg = L->fg;
	unsigned short link = L->link;

	if (n <= 0 || L->m == NULL) {
		pad_to(L, x);
	} else {
		char b[LAYOUT_IMG_BYTES];

		L->attr = 0;
		L->link = 0;
		L->fg = 0;
		L->asc = 0;
		L->face = LF_IMAGE;
		set_span(L);
		b[0] = '\003';
		b[1] = (char)(2 + n / 900 % 30);
		b[2] = (char)(2 + n / 30 % 30);
		b[3] = (char)(2 + n % 30);
		put_bytes(L, b, sizeof b);
		L->col = x;
	}
	L->attr = a;
	L->face = f;
	L->fg = fg;
	L->link = link;
	set_span(L);
}

/* line ln of cell gc's page onto the open line; dy >= 0 (with metrics):
 * the line's top is that far below the open line's (a band of a grid),
 * so its text keeps its own baseline; ondark: on a dark background */
static void put_cell_line(struct lay *L, struct gcell *gc, unsigned long ln,
	long dy, int ondark)
{
	const struct page *tp = &gc->pg;
	const struct lline *l = &tp->lines[ln];
	unsigned long off = l->off, end = l->off + l->len, s = l->span;
	struct page *p = L->p;

	while (off < end && !L->stop) {
		unsigned long next = end;
		const struct lspan *sp;
		int w;

		s = layout_span_at(tp, s, off);
		sp = &tp->spans[s];
		if (s + 1 < tp->nspans && tp->spans[s + 1].off < end)
			next = tp->spans[s + 1].off;
		w = seg_w(L, tp, sp->attr, sp->face | sp->family << 8, tp->text + off, (int)(next - off));
		L->attr = sp->attr | (ondark ? SA_ONDARK : 0);
		L->face = sp->face;
		L->family = sp->family;
		L->asc = 0;
		if (dy >= 0 && L->m && tp->heights) {
			long a = dy + (sp->asc ? sp->asc : tp->heights[ln].ascent);

			L->asc = (unsigned short)(a > 0xFFFF ? 0xFFFF : a);
		}
		L->fg = sp->color && tp->palette ? page_color(p, tp->palette[sp->color - 1]) : 0;
		L->link = 0;
		if (sp->link && gc->lmap) {
			int k = sp->link - 1;

			if (gc->lmap[k] < 0 && GROW(L, links, links_cap, p->nlinks + 1, 64) == 0) {
				struct llink *nk = &p->links[p->nlinks];

				*nk = tp->links[k];
				nk->line = p->nlines;
				nk->col = (unsigned short)L->col;
				gc->lmap[k] = (int)p->nlinks++;
			}
			if (gc->lmap[k] >= 0)
				L->link = (unsigned short)(gc->lmap[k] + 1);
		}
		set_span(L);
		if (sp->face & LF_IMAGE) {
			/* pictures get their number in the page; spacers as
			 * they are */
			unsigned long a;

			for (a = off; a + LAYOUT_IMG_BYTES <= next; a += LAYOUT_IMG_BYTES) {
				char b[LAYOUT_IMG_BYTES];
				long k = layout_image(tp, tp->text + a);

				memcpy(b, tp->text + a, sizeof b);
				if (k >= 0) {
					unsigned long ni;

					if (p->nimages >= LAYOUT_MAX_IMAGES
						|| GROW(L, images, images_cap, p->nimages + 1, 16) < 0)
						continue;
					ni = p->nimages++;
					p->images[ni] = tp->images[k];
					p->images[ni].line = p->nlines;
					b[1] = (char)(2 + ni / 900);
					b[2] = (char)(2 + ni / 30 % 30);
					b[3] = (char)(2 + ni % 30);
				}
				put_bytes(L, b, sizeof b);
			}
		} else
			put_bytes(L, tp->text + off, (size_t)(next - off));
		L->col += w;
		off = next;
	}
	L->asc = 0;
}

/* --- grids in fonts: bands across them, boxes under them ------------------ */

/* a table's look, with metrics only (a terminal shows none of it) */
struct gdecor {
	int border;			/* the table's border's width, 0: none */
	int spacing, padding;		/* cellspacing=, cellpadding= */
	int hin;			/* a cell's box reaches this far beside its text */
	int margin;			/* the cells' text this far in from the table's box */
	int gap;			/* between columns' text, when boxed */
	int boxed;			/* boxes drawn: spaced as HTML says */
	unsigned long bg, border_rgb;	/* the table's; LBOX_NONE: none */
	unsigned short bgi;		/* its picture (lbox.bgi), 0 */
};

#define BORDER_GREY	0x808080UL	/* (browsers' raised and sunken greys) */

/* attribute a of id in whole units (pixels): dflt if not said, or a % */
static int attr_units(const struct doc *d, nodeid id, int a, int dflt)
{
	const char *v = doc_attr(d, id, a);
	long n = 0;

	if (v == NULL)
		return dflt;
	while (*v == ' ')
		v++;
	if (*v < '0' || *v > '9')
		return dflt;
	while (*v >= '0' && *v <= '9' && n < 100000)
		n = n * 10 + (*v++ - '0');
	return *v == '%' ? dflt : (int)n;
}

/* a style=""'s background colour, or LBOX_NONE */
static unsigned long style_bg(const char *st)
{
	struct css_text ct;

	if (st == NULL)
		return LBOX_NONE;
	memset(&ct, 0, sizeof ct);
	css_inline_text(NULL, st, &ct);
	return ct.bg & CSS_RGB_SET ? ct.bg & 0xFFFFFFUL : LBOX_NONE;
}

/* a table's, a row's or a cell's background into *rgb (LBOX_NONE: none)
 * and its picture into *bgi (0: none): bgcolor= and background=, which
 * the sheet and style="" say over. 1 if either */
static int el_back(struct lay *L, nodeid id, unsigned long *rgb, unsigned short *bgi)
{
	const struct doc *d = L->d;
	struct eattr ea;
	struct css_box b;
	const char *v;

	*bgi = 0;
	if (!css_attr_color(doc_attr(d, id, ATTR_BGCOLOR), rgb))
		*rgb = LBOX_NONE;
	scan_attrs(d, id, &ea);
	if (!el_box(L, id, &ea, &b)) {
		/* (no boxes from sheets: style="" all the same) */
		unsigned long c = style_bg(ea.style);

		if (c != LBOX_NONE)
			*rgb = c;
	} else if (b.set & CSS_B_BG)
		*rgb = b.bg == CSS_BG_NONE ? LBOX_NONE : b.bg & 0xFFFFFFUL;
	if (!has_pic(&b) && (v = doc_attr(d, id, ATTR_BACKGROUND)) != NULL && *v) {
		b.bgsrc = v;
		b.bgsrc_n = (unsigned short)strlen(v);
		b.bgbase = NULL;
		b.bgrep = CSS_BR_REPEAT;
		b.bgfixed = 0;
		b.bgpos[0].u = b.bgpos[1].u = CSS_U_PCT;
		b.bgpos[0].v = b.bgpos[1].v = 0;
		b.set2 |= CSS_B2_BGI;
	}
	*bgi = bg_pic(L, &b, NULL);
	return *rgb != LBOX_NONE || *bgi;
}

/* a cell's background: its own, else its row's */
static void cell_bg(struct lay *L, struct gcell *gc)
{
	nodeid row = L->d->nodes[gc->node].parent;

	if (!el_back(L, gc->node, &gc->bg, &gc->bgi) && row
		&& L->d->nodes[row].tag == TAG_TR)
		el_back(L, row, &gc->bg, &gc->bgi);
}

/* too dark for the screen's darkened text colours (no brighter than 150)
 * to be read on: the page's own are kept (white on orange) */
static int dark(unsigned long rgb)
{
	return rgb != LBOX_NONE && ((rgb >> 16 & 255) * 299 + (rgb >> 8 & 255) * 587
		+ (rgb & 255) * 114) / 1000 < 200;
}

/* table id's look into *dc, its cells' backgrounds into its cells */
static void grid_decor(struct lay *L, nodeid id, struct grid *g, int gap,
	struct gdecor *dc)
{
	const struct doc *d = L->d;
	const char *b = doc_attr(d, id, ATTR_BORDER);
	unsigned long rgb;
	int i, any = 0;

	memset(dc, 0, sizeof *dc);
	dc->bg = dc->border_rgb = LBOX_NONE;
	for (i = 0; i < g->ncells; i++) {
		g->cell[i].bg = LBOX_NONE;
		g->cell[i].bgi = 0;
	}
	if (L->m == NULL)
		return;
	dc->border = b == NULL ? 0 : *b == '\0' ? 1 : attr_units(d, id, ATTR_BORDER, 1);
	if (dc->border > 8)
		dc->border = 8;
	dc->spacing = attr_units(d, id, ATTR_CELLSPACING, 2);
	dc->padding = attr_units(d, id, ATTR_CELLPADDING, 1);
	if (dc->spacing > 40)
		dc->spacing = 40;
	if (dc->padding > 40)
		dc->padding = 40;
	el_back(L, id, &dc->bg, &dc->bgi);
	dc->border_rgb = css_attr_color(doc_attr(d, id, ATTR_BORDERCOLOR), &rgb)
		? rgb : BORDER_GREY;
	any = dc->bg != LBOX_NONE || dc->bgi;
	for (i = 0; i < g->ncells; i++) {
		cell_bg(L, &g->cell[i]);
		if (g->cell[i].bg != LBOX_NONE || g->cell[i].bgi)
			any = 1;
	}
	/* (boxes: each cell's text its padding (and border) inside its box,
	 * the boxes cellspacing apart, and from the table's border) */
	if (dc->border || any) {
		dc->hin = dc->padding + (dc->border ? 1 : 0);
		dc->margin = dc->hin + dc->spacing + dc->border;
		dc->gap = 2 * dc->hin + dc->spacing;
		dc->boxed = 1;
	}
	(void)gap;
}

static void add_box(struct lay *L, unsigned long line, long dy, int x, int w,
	long h, unsigned long bg, int border, unsigned long border_rgb, unsigned bgi)
{
	struct page *p = L->p;
	struct lbox *b;

	if (w <= 0 || h <= 0 || (bg == LBOX_NONE && border == 0 && bgi == 0)
		|| GROW(L, boxes, boxes_cap, p->nboxes + 1, 16) < 0)
		return;
	b = &p->boxes[p->nboxes++];
	b->kind = (unsigned char)L->kind;
	b->side = 0;
	b->cut[0] = b->cut[1] = 0;
	b->bgi = (unsigned short)bgi;
	b->line = line;
	b->dy = dy;
	b->x = x;
	b->w = w;
	b->h = h;
	b->bg = bg;
	b->border = (unsigned char)border;
	b->border_rgb = border_rgb;
}

/* box b of a cell's (or a float's) page into this one: on line, dy below
 * its top, at x; drawn as L->kind says, or (none) as it was */
static void copy_box(struct lay *L, const struct lbox *b, unsigned long line, long dy,
	int x)
{
	struct page *p = L->p;
	unsigned long n = p->nboxes;

	add_box(L, line, dy, x, b->w, b->h, b->bg, b->border, b->border_rgb, b->bgi);
	if (p->nboxes > n) {
		struct lbox *c = &p->boxes[n];

		c->side = b->side;
		c->cut[0] = b->cut[0];
		c->cut[1] = b->cut[1];
		if (L->kind == LBOX_BLOCK)
			c->kind = b->kind;
	}
}

/* a cell's line in a grid in fonts: where it starts */
struct bev {
	long y;				/* its top, below the grid's */
	int c, cell;
	unsigned long ln;
};

static int bev_cmp(const void *a, const void *b)
{
	const struct bev *p = a, *q = b;

	if (p->y != q->y)
		return p->y < q->y ? -1 : 1;
	return p->c - q->c;
}

/* a cell's valign= (else its row's): 0 top, 1 middle (as browsers, when
 * neither says), 2 bottom */
static int cell_valign(const struct doc *d, nodeid cell)
{
	const char *v = doc_attr(d, cell, ATTR_VALIGN);
	nodeid row = d->nodes[cell].parent;

	if (v == NULL && row && d->nodes[row].tag == TAG_TR)
		v = doc_attr(d, row, ATTR_VALIGN);
	if (v == NULL)
		return 1;
	if ((v[0] | 32) == 't' || (v[0] | 32) == 'b') {
		/* top, baseline: at the top; bottom */
		return (v[0] | 32) == 'b' && (v[1] | 32) == 'o' ? 2 : 0;
	}
	return 1;
}

/*
 * With metrics: grid g as bands. Each cell's lines keep their own heights,
 * one under the other, whatever the cells beside hold (a tall picture in
 * one no longer opens gaps in the rest). A band - a line of the page - runs
 * from where some cell's line starts to where the next one does; each
 * cell's line goes in the band it starts in, at its own baseline (struct
 * lspan's asc), reaching down into the bands below where it is taller
 * (struct lheight's over). A row is as tall as its tallest cell, the
 * others' text at its top, middle (as browsers, unless valign= says) or
 * bottom; cellspacing and cellpadding between and around; the table's and
 * the cells' backgrounds and borders are boxes under it all. 0, or -1
 * (out of memory: nothing done).
 */
static int compose_bands(struct lay *L, struct grid *g, const struct gdecor *dc,
	int shift, int attr, int face, unsigned short link)
{
	struct page *p = L->p;
	int cb = dc->border ? 1 : 0, vpad = cb + dc->padding, i, r, nb = 0, x0 = 0;
	long *rh, *ra, *cy, *band, y, H, over;
	unsigned long *bl, *first, nev = 0, e, k, base = 0, j;
	struct bev *ev;
	int gw = g->x[g->ncols - 1] + g->w[g->ncols - 1];

	for (i = 0; i < g->ncells; i++)
		nev += g->cell[i].pg.heights ? g->cell[i].pg.nlines : 0;
	rh = xmalloc((size_t)g->nrows * sizeof *rh);
	ra = xmalloc(((size_t)g->nrows + 1) * sizeof *ra);
	cy = xmalloc((size_t)g->ncells * sizeof *cy);
	first = xmalloc(((size_t)g->ncells + 1) * sizeof *first);
	ev = xmalloc((nev + 1) * sizeof *ev);
	band = xmalloc((nev + 1) * sizeof *band);
	bl = xmalloc((nev + 1) * sizeof *bl);
	if (!rh || !ra || !cy || !first || !ev || !band || !bl) {
		xfree(rh);
		xfree(ra);
		xfree(cy);
		xfree(first);
		xfree(ev);
		xfree(band);
		xfree(bl);
		return -1;
	}

	/* the rows' heights: their tallest cells, padded (a cell spanning
	 * rows lengthens the last of them if it must) */
	for (r = 0; r < g->nrows; r++)
		rh[r] = 0;
	for (i = 0; i < g->ncells; i++) {
		const struct gcell *gc = &g->cell[i];
		long need = 2L * vpad, have;
		nodeid row = L->d->nodes[gc->node].parent;
		int ha = attr_units(L->d, gc->node, ATTR_HEIGHT, 0);

		if (row && L->d->nodes[row].tag == TAG_TR
			&& attr_units(L->d, row, ATTR_HEIGHT, 0) > ha)
			ha = attr_units(L->d, row, ATTR_HEIGHT, 0);
		if (gc->pg.heights)
			for (j = 0; j < gc->pg.nlines; j++)
				need += gc->pg.heights[j].height;
		if (ha > need && ha < 8192)
			need = ha;
		if (gc->rs == 1) {
			if (need > rh[gc->r])
				rh[gc->r] = need;
			continue;
		}
		for (have = 0, r = gc->r; r < gc->r + gc->rs; r++)
			have += rh[r] + (r > gc->r ? dc->spacing : 0);
		if (need > have)
			rh[gc->r + gc->rs - 1] += need - have;
	}
	y = dc->border + dc->spacing;
	for (r = 0; r < g->nrows; r++) {
		ra[r] = y;
		y += rh[r] + dc->spacing;
	}
	ra[g->nrows] = y;
	H = y + dc->border;

	/* each cell's text: where it starts; then its lines, all in order */
	for (i = 0, e = 0; i < g->ncells; i++) {
		const struct gcell *gc = &g->cell[i];
		int last = gc->r + gc->rs - 1;
		long box_h = ra[last] + rh[last] - ra[gc->r], ch = 0, room;

		first[i] = e;
		if (gc->pg.heights)
			for (j = 0; j < gc->pg.nlines; j++)
				ch += gc->pg.heights[j].height;
		room = box_h - 2L * vpad - ch;
		if (room < 0)
			room = 0;
		cy[i] = ra[gc->r] + vpad;
		switch (cell_valign(L->d, gc->node)) {
		case 1:
			cy[i] += room / 2;
			break;
		case 2:
			cy[i] += room;
			break;
		}
		y = cy[i];
		if (gc->pg.heights)
			for (j = 0; j < gc->pg.nlines; j++, e++) {
				ev[e].y = y;
				ev[e].c = gc->c;
				ev[e].cell = i;
				ev[e].ln = j;
				bl[e] = (unsigned long)-1;
				y += gc->pg.heights[j].height;
			}
	}
	first[g->ncells] = e;
	qsort(ev, (size_t)nev, sizeof *ev, bev_cmp);
	/* the bands: the first from the grid's top; the next wherever a
	 * line starts that the band before doesn't hold already */
	for (e = 0; e < nev; e++)
		if (nb == 0)
			band[nb++] = 0;
		else if (ev[e].y != ev[e - 1].y && ev[e].y > band[nb - 1])
			band[nb++] = ev[e].y;
	if (nb == 0 && H > 0)
		band[nb++] = 0;

	for (k = 0, e = 0; k < (unsigned long)nb && !L->stop; k++) {
		long bt = band[k], bb = k + 1 < (unsigned long)nb ? band[k + 1] : H;

		open_line(L);
		if (k == 0) {
			/* the boxes under the grid: the table's, the cells' */
			base = p->nlines;
			x0 = L->col + shift + dc->margin;
			add_box(L, base, 0, x0 - dc->margin, gw + 2 * dc->margin, H,
				dc->bg, dc->border, dc->border_rgb, dc->bgi);
			for (i = 0; i < g->ncells; i++) {
				const struct gcell *gc = &g->cell[i];
				int last = gc->r + gc->rs - 1;
				int w = g->x[gc->c + gc->cs - 1] + g->w[gc->c + gc->cs - 1]
					- g->x[gc->c];

				add_box(L, base, ra[gc->r], x0 + g->x[gc->c] - dc->hin,
					w + 2 * dc->hin, ra[last] + rh[last] - ra[gc->r],
					gc->bg, cb, dc->border_rgb, gc->bgi);
			}
		}
		over = 0;
		for (; e < nev && (k + 1 >= (unsigned long)nb || ev[e].y < band[k + 1]); e++) {
			struct gcell *gc = &g->cell[ev[e].cell];
			unsigned long ln = ev[e].ln;
			long dy = ev[e].y - bt, ext;

			pad_to(L, x0 + g->x[gc->c] + gc->pg.lines[ln].indent);
			bl[first[ev[e].cell] + ln] = p->nlines;
			put_cell_line(L, gc, ln, dy,
				gc->bg != LBOX_NONE ? dark(gc->bg) : dark(dc->bg));
			ext = dy + gc->pg.heights[ln].height + gc->pg.heights[ln].over
				- (bb - bt);
			if (ext > over)
				over = ext;
			/* boxes in the cell (a table in it): into the grid's */
			for (; gc->box_i < gc->pg.nboxes
				&& gc->pg.boxes[gc->box_i].line <= ln; gc->box_i++) {
				const struct lbox *b = &gc->pg.boxes[gc->box_i];

				if (b->line == ln)
					copy_box(L, b, p->nlines, b->dy + dy, x0 + g->x[gc->c] + b->x);
			}
		}
		L->attr = attr;
		L->face = face;
		L->link = link;
		L->asc = 0;
		set_span(L);
		L->line_a = (int)(bb - bt);
		L->line_d = 0;
		end_line(L);
		if (p->heights && p->nlines) {
			if (over > 0xFFFF)
				over = 0xFFFF;
			p->heights[p->nlines - 1].over = (unsigned short)over;
			if (over > p->max_over)
				p->max_over = (int)over;
		}
	}

	/* what the cells knew of the page: anchors, where content starts */
	for (i = 0; i < g->ncells && nb > 0; i++) {
		const struct page *tp = &g->cell[i].pg;
		unsigned long n = first[i + 1] - first[i];

		for (j = 0; j < tp->nanchors; j++)
			if (tp->anchors[j].line < n && bl[first[i] + tp->anchors[j].line]
				!= (unsigned long)-1
				&& GROW(L, anchors, anchors_cap, p->nanchors + 1, 64) == 0) {
				p->anchors[p->nanchors].node = tp->anchors[j].node;
				p->anchors[p->nanchors].line = bl[first[i] + tp->anchors[j].line];
				p->nanchors++;
			}
		if (p->main_line < 0 && tp->main_line >= 0 && (unsigned long)tp->main_line < n
			&& bl[first[i] + (unsigned long)tp->main_line] != (unsigned long)-1)
			p->main_line = (long)bl[first[i] + (unsigned long)tp->main_line];
		if (p->content_line < 0 && tp->content_line >= 0
			&& (unsigned long)tp->content_line < n
			&& bl[first[i] + (unsigned long)tp->content_line] != (unsigned long)-1)
			p->content_line = (long)bl[first[i] + (unsigned long)tp->content_line];
	}
	xfree(rh);
	xfree(ra);
	xfree(cy);
	xfree(first);
	xfree(ev);
	xfree(band);
	xfree(bl);
	return 0;
}

/* lay table id out as a grid: 1, or 0 when it is to be laid out as rows */
static int grid_table(struct lay *L, nodeid id)
{
	struct grid g;
	struct gdecor dc;
	struct lay *S;
	int gap = L->m ? L->em : 2, avail, i, c, total, attr = L->attr, face = L->face;
	int cell = L->cell, was_align = L->align, align = L->align, shift = 0, gw, want;
	const char *ta;
	unsigned short link = L->link;
	unsigned long base = 0, ln;
	nodeid n;

	if (L->pre || L->marker_w || L->gdepth >= GRID_DEPTH)
		return 0;
	float_flush(L);
	avail = L->width - (L->indent > L->width / 2 ? L->width / 2 : L->indent);
	{
		/* a width= in units: as wide as that, where there's room
		 * (grid or not) */
		const char *wv = doc_attr(L->d, id, ATTR_WIDTH);
		long tw = wv && !strchr(wv, '%') && L->m ? dim(L, wv, 0) : 0;

		if (tw > 0 && tw <= avail && L->indent + tw > L->p->min_w)
			L->p->min_w = (int)(L->indent + tw);
	}
	if (grid_build(L, id, &g, avail) < 0)
		return 0;
	if ((S = xmalloc(sizeof *S)) == NULL) {
		grid_free(&g);
		return 0;
	}
	grid_decor(L, id, &g, gap, &dc);
	if (dc.boxed)
		gap = dc.gap;
	{
		/* its width= (a % of the room it has, once that is known) */
		const char *wv = doc_attr(L->d, id, ATTR_WIDTH);

		want = 0;
		if (wv && strchr(wv, '%') && L->sizing)
			L->pct_wide = 1;
		else if (wv)
			want = (int)dim(L, wv, avail) - 2 * dc.margin;
#ifdef MANX_BIG
		else {
			/* (or its style's) */
			struct eattr ea;
			struct css_box tb;

			scan_attrs(L->d, id, &ea);
			if (el_box(L, id, &ea, &tb) && (tb.set & CSS_B_W)
				&& tb.w.u != CSS_U_AUTO) {
				if (tb.w.u == CSS_U_PCT && L->sizing)
					L->pct_wide = 1;
				else if ((want = box_units(L, tb.w, avail)) > avail)
					want = avail;
				if (want > 0)
					want -= 2 * dc.margin;
			}
		}
#endif
	}
	if (grid_widths(L, S, &g, avail - 2 * dc.margin, gap, want) < 0) {
		xfree(S);
		grid_free(&g);
		return 0;
	}
	/* each cell at its column's width (if narrower than it was laid) */
	for (i = 0; i < g.ncells && !L->stop; i++) {
		struct gcell *gc = &g.cell[i];
		int w = g.x[gc->c + gc->cs - 1] + g.w[gc->c + gc->cs - 1] - g.x[gc->c];

		if ((gc->maxw > w || (gc->rule && gc->laid_w != w) || gc->pg.partial
			|| (gc->pct_wide && gc->laid_w != w)
			|| (gc->aligned && !gc->at_width))
			&& lay_cell(L, S, gc, w, 0, 1, NULL) < 0) {
			xfree(S);
			grid_free(&g);
			return 0;
		}
		if (gc->pg.nlinks && (gc->lmap = xmalloc(gc->pg.nlinks * sizeof *gc->lmap)) != NULL)
			for (c = 0; c < (int)gc->pg.nlinks; c++)
				gc->lmap[c] = -1;
	}
	xfree(S);
	/* the rows' heights: their cells' lines (a cell spanning rows
	 * lengthens the last of them if it must) */
	for (i = 0; i < g.nrows; i++)
		g.row_h[i] = 0;
	for (i = 0; i < g.ncells; i++)
		if (g.cell[i].rs == 1 && (int)g.cell[i].pg.nlines > g.row_h[g.cell[i].r])
			g.row_h[g.cell[i].r] = (int)g.cell[i].pg.nlines;
	for (i = 0; i < g.ncells; i++) {
		struct gcell *gc = &g.cell[i];
		int have = 0, k;

		if (gc->rs == 1)
			continue;
		for (k = gc->r; k < gc->r + gc->rs; k++)
			have += g.row_h[k];
		if ((int)gc->pg.nlines > have)
			g.row_h[gc->r + gc->rs - 1] += (int)gc->pg.nlines - have;
	}
	for (i = 0, total = 0; i < g.nrows; i++) {
		g.row_at[i] = total;
		total += g.row_h[i];
	}
	g.row_at[g.nrows] = total;

	/* the grid is placed as a block - centred or to the right as a whole
	 * (its align=, or where it stands), not a line at a time - and its
	 * cells' text keeps the alignment the cells gave it */
	gw = g.x[g.ncols - 1] + g.w[g.ncols - 1] + 2 * dc.margin;
	ta = doc_attr(L->d, id, ATTR_ALIGN);
	if (ta && (ta[0] == 'c' || ta[0] == 'C'))
		align = CSS_TA_CENTER;
	else if (ta && (ta[0] == 'r' || ta[0] == 'R'))
		align = CSS_TA_RIGHT;
	else if (ta && (ta[0] == 'l' || ta[0] == 'L'))
		align = CSS_TA_LEFT;
	if (align >= CSS_TA_CENTER && !L->small && avail > gw)
		shift = align == CSS_TA_CENTER ? (avail - gw) / 2 : avail - gw;
	L->align = 0;

	/* the caption, then the rows a line at a time (in a cell of a table
	 * laid out as rows, the grid is a block of its own all the same) */
	L->cell = 0;
	L->cell_break = 0;
	block_break(L, 1);
	for (n = doc_flat_first(L->d, id); n; n = doc_flat_next(L->d, n))
		if (L->d->nodes[n].type == NODE_ELEM && L->d->nodes[n].tag == TAG_CAPTION
			&& !el_hidden(L, n)) {
			L->attr = attr | SA_BOLD;
			set_span(L);
			walk(L, n, 0);
			end_line(L);
			L->attr = attr;
			set_span(L);
		}
	if (L->m && compose_bands(L, &g, &dc, shift, attr, face, link) == 0)
		;	/* (in fonts: bands, boxes) */
	else {
		for (ln = 0, i = 0; ln < (unsigned long)total && !L->stop; ln++) {
			int x0, a = 0, h = 0;

			while (i + 1 < g.nrows && (int)ln >= g.row_at[i + 1])
				i++;
			open_line(L);
			if (ln == 0)
				base = L->p->nlines;
			x0 = L->col + shift;
			for (c = 0; c < g.ncols; c++) {
				int k = g.slot[i * g.ncols + c];
				struct gcell *gc;
				unsigned long cl;

				if (k < 0 || (gc = &g.cell[k])->c != c)
					continue;	/* (nothing, or a span's continuation) */
				cl = ln - (unsigned long)g.row_at[gc->r];
				if (cl >= gc->pg.nlines)
					continue;
				pad_to(L, x0 + g.x[c] + gc->pg.lines[cl].indent);
				put_cell_line(L, gc, cl, -1, 0);
				if (L->m && gc->pg.heights) {
					const struct lheight *lh = &gc->pg.heights[cl];

					if (lh->ascent > a)
						a = lh->ascent;
					if (lh->height - lh->ascent > h)
						h = lh->height - lh->ascent;
				}
			}
			if (a > L->line_a)
				L->line_a = a;
			if (h > L->line_d)
				L->line_d = h;
			L->attr = attr;
			L->face = face;
			L->link = link;
			set_span(L);
			end_line(L);
		}
		/* what the cells knew of the page: anchors, where content starts */
		for (i = 0; i < g.ncells && !L->stop && total > 0; i++) {
			const struct page *tp = &g.cell[i].pg;
			unsigned long at = base + (unsigned long)g.row_at[g.cell[i].r], k;

			for (k = 0; k < tp->nanchors; k++)
				if (GROW(L, anchors, anchors_cap, L->p->nanchors + 1, 64) == 0) {
					L->p->anchors[L->p->nanchors].node = tp->anchors[k].node;
					L->p->anchors[L->p->nanchors].line = at + tp->anchors[k].line;
					L->p->nanchors++;
				}
			if (L->p->main_line < 0 && tp->main_line >= 0)
				L->p->main_line = (long)(at + (unsigned long)tp->main_line);
			if (L->p->content_line < 0 && tp->content_line >= 0)
				L->p->content_line = (long)(at + (unsigned long)tp->content_line);
		}
	}
	L->attr = attr;
	L->face = face;
	L->link = link;
	set_span(L);
	block_break(L, 1);
	L->cell = cell;
	L->cell_break = 0;
	L->align = was_align;
	grid_free(&g);
	return 1;
}

/* --- floats (with metrics) ----------------------------------------------- */

/*
 * A run of floated elements (and blocks holding nothing but floats) is
 * laid out as boxes in rows: each box's content on a page of its own, as
 * wide as its width says (or shrunk to fit), left floats from the left,
 * right ones from the right, a new row when the next doesn't fit beside
 * them. The rows then go into the page as bands, as a grid's do. What
 * follows the run starts below it (text doesn't flow round floats).
 */
#define FLOAT_MAX	64

struct fitem {
	struct gcell gc;		/* its content, laid out */
	int fl;				/* CSS_FL_LEFT or CSS_FL_RIGHT */
	int m[4], bw[4], pd[4];
	unsigned long bg;		/* LBOX_NONE: no background */
	unsigned long bc[4];		/* each side's border colour */
	unsigned short bgi;		/* its background picture (lbox.bgi) */
	int w;				/* its content's width */
	long h;				/* ... and height */
	int x;				/* its margin box's left, in the run */
	long y;				/* ... and top */
};

/* does box b say where it goes: any of top, right, bottom, left? */
static int placed(const struct css_box *b)
{
	int i;

	for (i = 0; i < 4; i++)
		if ((b->set & CSS_B_OFF(i)) && b->off[i].u != CSS_U_AUTO
			&& b->off[i].u != CSS_U_NONE)
			return 1;
	return 0;
}

/*
 * Is box b absolute or fixed, laid out as a layer here (out of the flow,
 * floating or not)? Not one that says nowhere (top, left... all auto):
 * where it would be anyway, it takes its room there, as the menus and
 * pop-ups such are, placed and shown by scripts, read better so.
 */
static int out_of_flow(const struct lay *L, const struct css_box *b)
{
	return L->layers_ok && (b->set & CSS_B_POS)
		&& (b->pos == CSS_PO_ABSOLUTE || b->pos == CSS_PO_FIXED)
		&& !tiny_box(L, b) && placed(b);
}

/* is element id floated (and shown)? its box into *b */
static int float_of(struct lay *L, nodeid id, struct css_box *b)
{
	struct eattr ea;
	nodeid a;
	int k;

	scan_attrs(L->d, id, &ea);
	if (!el_box(L, id, &ea, b))
		return 0;
	/* (float: inherit - its parent's, theirs...) */
	for (a = id, k = 0; (b->set & CSS_B_FLOAT) && b->fl == CSS_FL_INHERIT && k < 16; k++) {
		struct css_box pb;
		struct eattr pa;

		if ((a = L->d->nodes[a].parent) == 0 || L->d->nodes[a].type != NODE_ELEM) {
			b->fl = CSS_FL_NONE;
			break;
		}
		scan_attrs(L->d, a, &pa);
		el_box(L, a, &pa, &pb);
		b->fl = (pb.set & CSS_B_FLOAT) ? pb.fl : CSS_FL_NONE;
	}
	if (!(b->set & CSS_B_FLOAT)
		|| (b->fl != CSS_FL_LEFT && b->fl != CSS_FL_RIGHT) || out_of_flow(L, b))
		return 0;
	return !el_hidden(L, id);
}

static int all_blank(const char *s)
{
	for (; *s; s++)
		if (*s != ' ' && *s != '\n' && *s != '\t')
			return 0;
	return 1;
}

/* a block holding nothing but floats (and white space): its floats are
 * its parent's (it has no height of its own) */
static int only_floats(struct lay *L, nodeid id)
{
	const struct doc *d = L->d;
	struct css_box b;
	struct eattr ea;
	nodeid k;
	int any = 0;

	scan_attrs(d, id, &ea);
	if (el_box(L, id, &ea, &b) && (box_shows(&b) || out_of_flow(L, &b)))
		return 0;
	if (L->d->sheet) {
		/* (its ::before or ::after has text, or clears its floats - a
		 * "clearfix": not only floats) */
		int f = css_display(L->d->sheet, d, id, ea.id, ea.cls, L->vw), w;

		for (w = 1; w <= 2; w++) {
			char buf[64];
			struct css_text ct;

			memset(&b, 0, sizeof b);
			if ((f & (w == 1 ? CSS_BEFORE : CSS_AFTER))
				&& css_pseudo(L->d->sheet, d, id, ea.id, ea.cls, L->vw, w, &ct,
				&b, buf, sizeof buf) && (buf[0] || ((b.set & CSS_B_CLEAR)
				&& b.clr != CSS_CL_NONE)))
				return 0;
		}
	}
	for (k = doc_flat_first(d, id); k; k = doc_flat_next(d, k)) {
		if (d->nodes[k].type == NODE_TEXT) {
			if (!all_blank(doc_text(d, k)))
				return 0;
		} else if (d->nodes[k].type == NODE_ELEM) {
			if (float_of(L, k, &b))
				any = 1;
			else if (!el_hidden(L, k))
				return 0;
		}
	}
	return any;
}

/* the floats from id on among its siblings, into it[]: how many; *last
 * the last sibling taken */
static int float_gather(struct lay *L, nodeid id, nodeid *items, int max,
	nodeid *last)
{
	const struct doc *d = L->d;
	struct css_box b;
	nodeid k;
	int n = 0;

	*last = id;
	for (k = id; k && n < max; k = doc_flat_next(d, k)) {
		const struct node *nd = &d->nodes[k];

		if (nd->type == NODE_TEXT) {
			if (!all_blank(doc_text(d, k)))
				break;
		} else if (nd->type == NODE_ELEM) {
			if (float_of(L, k, &b))
				items[n++] = k;
			else if (only_floats(L, k)) {
				nodeid c;

				for (c = doc_flat_first(d, k); c && n < max; c = doc_flat_next(d, c))
					if (d->nodes[c].type == NODE_ELEM && float_of(L, c, &b))
						items[n++] = c;
			} else if (!el_hidden(L, k))
				break;
		} else
			break;
		*last = k;
	}
	return n;
}

/* the rows' boxes and lines into the page, as bands (compose_bands' way) */
static void float_emit(struct lay *L, struct fitem *it, int n, long H)
{
	struct page *p = L->p;
	unsigned long nev = 0, e, k, base = 0, j;
	struct bev *ev;
	long *band, *cy, over, ink = 0;
	int *cx, i, nb = 0, x0 = 0;
	unsigned long *at;		/* each event's line in the page */

	for (i = 0; i < n; i++)
		nev += it[i].gc.pg.heights ? it[i].gc.pg.nlines : 0;
	ev = xmalloc((nev + 1) * sizeof *ev);
	band = xmalloc((nev + 1) * sizeof *band);
	cy = xmalloc((size_t)n * sizeof *cy);
	cx = xmalloc((size_t)n * sizeof *cx);
	at = xmalloc((nev + 1) * sizeof *at);
	if (!ev || !band || !cy || !cx || !at) {
		xfree(ev);
		xfree(band);
		xfree(cy);
		xfree(cx);
		xfree(at);
		return;
	}
	for (i = 0, e = 0; i < n; i++) {
		const struct fitem *f = &it[i];
		long y;

		cx[i] = f->x + f->m[3] + f->bw[3] + f->pd[3];
		cy[i] = f->y + f->m[0] + f->bw[0] + f->pd[0];
		y = cy[i];
		if (f->gc.pg.heights)
			for (j = 0; j < f->gc.pg.nlines; j++, e++) {
				ev[e].y = y;
				ev[e].c = cx[i];
				ev[e].cell = i;
				ev[e].ln = j;
				y += f->gc.pg.heights[j].height;
			}
		if (y > ink)
			ink = y;
		y = f->y + f->m[0] + f->bw[0] + f->pd[0] + f->h + f->pd[2] + f->bw[2];
		if (y > ink)
			ink = y;
	}
	qsort(ev, (size_t)nev, sizeof *ev, bev_cmp);
	for (e = 0; e < nev; e++)
		if (nb == 0)
			band[nb++] = 0;
		else if (ev[e].y != ev[e - 1].y && ev[e].y > band[nb - 1])
			band[nb++] = ev[e].y;
	if (nb == 0 && H > 0)
		band[nb++] = 0;
	for (k = 0, e = 0; k < (unsigned long)nb && !L->stop; k++) {
		long bt = band[k], bb = k + 1 < (unsigned long)nb ? band[k + 1] : H;

		open_line(L);
		L->kind = LBOX_FLOAT;
		if (k == 0) {
			base = p->nlines;
			x0 = L->col;
			for (i = 0; i < n; i++) {
				const struct fitem *f = &it[i];
				int bx = x0 + f->x + f->m[3];
				long by = f->y + f->m[0];
				int bwid = f->bw[3] + f->pd[3] + f->w + f->pd[1] + f->bw[1];
				long bht = f->bw[0] + f->pd[0] + f->h + f->pd[2] + f->bw[2];

				add_box(L, base, by, bx, bwid, bht, f->bg, 0, 0, f->bgi);
				if (bx + bwid + f->m[1] + L->rin > p->need_w)
					p->need_w = bx + bwid + f->m[1] + L->rin;
				add_box(L, base, by, bx, bwid, f->bw[0], f->bc[0], 0, 0, 0);
				add_box(L, base, by + bht - f->bw[2], bx, bwid, f->bw[2], f->bc[2], 0, 0, 0);
				add_box(L, base, by, bx, f->bw[3], bht, f->bc[3], 0, 0, 0);
				add_box(L, base, by, bx + bwid - f->bw[1], f->bw[1], bht, f->bc[1], 0, 0, 0);
			}
		}
		over = 0;
		for (; e < nev && (k + 1 >= (unsigned long)nb || ev[e].y < band[k + 1]); e++) {
			struct fitem *f = &it[ev[e].cell];
			struct gcell *gc = &f->gc;
			unsigned long ln = ev[e].ln;
			long dy = ev[e].y - bt, ext;

			at[e] = p->nlines;
			pad_to(L, x0 + cx[ev[e].cell] + gc->pg.lines[ln].indent);
			put_cell_line(L, gc, ln, dy, f->bg != LBOX_NONE && dark(f->bg));
			ext = dy + gc->pg.heights[ln].height + gc->pg.heights[ln].over - (bb - bt);
			if (ext > over)
				over = ext;
			for (; gc->box_i < gc->pg.nboxes
				&& gc->pg.boxes[gc->box_i].line <= ln; gc->box_i++) {
				const struct lbox *b = &gc->pg.boxes[gc->box_i];

				if (b->line == ln)
					copy_box(L, b, p->nlines, b->dy + dy, x0 + cx[ev[e].cell] + b->x);
			}
		}
		L->kind = LBOX_BLOCK;
		L->asc = 0;
		set_span(L);
		L->line_a = (int)(bb - bt);
		L->line_d = 0;
		end_line(L);
		if (p->heights && p->nlines) {
			if (over > 0xFFFF)
				over = 0xFFFF;
			p->heights[p->nlines - 1].over = (unsigned short)over;
			if (over > p->max_over)
				p->max_over = (int)over;
		}
	}
	/* what the items knew of the page: anchors, where content starts
	 * (a line of theirs is where it went; one past their lines, or of
	 * an item with none, is the run's first) */
	for (i = 0; i < n && !L->stop; i++) {
		const struct page *tp = &it[i].gc.pg;
		unsigned long nmapped = e;

		for (j = 0; j < tp->nanchors + 2; j++) {
			long want = j < tp->nanchors ? (long)tp->anchors[j].line
				: j == tp->nanchors ? tp->main_line : tp->content_line;
			unsigned long got = base, q;

			if (want < 0)
				continue;
			for (q = 0; q < nmapped; q++)
				if (ev[q].cell == i && (long)ev[q].ln == want) {
					got = at[q];
					break;
				}
			if (j < tp->nanchors) {
				if (GROW(L, anchors, anchors_cap, p->nanchors + 1, 64) == 0) {
					p->anchors[p->nanchors].node = tp->anchors[j].node;
					p->anchors[p->nanchors].line = got;
					p->nanchors++;
				}
			} else if (j == tp->nanchors) {
				if (p->main_line < 0)
					p->main_line = (long)got;
			} else if (p->content_line < 0)
				p->content_line = (long)got;
		}
	}
	if (nb > 0) {
		p->gap_line = p->nlines;
		p->gap = H > ink ? H - ink : 0;
	}
	xfree(ev);
	xfree(band);
	xfree(cy);
	xfree(cx);
	xfree(at);
}

/* a box at this place, kept even with nothing to draw (yet): fill, or
 * LBOX_NONE */
static void add_box_any(struct lay *L, unsigned long line, long dy, int x, int w,
	long h, unsigned long bg)
{
	struct page *p = L->p;
	struct lbox *b;

	if (GROW(L, boxes, boxes_cap, p->nboxes + 1, 16) < 0)
		return;
	b = &p->boxes[p->nboxes++];
	memset(b, 0, sizeof *b);
	b->kind = (unsigned char)L->kind;
	b->line = line;
	b->dy = dy;
	b->x = x;
	b->w = w;
	b->h = h;
	b->bg = bg;
	b->border_rgb = LBOX_NONE;
}

/* the float beside the text is done with */
static void fl_end(struct lay *L)
{
	struct fitem *f = L->fl;

	if (f == NULL)
		return;
	/* (its lines may have gone lower than planned: its box reaches them) */
	if (L->fl_box + 5 <= L->p->nboxes && L->fl_ln > 0) {
		struct lbox *b = &L->p->boxes[L->fl_box];
		long h = L->fl_next - L->fl_top + f->pd[2] + f->bw[2]
			+ (L->fl_top - f->m[0]);

		if (h > b->h) {
			b[2].dy += h - b->h;
			b[3].h = b[4].h = h;
			b[0].h = h;
		}
	}
	L->width += L->fl_cut;
	L->fl_cut = 0;
	L->fl = NULL;
	L->fl_narrow = 0;
	layout_free(&f->gc.pg);
	xfree(f->gc.lmap);
	xfree(f);
}

/* a plain line's height */
static int plain_h(const struct lay *L)
{
	int a;

	return L->m ? L->m->height(L->m->ctx, 0, 0, &a) : 1;
}

/*
 * A line is opening beside the float: its next line goes at its start
 * (if its top is above this line's foot), and the text's start is put in
 * *ind (beside a left one). 1 when a line of it went on, 0 if not (and
 * when the float is past: it's done).
 */
static int fl_place(struct lay *L, int *ind)
{
	struct page *p = L->p;
	struct fitem *f = L->fl;
	int a = L->attr, fa = L->face, fg = L->fg;
	unsigned short link = L->link;
	unsigned long ln;
	long dy, h;

	while (L->fl_seen < p->nlines) {
		if (p->heights)
			L->fl_y += p->heights[L->fl_seen].height;
		L->fl_seen++;
	}
	if (L->fl_ln >= f->gc.pg.nlines && L->fl_y >= L->fl_bottom
		&& L->fl_y >= L->fl_next + f->pd[2] + f->bw[2] + f->m[2]) {
		fl_end(L);
		return 0;
	}
	if (!L->fl_right && *ind < L->fl_edge)
		*ind = L->fl_edge;
	if (L->fl_ln >= f->gc.pg.nlines || L->fl_next >= L->fl_y + plain_h(L)) {
		L->line_indent = L->col = *ind;
		return 0;
	}
	ln = L->fl_ln++;
	/* (above this line's top - a negative margin - only with no text:
	 * its boxes can go there) */
	dy = L->fl_next > L->fl_y || f->gc.pg.lines[ln].len == 0 ? L->fl_next - L->fl_y : 0;
	h = f->gc.pg.heights ? f->gc.pg.heights[ln].height : 1;
	L->line_indent = L->col = L->fl_cx + f->gc.pg.lines[ln].indent;
	L->fl_line_x = L->col;
	put_cell_line(L, &f->gc, ln, dy, f->bg != LBOX_NONE && dark(f->bg));
	/* boxes in it (a table, a box): with the line, drawn as the
	 * float's */
	L->kind = LBOX_FLOAT;
	for (; f->gc.box_i < f->gc.pg.nboxes
		&& f->gc.pg.boxes[f->gc.box_i].line <= ln; f->gc.box_i++) {
		const struct lbox *b = &f->gc.pg.boxes[f->gc.box_i];

		if (b->line == ln)
			copy_box(L, b, p->nlines, b->dy + dy, L->fl_cx + b->x);
	}
	L->kind = LBOX_BLOCK;
	if (dy + h + (f->gc.pg.heights ? f->gc.pg.heights[ln].over : 0) > L->fl_over)
		L->fl_over = dy + h + (f->gc.pg.heights ? f->gc.pg.heights[ln].over : 0);
	L->fl_next = L->fl_y + dy + h;
	L->fl_inline = 1;
	L->attr = a;
	L->face = fa;
	L->fg = fg;
	L->link = link;
	set_span(L);
	return 1;
}

/* the float beside the text runs out here: its lines on lines of their
 * own, its foot reached */
static void float_flush(struct lay *L)
{
	if (L->fl == NULL)
		return;
	end_line(L);
	L->fl_flushing = 1;
	while (L->fl && !L->stop && L->fl_ln < L->fl->gc.pg.nlines) {
		long want, reach;
		int put;

		open_line(L);
		/* (each of its lines as tall as it is: nothing beside it) */
		put = L->fl_inline;
		want = L->fl_next - L->fl_y;
		reach = L->fl_over;
		end_line(L);
		if (put && L->p->heights && L->p->nlines) {
			struct lheight *ht = &L->p->heights[L->p->nlines - 1];

			if (want < 0)
				want = 0;
			ht->height = (unsigned short)(want > 0xFFFF ? 0xFFFF : want);
			reach -= want;
			ht->over = (unsigned short)(reach < 0 ? 0 : reach > 0xFFFF ? 0xFFFF : reach);
			if (ht->over > L->p->max_over)
				L->p->max_over = ht->over;
			if (ht->ascent > ht->height + ht->over)
				ht->ascent = (unsigned short)(ht->height + ht->over);
		}
	}
	if (L->fl) {
		long y = L->fl_y;
		unsigned long k;

		for (k = L->fl_seen; k < L->p->nlines; k++)
			if (L->p->heights)
				y += L->p->heights[k].height;
		if (y < L->fl_bottom)
			vspace(L, (int)(L->fl_bottom - y));
		fl_end(L);
	}
	L->fl_flushing = 0;
}

/* float f (laid out, a single one) goes beside the text from here */
static void fl_start(struct lay *L, struct fitem *f)
{
	struct page *p = L->p;
	int ow = f->m[3] + f->bw[3] + f->pd[3] + f->w + f->pd[1] + f->bw[1] + f->m[1];
	int bx, bwid;
	long by, bht;

	L->fl = f;
	L->fl_right = f->fl == CSS_FL_RIGHT && !L->measure;
	if (f->fl == CSS_FL_RIGHT && L->measure)
		L->right_measured = 1;
	f->x = L->fl_right ? L->width - ow : L->indent;
	if (f->x < L->indent)
		f->x = L->indent;
	bx = f->x + f->m[3];
	by = f->m[0];
	bwid = f->bw[3] + f->pd[3] + f->w + f->pd[1] + f->bw[1];
	bht = f->bw[0] + f->pd[0] + f->h + f->pd[2] + f->bw[2];
	/* its boxes: on the next line, reaching down (five, even those
	 * with nothing to draw: fl_end may stretch them) */
	L->fl_box = p->nboxes;
	if (bx + bwid + f->m[1] + L->rin > p->need_w)
		p->need_w = bx + bwid + f->m[1] + L->rin;
	L->kind = LBOX_FLOAT;
	add_box_any(L, p->nlines, by, bx, bwid, bht, f->bg);
	if (p->nboxes > L->fl_box)
		p->boxes[L->fl_box].bgi = f->bgi;
	add_box_any(L, p->nlines, by, bx, bwid, f->bw[0], f->bc[0]);
	add_box_any(L, p->nlines, by + bht - f->bw[2], bx, bwid, f->bw[2], f->bc[2]);
	add_box_any(L, p->nlines, by, bx, f->bw[3], bht, f->bc[3]);
	add_box_any(L, p->nlines, by, bx + bwid - f->bw[1], f->bw[1], bht, f->bc[1]);
	L->kind = LBOX_BLOCK;
	if (L->fl_box + 5 <= p->nboxes)
		mitre(&p->boxes[L->fl_box + 1], &p->boxes[L->fl_box + 4],
			&p->boxes[L->fl_box + 2], &p->boxes[L->fl_box + 3], f->bw);
	L->fl_level = L->in_box;
	L->fl_cx = bx + f->bw[3] + f->pd[3];
	/* (an em between it and the text; one of no width takes none) */
	L->fl_cut = L->fl_right && ow > 0 ? ow + L->em : 0;
	L->width -= L->fl_cut;
	L->fl_edge = L->fl_right || ow <= 0 ? 0 : f->x + ow + L->em;
	L->fl_ln = 0;
	L->fl_y = 0;
	L->fl_seen = p->nlines;
	L->fl_next = f->m[0] + f->bw[0] + f->pd[0];
	L->fl_top = L->fl_next;
	L->fl_bottom = f->m[0] + bht + f->m[2];
	f->gc.box_i = 0;
	/* (margins after it collapse: not with those above it, that place it) */
	L->gap_from = p->nlines;
	L->fl_line0 = p->nlines;
}

/* lay the floats from sibling id on: the last sibling taken, or 0 when
 * id isn't one to be laid so */
static nodeid float_run(struct lay *L, nodeid id)
{
	nodeid nodes[FLOAT_MAX], last;
	struct fitem *it;
	struct lay *S;
	int n, i, avail, lx, rx, attr = L->attr, face = L->face, fg = L->fg;
	long row_y = 0, row_h = 0;
	unsigned short link = L->link;

	if (L->m == NULL || L->pre || L->cell || L->gdepth >= FLOAT_DEPTH
		|| (n = float_gather(L, id, nodes, FLOAT_MAX, &last)) == 0)
		return 0;
	avail = L->width - L->indent;
	it = xmalloc((size_t)n * sizeof *it);
	S = xmalloc(sizeof *S);
	if (it == NULL || S == NULL) {
		xfree(it);
		xfree(S);
		return 0;
	}
	memset(it, 0, (size_t)n * sizeof *it);
	float_flush(L);
	block_break(L, 0);
	flush_blank(L);
	lx = 0;
	rx = avail;
	for (i = 0; i < n; i++) {
		struct fitem *f = &it[i];
		struct css_box b;
		int extra, ow, cw, shrink;
		unsigned long ln;

		float_of(L, nodes[i], &b);
		f->fl = b.fl;
		box_sides(L, &b, avail, f->m, f->bw, f->pd);
		f->bg = (b.set & CSS_B_BG) && b.bg != CSS_BG_NONE ? b.bg : LBOX_NONE;
		f->bgi = bg_pic(L, &b, f->bw);
		side_rgbs(L, &b, f->bc);
		f->gc.node = nodes[i];
		extra = f->m[1] + f->m[3] + f->bw[1] + f->bw[3] + f->pd[1] + f->pd[3];
		cw = avail - extra;
		if ((b.set & CSS_B_W) && b.w.u != CSS_U_AUTO)
			cw = box_w(L, &b, b.w, avail);
		cw = clamp_w(L, &b, avail, cw);
		if (cw < L->em)
			cw = L->em;
		/* (shrunk to fit: measured first, its right floats put left) */
		shrink = !((b.set & CSS_B_W) && b.w.u != CSS_U_AUTO);
		f->gc.measure = shrink;
		if (lay_cell(L, S, &f->gc, cw, 0, 1, NULL) < 0) {
			layout_free(&f->gc.pg);	/* (out of room: as far as here) */
			break;
		}
		if (shrink) {
			/* (shrunk to fit its widest line) */
			int w = f->gc.pg.need_w, lw, word, again = S->right_measured, empty;

			for (ln = 0; ln < f->gc.pg.nlines; ln++) {
				line_widths(L, &f->gc.pg, ln, &lw, &word);
				if (lw > w)
					w = lw;
			}
			/* (no narrower than min-width says; with nothing in it,
			 * nothing wide) */
			empty = w == 0;
			if ((w = clamp_w(L, &b, avail, w)) < cw) {
				cw = w;
				again = !empty;
			}
			f->gc.measure = 0;
			if (again && lay_cell(L, S, &f->gc, cw, 0, 1, NULL) < 0) {
				layout_free(&f->gc.pg);
				break;
			}
		}
		f->w = cw;
		f->h = 0;
		if (f->gc.pg.heights)
			for (ln = 0; ln < f->gc.pg.nlines; ln++)
				f->h += f->gc.pg.heights[ln].height;
		if (box_min_h(L, &b) > 0) {
			/* as tall as it says: what's drawn may reach lower, its
			 * floats' bottom margins may not (Acid1's dd) */
			if (f->gc.pg.nlines && f->gc.pg.gap_line == f->gc.pg.nlines)
				f->h -= f->gc.pg.gap;
			if (box_min_h(L, &b) > f->h)
				f->h = box_min_h(L, &b);
		}
		if (box_max_h(L, &b) >= 0 && f->h > box_max_h(L, &b)
			&& !lines_read(&f->gc.pg, 0)) {
			overflow_to(&f->gc.pg, 0, box_max_h(L, &b));
			f->h = box_max_h(L, &b);
		}
		if (f->gc.pg.nlinks
			&& (f->gc.lmap = xmalloc(f->gc.pg.nlinks * sizeof *f->gc.lmap)) != NULL) {
			unsigned long k;

			for (k = 0; k < f->gc.pg.nlinks; k++)
				f->gc.lmap[k] = -1;
		}
		/* its place: beside the others in the row, or a row below */
		ow = cw + extra;
		/* (2 units to spare: ems and percentages round) */
		if (L->measure)
			f->fl = CSS_FL_LEFT;
		if ((f->fl == CSS_FL_LEFT ? lx + ow > rx + 2 : rx - ow < lx - 2)
			&& (lx > 0 || rx < avail)) {
			row_y += row_h;
			row_h = 0;
			lx = 0;
			rx = avail;
		}
		if (f->fl == CSS_FL_LEFT) {
			f->x = lx;
			lx += ow;
		} else {
			f->x = rx - ow;
			if (f->x < 0)
				f->x = 0;
			rx = f->x;
		}
		f->y = row_y;
		if (f->m[0] + f->bw[0] + f->pd[0] + f->h + f->pd[2] + f->bw[2] + f->m[2] > row_h)
			row_h = f->m[0] + f->bw[0] + f->pd[0] + f->h + f->pd[2] + f->bw[2] + f->m[2];
	}
	n = i;
	xfree(S);
	/* one: beside what follows (text only if it isn't too wide: else
	 * text goes below it, the boxes it is in beside it) */
	if (n == 1) {
		fl_start(L, it);
		L->fl_narrow = it[0].m[1] + it[0].m[3] + it[0].bw[1] + it[0].bw[3]
			+ it[0].pd[1] + it[0].pd[3] + it[0].w > avail * 3 / 5;
		L->attr = attr;
		L->face = face;
		L->fg = fg;
		L->link = link;
		set_span(L);
		return last;		/* (it's L->fl's now) */
	}
	float_emit(L, it, n, row_y + row_h);
	for (i = 0; i < n; i++) {
		layout_free(&it[i].gc.pg);
		xfree(it[i].gc.lmap);
	}
	xfree(it);
	L->attr = attr;
	L->face = face;
	L->fg = fg;
	L->link = link;
	set_span(L);
	return last;
}

/* --- CSS tables ---------------------------------------------------------- */

#define CTAB_MAX	16		/* cells in a CSS table's row */

/*
 * Element id, display: table (b its box), laid out as a row of cells: each
 * child one (a table-cell's box as tall as the row; another element is in
 * a cell of its own, as tall as it is), the table's box around them as
 * wide as they are. 1 when it was; 0 when not (rows in it, text, more
 * than the room): it goes on as a block.
 */
static int css_table(struct lay *L, nodeid id, int depth, const struct css_box *b)
{
	const struct doc *d = L->d;
	nodeid nodes[CTAB_MAX], k;
	unsigned char cellk[CTAB_MAX], autow[CTAB_MAX];
	struct fitem *it;
	struct lay *S;
	struct css_box tb;
	struct saved *sv;
	int n = 0, i, avail, x = 0, tm[4], tbw[4], tpd[4], indent = L->indent;
	int attr = L->attr, face = L->face, fg = L->fg;
	unsigned short link = L->link;
	long H = 0;

	if (L->pre || L->cell || L->gdepth >= FLOAT_DEPTH || depth >= MAX_DEPTH - 1)
		return 0;
	for (k = doc_flat_first(d, id); k; k = doc_flat_next(d, k)) {
		struct css_box cb;
		struct eattr ea;

		if (d->nodes[k].type == NODE_TEXT) {
			if (!all_blank(doc_text(d, k)))
				return 0;
			continue;
		}
		if (d->nodes[k].type != NODE_ELEM || el_hidden(L, k))
			continue;
		if (n == CTAB_MAX)
			return 0;
		scan_attrs(d, k, &ea);
		el_box(L, k, &ea, &cb);
		if (((cb.set & CSS_B_DISP) && cb.disp == CSS_DI_TABLE_ROW)
			|| ((cb.set & CSS_B_POS) && cb.pos != CSS_PO_STATIC))
			return 0;
		cellk[n] = (unsigned char)((cb.set & CSS_B_DISP) && cb.disp == CSS_DI_TABLE_CELL);
		nodes[n++] = k;
	}
	if (n == 0)
		return 0;
	box_sides(L, b, L->width - L->indent, tm, tbw, tpd);
	avail = L->width - L->indent - tm[1] - tm[3] - tbw[1] - tbw[3] - tpd[1] - tpd[3];
	if (avail < 1 || (it = xmalloc((size_t)n * sizeof *it)) == NULL)
		return 0;
	if ((S = xmalloc(sizeof *S)) == NULL) {
		xfree(it);
		return 0;
	}
	memset(it, 0, (size_t)n * sizeof *it);
	for (i = 0; i < n; i++) {
		struct fitem *f = &it[i];
		struct css_box cb;
		struct eattr ea;
		int extra, cw, shrink;
		unsigned long ln;

		scan_attrs(d, nodes[i], &ea);
		el_box(L, nodes[i], &ea, &cb);
		f->fl = CSS_FL_LEFT;
		box_sides(L, &cb, avail, f->m, f->bw, f->pd);
		if (cellk[i])
			f->m[0] = f->m[1] = f->m[2] = f->m[3] = 0;	/* (a cell has none) */
		f->bg = (cb.set & CSS_B_BG) && cb.bg != CSS_BG_NONE ? cb.bg : LBOX_NONE;
		f->bgi = bg_pic(L, &cb, f->bw);
		side_rgbs(L, &cb, f->bc);
		f->gc.node = nodes[i];
		extra = f->m[1] + f->m[3] + f->bw[1] + f->bw[3] + f->pd[1] + f->pd[3];
		shrink = !((cb.set & CSS_B_W) && cb.w.u != CSS_U_AUTO);
		autow[i] = (unsigned char)shrink;
		cw = shrink ? avail - x - extra : box_w(L, &cb, cb.w, avail);
		cw = clamp_w(L, &cb, avail, cw);
		if (cw < 1)
			cw = 1;
		f->gc.measure = shrink;
		if (lay_cell(L, S, &f->gc, cw, 0, 1, NULL) < 0)
			break;
		if (shrink) {
			int w = f->gc.pg.need_w, lw, word;

			for (ln = 0; ln < f->gc.pg.nlines; ln++) {
				line_widths(L, &f->gc.pg, ln, &lw, &word);
				if (lw > w)
					w = lw;
			}
			if ((w = clamp_w(L, &cb, avail, w)) < 0)
				w = 0;
			cw = w > 0 ? w : 0;
			f->gc.measure = 0;
			if (lay_cell(L, S, &f->gc, cw > 0 ? cw : 1, 0, 1, NULL) < 0)
				break;
		}
		f->w = cw;
		f->h = 0;
		if (f->gc.pg.heights)
			for (ln = 0; ln < f->gc.pg.nlines; ln++)
				f->h += f->gc.pg.heights[ln].height;
		if (box_min_h(L, &cb) > f->h)
			f->h = box_min_h(L, &cb);
		if (box_max_h(L, &cb) >= 0 && f->h > box_max_h(L, &cb)
			&& !lines_read(&f->gc.pg, 0)) {
			overflow_to(&f->gc.pg, 0, box_max_h(L, &cb));
			f->h = box_max_h(L, &cb);
		}
		if (f->gc.pg.nlinks
			&& (f->gc.lmap = xmalloc(f->gc.pg.nlinks * sizeof *f->gc.lmap)) != NULL) {
			unsigned long q;

			for (q = 0; q < f->gc.pg.nlinks; q++)
				f->gc.lmap[q] = -1;
		}
		f->x = x;
		f->y = 0;
		x += cw + extra;
		if (f->m[0] + f->bw[0] + f->pd[0] + f->h + f->pd[2] + f->bw[2] + f->m[2] > H)
			H = f->m[0] + f->bw[0] + f->pd[0] + f->h + f->pd[2] + f->bw[2] + f->m[2];
	}
	/* as wide as the table says: the cells with no width of their own
	 * share what's over, as wide as they are */
	if (i == n && (b->set & CSS_B_W) && b->w.u != CSS_U_AUTO) {
		int tw = box_units(L, b->w, L->width - L->indent - tm[1] - tm[3])
			- tbw[1] - tbw[3] - tpd[1] - tpd[3], over, sum = 0, na = 0, j;

		if (tw > avail)
			tw = avail;
		for (j = 0; j < n; j++)
			if (autow[j]) {
				sum += it[j].w;
				na++;
			}
		if ((over = tw - x) > 0 && na == 0)
			for (j = 0; j < n; j++)
				autow[j] = 1, sum += it[j].w, na++;
		for (j = 0, x = 0, H = 0; over > 0 && j < n; j++) {
			struct fitem *f = &it[j];

			if (autow[j]) {
				int add = sum > 0 ? (int)((long)over * f->w / sum) : over / na;
				unsigned long ln;

				f->w += add;
				over -= add;
				sum -= f->w - add;
				na--;
				if (lay_cell(L, S, &f->gc, f->w, 0, 1, NULL) < 0) {
					i = 0;
					break;
				}
				if (f->h < 0)
					f->h = 0;
				{
					long ch = 0;

					if (f->gc.pg.heights)
						for (ln = 0; ln < f->gc.pg.nlines; ln++)
							ch += f->gc.pg.heights[ln].height;
					if (ch > f->h)
						f->h = ch;
				}
			}
		}
		for (j = 0, x = 0; i == n && j < n; j++) {
			struct fitem *f = &it[j];

			f->x = x;
			x += f->w + f->m[1] + f->m[3] + f->bw[1] + f->bw[3] + f->pd[1] + f->pd[3];
			if (f->m[0] + f->bw[0] + f->pd[0] + f->h + f->pd[2] + f->bw[2] + f->m[2] > H)
				H = f->m[0] + f->bw[0] + f->pd[0] + f->h + f->pd[2] + f->bw[2] + f->m[2];
		}
	}
	xfree(S);
	if (i < n || x > avail) {
		/* (out of room, or too wide: as blocks) */
		for (i = 0; i < n; i++) {
			layout_free(&it[i].gc.pg);
			xfree(it[i].gc.lmap);
		}
		xfree(it);
		return 0;
	}
	/* the cells as tall as the row */
	for (i = 0; i < n; i++)
		if (cellk[i])
			it[i].h = H - it[i].bw[0] - it[i].pd[0] - it[i].pd[2] - it[i].bw[2];
	/* the table's box: around them */
	tb = *b;
	tb.set = (tb.set | CSS_B_W) & ~(CSS_B_MINW | CSS_B_MAXW | CSS_B_H | CSS_B_MINH | CSS_B_MAXH);
	tb.w.u = CSS_U_PX;
	tb.w.v = (short)(x > 3000 ? 30000 : x * 10);
	sv = &L->st[depth];
	sv->box = 0;
	sv->boxk = 0;
	sv->cb = 0;
	block_break(L, 0);
	box_open(L, sv, &tb, 1);
	float_emit(L, it, n, H);
	box_close(L, sv);
	L->indent = indent;
	block_break(L, 0);
	for (i = 0; i < n; i++) {
		layout_free(&it[i].gc.pg);
		xfree(it[i].gc.lmap);
	}
	xfree(it);
	L->attr = attr;
	L->face = face;
	L->fg = fg;
	L->link = link;
	set_span(L);
	return 1;
}

/* --- flex and grid (with metrics) ------------------------------------------- */

/*
 * A flex container's items go in rows, its lines: each item is laid out
 * on a page of its own, first to measure it (its widest line, its longest
 * word), then at the width its line gives it - its basis, grown or shrunk
 * as its flex factors say, within the room - and a line is as tall as its
 * tallest item, the others stretched to it or put at its top, middle or
 * bottom. Each line goes into the page as a run of boxes, as a float run
 * does, so the page needs one line's items at a time. A column
 * container's items go one below the other: in the flow, as blocks, with
 * the gap between; one that isn't stretched is a run of its own, shrunk
 * to fit and put where align-items says.
 *
 * A grid's items go in its cells - where the sheet puts them (grid-area,
 * grid-column, grid-row), the rest in order into the next cells free -
 * its columns sized by its template (lengths; fr shares of what is left;
 * auto, min-content and max-content from what is in them; minmax, repeat,
 * auto-fill and auto-fit) and its rows by what is in them. The rows go
 * into the page as runs, cut wherever no item spans from one to the next.
 *
 * A container too narrow for its items' narrowest side by side lets them
 * wrap (a flex one), or lays them out as blocks (a grid): nothing is cut
 * off at the window's edge.
 */
#define FG_MAX_ITEMS	512		/* items of one container */
#define FG_MAX_COLS	64		/* a grid's columns */
#define FG_MAX_ROWS	1024		/* ... rows */
#define FG_MAX_AREAS	48		/* named areas */
#define FG_MEASURE	60		/* lines an item is measured by */
#define FG_LATER	32		/* absolute ones among the items */
#define FG_TPL		512		/* a template's text, at most */
#define FG_FACTOR	1000		/* a flex factor, an fr: 10.00 at most */

struct fgitem {
	nodeid node;
	struct css_box cb;
	int ex_w, ex_h;			/* margins, borders and padding beside;
					 * above and below */
	int minw, maxw;			/* its content's narrowest and widest */
	int hyp, floor;			/* flex: its hypothetical main size, and
					 * the least it shrinks to */
	int w;				/* its content's width, settled */
	long h;				/* ... and height */
	int am[2];			/* margin: auto on the left, the right */
	short order;
	unsigned char align, justify;	/* its own (CSS_AL_*), 0: the container's */
	unsigned char has_w, has_h;
	unsigned char frozen;		/* (flexing) */
	int grow, shrink;		/* hundredths */
	int r, c, rs, cs;		/* grid: its area */
	unsigned char placed;		/* grid: 1 both known, 2 the row, 3 the column */
};

/* a grid track (a column, a row) */
enum { TK_AUTO, TK_MINC, TK_MAXC };
struct track {
	int fixed;			/* units, or -1 */
	int minpx, maxpx;		/* minmax(): a length either side, or -1 */
	int fr;				/* hundredths, 0: not flexible */
	int lo, hi;			/* its narrowest and widest, from what is in it */
	int w, x;
	unsigned char kind;		/* TK_* */
	unsigned char fit;		/* of an auto-fit repeat: empty, it collapses */
	unsigned char empty;
	unsigned char rep;		/* of an auto-fill or auto-fit repeat: which
					 * repetition (1: the first), 0: not of one */
};

struct area {
	unsigned long name;		/* the name's hash */
	int r0, c0, r1, c1;		/* its rows and columns (r1, c1: past) */
};

/* is w (wn bytes) the word k, case aside? */
static int kw_is(const char *w, size_t wn, const char *k)
{
	size_t i;

	for (i = 0; i < wn; i++)
		if (k[i] == '\0' || ((unsigned char)w[i] | 32) != (unsigned char)k[i])
			return 0;
	return k[wn] == '\0';
}

static int kw_starts(const char *w, size_t wn, const char *k)
{
	size_t i;

	for (i = 0; k[i]; i++)
		if (i >= wn || ((unsigned char)w[i] | 32) != (unsigned char)k[i])
			return 0;
	return 1;
}

static int fg_space(int c)
{
	return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f';
}

/* the words of v (vn bytes), brackets kept together: how many, at most max */
static int fg_words(const char *v, size_t vn, const char **w, size_t *wn, int max)
{
	size_t i = 0;
	int n = 0;

	while (i < vn && n < max) {
		size_t j;
		int depth = 0;

		while (i < vn && fg_space((unsigned char)v[i]))
			i++;
		if (i == vn)
			break;
		for (j = i; j < vn && (depth || !fg_space((unsigned char)v[j])); j++)
			if (v[j] == '(')
				depth++;
			else if (v[j] == ')' && depth)
				depth--;
		w[n] = v + i;
		wn[n++] = j - i;
		i = j;
	}
	return n;
}

/* the items of container id: its children (those of one with display:
 * contents too, as its own), elements and runs of text that is not all
 * blank; the absolutely positioned among them aside, into later[]. 0, or
 * -1 when there are too many */
static int fg_gather(struct lay *L, nodeid id, nodeid *items, int *n, nodeid *later,
	int *nlater, int depth)
{
	const struct doc *d = L->d;
	nodeid k;

	for (k = doc_flat_first(d, id); k; k = doc_flat_next(d, k)) {
		const struct node *nd = &d->nodes[k];

		if (nd->type == NODE_TEXT) {
			if (all_blank(doc_text(d, k)))
				continue;
		} else if (nd->type != NODE_ELEM || nd->tag == TAG_BR || el_hidden(L, k))
			continue;
		else {
			struct css_box cb;
			struct eattr ea;

			scan_attrs(d, k, &ea);
			el_box(L, k, &ea, &cb);
			if ((cb.set & CSS_B_DISP) && cb.disp == CSS_DI_CONTENTS) {
				if (depth < 3 && fg_gather(L, k, items, n, later, nlater, depth + 1) < 0)
					return -1;
				continue;
			}
			if ((cb.set & CSS_B_POS)
				&& (cb.pos == CSS_PO_ABSOLUTE || cb.pos == CSS_PO_FIXED)) {
				if (*nlater == FG_LATER)
					return -1;
				later[(*nlater)++] = k;
				continue;
			}
		}
		if (*n == FG_MAX_ITEMS)
			return -1;
		items[(*n)++] = k;
	}
	return 0;
}

/* item it (its box f) for node: what its box says, its sides in units
 * (avail: what a % is of) */
static void fg_item(struct lay *L, struct fgitem *it, struct fitem *f, nodeid node, int avail)
{
	struct css_box *cb = &it->cb;

	memset(it, 0, sizeof *it);
	memset(f, 0, sizeof *f);
	it->node = node;
	if (L->d->nodes[node].type == NODE_ELEM) {
		struct eattr ea;

		scan_attrs(L->d, node, &ea);
		el_box(L, node, &ea, cb);
	}
	f->fl = CSS_FL_LEFT;
	box_sides(L, cb, avail, f->m, f->bw, f->pd);
	it->am[0] = (cb->set & CSS_B_M(3)) && cb->m[3].u == CSS_U_AUTO;
	it->am[1] = (cb->set & CSS_B_M(1)) && cb->m[1].u == CSS_U_AUTO;
	f->bg = (cb->set & CSS_B_BG) && cb->bg != CSS_BG_NONE ? cb->bg : LBOX_NONE;
	f->bgi = bg_pic(L, cb, f->bw);
	side_rgbs(L, cb, f->bc);
	f->gc.node = node;
	f->gc.whole = 1;
	it->ex_w = f->m[1] + f->m[3] + f->bw[1] + f->bw[3] + f->pd[1] + f->pd[3];
	it->ex_h = f->m[0] + f->m[2] + f->bw[0] + f->bw[2] + f->pd[0] + f->pd[2];
	if (it->ex_w < 0)
		it->ex_w = 0;
	it->order = (cb->set3 & CSS_B3_ORDER) ? cb->order : 0;
	it->align = (cb->set3 & CSS_B3_AS) ? cb->as : 0;
	it->justify = (cb->set3 & CSS_B3_JS) ? cb->js : 0;
	it->grow = (cb->set3 & CSS_B3_GROW) ? cb->grow : 0;
	it->shrink = (cb->set3 & CSS_B3_SHRINK) ? cb->shrink : 100;
	/* (within what 32-bit arithmetic below allows) */
	if (it->grow > FG_FACTOR)
		it->grow = FG_FACTOR;
	if (it->grow < 0)
		it->grow = 0;
	if (it->shrink > FG_FACTOR)
		it->shrink = FG_FACTOR;
	if (it->shrink < 0)
		it->shrink = 0;
	it->has_w = (cb->set & CSS_B_W) && cb->w.u != CSS_U_AUTO;
	it->has_h = (cb->set & CSS_B_H) && cb->h.u != CSS_U_AUTO && cb->h.u != CSS_U_PCT;
}

/* the items in order: as order says, else as they are (a stable sort,
 * only when some item says one) */
static void fg_order(struct fgitem *it, struct fitem *fi, int n)
{
	struct fgitem *ti;
	struct fitem *tf;
	int i, j, any = 0;

	for (i = 0; i < n; i++)
		any |= it[i].order != 0;
	if (!any || (ti = xmalloc((size_t)n * sizeof *ti)) == NULL)
		return;
	if ((tf = xmalloc((size_t)n * sizeof *tf)) == NULL) {
		xfree(ti);
		return;
	}
	/* (the lowest order first, equal ones in document order) */
	for (i = 0, j = 0; j < n; j++) {
		int lo = 32767, k, at = -1;

		for (k = 0; k < n; k++)
			if (it[k].placed != 9 && (at < 0 || it[k].order < lo)) {
				lo = it[k].order;
				at = k;
			}
		it[at].placed = 9;
		ti[i] = it[at];
		tf[i++] = fi[at];
	}
	for (i = 0; i < n; i++) {
		ti[i].placed = 0;
		it[i] = ti[i];
		fi[i] = tf[i];
	}
	xfree(ti);
	xfree(tf);
}

#ifdef MANX_BIG
/* What was measured in this layout: an item in items in items is asked for
 * again by each of them. */
#define MEAS	1024
static struct meas {
	unsigned long run;
	nodeid node;
	int w, attr, face, family, fsz, cfsz, align, nowrap;	/* (its look comes from outside) */
	int minw, maxw, aligned, pct_wide;
} g_meas[MEAS];
unsigned long g_meas_run;		/* the layout's number */
#endif

/* item it measured: laid out on its page as wide as the room, its widest
 * line and its longest word noted; the page is let go */
static int fg_measure(struct lay *L, struct lay *S, struct fgitem *it, struct fitem *f, int avail)
{
	int w = avail - it->ex_w, lw, word;
	unsigned long ln;
#ifdef MANX_BIG
	struct meas *m;
#endif

	if (w < 1)
		w = 1;
#ifdef MANX_BIG
	m = &g_meas[((unsigned)f->gc.node * 31U + (unsigned)w) % MEAS];
	if (m->run == g_meas_run && m->node == f->gc.node && m->w == w && m->attr == L->attr
		&& m->face == L->face && m->family == L->family && m->fsz == L->fsz && m->cfsz == L->cfsz
		&& m->align == L->align && m->nowrap == L->nowrap) {
		it->minw = m->minw;
		it->maxw = m->maxw;
		f->gc.aligned = m->aligned;
		f->gc.pct_wide = m->pct_wide;
		return 0;
	}
#endif
	f->gc.measure = 1;
	f->gc.sizing = 1;
	if (lay_cell(L, S, &f->gc, w, FG_MEASURE, 0, NULL) < 0)
		return -1;
	f->gc.measure = 0;
	f->gc.sizing = 0;
	it->maxw = f->gc.pg.need_w;
	it->minw = f->gc.pg.min_w;
	for (ln = 0; ln < f->gc.pg.nlines; ln++) {
		line_widths(L, &f->gc.pg, ln, &lw, &word);
		if (lw > it->maxw)
			it->maxw = lw;
		if (word > it->minw)
			it->minw = word;
	}
	if (it->minw > it->maxw)
		it->maxw = it->minw;
	layout_free(&f->gc.pg);
#ifdef MANX_BIG
	m->run = g_meas_run;
	m->node = f->gc.node;
	m->w = w;
	m->attr = L->attr;
	m->face = L->face;
	m->family = L->family;
	m->fsz = L->fsz;
	m->cfsz = L->cfsz;
	m->align = L->align;
	m->nowrap = L->nowrap;
	m->minw = it->minw;
	m->maxw = it->maxw;
	m->aligned = f->gc.aligned;
	m->pct_wide = f->gc.pct_wide;
#endif
	return 0;
}

/* item it laid out at width w (its content's); its height into it->h */
static int fg_lay(struct lay *L, struct lay *S, struct fgitem *it, struct fitem *f, int w)
{
	unsigned long ln;
	long ch = 0, k;

	if (w < 1)
		w = 1;
	xfree(f->gc.lmap);
	f->gc.lmap = NULL;
	if (lay_cell(L, S, &f->gc, w, 0, 1, NULL) < 0)
		return -1;
	if (f->gc.pg.heights)
		for (ln = 0; ln < f->gc.pg.nlines; ln++)
			ch += f->gc.pg.heights[ln].height;
	it->w = w;
	it->h = ch;
	if ((k = box_min_h(L, &it->cb)) > it->h)
		it->h = k;
	if ((k = box_max_h(L, &it->cb)) >= 0 && it->h > k && !lines_read(&f->gc.pg, 0)) {
		overflow_to(&f->gc.pg, 0, k);
		it->h = k;
	}
	f->w = w;
	f->h = it->h;
	if (f->gc.pg.nlinks
		&& (f->gc.lmap = xmalloc(f->gc.pg.nlinks * sizeof *f->gc.lmap)) != NULL)
		for (ln = 0; ln < f->gc.pg.nlinks; ln++)
			f->gc.lmap[ln] = -1;
	return 0;
}

/* the boxes fi[0..n) as a run H tall; their pages let go */
static void fg_emit(struct lay *L, struct fitem *fi, int n, long H)
{
	int i, align = L->align;

	L->align = 0;		/* (they are where they go: not centred again) */
	float_emit(L, fi, n, H);
	L->align = align;
	for (i = 0; i < n; i++) {
		layout_free(&fi[i].gc.pg);
		xfree(fi[i].gc.lmap);
		fi[i].gc.lmap = NULL;
	}
}

static void fg_free(struct fitem *fi, int n)
{
	int i;

	for (i = 0; fi && i < n; i++) {
		layout_free(&fi[i].gc.pg);
		xfree(fi[i].gc.lmap);
	}
	xfree(fi);
}

/* node as a block in the flow (a column's item): the element entered and
 * left here, a run of text put */
static void fg_block(struct lay *L, nodeid node, int depth)
{
	if (L->d->nodes[node].type == NODE_TEXT) {
		if (L->hov && L->cur != L->d->nodes[node].parent) {
			L->cur = L->d->nodes[node].parent;
			set_span(L);
		}
		put_text(L, doc_text(L->d, node));
		return;
	}
	if (depth >= MAX_DEPTH - 1)
		return;
	block_break(L, 0);
	if (enter(L, node, depth)) {
		walk(L, node, depth + 1);
		leave(L, node, depth);
	}
	block_break(L, 0);
}

/* the start x and the gap between k items sharing free units as jc
 * (CSS_JC_*) says */
static void fg_justify(int jc, long free, int k, int *x0, int *between)
{
	*x0 = 0;
	if (free <= 0 || k < 1)
		return;
	switch (jc) {
	case CSS_JC_END:
		*x0 = (int)free;
		break;
	case CSS_JC_CENTER:
		*x0 = (int)(free / 2);
		break;
	case CSS_JC_BETWEEN:
		if (k > 1)
			*between += (int)(free / (k - 1));
		break;
	case CSS_JC_AROUND:
		*x0 = (int)(free / k / 2);
		*between += (int)(free / k);
		break;
	case CSS_JC_EVENLY:
		*x0 = (int)(free / (k + 1));
		*between += (int)(free / (k + 1));
		break;
	default:
		break;
	}
}

/* a run of items: a flex line (items start..end), a grid's group of rows
 * (rows start..end); H: its height */
struct fgrun {
	int start, end;
	long H;
};

/* a flex container's items sized in rows (see above), each row's items
 * at their x and y in it: the rows into run[] (*nrun); 0, or -1 (as
 * blocks) */
static int flex_rows(struct lay *L, struct lay *S, struct fgitem *it, struct fitem *fi, int n,
	int avail, const struct css_box *b, int cgap, struct fgrun *run, int *nrun)
{
	int wrap = (b->set3 & CSS_B3_FWRAP) && b->fwrap != CSS_FW_NOWRAP;
	int rev = (b->set3 & CSS_B3_FDIR) && b->fdir == CSS_FD_ROW_REV;
	int jc = (b->set3 & CSS_B3_JC) ? b->jc : CSS_JC_START;
	int ai = (b->set3 & CSS_B3_AI) ? b->ai : CSS_AL_STRETCH;
	int i, start, end;
	long summin = 0;

	*nrun = 0;
	/* each item's hypothetical main size: its basis (else its width, else
	 * its content's widest), between its min- and max-width, no wider
	 * than the container; the least it shrinks to: its longest word (or
	 * its min-width) */
	for (i = 0; i < n; i++) {
		struct fgitem *t = &it[i];
		int room = avail - t->ex_w, hyp;

		if (room < 1)
			room = 1;
		if (fg_measure(L, S, t, &fi[i], avail) < 0)
			return -1;
		if ((t->cb.set3 & CSS_B3_BASIS) && t->cb.basis.u != CSS_U_AUTO)
			hyp = box_w(L, &t->cb, t->cb.basis, avail);
		else if (t->has_w)
			hyp = box_w(L, &t->cb, t->cb.w, avail);
		else
			hyp = t->maxw;
		hyp = clamp_w(L, &t->cb, avail, hyp);
		if (hyp > room)
			hyp = room;
		t->floor = (t->cb.set & CSS_B_MINW) && t->cb.minw.u != CSS_U_AUTO
			? box_w(L, &t->cb, t->cb.minw, avail) : (t->minw < hyp ? t->minw : hyp);
		if (t->floor > room)
			t->floor = room;
		if (t->floor < 0)
			t->floor = 0;
		if (hyp < t->floor)
			hyp = t->floor;
		t->hyp = hyp;
		summin += t->floor + t->ex_w + (i ? cgap : 0);
	}
	/* no wrapping asked, but the narrowest don't fit side by side: they
	 * wrap all the same, by their narrowest */
	if (!wrap && summin > avail)
		wrap = 2;
	for (start = 0; start < n; start = end) {
		long sum = 0, free, used = 0, LH = 0;
		int k, x, between, pass, idx;

		for (end = start; end < n; end++) {
			int o = (wrap == 2 ? it[end].floor : it[end].hyp) + it[end].ex_w;
			long need = sum + (end > start ? cgap : 0) + o;

			if (wrap && end > start && need > avail)
				break;
			sum = need;
		}
		k = end - start;
		for (i = start, sum = 0; i < end; i++) {
			sum += it[i].hyp + it[i].ex_w + (i > start ? cgap : 0);
			it[i].w = it[i].hyp;
			it[i].frozen = 0;
		}
		free = avail - sum;
		if (free > 0 && L->measure)
			free = 0;	/* (as wide as what is in it, no more) */
		if (free > 0) {
			/* grown by the factors, none past its max-width */
			long rem = free;

			for (pass = 0; pass < 4 && rem > 0; pass++) {
				long g = 0;
				int clamped = 0;

				for (i = start; i < end; i++)
					if (!it[i].frozen)
						g += it[i].grow;
				if (g == 0)
					break;
				for (i = start; i < end; i++)
					if (!it[i].frozen && it[i].grow > 0) {
						int w = it[i].hyp + (int)(rem * it[i].grow / g);
						int mx = clamp_w(L, &it[i].cb, avail, w);

						if (mx < w) {
							it[i].w = mx;
							it[i].frozen = 1;
							rem -= mx - it[i].hyp;
							clamped = 1;
						} else
							it[i].w = w;
					}
				if (!clamped)
					break;
				for (i = start; i < end; i++)
					if (!it[i].frozen)
						it[i].w = it[i].hyp;
			}
		} else if (free < 0) {
			/* shrunk in proportion to the factors and the sizes, none
			 * below the least it may be */
			long take = -free;

			for (pass = 0; pass < 4 && take > 0; pass++) {
				long sh = 0, r;
				int clamped = 0;

				for (i = start; i < end; i++)
					if (!it[i].frozen)
						sh += (long)it[i].shrink * it[i].hyp / 100;
				if (sh == 0)
					break;
				r = (take * 32768 + sh / 2) / sh;	/* (take / sh, in 32768ths) */
				for (i = start; i < end; i++)
					if (!it[i].frozen && it[i].shrink > 0) {
						int w = it[i].hyp - (int)(((long)it[i].shrink
							* it[i].hyp / 100 * r + 16384) / 32768);

						if (w < it[i].floor) {
							it[i].w = it[i].floor;
							it[i].frozen = 1;
							take -= it[i].hyp - it[i].floor;
							clamped = 1;
						} else
							it[i].w = w;
					}
				if (!clamped)
					break;
				for (i = start; i < end; i++)
					if (!it[i].frozen)
						it[i].w = it[i].hyp;
			}
		}
		/* (what rounding left over, to the last item flexed: so the
		 * line adds up) */
		if (free != 0) {
			long got = 0;
			int last = -1;

			for (i = start; i < end; i++) {
				got += it[i].w + it[i].ex_w + (i > start ? cgap : 0);
				if (!it[i].frozen && (free > 0 ? it[i].grow : it[i].shrink) > 0)
					last = i;
			}
			if (last >= 0 && avail - got != 0 && avail - got > -4 && avail - got < 4) {
				int w = it[last].w + (int)(avail - got);

				if (w >= it[last].floor && clamp_w(L, &it[last].cb, avail, w) == w)
					it[last].w = w;
			}
		}
		/* each laid out at its width; the line is as tall as the tallest */
		for (i = start; i < end; i++) {
			if (fg_lay(L, S, &it[i], &fi[i], it[i].w) < 0)
				return -1;
			if (it[i].h + it[i].ex_h > LH)
				LH = it[i].h + it[i].ex_h;
		}
		/* (one line of them: as tall as the box is said to be) */
		if (start == 0 && end == n && box_min_h(L, b) > LH)
			LH = box_min_h(L, b);
		/* across: stretched to the line, or at its top, middle or bottom */
		for (i = start; i < end; i++) {
			int a = it[i].align ? it[i].align : ai;
			long outer = it[i].h + it[i].ex_h, y = 0;

			if (a == CSS_AL_STRETCH && !it[i].has_h) {
				it[i].h = LH - it[i].ex_h;
				fi[i].h = it[i].h;
			} else if (a == CSS_AL_CENTER)
				y = (LH - outer) / 2;
			else if (a == CSS_AL_END)
				y = LH - outer;
			fi[i].y = y;
		}
		/* along: what is left goes to margins that are auto, else as
		 * justify-content says */
		for (i = start; i < end; i++)
			used += it[i].w + it[i].ex_w;
		used += (long)(k - 1) * cgap;
		free = avail - used;
		if (free < 0 || L->measure)
			free = 0;
		{
			int na = 0;

			for (i = start; i < end; i++)
				na += it[i].am[0] + it[i].am[1];
			if (na && free > 0) {
				int each = (int)(free / na);

				for (i = start; i < end; i++) {
					if (it[i].am[0])
						fi[i].m[3] += each;
					if (it[i].am[1])
						fi[i].m[1] += each;
				}
				free = 0;
			}
		}
		between = cgap;
		fg_justify(rev && jc == CSS_JC_START ? CSS_JC_END
			: rev && jc == CSS_JC_END ? CSS_JC_START : jc, free, k, &x, &between);
		for (idx = 0; idx < k; idx++) {
			i = rev ? end - 1 - idx : start + idx;
			fi[i].x = x;
			x += it[i].w + it[i].ex_w + between;
		}
		run[*nrun].start = start;
		run[*nrun].end = end;
		run[*nrun].H = LH;
		(*nrun)++;
	}
	return 0;
}

/* a column container's items sized (see above): the stretched ones go in
 * the flow (placed = 2), the others each a run of their own, at their x;
 * 0, or -1 */
static int flex_cols(struct lay *L, struct lay *S, struct fgitem *it, struct fitem *fi, int n,
	int avail, const struct css_box *b)
{
	int ai = (b->set3 & CSS_B3_AI) ? b->ai : CSS_AL_STRETCH;
	int i;

	for (i = 0; i < n; i++) {
		struct fgitem *t = &it[i];
		int a = t->align ? t->align : ai, w, x = 0, room;

		if (a == CSS_AL_BASELINE)
			a = CSS_AL_START;
		t->placed = 0;
		/* stretched, no width of its own: in the flow, a block */
		if (a == CSS_AL_STRETCH && !t->has_w && !t->am[0] && !t->am[1]) {
			t->placed = 2;
			continue;
		}
		room = avail - t->ex_w;
		if (room < 1)
			room = 1;
		if (t->has_w)
			w = box_w(L, &t->cb, t->cb.w, avail);
		else if (a == CSS_AL_STRETCH)
			w = room;
		else {
			if (fg_measure(L, S, t, &fi[i], avail) < 0)
				return -1;
			w = t->maxw;
		}
		w = clamp_w(L, &t->cb, avail, w);
		if (w > room)
			w = room;
		if (w < 1)
			w = 1;
		if (fg_lay(L, S, t, &fi[i], w) < 0)
			return -1;
		if (t->am[0] && t->am[1])
			x = (avail - w - t->ex_w) / 2;
		else if (t->am[0])
			x = avail - w - t->ex_w;
		else if (t->am[1])
			x = 0;
		else if (a == CSS_AL_CENTER)
			x = (avail - w - t->ex_w) / 2;
		else if (a == CSS_AL_END)
			x = avail - w - t->ex_w;
		if (x < 0 || L->measure)	/* (measured: as narrow as it may be) */
			x = 0;
		fi[i].x = x;
		fi[i].y = 0;
	}
	return 0;
}

/* the container's content width (its box is open: the layout is inside
 * it), and the gaps (units) */
static int fg_setup(struct lay *L, const struct css_box *b, int *rgap, int *cgap)
{
	int avail = L->width - L->indent;

	*rgap = (b->set3 & CSS_B3_RGAP) ? box_units(L, b->gap[0], avail) : 0;
	*cgap = (b->set3 & CSS_B3_CGAP) ? box_units(L, b->gap[1], avail) : 0;
	if (*rgap < 0)
		*rgap = 0;
	if (*cgap < 0)
		*cgap = 0;
	return avail;
}

/* the absolutely positioned children left over: each where it would
 * have been, as the layout has them */
static void fg_later(struct lay *L, const nodeid *later, int nlater, int depth)
{
	int i;

	for (i = 0; i < nlater && !L->stop && depth < MAX_DEPTH - 1; i++)
		if (enter(L, later[i], depth)) {
			walk(L, later[i], depth + 1);
			leave(L, later[i], depth);
		}
}

/* the items are in: what the layout was before them back */
static void fg_close(struct lay *L, int indent, int attr, int face, int fg,
	unsigned short link)
{
	L->indent = indent;
	L->attr = attr;
	L->face = face;
	L->fg = fg;
	L->link = link;
	set_span(L);
	block_break(L, 0);
}

/*
 * Element id, a flex container (b: its box, open: the layout is inside
 * it), its items (depth: theirs) laid out as such: 1, or 0 when they are
 * to be laid out as blocks.
 */
static int css_flex(struct lay *L, nodeid id, int depth, const struct css_box *b)
{
	nodeid nodes[FG_MAX_ITEMS], later[FG_LATER];
	struct fgitem *it;
	struct fitem *fi;
	struct fgrun *run;
	struct lay *S;
	int n = 0, nlater = 0, nrun = 0, i, avail, rgap, cgap, rc;
	int attr = L->attr, face = L->face, fg = L->fg, indent = L->indent;
	unsigned short link = L->link;
	int column = (b->set3 & CSS_B3_FDIR)
		&& (b->fdir == CSS_FD_COL || b->fdir == CSS_FD_COL_REV);
	int rev = (b->set3 & CSS_B3_FDIR) && b->fdir == CSS_FD_COL_REV;

	if (L->pre || L->cell || L->gdepth >= FLOAT_DEPTH || depth >= MAX_DEPTH - 1)
		return 0;
	if (fg_gather(L, id, nodes, &n, later, &nlater, 0) < 0 || n == 0)
		return 0;
	avail = fg_setup(L, b, &rgap, &cgap);
	if (avail < 1)
		return 0;
	it = xmalloc((size_t)n * sizeof *it);
	fi = xmalloc((size_t)n * sizeof *fi);
	run = xmalloc((size_t)n * sizeof *run);
	S = xmalloc(sizeof *S);
	if (!it || !fi || !run || !S) {
		xfree(it);
		xfree(fi);
		xfree(run);
		xfree(S);
		return 0;
	}
	memset(fi, 0, (size_t)n * sizeof *fi);
	for (i = 0; i < n; i++)
		fg_item(L, &it[i], &fi[i], nodes[i], avail);
	fg_order(it, fi, n);
	if (column)
		rc = flex_cols(L, S, it, fi, n, avail, b);
	else
		rc = flex_rows(L, S, it, fi, n, avail, b, cgap, run, &nrun);
	xfree(S);
	if (rc < 0) {
		fg_free(fi, n);
		xfree(it);
		xfree(run);
		return 0;
	}
	if (!column) {
		/* (what the page can't be narrower than: the widest item, or
		 * all of them side by side if they don't wrap) */
		long mc = 0, sum = 0;
		int wrap = (b->set3 & CSS_B3_FWRAP) && b->fwrap != CSS_FW_NOWRAP;

		for (i = 0; i < n; i++) {
			if (it[i].floor + it[i].ex_w > mc)
				mc = it[i].floor + it[i].ex_w;
			sum += it[i].floor + it[i].ex_w + (i ? cgap : 0);
		}
		if (!wrap && sum <= avail)
			mc = sum;
		if (mc > L->p->min_w)
			L->p->min_w = (int)mc;
	}
	float_flush(L);
	block_break(L, 0);
	if (column) {
		int idx;

		for (idx = 0; idx < n && !L->stop; idx++) {
			i = rev ? n - 1 - idx : idx;
			if (idx)
				vspace(L, rgap);
			if (it[i].placed == 2)
				fg_block(L, it[i].node, depth);
			else
				fg_emit(L, &fi[i], 1, it[i].h + it[i].ex_h);
		}
	} else {
		int wrev = (b->set3 & CSS_B3_FWRAP) && b->fwrap == CSS_FW_WRAP_REV;

		for (i = 0; i < nrun && !L->stop; i++) {
			const struct fgrun *r = &run[wrev ? nrun - 1 - i : i];

			if (i)
				vspace(L, rgap);
			fg_emit(L, fi + r->start, r->end - r->start, r->H);
		}
	}
	fg_free(fi, n);
	xfree(it);
	xfree(run);
	fg_close(L, indent, attr, face, fg, link);
	fg_later(L, later, nlater, depth);
	return 1;
}

/* --- grid --------------------------------------------------------------------- */

/* an fr value ("1fr", "1.5fr") in hundredths into *fr: 1, or 0 */
static int fr_value(const char *w, size_t wn, int *fr)
{
	long v = 0, scale = 100;
	size_t i = 0;
	int digits = 0;

	if (wn < 3 || !kw_is(w + wn - 2, 2, "fr"))
		return 0;
	wn -= 2;
	for (; i < wn && w[i] >= '0' && w[i] <= '9'; i++, digits = 1)
		if (v < 100000)
			v = v * 10 + (w[i] - '0');
	v *= 100;
	if (i < wn && w[i] == '.')
		for (i++; i < wn && w[i] >= '0' && w[i] <= '9'; i++, digits = 1)
			if (scale > 1) {
				scale /= 10;
				v += (w[i] - '0') * scale;
			}
	if (!digits || i != wn)
		return 0;
	*fr = (int)(v > FG_FACTOR ? FG_FACTOR : v);
	return 1;
}

/* a length in a template, in units (avail: what a % is of): 1, or 0 */
static int tpl_len(const struct lay *L, const char *w, size_t wn, int avail, int *out)
{
	struct css_len l;

	if (!css_parse_len(w, wn, &l) || l.u == CSS_U_AUTO || l.v < 0)
		return 0;
	*out = box_units(L, l, avail);
	return 1;
}

/* one track size w (wn bytes) into *t: 1, or 0 */
static int fg_track(const struct lay *L, const char *w, size_t wn, int avail, struct track *t)
{
	memset(t, 0, sizeof *t);
	t->fixed = t->minpx = t->maxpx = -1;
	if (kw_is(w, wn, "auto"))
		return 1;
	if (kw_is(w, wn, "min-content")) {
		t->kind = TK_MINC;
		return 1;
	}
	if (kw_is(w, wn, "max-content")) {
		t->kind = TK_MAXC;
		return 1;
	}
	if (fr_value(w, wn, &t->fr))
		return 1;
	if (kw_starts(w, wn, "minmax(") && w[wn - 1] == ')') {
		const char *a = w + 7, *c;
		size_t an, bn;
		int v;

		for (c = a; c < w + wn - 1 && *c != ','; c++)
			;
		an = (size_t)(c - a);
		bn = c < w + wn - 1 ? (size_t)(w + wn - 1 - c - 1) : 0;
		while (an && fg_space((unsigned char)*a)) {
			a++;
			an--;
		}
		while (an && fg_space((unsigned char)a[an - 1]))
			an--;
		if (tpl_len(L, a, an, avail, &v))
			t->minpx = v;
		if (bn) {
			const char *bb = c + 1;

			while (bn && fg_space((unsigned char)*bb)) {
				bb++;
				bn--;
			}
			while (bn && fg_space((unsigned char)bb[bn - 1]))
				bn--;
			if (tpl_len(L, bb, bn, avail, &v))
				t->maxpx = v;
			else if (fr_value(bb, bn, &v))
				t->fr = v;
			else if (kw_is(bb, bn, "min-content"))
				t->kind = TK_MINC;
			else
				t->kind = TK_MAXC;
		}
		return 1;
	}
	if (kw_starts(w, wn, "fit-content(") && w[wn - 1] == ')') {
		int v;

		if (tpl_len(L, w + 12, wn - 13, avail, &v))
			t->maxpx = v;
		return 1;
	}
	if (tpl_len(L, w, wn, avail, &t->fixed))
		return 1;
	return 0;
}

/* the least a track's size can be told from its template alone (an
 * auto-fill count), or 0 */
static int track_least(const struct track *t)
{
	if (t->fixed >= 0)
		return t->fixed;
	if (t->maxpx >= 0)
		return t->maxpx;
	if (t->minpx >= 0)
		return t->minpx;
	return 0;
}

/* the tracks of template text v (vn bytes, brackets of names let by)
 * into tr[]: how many (at most max), or -1 if it isn't one. gap: between
 * them (an auto-fill's count) */
static int fg_tracks(const struct lay *L, const char *v, size_t vn, int avail, int gap,
	struct track *tr, int max, int depth)
{
	char buf[FG_TPL];
	const char *w[FG_MAX_COLS];
	size_t wn[FG_MAX_COLS], i, j;
	int n, k, out = 0;

	if (vn >= sizeof buf || depth > 1)
		return -1;
	/* (line names, in brackets: not followed; strings, the areas of a
	 * grid-template shorthand: let by) */
	for (i = 0, j = 0; i < vn; i++) {
		if (v[i] == '[') {
			while (i < vn && v[i] != ']')
				i++;
			buf[j++] = ' ';
		} else if (v[i] == '"' || v[i] == '\'') {
			char q = v[i++];

			while (i < vn && v[i] != q)
				i++;
			buf[j++] = ' ';
		} else
			buf[j++] = v[i];
	}
	n = fg_words(buf, j, w, wn, FG_MAX_COLS);
	if (n == 0)
		return -1;
	for (k = 0; k < n; k++) {
		if (kw_starts(w[k], wn[k], "repeat(") && w[k][wn[k] - 1] == ')') {
			const char *a = w[k] + 7, *c;
			struct track sub[FG_MAX_COLS];
			int count, ns, m, fit = 0, least = 0, autorep = 0;
			size_t an;

			for (c = a; c < w[k] + wn[k] - 1 && *c != ','; c++)
				;
			if (c == w[k] + wn[k] - 1)
				return -1;
			an = (size_t)(c - a);
			while (an && fg_space((unsigned char)*a)) {
				a++;
				an--;
			}
			while (an && fg_space((unsigned char)a[an - 1]))
				an--;
			ns = fg_tracks(L, c + 1, (size_t)(w[k] + wn[k] - 1 - c - 1), avail, gap,
				sub, FG_MAX_COLS, depth + 1);
			if (ns <= 0)
				return -1;
			if (kw_is(a, an, "auto-fill") || kw_is(a, an, "auto-fit")) {
				fit = kw_is(a, an, "auto-fit");
				for (m = 0; m < ns; m++)
					least += track_least(&sub[m]) + gap;
				count = least > 0 ? (avail + gap) / least : 1;
				if (count < 1)
					count = 1;
				autorep = 1;
			} else {
				count = 0;
				for (i = 0; i < an; i++) {
					if (a[i] < '0' || a[i] > '9')
						return -1;
					if (count < 1000)
						count = count * 10 + (a[i] - '0');
				}
				if (count < 1)
					return -1;
			}
			if ((long)count * ns > max - out)
				count = (max - out) / ns;
			for (i = 1; count > 0; count--, i++)
				for (m = 0; m < ns; m++) {
					tr[out] = sub[m];
					tr[out].fit = (unsigned char)fit;
					tr[out++].rep = (unsigned char)(autorep ? (i < 255 ? i : 255) : 0);
				}
			continue;
		}
		if (out == max)
			return -1;
		if (!fg_track(L, w[k], wn[k], avail, &tr[out]))
			return -1;
		out++;
	}
	return out;
}

/* the named areas of template text v (its strings, a row each): how
 * many; *rows and *cols: the rows and columns they take */
static int fg_areas(const char *v, size_t vn, struct area *ar, int max, int *rows, int *cols)
{
	size_t i = 0;
	int na = 0, r = 0, c, k;

	*rows = *cols = 0;
	while (i < vn) {
		char q;

		while (i < vn && v[i] != '"' && v[i] != '\'')
			i++;
		if (i == vn)
			break;
		q = v[i++];
		c = 0;
		while (i < vn && v[i] != q) {
			size_t s;

			while (i < vn && v[i] != q && fg_space((unsigned char)v[i]))
				i++;
			if (i == vn || v[i] == q)
				break;
			for (s = i; i < vn && v[i] != q && !fg_space((unsigned char)v[i]); i++)
				;
			if (!(i - s == 1 && v[s] == '.') && !(v[s] == '.')) {
				unsigned long h = css_name_hash(v + s, i - s);

				for (k = 0; k < na; k++)
					if (ar[k].name == h)
						break;
				if (k == na) {
					if (na == max)
						return -1;
					ar[na].name = h;
					ar[na].r0 = r;
					ar[na].c0 = c;
					ar[na].r1 = r + 1;
					ar[na].c1 = c + 1;
					na++;
				} else {
					/* (a rectangle: its rows and columns extended) */
					if (c < ar[k].c0)
						ar[k].c0 = c;
					if (c + 1 > ar[k].c1)
						ar[k].c1 = c + 1;
					if (r + 1 > ar[k].r1)
						ar[k].r1 = r + 1;
				}
			}
			c++;
		}
		if (i < vn)
			i++;
		if (c > *cols)
			*cols = c;
		r++;
		if (r == FG_MAX_ROWS)
			break;
	}
	*rows = r;
	return na;
}

/* room in the occupancy map for rows rows (FG_MAX_COLS each) */
static int occ_grow(unsigned char **occ, int *cap, int rows)
{
	int nc;
	unsigned char *q;

	if (rows <= *cap)
		return 0;
	if (rows > FG_MAX_ROWS)
		return -1;
	nc = *cap ? *cap * 2 : 16;
	while (nc < rows)
		nc *= 2;
	if (nc > FG_MAX_ROWS)
		nc = FG_MAX_ROWS;
	if ((q = xrealloc(*occ, (size_t)nc * FG_MAX_COLS)) == NULL)
		return -1;
	memset(q + (size_t)*cap * FG_MAX_COLS, 0, (size_t)(nc - *cap) * FG_MAX_COLS);
	*occ = q;
	*cap = nc;
	return 0;
}

/* is the area r, c (rs x cs) free in the map (rows beyond it are)? */
static int occ_free(const unsigned char *occ, int cap, int r, int c, int rs, int cs)
{
	int i, j;

	for (i = r; i < r + rs && i < cap; i++)
		for (j = c; j < c + cs; j++)
			if (occ[i * FG_MAX_COLS + j])
				return 0;
	return 1;
}

static void occ_take(unsigned char *occ, int r, int c, int rs, int cs)
{
	int i, j;

	for (i = r; i < r + rs; i++)
		for (j = c; j < c + cs; j++)
			occ[i * FG_MAX_COLS + j] = 1;
}

/* a grid line value (CSS_GL_*) as a 0-based line, n explicit tracks
 * (lines 0..n): *span if it says one; 1, or 0 for auto */
static int gl_line(short v, int n, int *line, int *span)
{
	if (v == 0)
		return 0;
	if (v >= CSS_GL_SPAN) {
		*span = v - CSS_GL_SPAN;
		return 0;
	}
	*line = v > 0 ? v - 1 : n + 1 + v;
	if (*line < 0)
		*line = 0;
	return 1;
}

/* an item's start and span along an axis from its two lines (s, e), n
 * explicit tracks: *start (-1: auto), *span (at least 1) */
static void gl_place(short s, short e, int n, int *start, int *span)
{
	int a = -1, b = -1, sa = 0, sb = 0;

	*span = 1;
	gl_line(s, n, &a, &sa);
	gl_line(e, n, &b, &sb);
	if (a >= 0 && b >= 0) {
		if (b <= a)
			b = a + 1;
		*start = a;
		*span = b - a;
	} else if (a >= 0) {
		*start = a;
		*span = sb > 0 ? sb : 1;
	} else if (b >= 0) {
		*span = sa > 0 ? sa : 1;
		*start = b - *span;
		if (*start < 0) {
			*start = 0;
			*span = b > 0 ? b : 1;
		}
	} else {
		*start = -1;
		*span = sa > 0 ? sa : sb > 0 ? sb : 1;
	}
	if (*span > FG_MAX_COLS)
		*span = FG_MAX_COLS;
}

/* the items placed in the grid: *nrows, *ncols (grown as the items
 * need, up to the caps); 0, or -1 */
static int grid_place(struct fgitem *it, int n, int *ncols, int explicit_rows,
	const struct area *ar, int nar, int flow, int *nrows)
{
	unsigned char *occ = NULL;
	int cap = 0, i, k, cr = 0, cc = 0, rows = 0, cols = *ncols;
	int bycol = (flow & CSS_GF_COLUMN) != 0, dense = (flow & CSS_GF_DENSE) != 0;

	if (cols < 1)
		cols = 1;
	if (bycol && explicit_rows < 1)
		explicit_rows = 1;
	/* where the sheet says: by the name of an area, by lines */
	for (i = 0; i < n; i++) {
		struct fgitem *t = &it[i];
		int rstart, cstart;

		t->placed = 0;
		t->r = t->c = -1;
		t->rs = t->cs = 1;
		if ((t->cb.set3 & CSS_B3_GAREA) && t->cb.garea) {
			for (k = 0; k < nar; k++)
				if (ar[k].name == t->cb.garea)
					break;
			if (k < nar) {
				t->r = ar[k].r0;
				t->c = ar[k].c0;
				t->rs = ar[k].r1 - ar[k].r0;
				t->cs = ar[k].c1 - ar[k].c0;
				t->placed = 1;
			}
			continue;
		}
		gl_place(t->cb.gl[0], t->cb.gl[1], cols, &cstart, &t->cs);
		gl_place(t->cb.gl[2], t->cb.gl[3], explicit_rows, &rstart, &t->rs);
		if (cstart >= 0 && cstart + t->cs > FG_MAX_COLS)
			cstart = FG_MAX_COLS - t->cs;
		t->c = cstart;
		t->r = rstart;
		if (rstart >= 0 && cstart >= 0)
			t->placed = 1;
		else if (rstart >= 0)
			t->placed = 2;
		else if (cstart >= 0)
			t->placed = 3;
	}
	for (i = 0; i < n; i++)
		if (it[i].placed == 1) {
			if (it[i].r + it[i].rs > FG_MAX_ROWS || occ_grow(&occ, &cap, it[i].r + it[i].rs) < 0)
				goto fail;
			occ_take(occ, it[i].r, it[i].c, it[i].rs, it[i].cs);
			if (it[i].r + it[i].rs > rows)
				rows = it[i].r + it[i].rs;
			if (it[i].c + it[i].cs > cols)
				cols = it[i].c + it[i].cs;
		}
	/* those with a row (column) only: in it, the first place free */
	for (i = 0; i < n; i++) {
		struct fgitem *t = &it[i];

		if (t->placed != (bycol ? 3 : 2))
			continue;
		if (bycol) {
			int r;

			if (occ_grow(&occ, &cap, FG_MAX_ROWS < explicit_rows + t->rs ? FG_MAX_ROWS : explicit_rows + t->rs) < 0)
				goto fail;
			for (r = 0; ; r++) {
				if (r + t->rs > FG_MAX_ROWS)
					goto fail;
				if (occ_grow(&occ, &cap, r + t->rs) < 0)
					goto fail;
				if (occ_free(occ, cap, r, t->c, t->rs, t->cs))
					break;
			}
			t->r = r;
		} else {
			int c;

			if (occ_grow(&occ, &cap, t->r + t->rs) < 0)
				goto fail;
			for (c = 0; c + t->cs <= FG_MAX_COLS; c++)
				if (occ_free(occ, cap, t->r, c, t->rs, t->cs))
					break;
			if (c + t->cs > FG_MAX_COLS)
				goto fail;
			t->c = c;
			if (c + t->cs > cols)
				cols = c + t->cs;
		}
		t->placed = 1;
		occ_take(occ, t->r, t->c, t->rs, t->cs);
		if (t->r + t->rs > rows)
			rows = t->r + t->rs;
	}
	/* the rest in order, from the cursor on (dense: from the start) */
	for (i = 0; i < n; i++) {
		struct fgitem *t = &it[i];
		int r, c;

		if (t->placed == 1)
			continue;
		if (dense) {
			cr = 0;
			cc = 0;
		}
		if (!bycol) {
			if (t->cs > cols)
				t->cs = cols;
			if (t->placed == 3) {
				/* its column known: the next row it fits in */
				c = t->c;
				if (c + t->cs > cols)
					cols = c + t->cs;
				r = cr + (c < cc ? 1 : 0);
				for (;; r++) {
					if (occ_grow(&occ, &cap, r + t->rs) < 0)
						goto fail;
					if (occ_free(occ, cap, r, c, t->rs, t->cs))
						break;
				}
				cr = r;
				cc = c;
			} else {
				r = cr;
				c = cc;
				for (;;) {
					if (c + t->cs > cols) {
						r++;
						c = 0;
						continue;
					}
					if (occ_grow(&occ, &cap, r + t->rs) < 0)
						goto fail;
					if (occ_free(occ, cap, r, c, t->rs, t->cs))
						break;
					c++;
				}
				cr = r;
				cc = c;
			}
			cc = c + t->cs;
		} else {
			if (t->rs > explicit_rows)
				t->rs = explicit_rows;
			if (t->placed == 2) {
				r = t->r;
				c = cc + (r < cr ? 1 : 0);
				for (;; c++) {
					if (c + t->cs > FG_MAX_COLS)
						goto fail;
					if (occ_grow(&occ, &cap, r + t->rs) < 0)
						goto fail;
					if (occ_free(occ, cap, r, c, t->rs, t->cs))
						break;
				}
				cc = c;
				cr = r;
			} else {
				c = cc;
				r = cr;
				for (;;) {
					if (r + t->rs > explicit_rows) {
						c++;
						r = 0;
						continue;
					}
					if (c + t->cs > FG_MAX_COLS)
						goto fail;
					if (occ_grow(&occ, &cap, r + t->rs) < 0)
						goto fail;
					if (occ_free(occ, cap, r, c, t->rs, t->cs))
						break;
					r++;
				}
				cc = c;
				cr = r;
			}
			cr = r + t->rs;
			if (c + t->cs > cols)
				cols = c + t->cs;
		}
		t->r = r;
		t->c = c;
		t->placed = 1;
		occ_take(occ, r, c, t->rs, t->cs);
		if (r + t->rs > rows)
			rows = r + t->rs;
	}
	xfree(occ);
	*ncols = cols;
	*nrows = rows;
	return 0;
fail:
	xfree(occ);
	return -1;
}

/* the columns' widths from their tracks and what is in them: 0, or -1
 * (too narrow: as blocks) */
static int grid_cols(struct lay *L, struct track *tr, int ncols, struct fgitem *it, int n,
	int avail, int cgap, int jc)
{
	int c, i, live = 0, anyfr = 0, G;
	long need = 0, want = 0, F = 0, frlo = 0, space, left;

	for (c = 0; c < ncols; c++) {
		struct track *t = &tr[c];

		if (L->measure)
			t->fr = 0;	/* (as wide as what is in it, no share yet) */
		t->empty = 1;
		t->lo = t->fixed >= 0 ? t->fixed : t->minpx >= 0 ? t->minpx : 0;
		/* (minmax(a, b), both lengths: b; fit-content(b): what is in
		 * it, b at most) */
		t->hi = t->fixed >= 0 ? t->fixed
			: t->maxpx >= 0 && t->minpx >= 0 ? t->maxpx : 0;
	}
	for (i = 0; i < n; i++)
		for (c = it[i].c; c < it[i].c + it[i].cs && c < ncols; c++)
			tr[c].empty = 0;
	/* what the items in one column each need: its narrowest, its widest */
	for (i = 0; i < n; i++) {
		struct track *t;
		int cmin = it[i].minw + it[i].ex_w, cmax = it[i].maxw + it[i].ex_w;

		if (it[i].cs != 1 || it[i].c >= ncols)
			continue;
		t = &tr[it[i].c];
		if (t->fixed >= 0)
			continue;
		if (t->minpx < 0 && cmin > t->lo)
			t->lo = cmin;
		if (t->fr)
			continue;
		if (t->kind == TK_MINC) {
			if (cmin > t->hi)
				t->hi = cmin;
		} else if (t->maxpx < 0) {
			if (cmax > t->hi)
				t->hi = cmax;
		} else if (t->minpx < 0 && cmax > t->hi)
			t->hi = cmax < t->maxpx ? cmax : t->maxpx;
	}
	/* one spanning columns: what they lack together, shared */
	for (i = 0; i < n; i++) {
		int have_lo = 0, have_hi = 0, nfree = 0, cmin, cmax, extra;

		if (it[i].cs < 2)
			continue;
		cmin = it[i].minw + it[i].ex_w;
		cmax = it[i].maxw + it[i].ex_w;
		for (c = it[i].c; c < it[i].c + it[i].cs && c < ncols; c++) {
			have_lo += tr[c].lo + (c > it[i].c ? cgap : 0);
			have_hi += tr[c].hi + (c > it[i].c ? cgap : 0);
			nfree += tr[c].fixed < 0;
		}
		if (nfree == 0)
			continue;
		if ((extra = cmin - have_lo) > 0)
			for (c = it[i].c; c < it[i].c + it[i].cs && c < ncols; c++)
				if (tr[c].fixed < 0 && tr[c].minpx < 0)
					tr[c].lo += extra / nfree + (extra % nfree > 0);
		if ((extra = cmax - have_hi) > 0)
			for (c = it[i].c; c < it[i].c + it[i].cs && c < ncols; c++)
				if (tr[c].fixed < 0 && !tr[c].fr && tr[c].maxpx < 0)
					tr[c].hi += extra / nfree + (extra % nfree > 0);
	}
	for (c = 0; c < ncols; c++) {
		struct track *t = &tr[c];

		if (t->fit && t->empty) {
			t->w = 0;	/* (auto-fit: collapsed) */
			continue;
		}
		live++;
		if (t->hi < t->lo)
			t->hi = t->lo;
		if (t->fixed >= 0)
			F += t->fixed;
		else if (t->fr) {
			anyfr = 1;
			frlo += t->lo;
		} else {
			need += t->lo;
			want += t->hi;
		}
	}
	G = live > 1 ? (live - 1) * cgap : 0;
	space = avail - G - F - frlo;
	if (need > space || (anyfr == 0 && need + 0 > space))
		return -1;
	/* the inflexible ones: as wide as they would be, if that fits, else
	 * their narrowest and a share of what is left */
	for (c = 0; c < ncols; c++) {
		struct track *t = &tr[c];

		if ((t->fit && t->empty) || t->fixed >= 0 || t->fr)
			continue;
		t->w = want <= space ? t->hi : t->lo + (want > need
			? (int)((long)(t->hi - t->lo) * (space - need) / (want - need)) : 0);
	}
	for (c = 0; c < ncols; c++)
		if (tr[c].fixed >= 0 && !(tr[c].fit && tr[c].empty))
			tr[c].w = tr[c].fixed;
	left = avail - G;
	for (c = 0; c < ncols; c++)
		if (!tr[c].fr && !(tr[c].fit && tr[c].empty))
			left -= tr[c].w;
	if (L->measure)
		left = 0;
	if (anyfr) {
		/* the flexible ones share what is left; one whose narrowest is
		 * more than its share keeps that, and the others share the rest */
		int pass, fixed_any;

		for (c = 0; c < ncols; c++)
			tr[c].x = 0;	/* (x as "settled" meanwhile) */
		for (pass = 0; pass < 8; pass++) {
			long frsum = 0;

			fixed_any = 0;
			for (c = 0; c < ncols; c++)
				if (tr[c].fr && !tr[c].x && !(tr[c].fit && tr[c].empty))
					frsum += tr[c].fr;
			if (frsum == 0)
				break;
			for (c = 0; c < ncols; c++) {
				struct track *t = &tr[c];
				int share;

				if (!t->fr || t->x || (t->fit && t->empty))
					continue;
				share = (int)((left > 0 ? left : 0) * t->fr / frsum);
				if (share < t->lo) {
					t->w = t->lo;
					t->x = 1;
					left -= t->lo;
					fixed_any = 1;
				} else
					t->w = share;
			}
			if (!fixed_any)
				break;
		}
	} else if (left > 0 && jc != CSS_JC_START && jc != CSS_JC_END && jc != CSS_JC_CENTER
		&& jc != CSS_JC_BETWEEN && jc != CSS_JC_AROUND && jc != CSS_JC_EVENLY) {
		/* auto tracks stretch to fill the room */
		int na = 0;

		for (c = 0; c < ncols; c++)
			if (tr[c].fixed < 0 && tr[c].kind == TK_AUTO && tr[c].maxpx < 0
				&& !(tr[c].fit && tr[c].empty))
				na++;
		if (na)
			for (c = 0; c < ncols; c++)
				if (tr[c].fixed < 0 && tr[c].kind == TK_AUTO && tr[c].maxpx < 0
					&& !(tr[c].fit && tr[c].empty))
					tr[c].w += (int)(left / na);
		left = 0;
	}
	/* where each starts: the gaps between, what is left as
	 * justify-content says */
	{
		int x, between = cgap;

		if (anyfr)
			left = 0;
		fg_justify(jc, left, live, &x, &between);
		for (c = 0; c < ncols; c++) {
			tr[c].x = x;
			if (!(tr[c].fit && tr[c].empty))
				x += tr[c].w + between;
		}
	}
	return 0;
}

/*
 * Element id, a grid container (b: its box, open: the layout is inside
 * it), its items (depth: theirs) laid out in its cells: 1, or 0 when
 * they are to be laid out as blocks.
 */
static int css_grid(struct lay *L, nodeid id, int depth, const struct css_box *b)
{
	nodeid nodes[FG_MAX_ITEMS], later[FG_LATER];
	struct fgitem *it = NULL;
	struct fitem *fi = NULL;
	struct fgrun *run = NULL;
	struct lay *S = NULL;
	struct track *tr, *rt;
	struct area ar[FG_MAX_AREAS];
	int n = 0, nlater = 0, nrun = 0, i, avail, rgap, cgap, rc = -1, ncols = 0, nrows = 0;
	int nar = 0, arows = 0, acols = 0, nrt = 0, xrows, c, r;
	int attr = L->attr, face = L->face, fg = L->fg, indent = L->indent;
	unsigned short link = L->link;
	int jc = (b->set3 & CSS_B3_JC) ? b->jc : 0;
	int ai = (b->set3 & CSS_B3_AI) ? b->ai : CSS_AL_STRETCH;
	int ji = (b->set3 & CSS_B3_JI) ? b->ji : CSS_AL_STRETCH;
	int flow = (b->set3 & CSS_B3_GFLOW) ? b->gflow : 0;
	long *rh = NULL, *ry = NULL;

	if (L->pre || L->cell || L->gdepth >= FLOAT_DEPTH || depth >= MAX_DEPTH - 1)
		return 0;
	if (fg_gather(L, id, nodes, &n, later, &nlater, 0) < 0 || n == 0)
		return 0;
	avail = fg_setup(L, b, &rgap, &cgap);
	if (avail < 1)
		return 0;
	if ((tr = xmalloc(2 * FG_MAX_COLS * sizeof *tr)) == NULL)
		return 0;
	rt = tr + FG_MAX_COLS;
	/* the template: the columns, the rows (their lengths only), the
	 * areas (which give columns and rows of their own) */
	if ((b->set3 & CSS_B3_AREAS) && b->tpl[2]) {
		nar = fg_areas(b->tpl[2], b->tpl_n[2], ar, FG_MAX_AREAS, &arows, &acols);
		if (nar < 0)
			goto out;
	}
	if ((b->set3 & CSS_B3_TCOLS) && b->tpl[0])
		ncols = fg_tracks(L, b->tpl[0], b->tpl_n[0], avail, cgap, tr, FG_MAX_COLS, 0);
	if (ncols < 0)
		goto out;
	if ((b->set3 & CSS_B3_TROWS) && b->tpl[1])
		nrt = fg_tracks(L, b->tpl[1], b->tpl_n[1], 0, rgap, rt, FG_MAX_COLS, 0);
	if (nrt < 0)
		nrt = 0;
	for (c = ncols; c < acols && c < FG_MAX_COLS; c++) {
		memset(&tr[c], 0, sizeof tr[c]);
		tr[c].fixed = tr[c].minpx = tr[c].maxpx = -1;
	}
	if (acols > ncols)
		ncols = acols < FG_MAX_COLS ? acols : FG_MAX_COLS;
	xrows = arows > nrt ? arows : nrt;	/* (the explicit rows) */
	if (ncols == 0 && !(flow & CSS_GF_COLUMN)) {
		/* (no columns said: one, auto) */
		memset(&tr[0], 0, sizeof tr[0]);
		tr[0].fixed = tr[0].minpx = tr[0].maxpx = -1;
		ncols = 1;
	}
	it = xmalloc((size_t)n * sizeof *it);
	fi = xmalloc((size_t)n * sizeof *fi);
	run = xmalloc((size_t)n * sizeof *run);
	S = xmalloc(sizeof *S);
	if (!it || !fi || !run || !S)
		goto out;
	memset(fi, 0, (size_t)n * sizeof *fi);
	for (i = 0; i < n; i++)
		fg_item(L, &it[i], &fi[i], nodes[i], avail);
	fg_order(it, fi, n);
	{
		int explicit = ncols;

		if (grid_place(it, n, &ncols, xrows, ar, nar, flow, &nrows) < 0 || nrows < 1)
			goto out;
		/* columns the items made beyond the template: auto, or as
		 * grid-auto-columns says */
		for (c = explicit; c < ncols; c++) {
			memset(&tr[c], 0, sizeof tr[c]);
			tr[c].fixed = tr[c].minpx = tr[c].maxpx = -1;
			if ((b->set3 & CSS_B3_ACOLS) && b->acols.u != CSS_U_AUTO)
				tr[c].minpx = box_units(L, b->acols, avail);
		}
	}
	for (i = 0; i < n; i++)
		if (fg_measure(L, S, &it[i], &fi[i], avail) < 0)
			goto out;
	if (grid_cols(L, tr, ncols, it, n, avail, cgap, jc) < 0)
		goto out;
	{
		/* (what the page can't be narrower than: the columns' narrowest) */
		long mc = 0;
		int live = 0;

		/* (an auto-fill, auto-fit repeat: once, as a narrower page would
		 * have it) */
		for (c = 0; c < ncols; c++)
			if (!(tr[c].fit && tr[c].empty) && tr[c].rep <= 1) {
				mc += tr[c].fixed >= 0 ? tr[c].fixed : tr[c].lo;
				live++;
			}
		if (live > 1)
			mc += (long)(live - 1) * cgap;
		if (mc > L->p->min_w)
			L->p->min_w = (int)mc;
	}
	/* each item at its columns' width (or shrunk to fit, if justified
	 * in its cell) */
	for (i = 0; i < n; i++) {
		struct fgitem *t = &it[i];
		int cw = 0, w, j;

		for (c = t->c; c < t->c + t->cs && c < ncols; c++)
			cw += tr[c].w + (c > t->c && !(tr[c].fit && tr[c].empty) ? cgap : 0);
		j = t->justify ? t->justify : ji;
		w = cw - t->ex_w;
		if (t->has_w)
			w = box_w(L, &t->cb, t->cb.w, cw);
		else if (j != CSS_AL_STRETCH || t->am[0] || t->am[1])
			w = t->maxw < w ? t->maxw : w;
		w = clamp_w(L, &t->cb, cw, w);
		if (w > cw - t->ex_w)
			w = cw - t->ex_w;
		if (fg_lay(L, S, t, &fi[i], w) < 0)
			goto out;
		fi[i].x = tr[t->c].x;
		if (t->am[0] && t->am[1])
			fi[i].x += (cw - w - t->ex_w) / 2;
		else if (t->am[0])
			fi[i].x += cw - w - t->ex_w;
		else if (j == CSS_AL_CENTER)
			fi[i].x += (cw - w - t->ex_w) / 2;
		else if (j == CSS_AL_END)
			fi[i].x += cw - w - t->ex_w;
	}
	/* the rows' heights: the template's, grid-auto-rows', their items';
	 * one spanning rows lengthens the last of them */
	rh = xmalloc((size_t)nrows * sizeof *rh);
	ry = xmalloc((size_t)nrows * sizeof *ry);
	if (!rh || !ry)
		goto out;
	for (r = 0; r < nrows; r++) {
		rh[r] = 0;
		if (r < nrt && rt[r].fixed >= 0)
			rh[r] = rt[r].fixed;
		else if (r < nrt && rt[r].minpx >= 0)
			rh[r] = rt[r].minpx;
		else if (r >= xrows && (b->set3 & CSS_B3_AROWS) && b->arows.u != CSS_U_AUTO)
			rh[r] = box_units(L, b->arows, 0);
	}
	for (i = 0; i < n; i++)
		if (it[i].rs == 1 && it[i].h + it[i].ex_h > rh[it[i].r])
			rh[it[i].r] = it[i].h + it[i].ex_h;
	for (i = 0; i < n; i++) {
		long have = 0;
		int k;

		if (it[i].rs == 1)
			continue;
		for (k = it[i].r; k < it[i].r + it[i].rs && k < nrows; k++)
			have += rh[k] + (k > it[i].r ? rgap : 0);
		if (it[i].h + it[i].ex_h > have)
			rh[k - 1] += it[i].h + it[i].ex_h - have;
	}
	/* the rows in groups: cut wherever no item spans from one row to the
	 * next; each item's place across its rows: stretched to them, or at
	 * their top, middle or bottom */
	for (r = 0; r < nrows; ) {
		int r0 = r, r1, k;
		long y;

		for (r1 = r0 + 1; r1 < nrows; r1++) {
			int spans = 0;

			for (i = 0; i < n && !spans; i++)
				spans = it[i].r < r1 && it[i].r + it[i].rs > r1;
			if (!spans)
				break;
		}
		for (k = r0, y = 0; k < r1; k++) {
			ry[k] = y;
			y += rh[k] + (k + 1 < r1 ? rgap : 0);
		}
		for (i = 0; i < n; i++) {
			struct fgitem *t = &it[i];
			long ch = 0, outer;
			int a;

			if (t->r < r0 || t->r >= r1)
				continue;
			for (k = t->r; k < t->r + t->rs && k < r1; k++)
				ch += rh[k] + (k > t->r ? rgap : 0);
			a = t->align ? t->align : ai;
			outer = t->h + t->ex_h;
			fi[i].y = ry[t->r];
			if (a == CSS_AL_STRETCH && !t->has_h) {
				t->h = ch - t->ex_h;
				fi[i].h = t->h;
			} else if (a == CSS_AL_CENTER)
				fi[i].y += (ch - outer) / 2;
			else if (a == CSS_AL_END)
				fi[i].y += ch - outer;
		}
		run[nrun].start = r0;
		run[nrun].end = r1;
		run[nrun].H = y;
		nrun++;
		r = r1;
	}
	rc = 0;
	/* into the page: each group a run of its items */
	float_flush(L);
	block_break(L, 0);
	for (r = 0; r < nrun && !L->stop; r++) {
		const struct fgrun *g = &run[r];
		struct fitem *one;
		int any = 0, k;

		for (i = 0; i < n; i++)
			any += it[i].r >= g->start && it[i].r < g->end;
		if (r)
			vspace(L, rgap);
		if (any == 0 || (one = xmalloc((size_t)any * sizeof *one)) == NULL) {
			vspace(L, (int)g->H);
			continue;
		}
		for (i = 0, k = 0; i < n; i++)
			if (it[i].r >= g->start && it[i].r < g->end)
				one[k++] = fi[i];
		float_emit(L, one, any, g->H);
		for (i = 0, k = 0; i < n; i++)
			if (it[i].r >= g->start && it[i].r < g->end) {
				fi[i] = one[k++];
				layout_free(&fi[i].gc.pg);
				xfree(fi[i].gc.lmap);
				fi[i].gc.lmap = NULL;
			}
		xfree(one);
	}
	fg_close(L, indent, attr, face, fg, link);
out:
	xfree(S);
	xfree(rh);
	xfree(ry);
	fg_free(fi, n);
	xfree(it);
	xfree(run);
	xfree(tr);
	if (rc < 0)
		return 0;
	fg_later(L, later, nlater, depth);
	return 1;
}

/* element id, a flex container or grid entered (its box open): its items
 * laid out, depth: theirs; 1, or 0 when they are to be its children as
 * they come (blocks) */
static int fg_items(struct lay *L, nodeid id, int depth)
{
	struct css_box bx;
	struct eattr ea;

	scan_attrs(L->d, id, &ea);
	if (!el_box(L, id, &ea, &bx) || !(bx.set & CSS_B_DISP))
		return 0;
	if (bx.disp == CSS_DI_FLEX || bx.disp == CSS_DI_INLINE_FLEX)
		return css_flex(L, id, depth, &bx);
	if (bx.disp == CSS_DI_GRID || bx.disp == CSS_DI_INLINE_GRID)
		return css_grid(L, id, depth, &bx);
	return 0;
}

/*
 * A block that clears the float beside the text (b: its box): below it.
 * CSS's clearance: its border goes where it would have (its top margin
 * collapsed with those just above), or lower, at the float's foot - its
 * margin then taken into the clearance, not added below the float.
 */
static void clear_floats(struct lay *L, const struct css_box *b)
{
	long before, after, hyp, pos, neg;
	int m0;

	if (L->fl == NULL || L->m == NULL) {
		float_flush(L);
		return;
	}
	flush_blank(L);
	m0 = (b->set & CSS_B_M(0)) ? box_units(L, b->m[0], L->width - L->indent) : 0;
	before = lines_h(L, L->fl_line0);
	/* (where its border would be: the bottom of what's above, the
	 * margins between collapsed with its own) */
	pos = L->gap > m0 ? L->gap : m0;
	neg = L->mneg < m0 ? L->mneg : m0;
	if (pos < 0)
		pos = 0;
	if (neg > 0)
		neg = 0;
	hyp = before - (L->gap - L->cut) + pos + neg;
	float_flush(L);
	after = lines_h(L, L->fl_line0);
	if (hyp > after)
		push_spacer(L, hyp - after);
	/* (its margin is spent: margin() adds nothing for it) */
	L->gap = m0 > 0 ? m0 : 0;
	L->mneg = 0;
	L->cut = 0;
	L->gap_from = L->p->nlines;
	L->ntop_pend = 0;
}

/* --- positioned elements: layers --------------------------------------- */

/* a box 1 unit wide or less: text "visually hidden" for screen readers
 * (width: 1px; overflow: hidden...), which stays in the text (see css.c:
 * there's no icon here to stand for it) */
static int tiny_box(const struct lay *L, const struct css_box *b)
{
	return (b->set & CSS_B_W) && b->w.u != CSS_U_AUTO && b->w.u != CSS_U_PCT
		&& box_units(L, b->w, 0) <= 1;
}

/* the top, right, bottom and left a box says (has[i]: said, not auto), in
 * units of a containing block w x h */
static void offsets(const struct lay *L, const struct css_box *b, int w, long h,
	int *off, int *has)
{
	int i;

	for (i = 0; i < 4; i++) {
		has[i] = (b->set & CSS_B_OFF(i)) && b->off[i].u != CSS_U_AUTO
			&& b->off[i].u != CSS_U_NONE;
		off[i] = has[i] ? box_units(L, b->off[i], i % 2 ? w : (int)h) : 0;
	}
}

/* the look an element laid out on its own page starts from: L's now */
static void look_save(const struct lay *L, struct pend *pe)
{
	pe->attr = (unsigned char)L->attr;
	pe->face = (unsigned char)L->face;
	pe->family = (unsigned char)L->family;
	pe->fg = (unsigned char)L->fg;
	pe->nomarker = (unsigned char)L->nomarker;
	pe->fsz = (short)L->fsz;
	pe->cfsz = (short)L->cfsz;
	pe->lh = L->lh;
}

static void look_swap(struct lay *L, struct pend *pe)
{
	struct pend t = *pe;

	look_save(L, &t);
	L->attr = pe->attr;
	L->face = pe->face;
	L->family = pe->family;
	L->fg = pe->fg;
	L->nomarker = pe->nomarker;
	L->fsz = pe->fsz;
	L->cfsz = pe->cfsz;
	L->lh = pe->lh;
	*pe = t;
}

/* page pg's own background and border, under what's in it (its content's
 * top left is its origin) */
static void layer_boxes(struct page *pg, const int *bw, const int *pd, int w,
	long h, unsigned long bg, const unsigned long *bc, unsigned bgi)
{
	static const int side[5] = { 0, 0, 2, 3, 1 };
	struct lbox *b;
	int bx = -(bw[3] + pd[3]), bwid = bw[3] + pd[3] + w + pd[1] + bw[1], i;
	long by = -(bw[0] + pd[0]), bht = bw[0] + pd[0] + h + pd[2] + bw[2];

	b = xrealloc(pg->boxes, (pg->nboxes + 5) * sizeof *b);
	if (b == NULL)
		return;
	memmove(b + 5, b, pg->nboxes * sizeof *b);
	memset(b, 0, 5 * sizeof *b);
	for (i = 0; i < 5; i++) {
		b[i].bg = i ? bc[side[i]] : bg;
		b[i].border_rgb = LBOX_NONE;
		b[i].x = bx;
		b[i].dy = by;
		b[i].w = bwid;
		b[i].h = bht;
	}
	b[0].bgi = (unsigned short)bgi;
	b[1].h = bw[0];
	b[2].dy = by + bht - bw[2];
	b[2].h = bw[2];
	b[3].w = bw[3];
	b[4].x = bx + bwid - bw[1];
	b[4].w = bw[1];
	pg->boxes = b;
	pg->nboxes += 5;
	pg->boxes_cap = pg->nboxes;
}

/* how far page pg reaches: across (*w, if more), its lines (boxes: need_w
 * has those that say how wide they are, and floats; a block's is as wide
 * as it's let be); down (*h, if more), its lines and its boxes */
static void page_extent(const struct lay *L, const struct page *pg, int *w, long *h)
{
	unsigned long ln;
	long y = 0, *tops;
	int lw, word;

	tops = xmalloc((pg->nlines + 1) * sizeof *tops);
	for (ln = 0; ln < pg->nlines; ln++) {
		if (tops)
			tops[ln] = y;
		if (pg->heights)
			y += pg->heights[ln].height;
		if (w) {
			line_widths(L, pg, ln, &lw, &word);
			if (lw > *w)
				*w = lw;
		}
	}
	if (tops)
		tops[pg->nlines] = y;
	if (h && y > *h)
		*h = y;
	for (ln = 0; ln < pg->nboxes; ln++) {
		const struct lbox *b = &pg->boxes[ln];

		if (h && tops && b->line <= pg->nlines
			&& tops[b->line] + b->dy + b->h > *h)
			*h = tops[b->line] + b->dy + b->h;
	}
	xfree(tops);
}

/* the colours of page pg's spans (and its layers', already its own) as
 * pal has them, into page p's palette: the screen has the page's */
static void layer_colors(struct page *pg, const unsigned long *pal, struct page *p)
{
	unsigned long i;

	for (i = 0; i < pg->nspans; i++)
		if (pg->spans[i].color && pal)
			pg->spans[i].color = (unsigned char)page_color(p,
				pal[pg->spans[i].color - 1]);
	for (i = 0; i < pg->nlayers; i++)
		layer_colors(&pg->layers[i].pg, pal, p);
}

#define LAYER_FAR	3000		/* units: a layer so far below the page is out of sight
					 * on purpose */
#define LAYER_NARROW	80		/* units: narrower, it is looked at closely */

/*
 * Element pe->node on a page of its own, a layer of L's page: absolute
 * (or fixed) in containing block cb, or (rel) relative, moved by its
 * offsets from where it is in the flow (cb: the room there, its top on
 * line cb->line).
 */
static void lay_layer(struct lay *L, struct pend *pe, const struct cbox *cb,
	int rel)
{
	struct page *p = L->p;
	struct css_box b;
	struct eattr ea;
	struct gcell gc;
	struct lay *S;
	struct llayer *ly;
	int m[4], bw[4], pd[4], off[4], has[4], i, cw, said, shrink, ext_w;
	unsigned long ln, bg, bc[4];
	long h, ext_h, dy;
	int x;

	look_swap(L, pe);
	scan_attrs(L->d, pe->node, &ea);
	el_box(L, pe->node, &ea, &b);
	box_sides(L, &b, cb->w, m, bw, pd);
	if (rel)
		for (i = 0; i < 4; i++)
			if (m[i] < 0)
				m[i] = 0;	/* (as box_open has them) */
	offsets(L, &b, cb->w, rel ? 0 : cb->h, off, has);
	bg = (b.set & CSS_B_BG) && b.bg != CSS_BG_NONE ? b.bg : LBOX_NONE;
	if (bg != LBOX_NONE && dark(bg))
		L->attr |= SA_ONDARK;
	ext_w = m[1] + m[3] + bw[1] + bw[3] + pd[1] + pd[3];
	said = (b.set & CSS_B_W) && b.w.u != CSS_U_AUTO;
	shrink = 0;
	if (said)
		cw = box_w(L, &b, b.w, cb->w);
	else if (rel || (has[1] && has[3]))
		cw = cb->w - (rel ? 0 : off[1] + off[3]) - ext_w;
	else {
		/* shrunk to fit, in the room from where it starts */
		cw = (has[3] ? cb->w - off[3] : has[1] ? cb->w - off[1]
			: cb->x + cb->w - pe->x) - ext_w;
		shrink = 1;
	}
	cw = clamp_w(L, &b, cb->w, cw);
	if (cw < 1)
		cw = 1;
	S = xmalloc(sizeof *S);
	memset(&gc, 0, sizeof gc);
	gc.node = pe->node;
	if (S && shrink && cw < LAYER_NARROW) {
		/* hardly any room: as wide as its longest word or picture
		 * even so */
		int w, word, min = 0;

		gc.measure = 1;
		if (lay_cell(L, S, &gc, LAYER_NARROW * 4, 0, 0, pd) == 0) {
			for (ln = 0; ln < gc.pg.nlines; ln++) {
				line_widths(L, &gc.pg, ln, &w, &word);
				if (word > min)
					min = word;
			}
			if (gc.pg.min_w > min)
				min = gc.pg.min_w;
			if (cw < min)
				cw = clamp_w(L, &b, cb->w, min);
		}
		if (cw < 1)
			cw = 1;
	}
	gc.measure = shrink;
	/* (measuring: lines aren't centred or put right, see lay_cell) */
	if (S == NULL || lay_cell(L, S, &gc, cw, 0, !shrink, pd) < 0) {
		layout_free(&gc.pg);
		xfree(S);
		look_swap(L, pe);
		return;
	}
	if (shrink) {
		/* as wide as its widest line or box (right floats were put
		 * left to measure), then laid out again at that */
		int w = gc.pg.need_w;

		page_extent(L, &gc.pg, &w, NULL);
		if ((w = clamp_w(L, &b, cb->w, w)) < 1)
			w = 1;
		if (w < cw)
			cw = w;
		gc.measure = 0;
		if (lay_cell(L, S, &gc, cw, 0, 1, pd) < 0) {
			layout_free(&gc.pg);
			xfree(S);
			look_swap(L, pe);
			return;
		}
	}
	xfree(S);
	/* its height: as it says, or as tall as what's in it (its floats
	 * too: it's a block of its own), or (top and bottom both said)
	 * what's between them */
	h = 0;
	page_extent(L, &gc.pg, NULL, &h);
	if (gc.pg.nlines && gc.pg.gap_line == gc.pg.nlines && h >= gc.pg.gap)
		h -= gc.pg.gap;		/* (its floats' bottom margins) */
	ext_h = m[0] + bw[0] + pd[0] + pd[2] + bw[2] + m[2];
	if ((b.set & CSS_B_H) && b.h.u != CSS_U_AUTO && (b.h.u != CSS_U_PCT || !rel))
		h = box_units(L, b.h, (int)cb->h);
	else if (!rel && has[0] && has[2])
		h = cb->h - off[0] - off[2] - ext_h;
	if ((b.set & CSS_B_MAXH) && b.maxh.u != CSS_U_AUTO
		&& h > box_units(L, b.maxh, (int)cb->h))
		h = box_units(L, b.maxh, (int)cb->h);
	if ((b.set & CSS_B_MINH) && b.minh.u != CSS_U_AUTO
		&& h < box_units(L, b.minh, (int)cb->h))
		h = box_units(L, b.minh, (int)cb->h);
	if (h < 0)
		h = 0;
	side_rgbs(L, &b, bc);
	layer_boxes(&gc.pg, bw, pd, cw, h, bg, bc, bg_pic(L, &b, bw));
	/* where its border box goes */
	ln = cb->line;
	if (rel) {
		dy = cb->dy + m[0] + (has[0] ? off[0] : has[2] ? -off[2] : 0);
		x = cb->x + m[3] + (has[3] ? off[3] : has[1] ? -off[1] : 0);
	} else {
		if (has[0])
			dy = cb->dy + off[0] + m[0];
		else if (has[2])
			dy = cb->dy + cb->h - off[2] - m[2] - (bw[0] + pd[0] + h + pd[2] + bw[2]);
		else {
			ln = pe->line;		/* (where it would have been) */
			dy = m[0];
		}
		if (has[3])
			x = cb->x + off[3] + m[3];
		else if (has[1])
			x = cb->x + cb->w - off[1] - m[1] - (bw[3] + pd[3] + cw + pd[1] + bw[1]);
		else
			x = pe->x + m[3];
	}
	if (GROW(L, layers, layers_cap, p->nlayers + 1, 4) < 0) {
		layout_free(&gc.pg);
		look_swap(L, pe);
		return;
	}
	layer_colors(&gc.pg, gc.pg.palette, p);
	ly = &p->layers[p->nlayers++];
	memset(ly, 0, sizeof *ly);
	ly->pg = gc.pg;
	ly->node = pe->node;
	ly->z = (b.set & CSS_B_Z) ? b.z : 0;
	ly->line = ln;
	ly->dy = dy + bw[0] + pd[0];
	ly->x = x + bw[3] + pd[3];
	if (pe->fixed && (has[0] || has[2])) {
		/* the window's: below its top, or (1 + 1) up from its foot */
		ly->fixed = has[0] ? 1 : 2;
		ly->line = 0;
		if (!has[0])
			ly->dy = -(off[2] + m[2] + bw[2] + pd[2] + h);
	}
	xfree(gc.lmap);
	look_swap(L, pe);
}

/* the absolute (and fixed) ones waiting for containing block cb (-1: the
 * page's; -2: any, the page's end), laid out in c */
static void emit_pend(struct lay *L, int cb, const struct cbox *c)
{
	int i, k = 0;

	for (i = 0; i < L->npend; i++) {
		struct pend pe = L->pend[i];

		if (cb != -2 && pe.cb != cb) {
			L->pend[k++] = pe;
			continue;
		}
		if (pe.fixed) {
			/* (fixed: in the window, as wide as it) */
			struct cbox w;

			w.line = c->line;
			w.dy = 0;
			w.x = 0;
			w.w = L->vw;
			w.h = 0;
			lay_layer(L, &pe, &w, 0);
		} else
			lay_layer(L, &pe, c, 0);
	}
	L->npend = k;
}

/*
 * Does fixed element id (box b) fit the window: no more than a third of
 * its height (known: with the window's)? One that doesn't, kept there,
 * would hide the page under it as it scrolls: a menu or a panel that
 * scripts or a click would open and close, a <details> not folded.
 */
static int fixed_fits(struct lay *L, nodeid id, const struct css_box *b)
{
	struct gcell gc;
	struct lay *S;
	int m[4], bw[4], pd[4], w;
	long h = 0;

	if (L->m == NULL || L->m->view_h <= 0 || (S = xmalloc(sizeof *S)) == NULL)
		return 1;
	box_sides(L, b, L->vw, m, bw, pd);
	w = (b->set & CSS_B_W) && b->w.u != CSS_U_AUTO ? box_units(L, b->w, L->vw)
		: L->vw - m[1] - m[3] - bw[1] - bw[3] - pd[1] - pd[3];
	memset(&gc, 0, sizeof gc);
	gc.node = id;
	if (lay_cell(L, S, &gc, w > 1 ? w : 1, 0, 1, NULL) == 0)
		page_extent(L, &gc.pg, NULL, &h);
	layout_free(&gc.pg);
	xfree(S);
	return h + bw[0] + pd[0] + pd[2] + bw[2] <= L->m->view_h / 3;
}

/*
 * ... or is it a tall one at a side of it, no wider than a quarter? The page
 * leaves room for that: it goes beside the text, at the page's top (not kept in
 * the window, whose height it may be past).
 */
static int side_panel(const struct lay *L, const struct css_box *b)
{
	int off[4], has[4];

	offsets(L, b, L->vw, 0, off, has);
	return (b->set & CSS_B_W) && b->w.u != CSS_U_AUTO && (has[1] || has[3])
		&& (has[0] || has[2]) && box_units(L, b->w, L->vw) <= L->vw / 4;
}

/*
 * Positioned element id (box b) as enter() meets it: an absolute or fixed
 * one waits for its containing block's end; a block moved by top, left...
 * (relative) is laid out now, as a layer over the room it keeps. 1 when
 * it's taken care of so, 0 when it goes in the flow (a containing block
 * at most).
 */
static int positioned(struct lay *L, nodeid id, const struct css_box *b,
	int block)
{
	struct pend pe;
	int side = 0;

	memset(&pe, 0, sizeof pe);
	pe.node = id;
	look_save(L, &pe);
	if (b->pos == CSS_PO_ABSOLUTE || b->pos == CSS_PO_FIXED) {
		if (!out_of_flow(L, b))
			return 0;
		if (b->pos == CSS_PO_FIXED && !fixed_fits(L, id, b)
			&& !(side = side_panel(L, b)))
			return 0;
		if (L->npend == L->pend_cap) {
			int n = L->pend_cap ? L->pend_cap * 2 : 8;
			struct pend *q = xrealloc(L->pend, (size_t)n * sizeof *q);

			if (q == NULL)
				return 0;
			L->pend = q;
			L->pend_cap = n;
		}
		pe.cb = side ? -1 : L->cb_top;
		pe.fixed = b->pos == CSS_PO_FIXED && !side;
		/* its static position: a block's on the next line, an inline's
		 * where the text has got to; in an inline containing block,
		 * where that starts */
		if (L->cb_top >= 0 && L->st[L->cb_top].cb == 2) {
			pe.line = L->st[L->cb_top].cb_in->line;
			pe.x = L->st[L->cb_top].cb_in->x;
		} else if (block || !L->line_open) {
			pe.line = here_line(L) + (L->line_open ? 1 : 0);
			pe.x = L->indent;
		} else {
			pe.line = here_line(L);
			pe.x = L->col;
		}
		L->pend[L->npend++] = pe;
		return 1;
	}
	if (b->pos == CSS_PO_RELATIVE && block) {
		int off[4], has[4], i, moved = 0;
		struct cbox c;
		unsigned long k;

		offsets(L, b, L->width - L->indent, 0, off, has);
		for (i = 0; i < 4; i++)
			moved |= has[i] && off[i] != 0;
		if (!moved)
			return 0;
		/* in the flow: its margins and the room it takes; drawn moved */
		float_flush(L);
		block_break(L, 0);
		flush_blank(L);
		c.line = L->p->nlines;
		c.dy = 0;
		c.x = L->indent;
		c.w = L->width - L->indent;
		c.h = 0;
		k = L->p->nlayers;
		lay_layer(L, &pe, &c, 1);
		if (k < L->p->nlayers && L->p->layers[k].pg.nboxes >= 5) {
			/* the room it keeps: its border box (its first box, see
			 * layer_boxes), its margins around; its top there */
			int m[4], bw[4], pd[4];
			long bh = L->p->layers[k].pg.boxes[0].h;

			box_sides(L, b, c.w, m, bw, pd);
			if (m[0] > 0) {
				margin(L, m[0]);
				L->p->layers[k].dy -= m[0];
			}
			flush_blank(L);
			L->p->layers[k].line = L->p->nlines;
			vspace(L, (int)bh);
			if (m[2] > 0)
				margin(L, m[2]);
		}
		return 1;
	}
	return 0;
}

/* a link of the page or of a layer, as the page's list will have it */
struct lref {
	struct page *pg;		/* whose */
	unsigned long k;		/* its index there */
	unsigned long line;		/* where it is in the page */
};

/* the links of pg's layers (and theirs), at line (their top layer's) */
static unsigned long layer_links(struct page *pg, struct lref *r, unsigned long n,
	long line)
{
	unsigned long i, k;

	for (i = 0; i < pg->nlayers; i++) {
		struct llayer *ly = &pg->layers[i];
		unsigned long at = line >= 0 ? (unsigned long)line
			: ly->fixed ? 0 : ly->line;

		for (k = 0; k < ly->pg.nlinks; k++) {
			r[n].pg = &ly->pg;
			r[n].k = k;
			r[n++].line = at;
		}
		n = layer_links(&ly->pg, r, n, (long)at);
	}
	return n;
}

static unsigned long count_links(const struct page *pg)
{
	unsigned long i, n = 0;

	for (i = 0; i < pg->nlayers; i++)
		n += pg->layers[i].pg.nlinks + count_links(&pg->layers[i].pg);
	return n;
}

/* page pg's spans' links (1-based, its own) as map has them; its layers'
 * by theirs */
static void renumber(struct page *pg, struct lref *r, unsigned long n)
{
	unsigned long i, *map;

	if (pg->nlinks && (map = xmalloc(pg->nlinks * sizeof *map)) != NULL) {
		for (i = 0; i < n; i++)
			if (r[i].pg == pg)
				map[r[i].k] = i;
		for (i = 0; i < pg->nspans; i++)
			if (pg->spans[i].link)
				pg->spans[i].link = (unsigned short)(map[pg->spans[i].link - 1] + 1);
		xfree(map);
	}
	for (i = 0; i < pg->nlayers; i++)
		renumber(&pg->layers[i].pg, r, n);
}

/*
 * The layers' links into the page's list, in the order of the lines they
 * are at (a layer's: the line its top layer hangs from), so that they're
 * chosen and followed as any other; the spans' links renumbered.
 */
static void merge_links(struct lay *L)
{
	struct page *p = L->p;
	unsigned long n = count_links(p), m, i, j, k;
	struct lref *r, *t;
	struct llink *nl;

	if (n == 0 || p->nlinks + n > 0xFFFE)
		return;
	m = p->nlinks + n;
	r = xmalloc(m * sizeof *r);
	t = xmalloc(m * sizeof *t);
	nl = xmalloc(m * sizeof *nl);
	if (r == NULL || t == NULL || nl == NULL) {
		xfree(r);
		xfree(t);
		xfree(nl);
		return;
	}
	for (i = 0; i < p->nlinks; i++) {
		r[i].pg = p;
		r[i].k = i;
		r[i].line = p->links[i].line;
	}
	layer_links(p, r + p->nlinks, 0, -1);
	/* by line, the page's first on a line they share (stable: the
	 * page's are in order, and the layers' are few) */
	for (k = 0; k < m; k++) {
		for (j = k; j > 0 && t[j - 1].line > r[k].line; j--)
			t[j] = t[j - 1];
		t[j] = r[k];
	}
	for (k = 0; k < m; k++) {
		nl[k] = t[k].pg->links[t[k].k];
		nl[k].line = t[k].line;
	}
	renumber(p, t, m);
	xfree(p->links);
	p->links = nl;
	p->nlinks = p->links_cap = m;
	xfree(r);
	xfree(t);
}

int layout_run(struct page *p, const struct doc *d, int width,
	enum term_cs cs, unsigned long max_lines, size_t byte_cap,
	const struct forms *fs)
{
	return layout_run_m(p, d, width, cs, max_lines, byte_cap, fs, NULL);
}

int layout_run_m(struct page *p, const struct doc *d, int width,
	enum term_cs cs, unsigned long max_lines, size_t byte_cap,
	const struct forms *fs, const struct lmetrics *m)
{
	struct lay *L;

#ifdef MANX_BIG
	g_meas_run++;
#endif
	memset(p, 0, sizeof *p);
	p->d = d;
	p->width = width < 10 ? 10 : width;
	p->cs = cs;
	p->byte_cap = byte_cap ? byte_cap : LAYOUT_DEFAULT_CAP;
	p->main_line = -1;
	p->content_line = -1;
	p->page_bg = LBOX_NONE;
	L = xmalloc(sizeof *L);
	if (L == NULL)
		return -1;
	memset(L, 0, sizeof *L);
	L->p = p;
	L->root = p;
	L->d = d;
	L->fs = fs;
	L->m = m;
	L->hov = m != NULL && d->sheet && css_has_hover(d->sheet);
	L->em = m && m->em > 0 ? m->em : 1;
	L->fsz = 120;			/* (the screen's usual 12 pixels) */
	L->cfsz = 160;			/* (a browser's usual 16) */
	L->width = p->width;
	L->base_w = p->width;
	L->vw = m ? p->width : p->width * 8;
	L->max_lines = max_lines;
	L->heading_line = -1;
	L->layers_ok = m != NULL;
	L->cb_top = -1;
	set_span(L);
	if (d->nnodes > 1)
		walk(L, 1, 0);
	end_line(L);
	float_flush(L);
	fl_end(L);
	if (L->npend) {
		/* (absolute ones with no positioned box around: the page's) */
		struct cbox c;

		if (p->nlines == 0) {		/* (nothing else in it: a line to start from) */
			vspace(L, 1);
			end_line(L);
		}
		c.line = 0;
		c.dy = 0;
		c.x = 0;
		c.w = p->width;
		/* (as high as the window: a % or a bottom is of that) */
		c.h = m && m->view_h > 0 ? m->view_h : lines_h(L, 0);
		emit_pend(L, -2, &c);
	}
	xfree(L->pend);
	if (p->nlayers && p->heights) {
		/* the page goes on to where its lowest layer ends (one with
		 * nothing else in it is all layers) */
		long had = lines_h(L, 0), end = had;
		unsigned long i;

		for (i = 0; i < p->nlayers; i++) {
			const struct llayer *y = &p->layers[i];
			long h = 0, top = y->dy;
			unsigned long k;

			if (y->fixed)
				continue;
			for (k = 0; k < y->line && k < p->nlines; k++)
				top += p->heights[k].height;
			page_extent(L, &y->pg, NULL, &h);
			if (top + h > end && top < had + LAYER_FAR)
				end = top + h;
		}
		if (end > had) {
			vspace(L, (int)(end - had));
			end_line(L);
		}
	}
	if (p->nlayers)
		merge_links(L);
	/* (boxes reserved that had nothing to draw in the end: gone) */
	{
		unsigned long i, k = 0;

		for (i = 0; i < p->nboxes; i++) {
			const struct lbox *b = &p->boxes[i];

			if (b->w > 0 && b->h > 0 && (b->bg != LBOX_NONE || b->border || b->bgi))
				p->boxes[k++] = *b;
		}
		p->nboxes = k;
	}
	xfree(L);
	return 0;
}

void layout_free(struct page *p)
{
	xfree(p->text);
	xfree(p->lines);
	xfree(p->heights);
	xfree(p->spans);
	xfree(p->links);
	xfree(p->anchors);
	xfree(p->images);
	xfree(p->boxes);
	while (p->nbgimgs) {
		xfree(p->bgimgs[--p->nbgimgs].src);
		xfree(p->bgimgs[p->nbgimgs].base);
	}
	xfree(p->bgimgs);
	xfree(p->tops);
	xfree(p->palette);
	while (p->nlayers)
		layout_free(&p->layers[--p->nlayers].pg);
	xfree(p->layers);
	memset(p, 0, sizeof *p);
}

const long *layout_tops(struct page *p)
{
	unsigned long i;

	if (p->tops || p->heights == NULL)
		return p->tops;
	if ((p->tops = xmalloc((p->nlines + 1) * sizeof *p->tops)) == NULL)
		return NULL;
	p->tops[0] = 0;
	for (i = 0; i < p->nlines; i++)
		p->tops[i + 1] = p->tops[i] + p->heights[i].height;
	return p->tops;
}

long layout_image(const struct page *p, const char *s)
{
	long k;

	if (s[0] != '\001' || s[1] < 2 || s[2] < 2 || s[3] < 2)
		return -1;
	k = (long)(s[1] - 2) * 900 + (s[2] - 2) * 30 + (s[3] - 2);
	return k < (long)p->nimages ? k : -1;
}

int layout_spacer_w(const char *s)
{
	int w;

	if ((s[0] != '\002' && s[0] != '\003') || s[1] < 2 || s[2] < 2 || s[3] < 2)
		return LAYOUT_NO_SPACER;
	w = (s[1] - 2) * 900 + (s[2] - 2) * 30 + (s[3] - 2);
	return s[0] == '\003' ? -w : w;	/* (back: a float's line and text) */
}

int layout_images_w(const struct page *p, const char *s, int n)
{
	int w = 0;

	for (; n >= LAYOUT_IMG_BYTES; s += LAYOUT_IMG_BYTES, n -= LAYOUT_IMG_BYTES) {
		long k = layout_image(p, s);

		if (k >= 0)
			w += p->images[k].w;
		else if ((k = layout_spacer_w(s)) != LAYOUT_NO_SPACER)
			w += (int)k;
	}
	return w;
}

unsigned long layout_span_at(const struct page *p, unsigned long s,
	unsigned long off)
{
	/* (s is where to start looking: back too, should it be past off) */
	if (s >= p->nspans)
		s = p->nspans ? p->nspans - 1 : 0;
	while (s > 0 && p->spans[s].off > off)
		s--;
	while (s + 1 < p->nspans && p->spans[s + 1].off <= off)
		s++;
	return s;
}

long layout_anchor(const struct page *p, const char *name)
{
	unsigned long i;

	for (i = 0; i < p->nanchors; i++) {
		const char *v = doc_attr(p->d, p->anchors[i].node, ATTR_ID);

		if (v && strcmp(v, name) == 0)
			return (long)p->anchors[i].line;
		v = doc_attr(p->d, p->anchors[i].node, ATTR_NAME);
		if (v && strcmp(v, name) == 0)
			return (long)p->anchors[i].line;
	}
	return -1;
}

void layout_print(const struct page *p, void *file)
{
	FILE *f = file;
	unsigned long i;

	for (i = 0; i < p->nlines; i++) {
		const struct lline *ln = &p->lines[i];

		if (ln->len)
			fprintf(f, "%*s%.*s\n", ln->indent, "", (int)ln->len,
				p->text + ln->off);
		else
			fputc('\n', f);
	}
}
