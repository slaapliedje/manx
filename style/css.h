/*
 * css.h - the little of CSS Manx uses: which elements a page's style
 * sheets hide, and how text looks (colour, weight, italics, underline,
 * alignment). Rules are read as the <style> text streams in, and only
 * those that say something about these are kept (not text "visually
 * hidden" for screen readers: without icons, Manx's readers need it).
 * Selectors: tag, *, #id, .class, [attr], [attr=v], [attr~=v] for the
 * attributes Manx keeps, :root and :link, combined, with descendant,
 * child and sibling (+, ~) combinators, and ::before and ::after at the
 * end. A rule with anything else (other pseudo-classes and -elements,
 * unknown tags) is dropped: in doubt, content shows
 * as it would without the sheet. @media width conditions are checked
 * against the window's width at each layout. The cascade is followed for
 * each property: !important, then specificity, then order. Colours may
 * come from custom properties (var()) set on :root, html or body.
 */
#ifndef MANX_CSS_H
#define MANX_CSS_H

#include <stddef.h>
#include "doc.h"

/* a rule's say about a property */
enum { CSS_UNSET = 0, CSS_SHOW, CSS_HIDE };

/* what css_display says of an element (bits) */
#define CSS_HIDDEN	1	/* display:none or visibility:hidden */
#define CSS_NO_MARKER	2	/* list-style: none (inherited) */
#define CSS_MARKER	4	/* list-style: a marker again */
#define CSS_BEFORE	8	/* rules about its ::before hold (css_pseudo) */
#define CSS_AFTER	16	/* ... its ::after */

struct css_sheet;

/* A new, empty sheet (NULL: no memory). */
struct css_sheet *css_new(void);
void css_free(struct css_sheet *s);

/* A style sheet's text, in pieces of any size, between css_begin and
 * css_end. media: the <style media=""> (NULL: all); a sheet for print
 * only is read and dropped. pos: where the sheet is in the page (its
 * element's node), which orders it in the cascade: a sheet linked
 * early ranks below a later <style> whenever it arrives. */
void css_begin(struct css_sheet *s, const char *media, nodeid pos);
/* What is read from now on (after css_begin) is a shadow tree's sheet (doc.h):
 * its rules hold in that tree alone, root its TAG_SHADOW node; its :host is
 * the tree's host, its ::slotted() the host's children its slots show. */
void css_scope(struct css_sheet *s, nodeid root);
void css_feed(struct css_sheet *s, const char *text, size_t n);
void css_end(struct css_sheet *s);
/* The custom properties (--x: ...) in the root element's own style="", as if a
 * sheet had set them on html (not while another is being read). Returns a sum of
 * them, 0 if there are none; when it is was, nothing is read. */
unsigned long css_root_style(struct css_sheet *s, const char *style, unsigned long was);

/*
 * What the sheet does to element node of d (its tag, id and class
 * attributes given, NULL when absent), for a window vw pixels wide:
 * CSS_* bits, 0 when nothing.
 */
int css_display(struct css_sheet *s, const struct doc *d, nodeid node,
	const char *id, const char *cls, int vw);

/* how text looks: what the sheet (or a style="") says, 0 where nothing */
enum { CSS_FW_BOLD = 1, CSS_FW_NORMAL, CSS_FW_AS_IS };	/* font-weight (as is: inherit) */
enum { CSS_FS_ITALIC = 1, CSS_FS_NORMAL };	/* font-style */
enum { CSS_TD_UNDER = 1, CSS_TD_NONE };		/* text-decoration */
enum { CSS_TA_LEFT = 1, CSS_TA_CENTER, CSS_TA_RIGHT };	/* text-align */

/* a length: px, em (a font size: the parent's), % (of what it's of) */
enum { CSS_U_NONE, CSS_U_PX, CSS_U_EM, CSS_U_PCT, CSS_U_AUTO };

struct css_len {
	short v;			/* tenths of the unit */
	unsigned char u;		/* CSS_U_* */
};

#define CSS_RGB_SET	0x1000000UL	/* fg: this colour, 0xRRGGBB below */
#define CSS_RGB_DEFAULT	0x2000000UL	/* fg: back to the screen's own */

struct css_text {
	unsigned long fg;		/* 0: not said; CSS_RGB_* */
	unsigned char weight, style, deco, align;
	unsigned long bg;		/* background (style="" only): 0, or
					 * CSS_RGB_SET | 0xRRGGBB */
	struct css_len fsize;		/* font-size (u CSS_U_NONE: not said);
					 * keywords as px, rem as 16px */
	unsigned char family;		/* font-family: the first family named that
					 * isn't a generic one, 1-based (css_family);
					 * CSS_FAM_GENERIC: generic ones only; 0: not
					 * said */
};

#define CSS_FAM_GENERIC	255
#define CSS_MAX_FAMILIES 32		/* families named, a sheet's */

/* A web font the sheets ask for (@font-face): the i-th (0 <= i), into *f:
 * 1; 0 past the last. */
struct css_face {
	const char *family;		/* its name */
	int index;			/* css_text.family's value for it */
	const char *url, *base;		/* its file (the best of src's: TrueType,
					 * OpenType or WOFF), relative to base
					 * (NULL: the page) */
	int bold, italic;
};
int css_face(const struct css_sheet *s, int i, struct css_face *f);
/* the name of family k (css_text.family), or NULL */
const char *css_family(const struct css_sheet *s, int k);

/* Does a media query list (<source media="">) hold on a screen vw units
 * wide? */
int css_media_matches(const char *q, int vw);

/* An HTML attribute's colour (bgcolor=, bordercolor=): a CSS colour, or
 * hex without its '#' as browsers take it. 1 and *rgb, or 0. */
int css_attr_color(const char *v, unsigned long *rgb);

/*
 * css_display, and how the element's text looks into *t (only what the
 * sheet says of this element itself: inheriting is the caller's).
 */
int css_style(struct css_sheet *s, const struct doc *d, nodeid node,
	const char *id, const char *cls, int vw, struct css_text *t);

/* What an inline style="" says of the same, over *t (s: for var(); may be
 * NULL). */
void css_inline_text(struct css_sheet *s, const char *style, struct css_text *t);

/* Does an inline style="" set display to something other than none
 * (which beats the sheet's display:none)? */
int css_inline_shows(const char *style);

/* What an inline style="" says of list-style: CSS_NO_MARKER, CSS_MARKER
 * or 0. */
int css_inline_list(const char *style);

/*
 * Boxes: margin, border, padding, width, height (and their min- and
 * max-), float, clear, display, background (colour, image, repeat,
 * attachment, position), overflow (hidden or not), position (with top,
 * right, bottom, left and z-index), for a screen that draws them (css_boxes: 1, the
 * default; a terminal sets it 0 before reading sheets, and then their
 * rules about boxes take no memory and no time).
 */
extern int css_boxes;

/* The sheets read from now on are for d as it is, all of it there: their
 * rules about classes and ids no element of it has are dropped unread (most
 * of a big site's), and take no memory.
 * With scripts the page's classes change. again: the sheet is one read before,
 * and only its rules dropped then for want of what the page has now are taken
 * (each where it would have been). */
void css_only_for(struct css_sheet *s, const struct doc *d, int again);

/* A script gave an element this id or these classes (NULL: none): 1 when rules
 * were dropped for want of one, and the sheets are to be read again. */
int css_news(struct css_sheet *s, const char *id, const char *cls);

/* The sheet about to be read is kept whole, whatever the page has now (a
 * script's <style>, which isn't there to be read again). Before css_begin. */
void css_whole(struct css_sheet *s);

/* All of them are about to be. */
void css_reread(struct css_sheet *s);
/* Which names a sheet lacked, and those there were, kept by it (CSS_MISSED bytes):
 * before it is read (css_only_for's just been called; began 1) and after (0); then: is one of them in the page now? If not, there is
 * nothing in it to read again. */
#define CSS_MISSED	6144
void css_missed(struct css_sheet *s, unsigned char *own, int began);
int css_wanted(const struct css_sheet *s, const unsigned char *own);
/* ... or a custom property (--x) it asked for, which only a later one gave? */
int css_late(const struct css_sheet *s, const unsigned char *own);

/* The document was changed by a script: what was found out about its elements
 * holds no longer. */
void css_touch(struct css_sheet *s);

/* The pointer's element (0: none): :hover holds for it and its ancestors.
 * 1 when a rule that shows or hides has :hover on an element that was or
 * is under it, so the page needs laying out again */
int css_hover(struct css_sheet *s, const struct doc *d, nodeid node);
/* :checked is asked of checked(ctx, node) (NULL: never) */
void css_checked_by(struct css_sheet *s, int (*checked)(void *ctx, nodeid node), void *ctx);
/* has the sheet rules with :checked that show or hide? (a toggle then
 * needs the page laid out again, after css_touch) */
int css_has_checked(const struct css_sheet *s);
/* ... with :hover that show or hide? (the layout then notes whose text
 * each span is, for the pointer) */
int css_has_hover(const struct css_sheet *s);


/* which of struct css_box's fields were said */
#define CSS_B_BG	0x000001UL
#define CSS_B_FILL	0x000002UL	/* fill (an <svg>'s, itself) */
#define CSS_B_STROKE	0x000004UL	/* stroke (likewise) */
#define CSS_B_M(i)	(0x000008UL << (i))	/* margin: top right bottom left */
#define CSS_B_P(i)	(0x000080UL << (i))	/* padding */
#define CSS_B_BW(i)	(0x000800UL << (i))	/* border width */
#define CSS_B_W		0x008000UL
#define CSS_B_H		0x010000UL
#define CSS_B_FLOAT	0x020000UL
#define CSS_B_CLEAR	0x040000UL
#define CSS_B_DISP	0x080000UL
#define CSS_B_LH	0x100000UL	/* line-height (inherited: the layout's) */
#define CSS_B_MINW	0x200000UL	/* min-width (auto: none) */
#define CSS_B_MAXW	0x400000UL	/* max-width (auto: none) */
#define CSS_B_MINH	0x800000UL	/* min-height */
#define CSS_B_MAXH	0x1000000UL	/* max-height */
#define CSS_B_POS	0x2000000UL	/* position */
#define CSS_B_OFF(i)	(0x4000000UL << (i))	/* top right bottom left */
#define CSS_B_Z		0x40000000UL	/* z-index (auto: 0) */
#define CSS_B_NBITS	31
/* ... and of set2: */
#define CSS_B2_BS(i)	(0x01UL << (i))	/* border style: top right bottom left */
#define CSS_B2_BC(i)	(0x10UL << (i))	/* border colour */
#define CSS_B2_BGI	0x100UL		/* background-image */
#define CSS_B2_BGR	0x200UL		/* background-repeat */
#define CSS_B2_BGA	0x400UL		/* background-attachment */
#define CSS_B2_BGP	0x800UL		/* background-position */
#define CSS_B2_OVF	0x1000UL	/* overflow */
#define CSS_B2_SW	0x2000UL	/* stroke-width */
#define CSS_B2_OFIT	0x4000UL	/* object-fit */
#define CSS_B2_VA	0x8000UL	/* vertical-align (not inherited) */
#define CSS_B2_MASK	0x10000UL	/* its picture is a mask-image: the
					 * background's colour in its shape */
#define CSS_B2_WS	0x20000UL	/* white-space (the layout inherits it) */
#define CSS_B2_SZ	0x40000UL	/* box-sizing */
#define CSS_B2_TO	0x80000UL	/* text-overflow */
#define CSS_B2_NBITS	20
/* ... and of set3: flex and grid */
#define CSS_B3_FDIR	0x0001UL	/* flex-direction */
#define CSS_B3_FWRAP	0x0002UL	/* flex-wrap */
#define CSS_B3_JC	0x0004UL	/* justify-content */
#define CSS_B3_AI	0x0008UL	/* align-items */
#define CSS_B3_AS	0x0010UL	/* align-self */
#define CSS_B3_JI	0x0020UL	/* justify-items */
#define CSS_B3_JS	0x0040UL	/* justify-self */
#define CSS_B3_GROW	0x0080UL	/* flex-grow */
#define CSS_B3_SHRINK	0x0100UL	/* flex-shrink */
#define CSS_B3_BASIS	0x0200UL	/* flex-basis */
#define CSS_B3_ORDER	0x0400UL	/* order */
#define CSS_B3_RGAP	0x0800UL	/* row-gap */
#define CSS_B3_CGAP	0x1000UL	/* column-gap */
#define CSS_B3_TCOLS	0x2000UL	/* grid-template-columns */
#define CSS_B3_TROWS	0x4000UL	/* grid-template-rows */
#define CSS_B3_AREAS	0x8000UL	/* grid-template-areas */
#define CSS_B3_GCOL	0x10000UL	/* grid-column (start and end) */
#define CSS_B3_GROW_	0x20000UL	/* grid-row */
#define CSS_B3_GAREA	0x40000UL	/* grid-area: a name */
#define CSS_B3_GFLOW	0x80000UL	/* grid-auto-flow */
#define CSS_B3_AROWS	0x100000UL	/* grid-auto-rows */
#define CSS_B3_ACOLS	0x200000UL	/* grid-auto-columns */
#define CSS_B3_NBITS	22

enum { CSS_FL_NONE = 1, CSS_FL_LEFT, CSS_FL_RIGHT, CSS_FL_INHERIT };
enum { CSS_CL_NONE = 1, CSS_CL_LEFT, CSS_CL_RIGHT, CSS_CL_BOTH };
enum { CSS_DI_BLOCK = 1, CSS_DI_INLINE, CSS_DI_LIST_ITEM, CSS_DI_INLINE_BLOCK,
	CSS_DI_TABLE, CSS_DI_TABLE_ROW, CSS_DI_TABLE_CELL, CSS_DI_FLEX,
	CSS_DI_INLINE_FLEX, CSS_DI_GRID, CSS_DI_INLINE_GRID, CSS_DI_CONTENTS };
/* flex-direction */
enum { CSS_FD_ROW = 1, CSS_FD_ROW_REV, CSS_FD_COL, CSS_FD_COL_REV };
/* flex-wrap */
enum { CSS_FW_NOWRAP = 1, CSS_FW_WRAP, CSS_FW_WRAP_REV };
/* justify-content, and the grid's justify-content; align-content */
enum { CSS_JC_START = 1, CSS_JC_END, CSS_JC_CENTER, CSS_JC_BETWEEN,
	CSS_JC_AROUND, CSS_JC_EVENLY, CSS_JC_STRETCH };
/* align-items, align-self, justify-items, justify-self (auto: 0) */
enum { CSS_AL_STRETCH = 1, CSS_AL_START, CSS_AL_END, CSS_AL_CENTER,
	CSS_AL_BASELINE };
/* grid-auto-flow (bits) */
#define CSS_GF_COLUMN	1
#define CSS_GF_DENSE	2
/* a grid line (grid-column-start...): 0 auto; 1..CSS_GL_SPAN-1 the line
 * counted from the start, negative from the end; CSS_GL_SPAN + n: span n */
#define CSS_GL_SPAN	1000
enum { CSS_PO_STATIC = 1, CSS_PO_RELATIVE, CSS_PO_ABSOLUTE, CSS_PO_FIXED,
	CSS_PO_STICKY };

/* vertical-align (CSS_VA_LEN: va, above the baseline) */
enum { CSS_VA_BASELINE, CSS_VA_MIDDLE, CSS_VA_TOP, CSS_VA_BOTTOM, CSS_VA_TTOP,
	CSS_VA_TBOTTOM, CSS_VA_SUB, CSS_VA_SUPER, CSS_VA_LEN };
enum { CSS_OF_FILL, CSS_OF_CONTAIN, CSS_OF_COVER, CSS_OF_NONE, CSS_OF_DOWN };	/* object-fit */
enum { CSS_BR_REPEAT, CSS_BR_X, CSS_BR_Y, CSS_BR_NONE };	/* background-repeat */

#define CSS_BG_NONE	0xFFFFFFFFUL	/* transparent */
#define CSS_BG_CURRENT	0xFFFFFFFEUL	/* currentcolor (a border's) */

struct css_box {
	unsigned long set;		/* CSS_B_* */
	unsigned long set2;		/* CSS_B2_* */
	unsigned long bg;		/* 0xRRGGBB, or CSS_BG_NONE */
	unsigned long fill, stroke;	/* ... or CSS_BG_CURRENT */
	struct css_len sw;		/* stroke-width (a number: px) */
	unsigned long bcolor[4];	/* each side's border colour, 0xRRGGBB,
					 * CSS_BG_NONE: transparent, or
					 * CSS_BG_CURRENT (unset: currentcolor) */
	unsigned char bstyle[4];	/* each side's border is drawn
					 * (solid...): 1 */
	unsigned char fl, clr, disp;	/* CSS_FL_*, CSS_CL_*, CSS_DI_* */
	unsigned char pos;		/* CSS_PO_* */
	short z;			/* z-index */
	struct css_len m[4], p[4], bw[4], w, h;
	struct css_len minw, maxw, minh, maxh;	/* (max: none is auto) */
	struct css_len lh;		/* line-height: em (a number: times the
					 * font's size), % (an em or a %, in
					 * tenths of the font's size: a length),
					 * px, or auto: normal */
	struct css_len off[4];		/* top, right, bottom, left (auto) */
	/* background-image: the url()'s URL, bgsrc_n bytes (NULL: none),
	 * good until the sheet is read further; relative to bgbase (its
	 * sheet's URL; NULL: the page's) */
	const char *bgsrc, *bgbase;
	unsigned short bgsrc_n;
	unsigned char bgrep;		/* CSS_BR_* */
	unsigned char bgfixed;		/* background-attachment: fixed */
	struct css_len bgpos[2];	/* background-position: x, y (px, em
					 * or %) */
	unsigned long bgi;		/* (the sheet's: where bgsrc is kept) */
	unsigned char valign;		/* vertical-align: CSS_VA_* */
	struct css_len va;
	unsigned char nowrap;		/* white-space: nowrap (or pre) */
	unsigned char border_box;	/* box-sizing: its width and height are
					 * its border's */
	unsigned char ofit;		/* object-fit: CSS_OF_* */
	unsigned char clip;		/* overflow: hidden or clip (1) */
	unsigned char ellipsis;		/* text-overflow: ellipsis (1) */
	/* flex and grid (set3) */
	unsigned long set3;		/* CSS_B3_* */
	unsigned char fdir, fwrap;	/* CSS_FD_*, CSS_FW_* */
	unsigned char jc, ai, as, ji, js;	/* CSS_JC_*, CSS_AL_* */
	unsigned char gflow;		/* CSS_GF_* bits */
	short grow, shrink;		/* flex-grow, flex-shrink: hundredths */
	short order;
	struct css_len basis;		/* flex-basis (auto: the width's) */
	struct css_len gap[2];		/* row-gap, column-gap */
	struct css_len arows, acols;	/* grid-auto-rows, -columns (auto: by
					 * what is in them) */
	short gl[4];			/* grid-column start, end; grid-row
					 * start, end (see CSS_GL_SPAN) */
	unsigned long garea;		/* grid-area: the name's hash, 0: none */
	/* grid-template-columns, -rows, -areas: their text, as written
	 * (NULL: none), good as bgsrc is; where the sheet keeps each */
	const char *tpl[3];
	unsigned short tpl_n[3];
	unsigned long tpl_at[3];
};

/*
 * What the sheet says of element node's box (asked after css_style, for
 * the same element), over *b: 1 if anything.
 */
int css_box(struct css_sheet *s, const struct doc *d, nodeid node,
	const char *id, const char *cls, int vw, struct css_box *b);

/* The URL the sheet's text from now on (until css_begin) came from:
 * its url()s are relative to it. */
void css_base(struct css_sheet *s, const char *url);

/* What an inline style="" says of the box, over *b. */
void css_inline_box(const char *style, struct css_box *b);

/* a length (or auto) at v (vn bytes) into *l: 1, or 0 if not one */
int css_parse_len(const char *v, size_t vn, struct css_len *l);

/* the hash a name is kept by (css_box.garea): never 0 */
unsigned long css_name_hash(const char *s, size_t n);

/*
 * Element node's ::before (which: 1) or ::after (2), asked when css_style
 * said CSS_BEFORE or CSS_AFTER of it: 1 when there is one, its content
 * (UTF-8, its strings and attr()s) in out (n bytes, NUL-ended), its text's
 * look in *t (what isn't said: the element's) and what is said of its box
 * over *b (with css_boxes); 0 when there is none (no content, or none,
 * or display: none).
 */
int css_pseudo(struct css_sheet *s, const struct doc *d, nodeid node,
	const char *id, const char *cls, int vw, int which, struct css_text *t,
	struct css_box *b, char *out, size_t n);

/* How many rules the sheet kept (tests, the = page). */
unsigned long css_rules(const struct css_sheet *s);

#endif /* MANX_CSS_H */
