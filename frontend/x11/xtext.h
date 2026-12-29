/*
 * xtext.h - a font of the X11 screen: a core X font (the server's, 8-bit,
 * Latin-1), or with MANX_XFT a TrueType one through Xft and fontconfig
 * (xtext.c): anti-aliased, any Unicode character, with fontconfig's
 * other fonts standing in for the glyphs it lacks. xscreen.c draws with
 * whichever kind it has.
 */
#ifndef MANX_XTEXT_H
#define MANX_XTEXT_H

#include <stddef.h>
#include <X11/Xlib.h>

struct pfont {
	XFontStruct *core;	/* a core X font; NULL: an Xft one (xf) */
	void *xf;		/* XftFont * */
	void *fb;		/* struct xfb *: its pattern and fallbacks */
	int ascent, descent;	/* the line's: the baseline this far down,
				 * and the rest */
	int max_ascent, max_descent;	/* any glyph's */
	int web, fam;		/* a web font's (@font-face), of family fam:
				 * the page's */
	int px, bold, italic;	/* what it was opened for (xf) */
	int w_ok;		/* core: w[] holds the 256 bytes' widths (0:
				 * a two-byte font, XTextWidth measures) */
	short w[256];		/* core: each byte's width; xf: the ASCII
				 * advances (-1: not asked yet, -2: no glyph) */
};

#ifdef MANX_XFT
/* Xft on this display, if it has RENDER and fonts: 1, else 0 (core fonts) */
int xt_init(Display *dpy, int screen, Visual *vis, Colormap cmap);
/* the window drawn in (its XftDraw lasts; other drawables get one a call) */
void xt_window(Window w);
/* a font by fontconfig: a family ("sans-serif", "monospace", a name), or a
 * pattern spec for the cells ("DejaVu Sans Mono:pixelsize=13"; bold is
 * added) at px pixels; NULL when fontconfig has nothing */
struct pfont *xt_open(const char *family, int bold, int italic, int px);
struct pfont *xt_open_spec(const char *spec, int bold, int *cellw);
/* a font file (a web font) at px; emb/slant: synthesize bold / italic */
struct pfont *xt_open_file(const char *path, int bold, int italic, int px,
	int emb, int slant);
void xt_close(struct pfont *f);
/* how wide n bytes of UTF-8 are in f; draw them at x, y (the baseline) */
int xt_width(struct pfont *f, const char *s, int n);
void xt_draw(Drawable d, struct pfont *f, int x, int y, const char *s, int n,
	unsigned long fg);
/* n cells' code points (0: skip the cell) in f, each at its cell, cw apart */
void xt_draw_cells(Drawable d, struct pfont *f, int x, int y, int cw,
	const unsigned *cps, int n, unsigned long fg);
/* clip the window's drawing to r (NULL: no clip), as the GC's clip is set */
void xt_clip(const XRectangle *r);
/* a web font's bytes into a file of its own (NULL: couldn't); forgotten
 * and removed with xt_drop_file */
const char *xt_store_file(const unsigned char *data, size_t n);
void xt_drop_file(const char *path);
#else
/* no Xft in this build: nothing is ever an Xft font */
static inline int xt_init(Display *d, int s, Visual *v, Colormap c)
{ (void)d; (void)s; (void)v; (void)c; return 0; }
static inline void xt_window(Window w) { (void)w; }
static inline struct pfont *xt_open(const char *f, int b, int i, int p)
{ (void)f; (void)b; (void)i; (void)p; return 0; }
static inline struct pfont *xt_open_spec(const char *s, int b, int *w)
{ (void)s; (void)b; (void)w; return 0; }
static inline struct pfont *xt_open_file(const char *p, int b, int i, int x, int e, int s)
{ (void)p; (void)b; (void)i; (void)x; (void)e; (void)s; return 0; }
static inline void xt_close(struct pfont *f) { (void)f; }
static inline int xt_width(struct pfont *f, const char *s, int n)
{ (void)f; (void)s; (void)n; return 0; }
static inline void xt_draw(Drawable d, struct pfont *f, int x, int y, const char *s,
	int n, unsigned long fg)
{ (void)d; (void)f; (void)x; (void)y; (void)s; (void)n; (void)fg; }
static inline void xt_draw_cells(Drawable d, struct pfont *f, int x, int y, int cw,
	const unsigned *c, int n, unsigned long fg)
{ (void)d; (void)f; (void)x; (void)y; (void)cw; (void)c; (void)n; (void)fg; }
static inline void xt_clip(const XRectangle *r) { (void)r; }
static inline const char *xt_store_file(const unsigned char *d, size_t n)
{ (void)d; (void)n; return 0; }
static inline void xt_drop_file(const char *p) { (void)p; }
#endif

#endif /* MANX_XTEXT_H */
