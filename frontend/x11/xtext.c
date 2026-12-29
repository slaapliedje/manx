/*
 * xtext.c - the X11 screen's text through Xft (MANX_XFT): TrueType from
 * fontconfig, anti-aliased by the server's RENDER extension, with
 * fontconfig's other fonts standing in for the glyphs the one asked for
 * lacks (a page in Greek, Cyrillic or CJK, or with emoji, in whatever
 * fonts the machine has), and web fonts (@font-face) from files. The
 * text is UTF-8. xscreen.c keeps its core fonts for a server without
 * RENDER, or with the setting xft off.
 */
#define _XOPEN_SOURCE 600
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <X11/Xlib.h>
#ifdef MANX_XFT
#include <X11/Xft/Xft.h>
#include <fontconfig/fontconfig.h>
#endif
#include "os.h"
#include "utf8.h"
#include "xtext.h"

#ifdef MANX_XFT

static Display *dpy;
static int scrn;
static Visual *vis;
static Colormap cmap;
static Window win;
static XftDraw *xd;			/* the window's */
static int font_log = -1;		/* MANX_FONTLOG: fonts found, to stderr */

#define FB_MAX	8			/* fallback fonts a font may open */
#define MISS	16			/* code points remembered as nowhere */

/* a font's pattern and fallbacks */
struct xfb {
	FcPattern *pat;			/* the request, substituted: what the
					 * fallbacks are sorted for */
	FcFontSet *sorted;		/* fontconfig's fonts for it, best first
					 * (asked for when first needed) */
	XftFont *f[FB_MAX];
	int n;
	FcChar32 miss[MISS];		/* code points no font here has */
	int nmiss;
};

static int logging(void)
{
	if (font_log < 0)
		font_log = getenv("MANX_FONTLOG") != NULL;
	return font_log;
}

int xt_init(Display *d, int screen, Visual *v, Colormap c)
{
	int a, b;

	dpy = d;
	scrn = screen;
	vis = v;
	cmap = c;
	if (!XRenderQueryExtension(dpy, &a, &b)) {
		if (logging())
			fprintf(stderr, "xft: the server has no RENDER: core fonts\n");
		return 0;
	}
	if (!FcInit()) {
		if (logging())
			fprintf(stderr, "xft: fontconfig would not start: core fonts\n");
		return 0;
	}
	return 1;
}

void xt_window(Window w)
{
	if (dpy == NULL)
		return;
	win = w;
	if (xd)
		XftDrawDestroy(xd);
	xd = XftDrawCreate(dpy, w, vis, cmap);
}

/* the request for a look, substituted as fontconfig and Xft do before a
 * match (XftFontMatch's own steps, kept for the fallbacks' sort) */
static FcPattern *request(const char *family, int bold, int italic, int px)
{
	FcPattern *p = FcPatternCreate();

	if (p == NULL)
		return NULL;
	FcPatternAddString(p, FC_FAMILY, (const FcChar8 *)family);
	FcPatternAddInteger(p, FC_WEIGHT, bold ? FC_WEIGHT_BOLD : FC_WEIGHT_REGULAR);
	FcPatternAddInteger(p, FC_SLANT, italic ? FC_SLANT_ITALIC : FC_SLANT_ROMAN);
	FcPatternAddDouble(p, FC_PIXEL_SIZE, (double)px);
	FcConfigSubstitute(NULL, p, FcMatchPattern);
	XftDefaultSubstitute(dpy, scrn, p);
	return p;
}

/* xf, opened, as a pfont with req (owned from here) for its fallbacks */
static struct pfont *wrap(XftFont *xf, FcPattern *req, int bold, int italic, int px,
	const char *what)
{
	struct pfont *f = xmalloc(sizeof *f);
	struct xfb *fb = xmalloc(sizeof *fb);
	int i;

	if (f == NULL || fb == NULL) {
		xfree(f);
		xfree(fb);
		XftFontClose(dpy, xf);
		if (req)
			FcPatternDestroy(req);
		return NULL;
	}
	memset(f, 0, sizeof *f);
	memset(fb, 0, sizeof *fb);
	fb->pat = req;
	f->xf = xf;
	f->fb = fb;
	f->ascent = xf->ascent;
	f->descent = xf->descent;
	f->max_ascent = xf->ascent;
	f->max_descent = xf->descent;
	f->px = px;
	f->bold = bold;
	f->italic = italic;
	for (i = 0; i < 256; i++)
		f->w[i] = -1;
	if (logging()) {
		FcChar8 *file = NULL;

		FcPatternGetString(xf->pattern, FC_FILE, 0, &file);
		fprintf(stderr, "xft %s %d%s%s: %s\n", what, px, bold ? " bold" : "",
			italic ? " italic" : "", file ? (const char *)file : "?");
	}
	return f;
}

/* the font fontconfig matches req (owned from here) with */
static struct pfont *open_match(FcPattern *req, const char *what, int bold,
	int italic, int px)
{
	FcResult res;
	FcPattern *m;
	XftFont *xf;

	if (req == NULL)
		return NULL;
	if ((m = FcFontMatch(NULL, req, &res)) == NULL) {
		FcPatternDestroy(req);
		return NULL;
	}
	if ((xf = XftFontOpenPattern(dpy, m)) == NULL) {
		FcPatternDestroy(m);
		FcPatternDestroy(req);
		return NULL;
	}
	return wrap(xf, req, bold, italic, px, what);
}

struct pfont *xt_open(const char *family, int bold, int italic, int px)
{
	return open_match(request(family, bold, italic, px), family, bold, italic, px);
}

struct pfont *xt_open_spec(const char *spec, int bold, int *cellw)
{
	FcPattern *p = FcNameParse((const FcChar8 *)spec);
	struct pfont *f;
	double sz;

	if (p == NULL && (p = FcNameParse((const FcChar8 *)"monospace")) == NULL)
		return NULL;
	if (FcPatternGetDouble(p, FC_PIXEL_SIZE, 0, &sz) != FcResultMatch
		&& FcPatternGetDouble(p, FC_SIZE, 0, &sz) != FcResultMatch)
		FcPatternAddDouble(p, FC_PIXEL_SIZE, 13.0);
	if (bold) {
		FcPatternDel(p, FC_WEIGHT);
		FcPatternAddInteger(p, FC_WEIGHT, FC_WEIGHT_BOLD);
	}
	FcConfigSubstitute(NULL, p, FcMatchPattern);
	XftDefaultSubstitute(dpy, scrn, p);
	if ((f = open_match(p, spec, bold, 0, 0)) == NULL)
		return NULL;
	if (FcPatternGetDouble(((XftFont *)f->xf)->pattern, FC_PIXEL_SIZE, 0, &sz)
		== FcResultMatch)
		f->px = (int)(sz + 0.5);
	if (cellw) {
		/* a cell: the advance of M (the font's own max_advance_width
		 * may count a glyph wider than its letters) */
		XGlyphInfo gi;

		XftTextExtents8(dpy, f->xf, (const FcChar8 *)"M", 1, &gi);
		*cellw = gi.xOff > 0 ? gi.xOff : ((XftFont *)f->xf)->max_advance_width;
	}
	return f;
}

struct pfont *xt_open_file(const char *path, int bold, int italic, int px,
	int emb, int slant)
{
	FcPattern *p = FcPatternCreate();
	XftFont *xf;
	struct pfont *f;

	if (p == NULL)
		return NULL;
	FcPatternAddString(p, FC_FILE, (const FcChar8 *)path);
	FcPatternAddInteger(p, FC_INDEX, 0);
	FcPatternAddDouble(p, FC_PIXEL_SIZE, (double)px);
	if (emb)
		FcPatternAddBool(p, FC_EMBOLDEN, FcTrue);
	if (slant) {
		FcMatrix m;

		m.xx = 1;
		m.xy = 0.2;
		m.yx = 0;
		m.yy = 1;
		FcPatternAddMatrix(p, FC_MATRIX, &m);
	}
	XftDefaultSubstitute(dpy, scrn, p);
	if ((xf = XftFontOpenPattern(dpy, p)) == NULL) {
		FcPatternDestroy(p);
		if (logging())
			fprintf(stderr, "xft: %s would not open\n", path);
		return NULL;
	}
	/* its fallbacks: the page's sans-serif in the same look */
	if ((f = wrap(xf, request("sans-serif", bold, italic, px), bold, italic, px,
			path)) != NULL)
		f->web = 1;
	return f;
}

void xt_close(struct pfont *f)
{
	struct xfb *fb;
	int i;

	if (f == NULL)
		return;
	if ((fb = f->fb) != NULL) {
		for (i = 0; i < fb->n; i++)
			XftFontClose(dpy, fb->f[i]);
		if (fb->sorted)
			FcFontSetDestroy(fb->sorted);
		if (fb->pat)
			FcPatternDestroy(fb->pat);
		xfree(fb);
	}
	if (f->xf)
		XftFontClose(dpy, f->xf);
	xfree(f);
}

/*
 * The font with a glyph for cp: f's own, one of the fallbacks it has
 * opened, or the next of fontconfig's fonts for its look that has one
 * (opened now); f's own when none does (its box shows). Colour fonts
 * (emoji as pictures) are passed over unless MANX_COLOR_FONTS is set:
 * their bitmaps come in one size.
 */
static XftFont *font_for(struct pfont *f, FcChar32 cp)
{
	struct xfb *fb = f->fb;
	XftFont *xf = f->xf;
	int i, n;

	if (XftCharExists(dpy, xf, cp))
		return xf;
	for (i = 0; i < fb->n; i++)
		if (XftCharExists(dpy, fb->f[i], cp))
			return fb->f[i];
	n = fb->nmiss < MISS ? fb->nmiss : MISS;
	for (i = 0; i < n; i++)
		if (fb->miss[i] == cp)
			return xf;
	if (fb->n < FB_MAX && fb->pat) {
		static int color = -1;
		FcResult res;

		if (color < 0)
			color = getenv("MANX_COLOR_FONTS") != NULL;
		if (fb->sorted == NULL)
			fb->sorted = FcFontSort(NULL, fb->pat, FcTrue, NULL, &res);
		for (i = 0; fb->sorted && i < fb->sorted->nfont; i++) {
			FcPattern *cand = fb->sorted->fonts[i], *rp;
			FcCharSet *cs;
			FcBool col = FcFalse;
			XftFont *nf;

			if (FcPatternGetCharSet(cand, FC_CHARSET, 0, &cs) != FcResultMatch
				|| !FcCharSetHasChar(cs, cp))
				continue;
			if (!color && FcPatternGetBool(cand, FC_COLOR, 0, &col) == FcResultMatch
				&& col)
				continue;
			if ((rp = FcFontRenderPrepare(NULL, fb->pat, cand)) == NULL)
				continue;
			if ((nf = XftFontOpenPattern(dpy, rp)) == NULL) {
				FcPatternDestroy(rp);
				continue;
			}
			if (logging()) {
				FcChar8 *file = NULL;

				FcPatternGetString(nf->pattern, FC_FILE, 0, &file);
				fprintf(stderr, "xft fallback for U+%04lX: %s\n",
					(unsigned long)cp, file ? (const char *)file : "?");
			}
			fb->f[fb->n++] = nf;
			return nf;
		}
	}
	fb->miss[fb->nmiss % MISS] = cp;
	fb->nmiss++;
	return xf;
}

/* the next run of text at *p (to e) drawn in one font, which *use gets:
 * how many bytes */
static int segment(struct pfont *f, const char **p, const char *e, XftFont **use)
{
	const char *s = *p;

	*use = NULL;
	while (*p < e) {
		const char *q = *p;
		unsigned long cp = utf8_get(&q);
		XftFont *xf = font_for(f, (FcChar32)cp);

		if (*use == NULL)
			*use = xf;
		else if (xf != *use)
			break;
		*p = q;
	}
	return (int)(*p - s);
}

int xt_width(struct pfont *f, const char *s, int n)
{
	const char *p = s, *e = s + n;
	int x = 0;

	/* ASCII from the table */
	while (p < e && (unsigned char)*p < 0x80) {
		int c = (unsigned char)*p;

		if (f->w[c] == -1) {
			XGlyphInfo gi;
			FcChar8 ch = (FcChar8)c;

			if (XftCharExists(dpy, f->xf, (FcChar32)c)) {
				XftTextExtents8(dpy, f->xf, &ch, 1, &gi);
				f->w[c] = gi.xOff;
			} else
				f->w[c] = -2;
		}
		if (f->w[c] == -2)
			break;
		x += f->w[c];
		p++;
	}
	while (p < e) {
		const char *seg = p;
		XftFont *use;
		XGlyphInfo gi;
		int k = segment(f, &p, e, &use);

		if (k <= 0 || use == NULL)
			break;
		XftTextExtentsUtf8(dpy, use, (const FcChar8 *)seg, k, &gi);
		x += gi.xOff;
	}
	return x;
}

/* the XftColor of a pixel of ours (asked of the colormap once) */
static XftColor *color_of(unsigned long px)
{
	static struct {
		unsigned long px;
		XftColor c;
	} cache[32];
	static int n;
	XColor xc;
	XRenderColor rc;
	int i;

	for (i = 0; i < n; i++)
		if (cache[i].px == px)
			return &cache[i].c;
	if (n < 32)
		i = n++;
	else {
		i = 0;
		XftColorFree(dpy, vis, cmap, &cache[0].c);
	}
	xc.pixel = px;
	XQueryColor(dpy, cmap, &xc);
	rc.red = xc.red;
	rc.green = xc.green;
	rc.blue = xc.blue;
	rc.alpha = 0xffff;
	XftColorAllocValue(dpy, vis, cmap, &rc, &cache[i].c);
	cache[i].px = px;
	return &cache[i].c;
}

/* the XftDraw for d: the window's, or one for the call (in *tmp) */
static XftDraw *draw_for(Drawable d, XftDraw **tmp)
{
	*tmp = NULL;
	if (d == win && xd)
		return xd;
	return *tmp = XftDrawCreate(dpy, d, vis, cmap);
}

void xt_draw(Drawable d, struct pfont *f, int x, int y, const char *s, int n,
	unsigned long fg)
{
	XftDraw *tmp, *xdr = draw_for(d, &tmp);
	XftColor *c = color_of(fg);
	const char *p = s, *e = s + n;

	if (xdr == NULL)
		return;
	while (p < e) {
		const char *seg = p;
		XftFont *use;
		int k = segment(f, &p, e, &use);

		if (k <= 0 || use == NULL)
			break;
		XftDrawStringUtf8(xdr, c, use, x, y, (const FcChar8 *)seg, k);
		if (p < e) {
			XGlyphInfo gi;

			XftTextExtentsUtf8(dpy, use, (const FcChar8 *)seg, k, &gi);
			x += gi.xOff;
		}
	}
	if (tmp)
		XftDrawDestroy(tmp);
}

void xt_draw_cells(Drawable d, struct pfont *f, int x, int y, int cw,
	const unsigned *cps, int n, unsigned long fg)
{
	XftCharSpec spec[512], batch[512];
	XftFont *fonts[512];
	XftDraw *tmp, *xdr;
	XftColor *c;
	int i, k = 0, left;

	if (n > 512)
		n = 512;
	for (i = 0; i < n; i++) {
		if (cps[i] == 0 || cps[i] == ' ')
			continue;
		spec[k].ucs4 = (FcChar32)cps[i];
		spec[k].x = (short)(x + i * cw);
		spec[k].y = (short)y;
		fonts[k] = font_for(f, (FcChar32)cps[i]);
		k++;
	}
	if (k == 0 || (xdr = draw_for(d, &tmp)) == NULL)
		return;
	c = color_of(fg);
	/* each font's characters in one request */
	for (left = k; left > 0; ) {
		XftFont *use = NULL;
		int m = 0;

		for (i = 0; i < k; i++) {
			if (fonts[i] == NULL)
				continue;
			if (use == NULL)
				use = fonts[i];
			if (fonts[i] != use)
				continue;
			batch[m++] = spec[i];
			fonts[i] = NULL;
			left--;
		}
		XftDrawCharSpec(xdr, c, use, batch, m);
	}
	if (tmp)
		XftDrawDestroy(tmp);
}

void xt_clip(const XRectangle *r)
{
	if (xd == NULL)
		return;
	if (r)
		XftDrawSetClipRectangles(xd, 0, 0, r, 1);
	else
		XftDrawSetClip(xd, NULL);
}

const char *xt_store_file(const unsigned char *data, size_t n)
{
	static char path[256];
	const char *t = getenv("TMPDIR");
	size_t off = 0;
	int fd;

	snprintf(path, sizeof path, "%s/manx-wfXXXXXX", t && *t ? t : "/tmp");
	if ((fd = mkstemp(path)) < 0)
		return NULL;
	while (off < n) {
		ssize_t k = write(fd, data + off, n - off);

		if (k <= 0) {
			close(fd);
			unlink(path);
			return NULL;
		}
		off += (size_t)k;
	}
	close(fd);
	return path;
}

void xt_drop_file(const char *path)
{
	unlink(path);
}

#else
typedef int manx_xtext_without_xft;	/* (nothing to compile) */
#endif /* MANX_XFT */
