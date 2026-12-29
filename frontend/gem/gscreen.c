/*
 * gscreen.c - the screen of screen.h in a GEM window (TOS/x86): the page in
 * proportional fonts, the window's controls, a menu bar, the mouse. Its
 * structure is win32/wscreen.c's: everything is drawn into a picture the
 * size of the window's work area, which goes to the screen where it
 * changed, through the window's rectangle list. On a screen of 16 bits a
 * pixel the picture has its pixels too, and the VDI copies it as it is;
 * else it has 32, made into the screen's on the way. A frame like the one
 * before is not drawn again, only the pictures in it that gained rows; one
 * that is the last one scrolled is moved, on the screen by the VDI (a
 * graphics card's own copying), and only what came into view is drawn.
 *
 * Text is UTF-8. The glyphs come from TrueType fonts in the browser's
 * directory (FONTS\SANS.TTF, SANSB, SANSI, SANSBI, MONO, MONOB: Liberation
 * Sans and Mono), drawn by third_party/stb's stb_truetype, smoothed.
 *
 * The screen must have 15 to 32 bits a pixel.
 */
#include <gem.h>
#include <osbind.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "os.h"
#include "entropy.h"
#include "style.h"
#include "css.h"
#include "screen.h"
#include "pixels.h"
#include "utf8.h"

/* (the C library has no libm yet: what the glyphs need) */
static double m_floor(double x)
{
	int i = (int)x;

	return (double)(i > x ? i - 1 : i);
}
static double m_ceil(double x) { return -m_floor(-x); }
static double m_abs(double x) { return x < 0 ? -x : x; }
static double m_sqrt(double x)
{
#ifdef __x86_64__
	__asm__("sqrtsd %0, %0" : "+x"(x));
#else
	__asm__("fsqrt" : "+t"(x));
#endif
	return x;
}

#define STBTT_ifloor(x)	((int)m_floor(x))
#define STBTT_iceil(x)	((int)m_ceil(x))
#define STBTT_sqrt(x)	m_sqrt(x)
#define STBTT_fabs(x)	m_abs(x)
#define STBTT_pow(x, y)	((void)(y), (x))	/* (these four: only for distance */
#define STBTT_fmod(x, y) ((void)(y), (x))	/* fields, not used here) */
#define STBTT_cos(x)	(x)
#define STBTT_acos(x)	(x)
#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_malloc(n, u)	((void)(u), xmalloc(n))
#define STBTT_free(p, u)	((void)(u), xfree(p))
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#include "stb_truetype.h"
#pragma GCC diagnostic pop

long _stksize = 2560L * 1024;		/* (layout and the certificates go deep, scripts
					 * deeper) */

typedef unsigned long COLORREF;		/* 0xRRGGBB */
#define GetRValue(c)	((unsigned char)((c) >> 16))
#define GetGValue(c)	((unsigned char)((c) >> 8))
#define GetBValue(c)	((unsigned char)(c))

int scr_rows = 36, scr_cols = 100;
int scr_color = 1;
int scr_link_color = 4;		/* blue: links on a white page */
enum term_cs scr_cs = TCS_UTF8;
int scr_mouse_row, scr_mouse_col;
int scr_mouse_x, scr_mouse_y;
int scr_drag_row, scr_drag_col, scr_drag_x, scr_drag_y;
int scr_proportional = 1;
int scr_xft = 1;			/* (X11's) */
long scr_scroll_target;
int scr_field_pos, scr_field_clicks;
static char paste_buf[4096];		/* what a paste brought */
const char *scr_paste = paste_buf;
const char *scr_font;			/* the cells' font: ":PX", its size */
const char *scr_geometry;
const char *scr_needs = "GEM with 32000 colours or more, and its fonts";

#define PAD	2			/* pixels around the cells */
#define CPAD	3			/* around the control area's buttons */
#define PANE_IN	3			/* the page's left inset */
#define CELL_NONE 0xFE			/* cell.n: nothing written (the pane shows) */

struct cell {
	unsigned char b[4];		/* UTF-8 */
	unsigned char n;		/* bytes; 0: right half of a wide char */
	unsigned char a;
	unsigned char fg;		/* the page's colour (scr_palette), 0: none */
};

static int app = -1, vh, planes, win = -1;
static int desk_w, desk_h;
static unsigned char *bbits;		/* the picture, top-down: 5-6-5 bits a pixel */
static int b16;				/* (b16), or BGRX */
static int bb_w, bb_h, bb_s;		/* its size; pixels a row takes */
static int ry0, ry1, ring;		/* its rows ry0..ry1 (the pane's) go round: the
					 * first of them is kept ring rows on, so that
					 * scrolling moves nothing in memory */
static int win_x, win_y, win_w, win_h;	/* the work area */
static int closing;
static int sized;			/* the work area changed size */

/* where things are: the control area (0..ctrl_h), the cells (from gx, gy) */
static int ctrl_h, bh, gx, gy;

static struct cell *cur, *nxt;		/* in the window / being built */
static unsigned pane_gen, drawn_gen = (unsigned)-1;
static int img_dirty;			/* an image gained rows since the pane was painted */
static int px_mode;			/* the page in fonts, in a pane */
static struct lmetrics metrics;
static int cur_row = -1, cur_col = -1;
static int drawn_row = -1, drawn_col = -1;
static struct { int x0, y0, x1, y1; } dirty[8];	/* what the window hasn't got yet */
static int ndirty;
static int clx0, cly0, clx1, cly1;	/* drawing stays in here */

/* --- fonts ---------------------------------------------------------------- */

struct glyph {
	struct glyph *next;
	unsigned long cp;
	short w, h, ox, oy, adv;
	unsigned char *bits;		/* w x h, 0-255 */
};

#define NHASH 64
struct wfont {
	const stbtt_fontinfo *tt;
	int px, file;
	float scale;
	int ascent, descent;
	short w[256];			/* advance widths of U+0000..U+00FF */
	struct glyph *hash[NHASH];
};

static struct wfont fonts[96];
static int nfonts;
static struct wfont *cellf, *cellb;	/* the cells' font, and its bold */
static int cw, ch, ascent;		/* cell size, baseline */
static struct wfont *uif;		/* the controls' */
static struct wfont *faces[2][256];	/* fonts by look: [bold][face, but LF_IMAGE] */

enum { F_SANS, F_SANSB, F_SANSI, F_SANSBI, F_MONO, F_MONOB, NFILES };

/* web fonts (@font-face), by the page's family number: file ids of
 * F_WEB + family * 4 + bold * 2 + italic */
#define WEBF_MAX 32
#define F_WEB 1000
static struct webf {
	stbtt_fontinfo tt;
	unsigned char *data;		/* the file (NULL: none) */
} webf[WEBF_MAX + 1][2][2];

/* a font file, read at its first use; NULL: not there */
static const stbtt_fontinfo *font_file(int k)
{
	if (k >= F_WEB) {
		int fam = (k - F_WEB) / 4, b = (k - F_WEB) / 2 & 1, i = (k - F_WEB) & 1;

		return fam >= 1 && fam <= WEBF_MAX && webf[fam][b][i].data ?
			&webf[fam][b][i].tt : NULL;
	}
	static const char *const names[NFILES] = {
		"SANS", "SANSB", "SANSI", "SANSBI", "MONO", "MONOB" };
	static stbtt_fontinfo tt[NFILES];
	static signed char state[NFILES];
	char leaf[24], path[560];
	unsigned char *d;
	size_t n;

	if (state[k] == 0) {
		state[k] = -1;
		sprintf(leaf, "fonts/%s.ttf", names[k]);
		if (os_datapath(path, sizeof path, leaf)
			&& (d = os_read_file(path, &n)) != NULL && n > 1000
			&& stbtt_InitFont(&tt[k], d, stbtt_GetFontOffsetForIndex(d, 0)))
			state[k] = 1;
	}
	return state[k] > 0 ? &tt[k] : NULL;
}

static struct wfont *get_font(int file, int px)
{
	struct wfont *f;
	const stbtt_fontinfo *tt;
	int i, a, d, g, x0, y0, x1, y1;

	for (i = 0; i < nfonts; i++)
		if (fonts[i].px == px && fonts[i].file == file)
			return &fonts[i];
	for (i = 0; i < nfonts && fonts[i].px != 0; i++)
		;			/* (a slot freed of a web font) */
	if (i == nfonts && nfonts == (int)(sizeof fonts / sizeof fonts[0]))
		return &fonts[0];
	if ((tt = font_file(file)) == NULL
		&& (tt = font_file(file >= F_MONO && file < F_WEB ? F_MONO : F_SANS)) == NULL)
		return nfonts ? &fonts[0] : NULL;
	f = i == nfonts ? &fonts[nfonts++] : &fonts[i];
	memset(f, 0, sizeof *f);
	f->tt = tt;
	f->px = px;
	f->file = file;
	f->scale = stbtt_ScaleForMappingEmToPixels(tt, (float)px);
	/* small sizes: scaled so that an x is a whole number of pixels
	 * high, which keeps the tops of the small letters sharp */
	if (px < 26 && stbtt_GetCodepointBox(tt, 'x', &x0, &y0, &x1, &y1) && y1 > 0) {
		float xh = (float)y1 * f->scale, r = (float)m_floor(xh + 0.5f);

		if (r >= 1)
			f->scale *= r / xh;
	}
	stbtt_GetFontVMetrics(tt, &a, &d, &g);
	f->ascent = (int)m_ceil((float)a * f->scale - 0.2f);
	f->descent = (int)m_ceil((float)-d * f->scale - 0.2f);
	for (i = 0; i < 256; i++) {
		int adv, lsb;

		stbtt_GetCodepointHMetrics(tt, i, &adv, &lsb);
		f->w[i] = (short)m_floor((float)adv * f->scale + 0.5f);
	}
	f->w[0xA0] = f->w[' '];
	return f;
}

static struct glyph *get_glyph(struct wfont *f, unsigned long cp)
{
	struct glyph *g, **b;
	int adv, lsb, w, h, ox, oy;
	unsigned char *bits;

	if (cp == 0xA0)
		cp = ' ';
	b = &f->hash[cp % NHASH];
	for (g = *b; g; g = g->next)
		if (g->cp == cp)
			return g;
	if ((g = xmalloc(sizeof *g)) == NULL)
		return NULL;
	memset(g, 0, sizeof *g);
	g->cp = cp;
	stbtt_GetCodepointHMetrics(f->tt, (int)cp, &adv, &lsb);
	g->adv = (short)m_floor((float)adv * f->scale + 0.5f);
	if (cp > ' ' && (bits = stbtt_GetCodepointBitmap(f->tt, f->scale, f->scale,
			(int)cp, &w, &h, &ox, &oy)) != NULL) {
		g->bits = bits;
		g->w = (short)w;
		g->h = (short)h;
		g->ox = (short)ox;
		g->oy = (short)oy;
	}
	g->next = *b;
	*b = g;
	return g;
}

/* how wide n bytes of text are in f */
static int font_width(struct wfont *f, const char *s, int n)
{
	const char *p = s, *e = s + n;
	int x = 0;

	while (p < e) {
		unsigned long cp = utf8_get(&p);
		struct glyph *g;

		if (cp < 256)
			x += f->w[cp];
		else if (ucs_width(cp) != 0 && (g = get_glyph(f, cp)) != NULL)
			x += g->adv;
	}
	return x;
}

/* where in memory row y of the picture is */
static int bb_row(int y)
{
	if (ring && y >= ry0 && y < ry1 && (y += ring) >= ry1)
		y -= ry1 - ry0;
	return y;
}

static unsigned char *bb_px(int x, int y)
{
	y = bb_row(y);
	return bbits + ((size_t)y * (size_t)bb_s + (size_t)x) * (b16 ? 2 : 4);
}

static unsigned short to16(COLORREF c)
{
	return (unsigned short)((c >> 8 & 0xF800) | (c >> 5 & 0x07E0) | (c >> 3 & 0x001F));
}

/* a pixel of 5-6-5 bits (as spread by SPREAD, green out of the way of the
 * others, so that all three are blended at once) a 32nds of the way to c */
#define SPREAD(p)	(((unsigned)(p) | (unsigned)(p) << 16) & 0x07E0F81FU)
static unsigned short blend16(unsigned short d, unsigned spread_c, unsigned a)
{
	unsigned b = SPREAD(d);

	b = (b + ((spread_c - b) * a >> 5)) & 0x07E0F81FU;
	return (unsigned short)(b | b >> 16);
}

/* one glyph, its origin at x on the baseline */
static void draw_glyph(const struct glyph *g, int x, int base, COLORREF fg)
{
	int x0 = x + g->ox, y0 = base + g->oy, i, j, i0 = 0, i1 = g->w;
	unsigned r = GetRValue(fg), gr = GetGValue(fg), b = GetBValue(fg);

	if (g->bits == NULL)
		return;
	if (x0 < clx0)
		i0 = clx0 - x0;
	if (x0 + i1 > clx1)
		i1 = clx1 - x0;
	for (j = 0; j < g->h; j++) {
		const unsigned char *s = g->bits + (size_t)j * (size_t)g->w;
		unsigned char *d;

		if (y0 + j < cly0 || y0 + j >= cly1 || i0 >= i1)
			continue;
		d = bb_px(x0 + i0, y0 + j);
		if (b16) {
			unsigned short *q = (unsigned short *)(void *)d;
			unsigned sc = SPREAD(to16(fg));

			for (i = i0; i < i1; i++, q++)
				if (s[i])
					*q = blend16(*q, sc, ((unsigned)s[i] + 4) >> 3);
			continue;
		}
		for (i = i0; i < i1; i++, d += 4) {
			unsigned a = s[i];

			if (a == 0)
				continue;
			a += a >> 7;
			d[0] = (unsigned char)((b * a + d[0] * (256 - a)) >> 8);
			d[1] = (unsigned char)((gr * a + d[1] * (256 - a)) >> 8);
			d[2] = (unsigned char)((r * a + d[2] * (256 - a)) >> 8);
		}
	}
}

/* n bytes of text at x, on the baseline */
static void draw_text(struct wfont *f, int x, int base, const char *s, int n, COLORREF fg)
{
	const char *p = s, *e = s + n;

	while (p < e && x < clx1) {
		unsigned long cp = utf8_get(&p);
		struct glyph *g = get_glyph(f, cp);

		if (g == NULL)
			continue;
		if (cp >= 256 && ucs_width(cp) == 0) {
			draw_glyph(g, x - g->adv, base, fg);	/* combining */
			continue;
		}
		draw_glyph(g, x, base, fg);
		x += g->adv;
	}
}

/* the page's text size, in percent of the look's own (scr_zoom_text) */
static int zoom_pct = 115;
#define ZOOM_OWN 115			/* (these pages were made for more dots an inch) */

int scr_webfonts(void)
{
	return 1;
}

int scr_webfont(int family, int bold, int italic, unsigned char *data, size_t n)
{
	struct webf *w;

	bold = bold != 0;
	italic = italic != 0;
	if (family < 1 || family > WEBF_MAX || n < 12) {
		xfree(data);
		return 0;
	}
	w = &webf[family][bold][italic];
	if (w->data) {			/* (one is enough) */
		xfree(data);
		return 1;
	}
	if (!stbtt_InitFont(&w->tt, data, stbtt_GetFontOffsetForIndex(data, 0))) {
		xfree(data);
		return 0;
	}
	w->data = data;
	return 1;
}

static void free_glyphs(struct wfont *f)
{
	int b;

	for (b = 0; b < NHASH; b++) {
		struct glyph *g = f->hash[b], *next;

		for (; g; g = next) {
			next = g->next;
			xfree(g->bits);
			xfree(g);
		}
		f->hash[b] = NULL;
	}
}

void scr_webfonts_clear(void)
{
	int f, b, i;

	/* the fonts made of them go first: their slots are used again */
	for (i = 0; i < nfonts; i++)
		if (fonts[i].file >= F_WEB) {
			free_glyphs(&fonts[i]);
			fonts[i].px = 0;
			fonts[i].file = -1;
			fonts[i].tt = NULL;
		}
	for (f = 1; f <= WEBF_MAX; f++)
		for (b = 0; b < 2; b++)
			for (i = 0; i < 2; i++)
				if (webf[f][b][i].data) {
					xfree(webf[f][b][i].data);
					webf[f][b][i].data = NULL;
				}
}

/* family fam's web font at px, bold and italic as asked, or the nearest
 * style it has; NULL: none */
static struct wfont *web_font(int fam, int b, int i, int px)
{
	static const int order[4][2] = { { 0, 0 }, { 0, 1 }, { 1, 0 }, { 1, 1 } };
	int k;

	if (fam < 1 || fam > WEBF_MAX)
		return NULL;
	for (k = 0; k < 4; k++) {
		int tb = b ^ order[k][0], ti = i ^ order[k][1];
		struct wfont *f;

		if (webf[fam][tb][ti].data == NULL)
			continue;
		f = get_font(F_WEB + fam * 4 + tb * 2 + ti, px);
		if (f && f->file == F_WEB + fam * 4 + tb * 2 + ti)
			return f;
	}
	return NULL;
}

static struct wfont *face_font(int attr, int face)
{
	int b = (attr & CA_BOLD) != 0, k = face & ~LF_IMAGE & 0xFF, h = face & LF_HMASK;
	int fam = (face >> 8) & 0xFF;
	static const int sizes[4] = { 12, 18, 14, 12 };
	static const int csize[8] = LF_SIZE_PX;
	int px = face & LF_SMASK ? csize[(face & LF_SMASK) >> 5] : sizes[h];

	px = (px * zoom_pct + 50) / 100;
	if (fam) {
		/* a web font (@font-face) of the family the page asked for */
		struct wfont *f = web_font(fam, b, (face & LF_ITALIC) != 0, px);

		if (f)
			return f;
	}
	if (faces[b][k] == NULL) {
		faces[b][k] = get_font((face & LF_MONO ? F_MONO : face & LF_ITALIC
			? F_SANSI : F_SANS) + b, px);
		if (faces[b][k] == NULL)
			faces[b][k] = cellf;
	}
	return faces[b][k];
}

static int toggle_of(const char *t, int n);
static int toggle_d(const struct wfont *f);

static int look_width(int attr, int face, const char *s, int n)
{
	return font_width(face_font(attr, face), s, n);
}

static int m_width(void *ctx, int attr, int face, const char *s, int n)
{
	int b = attr & SA_BOLD ? CA_BOLD : 0;

	(void)ctx;
	if ((attr & SA_FIELD) && toggle_of(s, n))
		return toggle_d(face_font(b, face)) + 6;	/* (its frame, when selected) */
	return look_width(b, face, s, n);
}

static int m_height(void *ctx, int attr, int face, int *asc)
{
	struct wfont *f = face_font(attr & SA_BOLD ? CA_BOLD : 0, face);

	(void)ctx;
	*asc = f->ascent + 1;
	return f->ascent + f->descent + 2;
}

static int make_fonts(void)
{
	int px = 13;

	if (scr_font && strchr(scr_font, ':') && atoi(strchr(scr_font, ':') + 1) >= 6
		&& atoi(strchr(scr_font, ':') + 1) <= 72)
		px = atoi(strchr(scr_font, ':') + 1);
	if ((cellf = get_font(F_MONO, px)) == NULL)
		return -1;
	cellb = get_font(F_MONOB, px);
	uif = get_font(F_SANS, px);
	cw = cellf->w['M'];
	ch = cellf->ascent + cellf->descent + 1;
	ascent = cellf->ascent;
	if (cellb && cellb->w['M'] != cw)
		cellb = NULL;
	return cw > 0 ? 0 : -1;
}

/* --- colours --------------------------------------------------------------- */

static COLORREF c_fg = 0x000000, c_bg = 0xFFFFFF, c_face = 0xDCDCDC, c_shadow = 0x808080,
	c_mark = 0xFFFF60, c_select = 0x204080;
static COLORREF text_px[256], text_raw[256];	/* the page's (scr_palette) */
static unsigned char text_ok[256];

/* ANSI colours 0-7 for links, darkened for a white page */
static const COLORREF c_link[8] = {
	0x000000, 0xb00000, 0x007000, 0x806000,
	0x0000c0, 0xa000a0, 0x007878, 0x606060
};

static COLORREF cref(unsigned long rgb) { return rgb & 0xFFFFFF; }

void scr_palette(const unsigned long *rgb, int n)
{
	int i;

	memset(text_ok, 0, sizeof text_ok);
	for (i = 1; i <= n && i < 256 && scr_color; i++) {
		unsigned long c = rgb[i - 1], r = c >> 16 & 255, g = c >> 8 & 255,
			b = c & 255, y = (r * 299 + g * 587 + b * 114) / 1000;

		text_raw[i] = cref(c);
		/* the page is white here: too pale to read is darkened, its
		 * hue kept */
		if (y > 150) {
			r = r * 150 / y;
			g = g * 150 / y;
			b = b * 150 / y;
		}
		text_px[i] = cref(r << 16 | g << 8 | b);
		text_ok[i] = 1;
	}
}

/* --- the picture ------------------------------------------------------------ */

static void fill(int x0, int y0, int x1, int y1, COLORREF c)
{
	int x, y;

	if (x0 < clx0)
		x0 = clx0;
	if (y0 < cly0)
		y0 = cly0;
	if (x1 > clx1)
		x1 = clx1;
	if (y1 > cly1)
		y1 = cly1;
	if (b16) {
		unsigned p = to16(c);
		unsigned two = p << 16 | p;

		for (y = y0; y < y1 && x0 < x1; y++) {
			unsigned short *d = (unsigned short *)(void *)bb_px(x0, y);
			int n = x1 - x0;

			if ((size_t)d & 2) {
				*d++ = (unsigned short)p;
				n--;
			}
			for (; n >= 2; n -= 2, d += 2)
				*(unsigned int *)(void *)d = two;
			if (n > 0)
				*d = (unsigned short)p;
		}
		return;
	}
	for (y = y0; y < y1 && x0 < x1; y++) {
		unsigned int *d = (unsigned int *)(void *)bb_px(x0, y);

		for (x = x0; x < x1; x++)
			*d++ = (unsigned int)c;
	}
}

static void clip_all(void)
{
	clx0 = cly0 = 0;
	clx1 = bb_w;
	cly1 = bb_h;
}

/* box x0, y0 - x1, y1 has changed: added to the boxes to show, those that
 * touch it taken in */
static void dirt(int x0, int y0, int x1, int y1)
{
	int i;

	if (x0 >= x1 || y0 >= y1)
		return;
	for (i = 0; i < ndirty; ) {
		if ((x0 <= dirty[i].x1 && x1 >= dirty[i].x0 && y0 <= dirty[i].y1
				&& y1 >= dirty[i].y0) || ndirty == (int)(sizeof dirty / sizeof dirty[0])) {
			if (dirty[i].x0 < x0)
				x0 = dirty[i].x0;
			if (dirty[i].y0 < y0)
				y0 = dirty[i].y0;
			if (dirty[i].x1 > x1)
				x1 = dirty[i].x1;
			if (dirty[i].y1 > y1)
				y1 = dirty[i].y1;
			dirty[i] = dirty[--ndirty];
			i = 0;
		} else
			i++;
	}
	dirty[ndirty].x0 = x0;
	dirty[ndirty].y0 = y0;
	dirty[ndirty].x1 = x1;
	dirty[ndirty++].y1 = y1;
}

static int make_backbuffer(int w, int h)
{
	unsigned char *nb, *old = bbits;
	int y, ow = bb_w, oh = bb_h, os = bb_s, px = b16 ? 2 : 4, was = ring, k;

	if (w < 1)
		w = 1;
	if (h < 1)
		h = 1;
	if (bbits && w == bb_w && h == bb_h)
		return 0;
	/* (rows of whole words: the VDI's bitmaps are) */
	if ((nb = xmalloc((size_t)((w + 15) & ~15) * (size_t)h * (size_t)px)) == NULL)
		return -1;
	bbits = nb;
	ring = 0;
	bb_w = w;
	bb_s = (w + 15) & ~15;
	bb_h = h;
	clip_all();
	fill(0, 0, w, h, c_bg);
	/* what was there stays until it is drawn again */
	for (y = 0; old && y < h && y < oh; y++) {
		ring = was;
		k = bb_row(y);
		ring = 0;
		memcpy(nb + (size_t)y * (size_t)bb_s * (size_t)px,
			old + (size_t)k * (size_t)os * (size_t)px,
			(size_t)(w < ow ? w : ow) * (size_t)px);
	}
	xfree(old);
	return 0;
}

/* Box x0, y0 - x1, y1 of the picture onto the screen, wherever the window
 * shows: copied by the VDI a rectangle of the window's list at a time (made
 * into the screen's pixels first, where the picture has others). */
static void show_part(int x0, int y0, int x1, int y1)
{
	static unsigned char *vbuf;
	static size_t vcap;
	int bytes = planes > 24 ? 4 : planes > 16 ? 3 : 2, w, x, y, ox = x0, oy = y0;
	size_t need;
	MFDB src, dst;
	GRECT r;
	short xy[8];

	if (x1 > bb_w)
		x1 = bb_w;
	if (y1 > bb_h)
		y1 = bb_h;
	if (x1 > win_w)
		x1 = win_w;
	if (y1 > win_h)
		y1 = win_h;
	if (x0 >= x1 || y0 >= y1 || win < 0)
		return;
	memset(&src, 0, sizeof src);
	memset(&dst, 0, sizeof dst);
	if (b16) {			/* as it is */
		ox = 0;
		oy = y0 - bb_row(y0);	/* (its rows follow each other: show) */
		src.fd_addr = bbits;
		src.fd_w = (short)bb_s;
		src.fd_h = (short)bb_h;
		src.fd_wdwidth = (short)(bb_s / 16);
		src.fd_nplanes = (short)planes;
		goto copy;
	}
	w = (x1 - x0 + 15) & ~15;
	need = (size_t)w * (size_t)(y1 - y0) * (size_t)bytes;
	if (need > vcap) {
		xfree(vbuf);
		vcap = 0;
		if ((vbuf = xmalloc(need)) == NULL)
			return;
		vcap = need;
	}
	for (y = y0; y < y1; y++) {
		const unsigned int *s = (const unsigned int *)(const void *)bb_px(x0, y);
		unsigned char *d = vbuf + (size_t)(y - y0) * (size_t)w * (size_t)bytes;

		if (planes == 15) {
			unsigned short *q = (unsigned short *)(void *)d;

			for (x = x0; x < x1; x++, s++)
				*q++ = (unsigned short)((*s >> 9 & 0x7C00) | (*s >> 6 & 0x03E0)
					| (*s >> 3 & 0x001F));
		} else if (bytes == 3) {
			for (x = x0; x < x1; x++, s++) {
				*d++ = (unsigned char)*s;
				*d++ = (unsigned char)(*s >> 8);
				*d++ = (unsigned char)(*s >> 16);
			}
		} else
			memcpy(d, s, (size_t)(x1 - x0) * 4);
	}
	src.fd_addr = vbuf;
	src.fd_w = (short)w;
	src.fd_h = (short)(y1 - y0);
	src.fd_wdwidth = (short)(w / 16);
	src.fd_nplanes = (short)planes;
copy:
	wind_update(BEG_UPDATE);
	graf_mouse(M_OFF, NULL);
	wind_get_grect(win, WF_FIRSTXYWH, &r);
	while (r.g_w > 0 && r.g_h > 0) {
		int a = win_x + x0, b = win_y + y0, c = win_x + x1, e = win_y + y1;

		if (a < r.g_x)
			a = r.g_x;
		if (b < r.g_y)
			b = r.g_y;
		if (c > r.g_x + r.g_w)
			c = r.g_x + r.g_w;
		if (e > r.g_y + r.g_h)
			e = r.g_y + r.g_h;
		if (a < 0)
			a = 0;
		if (c > desk_w)
			c = desk_w;
		if (e > desk_h)
			e = desk_h;
		if (a < c && b < e) {
			xy[0] = (short)(a - win_x - ox);
			xy[1] = (short)(b - win_y - oy);
			xy[2] = (short)(c - 1 - win_x - ox);
			xy[3] = (short)(e - 1 - win_y - oy);
			xy[4] = (short)a;
			xy[5] = (short)b;
			xy[6] = (short)(c - 1);
			xy[7] = (short)(e - 1);
			vro_cpyfm((short)vh, S_ONLY, xy, &src, &dst);
		}
		wind_get_grect(win, WF_NEXTXYWH, &r);
	}
	graf_mouse(M_ON, NULL);
	wind_update(END_UPDATE);
}

static void show(int x0, int y0, int x1, int y1)
{
	int y = y0, e;

	if (y1 > bb_h)
		y1 = bb_h;
	while (y < y1) {		/* as many rows as follow in memory */
		e = y1;
		if (ring && y < ry0)
			e = ry0;
		else if (ring && y < ry1)
			e = y < ry1 - ring ? ry1 - ring : ry1;
		if (e > y1)
			e = y1;
		show_part(x0, y, x1, e);
		y = e;
	}
}

/* rows ry0..ry1 of the window moved down by dy (up: < 0) on the screen,
 * and what that uncovers copied from the picture: in each rectangle of the
 * window's list by itself, so that nothing over the window comes along */
static void scroll_screen(int dy)
{
	GRECT list[32], r;
	MFDB scr;
	int n = 0, i, d = dy < 0 ? -dy : dy;
	short xy[8];

	memset(&scr, 0, sizeof scr);
	wind_update(BEG_UPDATE);
	graf_mouse(M_OFF, NULL);
	wind_get_grect(win, WF_FIRSTXYWH, &r);
	while (r.g_w > 0 && r.g_h > 0) {
		int a = r.g_x, b = r.g_y, c = r.g_x + r.g_w, e = r.g_y + r.g_h;

		if (a < win_x)
			a = win_x;
		if (a < 0)
			a = 0;
		if (b < win_y + ry0)
			b = win_y + ry0;
		if (c > win_x + win_w)
			c = win_x + win_w;
		if (c > desk_w)
			c = desk_w;
		if (e > win_y + ry1)
			e = win_y + ry1;
		if (e > desk_h)
			e = desk_h;
		if (a < c && b < e) {
			if (e - b > d) {
				xy[0] = xy[4] = (short)a;
				xy[2] = xy[6] = (short)(c - 1);
				xy[1] = (short)(dy < 0 ? b + d : b);
				xy[3] = (short)(dy < 0 ? e - 1 : e - 1 - d);
				xy[5] = (short)(dy < 0 ? b : b + d);
				xy[7] = (short)(dy < 0 ? e - 1 - d : e - 1);
				vro_cpyfm((short)vh, S_ONLY, xy, &scr, &scr);
				if (dy < 0)
					b = e - d;
				else
					e = b + d;
			}
			if (n < (int)(sizeof list / sizeof list[0])) {
				list[n].g_x = (short)(a - win_x);
				list[n].g_y = (short)(b - win_y);
				list[n].g_w = (short)(c - win_x);	/* (the box's far */
				list[n++].g_h = (short)(e - win_y);	/* corner) */
			} else
				dirt(0, ry0, win_w, ry1);
		}
		wind_get_grect(win, WF_NEXTXYWH, &r);
	}
	for (i = 0; i < n; i++)
		show(list[i].g_x, list[i].g_y, list[i].g_w, list[i].g_h);
	graf_mouse(M_ON, NULL);
	wind_update(END_UPDATE);
}

static void show_dirty(void)
{
	while (ndirty) {
		ndirty--;
		show(dirty[ndirty].x0, dirty[ndirty].y0, dirty[ndirty].x1, dirty[ndirty].y1);
	}
}

/* --- the controls' state ------------------------------------------------- */

struct button {
	const char *label;
	int key;
	int x, w;
	int on;				/* it can act now */
};

static struct button buttons[] = {
	{ "Back", 'u', 0, 0, 0 },
	{ "Forward", 'f', 0, 0, 0 },
	{ "Reload", 'r', 0, 0, 1 },
	{ "Stop", 'z', 0, 0, 0 },
	{ "Home", '~', 0, 0, 1 },
};
#define NBUTTONS ((int)(sizeof buttons / sizeof buttons[0]))

static int url_x;			/* the address field: from url_x */
static char url_text[512];
static char edit_text[1024];		/* a URL being typed into the field */
static int editing, edit_pos;
static int field_start;			/* the field's first byte shown */
static int sel_a, sel_b;		/* the highlighted part of edit_text */
static unsigned long last_click;	/* button 1 in the field: a double? */
static int pane_press = -1, pane_moved;	/* button 1 down on the pane: where */
static int press_x, press_y;
static long sc_top, sc_rows, sc_total;	/* the page, for the scrollbar */
static int controls_dirty = 1, scroll_dirty = 1;

/* --- keys ----------------------------------------------------------------- */

static int keyq[256];
static int kq_head, kq_n;

static void push_key(int k)
{
	if (kq_n < (int)(sizeof keyq / sizeof keyq[0])) {
		keyq[(kq_head + kq_n) % (int)(sizeof keyq / sizeof keyq[0])] = k;
		kq_n++;
	}
}

static int pop_key(void)
{
	int k = keyq[kq_head];

	kq_head = (kq_head + 1) % (int)(sizeof keyq / sizeof keyq[0]);
	kq_n--;
	return k;
}

static void push_utf8(unsigned long cp)
{
	char b[4];
	int n = utf8_put(b, cp), i;

	for (i = 0; i < n; i++)
		push_key((unsigned char)b[i]);
}

/* --- Atari's characters and the clipboard ------------------------------------- */

static const unsigned short atari[128] = {
	0x00C7, 0x00FC, 0x00E9, 0x00E2, 0x00E4, 0x00E0, 0x00E5, 0x00E7, 0x00EA, 0x00EB, 0x00E8, 0x00EF, 0x00EE, 0x00EC, 0x00C4, 0x00C5,
	0x00C9, 0x00E6, 0x00C6, 0x00F4, 0x00F6, 0x00F2, 0x00FB, 0x00F9, 0x00FF, 0x00D6, 0x00DC, 0x00A2, 0x00A3, 0x00A5, 0x00DF, 0x0192,
	0x00E1, 0x00ED, 0x00F3, 0x00FA, 0x00F1, 0x00D1, 0x00AA, 0x00BA, 0x00BF, 0x2310, 0x00AC, 0x00BD, 0x00BC, 0x00A1, 0x00AB, 0x00BB,
	0x00E3, 0x00F5, 0x00D8, 0x00F8, 0x0153, 0x0152, 0x00C0, 0x00C3, 0x00D5, 0x00A8, 0x00B4, 0x2020, 0x00B6, 0x00A9, 0x00AE, 0x2122,
	0x0133, 0x0132, 0x05D0, 0x05D1, 0x05D2, 0x05D3, 0x05D4, 0x05D5, 0x05D6, 0x05D7, 0x05D8, 0x05D9, 0x05DB, 0x05DC, 0x05DE, 0x05E0,
	0x05E1, 0x05E2, 0x05E4, 0x05E6, 0x05E7, 0x05E8, 0x05E9, 0x05EA, 0x05DF, 0x05DA, 0x05DD, 0x05E3, 0x05E5, 0x00A7, 0x2227, 0x221E,
	0x03B1, 0x03B2, 0x0393, 0x03C0, 0x03A3, 0x03C3, 0x00B5, 0x03C4, 0x03A6, 0x0398, 0x03A9, 0x03B4, 0x222E, 0x03C6, 0x2208, 0x2229,
	0x2261, 0x00B1, 0x2265, 0x2264, 0x2320, 0x2321, 0x00F7, 0x2248, 0x00B0, 0x2219, 0x00B7, 0x221A, 0x207F, 0x00B2, 0x00B3, 0x00AF
};

/* n bytes of UTF-8 for the AES or a file: what Atari hasn't got as ? */
static int to_atari(const char *s, int n, char *out, int cap)
{
	const char *p = s, *e = s + n;
	int k = 0, i;

	while (p < e && k < cap - 1) {
		unsigned long cp = utf8_get(&p);

		if (cp >= 0x80) {
			switch (cp) {
			case 0xA0: cp = ' '; break;
			case 0x2018: case 0x2019: cp = '\''; break;
			case 0x201C: case 0x201D: cp = '"'; break;
			case 0x2010: case 0x2011: case 0x2012: case 0x2013: case 0x2014: cp = '-'; break;
			case 0x2026: cp = '.'; break;
			default:
				for (i = 0; i < 128 && atari[i] != cp; i++)
					;
				cp = i < 128 ? (unsigned long)(i + 128) : '?';
			}
		}
		out[k++] = (char)cp;
	}
	out[k] = '\0';
	return k;
}

static int scrap_path(char *path)	/* of SCRAP.TXT: 0 when there's no clipboard */
{
	size_t n;

	path[0] = '\0';
	if (!scrp_read(path) || !path[0])
		return 0;
	n = strlen(path);
	if (path[n - 1] != '\\')
		strcat(path, "\\");
	strcat(path, "SCRAP.TXT");
	return 1;
}

static int clipboard_get(void)
{
	char path[200], b[1300];
	int n = 0, i, o = 0;
	FILE *f;

	paste_buf[0] = '\0';
	if (!scrap_path(path) || (f = fopen(path, "rb")) == NULL)
		return 0;
	n = (int)fread(b, 1, sizeof b, f);
	fclose(f);
	for (i = 0; i < n; i++) {
		unsigned char c = (unsigned char)b[i];

		if (c == '\r' || c == 0)
			continue;
		if (c < 0x80)
			paste_buf[o++] = (char)c;
		else
			o += utf8_put(paste_buf + o, atari[c - 128]);
	}
	paste_buf[o] = '\0';
	return o > 0;
}

static void clipboard_set(const char *s, int n)
{
	char path[200], *b;
	FILE *f;
	int k, i;

	if (!scrap_path(path) || (b = xmalloc((size_t)n + 1)) == NULL)
		return;
	k = to_atari(s, n, b, n + 1);
	if ((f = fopen(path, "wb")) != NULL) {
		for (i = 0; i < k; i++) {
			if (b[i] == '\n')
				putc('\r', f);
			putc(b[i], f);
		}
		fclose(f);
	}
	xfree(b);
}

/* --- the controls ----------------------------------------------------------- */

static void place_controls(void)
{
	int i, x = 4;

	bh = uif->ascent + uif->descent + 6;
	for (i = 0; i < NBUTTONS; i++) {
		buttons[i].x = x;
		buttons[i].w = font_width(uif, buttons[i].label, (int)strlen(buttons[i].label)) + 14;
		x += buttons[i].w + 3;
	}
	url_x = x + 3;
	ctrl_h = bh + 2 * CPAD + 1;
	gx = PAD;
	gy = ctrl_h + PAD;
}

/* the field's text and its box */
static const char *field_text(void) { return editing ? edit_text : url_text; }
static int field_x0(void) { return url_x + 4; }
static int field_x1(void) { return win_w - 5 - 4; }

/* the byte offset of the character at x in the field */
static int field_hit(int x)
{
	const char *t = field_text(), *p = t + field_start;
	int at = field_x0();

	while (*p) {
		const char *q = p;
		unsigned long cp = utf8_get(&q);
		int w = cp < 256 ? uif->w[cp] : font_width(uif, p, (int)(q - p));

		if (x < at + w / 2)
			break;
		at += w;
		p = q;
	}
	return (int)(p - t);
}

/* a box with a raised (or sunken) edge */
static void edge(int x0, int y0, int x1, int y1, COLORREF in, int up)
{
	fill(x0, y0, x1, y1, 0x404040);
	fill(x0 + 1, y0 + 1, x1 - 1, y1 - 1, up ? 0xFFFFFF : c_shadow);
	fill(x0 + 2, y0 + 2, x1 - 1, y1 - 1, up ? c_shadow : in);
	fill(x0 + 2, y0 + 2, x1 - 2, y1 - 2, in);
}

static void draw_controls(void)
{
	const char *t = field_text();
	int y = CPAD, fx = url_x, fx1 = win_w - 5, tx, base, i;

	controls_dirty = 0;
	clip_all();
	fill(0, 0, win_w, ctrl_h, c_face);
	fill(0, ctrl_h - 1, win_w, ctrl_h, c_shadow);
	dirt(0, 0, win_w, ctrl_h);
	base = y + 3 + uif->ascent;
	for (i = 0; i < NBUTTONS; i++) {
		struct button *b = &buttons[i];

		edge(b->x, y, b->x + b->w, y + bh, c_face, 1);
		draw_text(uif, b->x + 7, base, b->label, (int)strlen(b->label),
			b->on ? c_fg : 0x909090);
	}
	if (fx1 - fx < 4 * cw)
		return;
	edge(fx, y, fx1, y + bh, c_bg, 0);
	/* being typed: the part around the cursor */
	if (editing) {
		int avail = field_x1() - field_x0() - 2;

		if (field_start > edit_pos)
			field_start = 0;
		while (field_start < edit_pos
			&& font_width(uif, edit_text + field_start, edit_pos - field_start) > avail) {
			const char *q = edit_text + field_start;

			utf8_get(&q);
			field_start = (int)(q - edit_text);
		}
	} else
		field_start = 0;
	tx = field_x0();
	clx0 = tx;
	clx1 = field_x1() < bb_w ? field_x1() : bb_w;
	draw_text(uif, tx, base, t + field_start, (int)strlen(t + field_start), c_fg);
	/* a selection (a double click): highlighted */
	if (editing && sel_a < sel_b) {
		int a = sel_a > field_start ? sel_a : field_start, b = sel_b;

		if (a < b) {
			int x0 = tx + font_width(uif, edit_text + field_start, a - field_start);
			int x1 = x0 + font_width(uif, edit_text + a, b - a);

			fill(x0, y + 3, x1, y + bh - 3, c_select);
			draw_text(uif, x0, base, edit_text + a, b - a, c_bg);
		}
	}
	if (editing) {
		int cx = tx + font_width(uif, edit_text + field_start, edit_pos - field_start);

		fill(cx, y + 3, cx + 1, y + bh - 3, c_fg);
	}
	clip_all();
}

static long max_top(void) { return sc_total > sc_rows ? sc_total - sc_rows : 0; }

static void update_scrollbar(void)
{
	long m = max_top();
	int size = sc_total > sc_rows && sc_total > 0 ? (int)(sc_rows * 1000.0 / sc_total) : 1000;
	int pos = m > 0 ? (int)(sc_top * 1000.0 / m) : 1;

	scroll_dirty = 0;
	if (win < 0)
		return;
	wind_set((short)win, WF_VSLSIZE, (short)(size < 1 ? 1 : size > 1000 ? 1000 : size), 0, 0, 0);
	wind_set((short)win, WF_VSLIDE, (short)(pos < 1 ? 1 : pos > 1000 ? 1000 : pos), 0, 0, 0);
}

void scr_url(const char *url)
{
	if (url == NULL || strncmp(url, url_text, sizeof url_text - 1) == 0)
		return;
	strncpy(url_text, url, sizeof url_text - 1);
	url_text[sizeof url_text - 1] = '\0';
	controls_dirty = 1;
}

int scr_url_edit(const char *text, int pos)
{
	if (text == NULL) {
		editing = 0;
		sel_a = sel_b = 0;
		controls_dirty = 1;
		return 1;
	}
	strncpy(edit_text, text, sizeof edit_text - 1);
	edit_text[sizeof edit_text - 1] = '\0';
	edit_pos = pos;
	editing = 1;
	controls_dirty = 1;
	return 1;
}

/* (no PRIMARY selection on Windows: Ctrl+C copies what is highlighted) */
void scr_url_sel(int from, int to)
{
	if (from == sel_a && to == sel_b)
		return;
	sel_a = from;
	sel_b = to;
	controls_dirty = 1;
}

void scr_state(int can_back, int can_forward, int loading)
{
	int on[NBUTTONS], i;

	on[0] = can_back;
	on[1] = can_forward;
	on[2] = !loading;
	on[3] = loading;
	on[4] = 1;			/* Home */
	for (i = 0; i < NBUTTONS; i++)
		if (buttons[i].on != on[i]) {
			buttons[i].on = on[i];
			controls_dirty = 1;
		}
}

void scr_scroll(long top, long rows, long total)
{
	if (top == sc_top && rows == sc_rows && total == sc_total)
		return;
	sc_top = top;
	sc_rows = rows;
	sc_total = total;
	scroll_dirty = 1;
}

void scr_title(const char *title)
{
	static char last[200], b[220];		/* (the AES keeps the pointer) */

	if (win < 0 || title == NULL || strncmp(title, last, sizeof last - 1) == 0)
		return;
	strncpy(last, title, sizeof last - 1);
	last[sizeof last - 1] = '\0';
	to_atari(last, (int)strlen(last), b, 120);
	strcat(b, *b ? " - Manx" : "Manx");
	wind_set_str((short)win, WF_NAME, b);
}

/* --- the page in fonts ---------------------------------------------------- */

static int pane_x(void) { return gx; }
static int pane_y(void) { return gy + ch; }
static int pane_wpx(void) { return scr_cols * cw; }
static int pane_hpx(void) { return (scr_rows - 2) * ch; }

struct run {
	short x, y, a;			/* y: the line's top; a: its ascent */
	unsigned char attr, face;
	unsigned char family;		/* a web font's (face's bits 8-15) */
	unsigned char fg;		/* the page's colour (scr_palette), 0: none */
	unsigned off, n;		/* in rtext */
};

static struct run *runs;
static int nruns, runs_cap;
static char *rtext;
static unsigned rtext_len, rtext_cap;

struct wimg;
struct idraw {
	struct wimg *im;
	short x, y, w, h;
	int attr;
};

static struct idraw *idraws;
static int nidraws, idraws_cap;

struct rdraw {
	int x, y, w, h;
	unsigned long fill, line;	/* 0xRRGGBB */
	short border;
	unsigned char fill_ok, line_ok;
	unsigned char rep;		/* tile: CSS_BR_* */
	struct wimg *tile;		/* a picture over it (scr_tile), or NULL */
	int tx, ty;
	unsigned char side;		/* a border's side, mitred (scr_side) */
	short cut[2];
};

static struct rdraw *rdraws;
static int nrdraws, rdraws_cap;

const struct lmetrics *scr_metrics(void)
{
	return px_mode ? &metrics : NULL;
}

int scr_zoom_text(int dir)
{
	static const int steps[] = { 50, 67, 80, 90, 100, ZOOM_OWN, 130, 150, 175, 200 };
	int i, was = zoom_pct;

	if (!px_mode)
		return -1;
	for (i = 0; i < (int)(sizeof steps / sizeof steps[0]) && steps[i] != zoom_pct; i++)
		;
	if (dir == 0)
		zoom_pct = ZOOM_OWN;
	else if (i + dir >= 0 && i + dir < (int)(sizeof steps / sizeof steps[0]))
		zoom_pct = steps[i + dir];
	if (zoom_pct == was)
		return -1;
	/* the looks find their fonts again at the new size (the fonts made
	 * so far stay in the cache, for a size come back to) */
	memset(faces, 0, sizeof faces);
	metrics.em = font_width(face_font(0, 0), "0", 1);
	return 0;
}

int scr_pane_w(void)
{
	return px_mode ? pane_wpx() - 2 * PANE_IN : scr_cols;
}

int scr_pane_h(void)
{
	return px_mode ? pane_hpx() : scr_rows - 2;
}

void scr_rect(int x, int y, int w, int h, unsigned long fillc, int border,
	unsigned long border_rgb)
{
	struct rdraw *r;

	pane_gen++;
	if (!px_mode || w <= 0 || h <= 0)
		return;
	if (nrdraws == rdraws_cap) {
		int c = rdraws_cap ? rdraws_cap * 2 : 32;
		struct rdraw *q = xrealloc(rdraws, (size_t)c * sizeof *q);

		if (q == NULL)
			return;
		rdraws = q;
		rdraws_cap = c;
	}
	r = &rdraws[nrdraws];
	memset(r, 0, sizeof *r);
	r->x = x;
	r->y = y;
	r->w = w;
	r->h = h;
	r->fill_ok = (unsigned char)(fillc != LBOX_NONE && scr_color);
	r->fill = fillc;
	if (border > 0) {
		r->border = (short)border;
		r->line = scr_color ? border_rgb : 0;
		r->line_ok = 1;
	}
	if (r->fill_ok || r->line_ok)
		nrdraws++;
}

void scr_side(int x, int y, int w, int h, unsigned long rgb, int side, int c0,
	int c1)
{
	struct rdraw *r;

	scr_rect(x, y, w, h, rgb, 0, 0);
	if (nrdraws == 0)
		return;
	r = &rdraws[nrdraws - 1];
	if (r->x != x || r->y != y || r->w != w || r->h != h || !r->fill_ok)
		return;
	r->side = (unsigned char)side;
	r->cut[0] = (short)c0;
	r->cut[1] = (short)c1;
}

void scr_tile(int x, int y, int w, int h, void *img, int tx, int ty, int rep)
{
	struct rdraw *r;

	pane_gen++;
	if (!px_mode || w <= 0 || h <= 0 || img == NULL)
		return;
	if (nrdraws == rdraws_cap) {
		int c = rdraws_cap ? rdraws_cap * 2 : 32;
		struct rdraw *q = xrealloc(rdraws, (size_t)c * sizeof *q);

		if (q == NULL)
			return;
		rdraws = q;
		rdraws_cap = c;
	}
	r = &rdraws[nrdraws++];
	memset(r, 0, sizeof *r);
	r->x = x;
	r->y = y;
	r->w = w;
	r->h = h;
	r->tile = img;
	r->tx = tx;
	r->ty = ty;
	r->rep = (unsigned char)rep;
}

void scr_text(int x, int y, int asc, const char *s, int n, int attr, int face)
{
	struct run *r;

	pane_gen++;
	if (!px_mode) {
		scr_put(1 + y, x, s, n, attr);
		return;
	}
	if (n <= 0)
		return;
	if (nruns == runs_cap) {
		int c = runs_cap ? runs_cap * 2 : 256;
		struct run *q = xrealloc(runs, (size_t)c * sizeof *q);

		if (q == NULL)
			return;
		runs = q;
		runs_cap = c;
	}
	if (rtext_len + (unsigned)n > rtext_cap) {
		unsigned c = rtext_cap ? rtext_cap * 2 : 8192;
		char *q;

		while (c < rtext_len + (unsigned)n)
			c *= 2;
		if ((q = xrealloc(rtext, c)) == NULL)
			return;
		rtext = q;
		rtext_cap = c;
	}
	memcpy(rtext + rtext_len, s, (size_t)n);
	r = &runs[nruns++];
	memset(r, 0, sizeof *r);
	r->x = (short)x;
	r->y = (short)y;
	r->a = (short)asc;
	r->attr = (unsigned char)attr;
	r->face = (unsigned char)face;
	r->family = (unsigned char)(face >> 8);
	r->fg = (unsigned char)CA_FG_OF(attr);
	r->off = rtext_len;
	r->n = (unsigned)n;
	rtext_len += (unsigned)n;
}

/* a checkbox's or radio button's field ("[x]", "(_)"...): 1 a checkbox,
 * 2 a radio button, 0 neither */
static int toggle_of(const char *t, int n)
{
	if (n != 3 || (t[1] != '_' && t[1] != ' ' && t[1] != '*' && t[1] != 'x'))
		return 0;
	return t[0] == '[' && t[2] == ']' ? 1 : t[0] == '(' && t[2] == ')' ? 2 : 0;
}

/* its box's size in font f: as tall as a capital (odd: a disc is round) */
static int toggle_d(const struct wfont *f)
{
	return f->ascent < 9 ? 9 : f->ascent | 1;
}

static void hline(int x0, int x1, int y, COLORREF c) { fill(x0, y, x1, y + 1, c); }

/* a disc d across at x, y */
static void disc(int x, int y, int d, COLORREF c)
{
	int i, j;

	for (j = 0; j < d; j++)
		for (i = 0; i < d; i++) {
			int u = 2 * i + 1 - d, v = 2 * j + 1 - d;

			if (u * u + v * v <= d * d)
				fill(x + i, y + j, x + i + 1, y + j + 1, c);
		}
}

static void frame(int x, int y, int w, int h, COLORREF c);

/* a checkbox or radio button (r, its field t) at x, w wide: a white box
 * or disc, ticked or dotted, framed in hi when it is the selected link;
 * 0 when t is not one */
static int paint_toggle(const struct run *r, const char *t, int x, int base,
	struct wfont *f, COLORREF hi)
{
	int k = 0, kind, on, d, y, i;

	while (k < (int)r->n && t[k] == ' ')
		k++;
	if ((kind = toggle_of(t + k, (int)r->n - k)) == 0)
		return 0;
	on = t[k + 1] == '*' || t[k + 1] == 'x';
	d = toggle_d(f);
	x += look_width(r->attr, r->face | r->family << 8, t, k) + 3;
	y = base - d;
	if (kind == 2) {
		disc(x, y, d, c_fg);
		disc(x + 1, y + 1, d - 2, c_bg);
		if (on)
			disc(x + d / 4 + 1, y + d / 4 + 1, d - 2 * (d / 4 + 1), c_fg);
	} else {
		fill(x, y, x + d, y + d, c_bg);
		frame(x, y, d, d, c_fg);
		for (i = 2; on && i < d - 2; i++) {	/* a cross, two thick */
			fill(x + i, y + i, x + i + 2 < x + d ? x + i + 2 : x + d, y + i + 1, c_fg);
			fill(x + d - 1 - i, y + i, x + d + 1 - i, y + i + 1, c_fg);
		}
	}
	if (r->attr & CA_REV)
		frame(x - 2, y - 2, d + 4, d + 4, hi);
	return 1;
}

static void paint_run_at(const struct run *r, const char *t, struct wfont *f, int x,
	int base)
{
	int w = look_width(r->attr, r->face | r->family << 8, t, (int)r->n);
	COLORREF fg = c_fg, bg = c_bg;
	int fillbg = 0;

	if (r->fg && text_ok[r->fg])
		fg = r->attr & CA_ONDARK ? text_raw[r->fg] : text_px[r->fg];
	else if (r->attr & CA_LINK)
		fg = c_link[scr_link_color & 7];
	if ((r->attr & CA_FIELD) && paint_toggle(r, t, x, base, f, fg))
		return;
	if (r->attr & CA_REV) {
		/* (on a dark box the text is light: dark on it) */
		bg = fg;
		fg = bg == c_bg || ((r->attr & CA_ONDARK) && bg != c_fg) ? c_fg : c_bg;
		fillbg = 1;
	}
	if (r->attr & CA_MARK) {
		fg = c_fg;
		bg = c_mark;
		fillbg = 1;
	}
	if (fillbg)
		fill(x - 1, base - f->ascent, x + w + 1, base + f->descent, bg);
	draw_text(f, x, base, t, (int)r->n, fg);
	if ((r->attr & CA_UNDER) || ((r->attr & CA_LINK) && !(r->attr & CA_MARK)))
		hline(x, x + w, base + 1, fg);
}

/* one run (its text in text), onto the back buffer */
static void paint_run(const struct run *r, const char *text)
{
	struct wfont *f = face_font(r->attr, r->face | r->family << 8);
	int x = pane_x() + PANE_IN + r->x, base = pane_y() + r->y + r->a;
	const char *t = text + r->off;

	if (base + f->descent + 3 < cly0 || base - f->ascent - 3 > cly1 || x > clx1)
		return;		/* (not in what is drawn now) */
	paint_run_at(r, t, f, x, base);
}

/* --- images ----------------------------------------------------------------- */

struct wimg {
	int w, h;
	unsigned char *px;		/* w x h BGRX */
	unsigned char *mask;		/* (w + 7) / 8 x h bits, or NULL: all shown */
	unsigned char *rgba;		/* w x h RGBA: rows to blend (NULL: none) */
	unsigned char *blend;		/* h: row y is in rgba */
	int new0, new1;			/* rows gained since they were drawn: new0..new1 */
};

#define WIMG_BLEND_MAX	(16L * 1024 * 1024)	/* pixels: no bigger image blends */

/* an image's place on the window freed under it (scr_image_free): never
 * the same as a new one's, and painted as a frame */
static struct wimg gone;
static void forget_image(const struct wimg *im);

static struct px_format pxf;
static int pxf_state;

const struct px_format *scr_pixels(void)
{
	if (pxf_state == 0) {
		memset(&pxf, 0, sizeof pxf);
		pxf.kind = PX_TRUE;
		pxf.bpp = 32;
		pxf.byte_msb = 0;
		pxf.bit_msb = 1;
		pxf.mask[0] = 0xff0000;
		pxf.mask[1] = 0x00ff00;
		pxf.mask[2] = 0x0000ff;
		pxf_state = px_mode ? 1 : -1;
	}
	return pxf_state > 0 ? &pxf : NULL;
}

unsigned long scr_image_size(int w, int h, int masked)
{
	unsigned long px;

	if (w <= 0 || h <= 0)
		return 0;
	px = (unsigned long)w * (unsigned long)h;
	return px * 4 + (masked ? ((unsigned long)w + 7) / 8 * (unsigned long)h : 0);
}

unsigned long scr_image_bytes(const void *img)
{
	const struct wimg *im = img;

	return im == NULL ? 0 : scr_image_size(im->w, im->h, im->mask != NULL);
}

void scr_image_free(void *img)
{
	struct wimg *im = img;
	int i;

	if (im == NULL)
		return;
	for (i = 0; i < nidraws; i++)
		if (idraws[i].im == im)
			idraws[i].im = &gone;
	for (i = 0; i < nrdraws; i++)
		if (rdraws[i].tile == im)
			rdraws[i].tile = &gone;
	forget_image(im);		/* (the kept frame may have it) */
	xfree(im->px);
	xfree(im->mask);
	xfree(im->rgba);
	xfree(im->blend);
	xfree(im);
	pane_gen++;
}

void *scr_image_new(int w, int h, int masked)
{
	struct wimg *im;
	size_t i, n;

	if (scr_pixels() == NULL || w <= 0 || h <= 0 || w > 16384 || h > 16384
		|| (im = xmalloc(sizeof *im)) == NULL)
		return NULL;
	memset(im, 0, sizeof *im);
	im->w = w;
	im->h = h;
	im->new1 = h;			/* (all of it: not drawn yet) */
	n = (size_t)w * (size_t)h;
	im->px = xmalloc(n * 4);
	if (masked)
		im->mask = xmalloc(((size_t)w + 7) / 8 * (size_t)h);
	if (im->px == NULL || (masked && im->mask == NULL)) {
		scr_image_free(im);
		return NULL;
	}
	/* rows not yet come: the background (and, masked, not shown) */
	for (i = 0; i < n; i++) {
		im->px[i * 4] = GetBValue(c_bg);
		im->px[i * 4 + 1] = GetGValue(c_bg);
		im->px[i * 4 + 2] = GetRValue(c_bg);
		im->px[i * 4 + 3] = 0;
	}
	if (masked)
		memset(im->mask, 0, ((size_t)w + 7) / 8 * (size_t)h);
	return im;
}

/* row y of an image is new */
static void news(struct wimg *im, int y)
{
	if (im->new0 >= im->new1) {
		im->new0 = y;
		im->new1 = y + 1;
	} else if (y < im->new0)
		im->new0 = y;
	else if (y >= im->new1)
		im->new1 = y + 1;
	img_dirty = 1;
}

void scr_image_row(void *img, int y, const unsigned char *px,
	const unsigned char *mask)
{
	struct wimg *im = img;
	size_t mb;

	if (im == NULL || y < 0 || y >= im->h)
		return;
	memcpy(im->px + (size_t)y * (size_t)im->w * 4, px, (size_t)im->w * 4);
	if (im->mask) {
		mb = ((size_t)im->w + 7) / 8;
		if (mask)
			memcpy(im->mask + (size_t)y * mb, mask, mb);
		else
			memset(im->mask + (size_t)y * mb, 0xFF, mb);
	}
	news(im, y);
}

void scr_image_alpha(void *img, int y, const unsigned char *rgba)
{
	struct wimg *im = img;

	if (im == NULL || y < 0 || y >= im->h || (long)im->w * im->h > WIMG_BLEND_MAX)
		return;
	if (im->rgba == NULL) {
		im->rgba = xmalloc((size_t)im->w * (size_t)im->h * 4);
		im->blend = xmalloc((size_t)im->h);
		if (im->rgba == NULL || im->blend == NULL) {
			xfree(im->rgba);
			xfree(im->blend);
			im->rgba = im->blend = NULL;
			return;
		}
		memset(im->blend, 0, (size_t)im->h);
	}
	memcpy(im->rgba + (size_t)y * (size_t)im->w * 4, rgba, (size_t)im->w * 4);
	im->blend[y] = 1;
	news(im, y);
}

void scr_image_draw(void *img, int x, int y, int w, int h, int attr)
{
	struct idraw *d;

	pane_gen++;
	if (!px_mode || w <= 0 || h <= 0)
		return;
	if (nidraws == idraws_cap) {
		int c = idraws_cap ? idraws_cap * 2 : 32;
		struct idraw *q = xrealloc(idraws, (size_t)c * sizeof *q);

		if (q == NULL)
			return;
		idraws = q;
		idraws_cap = c;
	}
	d = &idraws[nidraws++];
	memset(d, 0, sizeof *d);
	d->im = img;
	d->x = (short)x;
	d->y = (short)y;
	d->w = (short)w;
	d->h = (short)h;
	d->attr = attr;
}

/* the pane's box on the window */
static int cx0, cy0, cx1, cy1;

static int mask_bit(const struct wimg *im, int x, int y)
{
	return im->mask == NULL
		|| (im->mask[(size_t)y * (((size_t)im->w + 7) / 8) + (size_t)(x >> 3)]
			& (0x80 >> (x & 7))) != 0;
}

/* image pixel (sx, sy) onto the back buffer at (dx, dy): through its mask,
 * blended where it is partly transparent */
static void put_pixel(const struct wimg *im, int sx, int sy, int dx, int dy)
{
	unsigned char *d = bb_px(dx, dy);
	const unsigned char *s;
	unsigned a = 255, r, g, b;

	if (im->rgba && im->blend[sy]) {
		s = im->rgba + ((size_t)sy * (size_t)im->w + (size_t)sx) * 4;
		if ((a = s[3]) == 0)
			return;
		r = s[0];
		g = s[1];
		b = s[2];
	} else {
		if (!mask_bit(im, sx, sy))
			return;
		s = im->px + ((size_t)sy * (size_t)im->w + (size_t)sx) * 4;
		b = s[0];
		g = s[1];
		r = s[2];
	}
	if (b16) {
		unsigned short *q = (unsigned short *)(void *)d;
		unsigned short c = (unsigned short)((r << 8 & 0xF800) | (g << 3 & 0x07E0) | b >> 3);

		if (a != 255) {		/* (finely: 32 steps would show in a gradient) */
			unsigned p = *q, k = 255 - a;

			r = r * a + (p >> 11) * 255 / 31 * k;
			g = g * a + (p >> 5 & 63) * 255 / 63 * k;
			b = b * a + (p & 31) * 255 / 31 * k;
			c = (unsigned short)((r / 2056 << 11) | (g / 1024 << 5) | b / 2056);
		}
		*q = c;
	} else if (a == 255) {
		d[0] = (unsigned char)b;
		d[1] = (unsigned char)g;
		d[2] = (unsigned char)r;
	} else {
		d[0] = (unsigned char)((b * a + d[0] * (255 - a) + 127) / 255);
		d[1] = (unsigned char)((g * a + d[1] * (255 - a) + 127) / 255);
		d[2] = (unsigned char)((r * a + d[2] * (255 - a) + 127) / 255);
	}
}

/* an image's rows onto the window at x, y (its top left), clipped to
 * the pane */
static void copy_image(const struct wimg *im, int x, int y, int w, int h)
{
	int x0 = x, y0 = y, x1 = x + (w < im->w ? w : im->w), y1 = y + (h < im->h ? h : im->h);
	int i, j;

	if (x0 < cx0)
		x0 = cx0;
	if (y0 < cy0)
		y0 = cy0;
	if (x1 > cx1)
		x1 = cx1;
	if (y1 > cy1)
		y1 = cy1;
	if (x0 >= x1 || y0 >= y1)
		return;
	for (j = y0; j < y1; j++) {
		if (b16 && im->mask == NULL && !(im->rgba && im->blend[j - y])) {
			const unsigned int *f = (const unsigned int *)(const void *)(im->px
				+ ((size_t)(j - y) * (size_t)im->w + (size_t)(x0 - x)) * 4);
			unsigned short *q = (unsigned short *)(void *)bb_px(x0, j);

			for (i = x0; i < x1; i++)
				*q++ = to16(*f++);
			continue;
		}
		for (i = x0; i < x1; i++)
			put_pixel(im, i - x, j - y, i, j);
	}
}

static void frame(int x, int y, int w, int h, COLORREF c)
{
	hline(x, x + w, y, c);
	hline(x, x + w, y + h - 1, c);
	fill(x, y, x + 1, y + h, c);
	fill(x + w - 1, y, x + w, y + h, c);
}

static void paint_image(const struct idraw *d)
{
	int x = pane_x() + PANE_IN + d->x, y = pane_y() + d->y;
	COLORREF fg = d->attr & CA_LINK ? c_link[scr_link_color & 7] : c_fg;

	if (d->im && d->im != &gone)
		copy_image(d->im, x, y, d->w, d->h);
	else if (d->w > 2 && d->h > 2)
		frame(x, y, d->w, d->h, c_shadow);	/* not here yet */
	if (d->attr & CA_REV) {
		/* the selected link: a frame round it */
		frame(x - 2, y - 2, d->w + 4, d->h + 4, fg);
		frame(x - 1, y - 1, d->w + 2, d->h + 2, fg);
	}
}

/* [x0, x1) x [y0, y1) of the pane in rgb */
static void fill_clipped(long x0, long y0, long x1, long y1, unsigned long rgb)
{
	long ox = pane_x() + PANE_IN, oy = pane_y();

	x0 += ox;
	x1 += ox;
	y0 += oy;
	y1 += oy;
	if (x0 < cx0)
		x0 = cx0;
	if (y0 < cy0)
		y0 = cy0;
	if (x1 > cx1)
		x1 = cx1;
	if (y1 > cy1)
		y1 = cy1;
	if (x0 >= x1 || y0 >= y1)
		return;
	fill((int)x0, (int)y0, (int)x1, (int)y1, cref(rgb));
}

/* a picture repeated over box r */
static void paint_tile(const struct rdraw *r)
{
	const struct wimg *im = r->tile;
	long x0 = r->x, y0 = r->y, x1 = (long)r->x + r->w, y1 = (long)r->y + r->h;
	long ox = pane_x() + PANE_IN, oy = pane_y(), i, j;

	if (im->w <= 0 || im->h <= 0)
		return;
	if (r->rep == CSS_BR_X || r->rep == CSS_BR_NONE) {
		if (y0 < r->ty)
			y0 = r->ty;
		if (y1 > (long)r->ty + im->h)
			y1 = (long)r->ty + im->h;
	}
	if (r->rep == CSS_BR_Y || r->rep == CSS_BR_NONE) {
		if (x0 < r->tx)
			x0 = r->tx;
		if (x1 > (long)r->tx + im->w)
			x1 = (long)r->tx + im->w;
	}
	x0 += ox;
	x1 += ox;
	y0 += oy;
	y1 += oy;
	if (x0 < cx0)
		x0 = cx0;
	if (y0 < cy0)
		y0 = cy0;
	if (x1 > cx1)
		x1 = cx1;
	if (y1 > cy1)
		y1 = cy1;
	if (x0 >= x1 || y0 >= y1)
		return;
	for (j = y0; j < y1; j++) {
		int sy = (int)(((j - oy - r->ty) % im->h + im->h) % im->h);

		for (i = x0; i < x1; i++) {
			int sx = (int)(((i - ox - r->tx) % im->w + im->w) % im->w);

			put_pixel(im, sx, sy, (int)i, (int)j);
		}
	}
}

static void paint_rect(const struct rdraw *r)
{
	long x0 = r->x, y0 = r->y, x1 = (long)r->x + r->w, y1 = (long)r->y + r->h;
	int k = r->border;

	if (r->tile) {
		if (r->tile != &gone)
			paint_tile(r);
		return;
	}
	if (r->fill_ok && r->side) {
		/* a border's side, a row at a time: where the diagonal is at
		 * each row's top (CSS's mitre, as browsers draw it) */
		long j, h = y1 - y0, w = x1 - x0, c0 = r->cut[0], c1 = r->cut[1];

		for (j = 0; j < h; j++) {
			long a = x0, b = x1;

			switch (r->side) {
			case 1:		/* top: narrower down */
				a = x0 + c0 * j / h;
				b = x1 - c1 * j / h;
				break;
			case 3:		/* bottom: wider down */
				a = x0 + c0 * (h - j) / h;
				b = x1 - c1 * (h - j) / h;
				break;
			default: {	/* a side: as wide as the corners let it be */
				long k2 = w;

				if (c0 > 0 && w * j / c0 < k2)
					k2 = w * j / c0;
				if (c1 > 0 && w * (h - j) / c1 < k2)
					k2 = w * (h - j) / c1;
				if (r->side == 4)
					b = x0 + k2;
				else
					a = x1 - k2;
			}
			}
			if (a < b)
				fill_clipped(a, y0 + j, b, y0 + j + 1, r->fill);
		}
		return;
	}
	if (r->fill_ok)
		fill_clipped(x0, y0, x1, y1, r->fill);
	if (r->line_ok && k > 0) {
		fill_clipped(x0, y0, x1, y0 + k, r->line);
		fill_clipped(x0, y1 - k, x1, y1, r->line);
		fill_clipped(x0, y0, x0 + k, y1, r->line);
		fill_clipped(x1 - k, y0, x1, y1, r->line);
	}
}

/* --- cells ------------------------------------------------------------------ */

static void blank(struct cell *c)
{
	c->b[0] = ' ';
	c->n = 1;
	c->a = 0;
	c->fg = 0;
}

static int alloc_cells(void)
{
	size_t n = (size_t)scr_rows * (size_t)scr_cols, i;

	xfree(cur);
	xfree(nxt);
	cur = xmalloc(n * sizeof *cur);
	nxt = xmalloc(n * sizeof *nxt);
	if (cur == NULL || nxt == NULL)
		return -1;
	for (i = 0; i < n; i++) {
		blank(&nxt[i]);
		blank(&cur[i]);
		cur[i].a = 0xFF;	/* unknown: redraw */
	}
	drawn_row = drawn_col = -1;
	return 0;
}

void scr_erase(void)
{
	size_t i, n = (size_t)scr_rows * (size_t)scr_cols;

	for (i = 0; i < n; i++) {
		blank(&nxt[i]);
		/* over the pane, a cell nothing writes is none at all: the
		 * page shows through */
		if (px_mode && i >= (size_t)scr_cols && i < n - (size_t)scr_cols)
			nxt[i].n = CELL_NONE;
	}
	nruns = 0;
	nidraws = 0;
	nrdraws = 0;
	rtext_len = 0;
	pane_gen++;
}

int scr_put(int row, int col, const char *s, int n, int attr)
{
	const char *e = s + n;
	struct cell *line;
	int c0 = col;

	if (row < 0 || row >= scr_rows || col < 0)
		return 0;
	line = nxt + (size_t)row * (size_t)scr_cols;
	if (row > 0 && row < scr_rows - 1)
		pane_gen++;	/* (over the pane) */
	while (s < e && col < scr_cols) {
		if ((unsigned char)*s < 0x80) {
			line[col].b[0] = (unsigned char)*s++;
			line[col].n = 1;
			line[col].a = (unsigned char)attr;
			line[col].fg = (unsigned char)CA_FG_OF(attr);
			col++;
			continue;
		}
		{
			const char *c = s;
			unsigned long cp = utf8_get(&s);
			int w = ucs_width(cp), k = (int)(s - c);

			if (w == 0) {
				/* combining: onto the previous cell, if room */
				if (col > c0 && line[col - 1].n && line[col - 1].n != CELL_NONE
					&& line[col - 1].n + k <= 4) {
					memcpy(line[col - 1].b + line[col - 1].n, c, (size_t)k);
					line[col - 1].n = (unsigned char)(line[col - 1].n + k);
				}
				continue;
			}
			if (w == 2 && col + 1 >= scr_cols) {
				blank(&line[col]);
				col++;
				break;
			}
			memcpy(line[col].b, c, (size_t)k);
			line[col].n = (unsigned char)k;
			line[col].a = (unsigned char)attr;
			line[col].fg = (unsigned char)CA_FG_OF(attr);
			col++;
			if (w == 2) {
				line[col].n = 0;
				line[col].a = (unsigned char)attr;
				line[col].fg = (unsigned char)CA_FG_OF(attr);
				col++;
			}
		}
	}
	return col - c0;
}

void scr_fill(int row, int col, int ncols, int c, int attr)
{
	struct cell *line;

	if (row < 0 || row >= scr_rows)
		return;
	line = nxt + (size_t)row * (size_t)scr_cols;
	if (row > 0 && row < scr_rows - 1)
		pane_gen++;
	for (; ncols > 0 && col < scr_cols; ncols--, col++) {
		line[col].b[0] = (unsigned char)c;
		line[col].n = 1;
		line[col].a = (unsigned char)attr;
		line[col].fg = (unsigned char)CA_FG_OF(attr);
	}
}

void scr_cursor(int row, int col)
{
	cur_row = row;
	cur_col = col;
}

static int same_cell(const struct cell *a, const struct cell *b)
{
	return a->n == b->n && a->a == b->a && a->fg == b->fg
		&& (a->n == 0 || a->n == CELL_NONE || memcmp(a->b, b->b, a->n) == 0);
}

/* a cell's colours and font */
static void cell_look(const struct cell *cl, COLORREF *fg, COLORREF *bg,
	struct wfont **f)
{
	*fg = c_fg;
	*bg = c_bg;
	if (cl->fg && text_ok[cl->fg])
		*fg = text_px[cl->fg];
	else if (cl->a & CA_LINK)
		*fg = c_link[scr_link_color & 7];
	if (cl->a & CA_REV) {
		COLORREF t = *fg;

		*fg = *bg;
		*bg = t;
	}
	*f = (cl->a & CA_BOLD) && cellb ? cellb : cellf;
}

/* n cells of one look at row/col (cursor: draw them inverted) */
static void draw_run(int row, int col, const struct cell *c, int n, int cursor)
{
	int a = c->a, x = gx + col * cw, y = gy + row * ch, i;
	COLORREF fg, bg;
	struct wfont *f;

	cell_look(c, &fg, &bg, &f);
	if (cursor) {
		COLORREF t = fg;

		fg = bg;
		bg = t;
	}
	/* a find match: black on yellow, reversed or not */
	if ((a & CA_MARK) && !cursor) {
		fg = c_fg;
		bg = c_mark;
	}
	fill(x, y, x + n * cw, y + ch, bg);
	for (i = 0; i < n; i++)
		if (c[i].n && c[i].n != CELL_NONE && c[i].b[0] != ' ')
			draw_text(f, x + i * cw, y + ascent, (const char *)c[i].b, c[i].n, fg);
	/* links are underlined too: colour alone may not be there */
	if ((a & CA_UNDER) || ((a & CA_LINK) && !(a & CA_MARK)))
		hline(x, x + n * cw, y + ascent + 1, fg);
	dirt(x, y, x + n * cw, y + ch);
}

/* draw the changed cells of row r (all of them when full) */
static void flush_row(int r, int full)
{
	struct cell *nl = nxt + (size_t)r * (size_t)scr_cols;
	struct cell *cl = cur + (size_t)r * (size_t)scr_cols;
	int c = 0;

	while (c < scr_cols) {
		int c1;

		if (!full && same_cell(&nl[c], &cl[c])) {
			c++;
			continue;
		}
		if (nl[c].n == 0 && c > 0) {
			/* a wide char's right half: from its left */
			c--;
		}
		for (c1 = c + 1; c1 < scr_cols && (nl[c1].n == 0
			|| (nl[c1].a == nl[c].a && nl[c1].fg == nl[c].fg
			&& (full || !same_cell(&nl[c1], &cl[c1])))); c1++)
			;
		draw_run(r, c, nl + c, c1 - c, 0);
		c = c1;
	}
	memcpy(cl, nl, (size_t)scr_cols * sizeof *cl);
}

/* the cells over the pane (CELL_NONE: none) */
static void paint_cells(void)
{
	int r, c;

	for (r = 1; r < scr_rows - 1; r++) {
		const struct cell *cl = nxt + (size_t)r * (size_t)scr_cols;

		c = 0;
		while (c < scr_cols) {
			int c0 = c;

			if (cl[c].n == CELL_NONE) {
				c++;
				continue;
			}
			for (c++; c < scr_cols && cl[c].n != CELL_NONE && (cl[c].n == 0
				|| (cl[c].a == cl[c0].a && cl[c].fg == cl[c0].fg)); c++)
				;
			draw_run(r, c0, cl + c0, c - c0, 0);
		}
	}
}

/* box x0, y0 - x1, y1 of the pane of this frame into the picture, afresh */
static void paint_pane(int x0, int y0, int x1, int y1)
{
	int i;

	cx0 = pane_x();
	cy0 = pane_y();
	cx1 = cx0 + pane_wpx();
	cy1 = cy0 + pane_hpx();
	if (cx1 > bb_w)
		cx1 = bb_w;
	if (cy1 > bb_h)
		cy1 = bb_h;
	if (cx0 < x0)
		cx0 = x0;
	if (cy0 < y0)
		cy0 = y0;
	if (cx1 > x1)
		cx1 = x1;
	if (cy1 > y1)
		cy1 = y1;
	if (cx0 >= cx1 || cy0 >= cy1)
		return;
	clx0 = cx0;
	cly0 = cy0;
	clx1 = cx1;
	cly1 = cy1;
	fill(cx0, cy0, cx1, cy1, c_bg);
	for (i = 0; i < nrdraws; i++)
		paint_rect(&rdraws[i]);
	for (i = 0; i < nruns; i++)
		paint_run(&runs[i], rtext);
	for (i = 0; i < nidraws; i++)
		paint_image(&idraws[i]);
	paint_cells();
	clip_all();
	dirt(cx0, cy0, cx1, cy1);
}

/* what this frame's pane shows, as a number: the same as the last one's,
 * and there is nothing to draw */
static unsigned long hash(unsigned long h, const void *p, size_t n)
{
	const unsigned char *b = p;

	while (n--)
		h = (h ^ *b++) * 16777619UL & 0xFFFFFFFFUL;
	return h;
}

static unsigned long frame_hash(void)
{
	unsigned long h = 2166136261UL;
	int r, c;

	h = hash(h, rdraws, (size_t)nrdraws * sizeof *rdraws);
	h = hash(h, idraws, (size_t)nidraws * sizeof *idraws);
	h = hash(h, runs, (size_t)nruns * sizeof *runs);
	h = hash(h, rtext, rtext_len);
	h = hash(h, text_px, sizeof text_px);
	h = hash(h, &zoom_pct, sizeof zoom_pct);
	for (r = 1; r < scr_rows - 1; r++) {	/* the cells over it */
		const struct cell *cl = nxt + (size_t)r * (size_t)scr_cols;

		for (c = 0; c < scr_cols; c++)
			if (cl[c].n != CELL_NONE) {
				h = hash(h, &r, sizeof r);
				h = hash(h, &c, sizeof c);
				h = hash(h, &cl[c], sizeof cl[c]);
			}
	}
	return h;
}

/* --- is it the last frame, scrolled? --- */

static struct frame {			/* the frame in the picture */
	struct run *runs;
	struct rdraw *rects;
	struct idraw *images;
	char *text;
	int nruns, nrects, nimages;
	int cruns, crects, cimages;
	unsigned ctext;
	int cells;			/* there were cells over it */
	unsigned long look;		/* the colours and the text's size */
	int ok;
} last;

static void forget_image(const struct wimg *im)
{
	int i;

	for (i = 0; i < last.nimages; i++)
		if (last.images[i].im == im)
			last.images[i].im = &gone;
	for (i = 0; i < last.nrects; i++)
		if (last.rects[i].tile == im)
			last.rects[i].tile = &gone;
}

static int keep(void **to, int *cap, const void *from, int n, size_t size)
{
	if (n > *cap) {
		void *q = xrealloc(*to, (size_t)n * 2 * size);

		if (q == NULL)
			return -1;
		*to = q;
		*cap = n * 2;
	}
	if (n)
		memcpy(*to, from, (size_t)n * size);
	return 0;
}

static int cells_over(void)
{
	size_t i, n = (size_t)(scr_rows - 1) * (size_t)scr_cols;

	for (i = (size_t)scr_cols; i < n; i++)
		if (nxt[i].n != CELL_NONE)
			return 1;
	return 0;
}

static unsigned long look_now(void)
{
	return hash(hash(2166136261UL, text_px, sizeof text_px), &zoom_pct, sizeof zoom_pct);
}

static void keep_frame(void)
{
	int ct = (int)last.ctext;

	last.ok = keep((void **)&last.runs, &last.cruns, runs, nruns, sizeof *runs) == 0
		&& keep((void **)&last.rects, &last.crects, rdraws, nrdraws, sizeof *rdraws) == 0
		&& keep((void **)&last.images, &last.cimages, idraws, nidraws, sizeof *idraws) == 0
		&& keep((void **)&last.text, &ct, rtext, (int)rtext_len, 1) == 0;
	last.ctext = (unsigned)ct;
	last.nruns = nruns;
	last.nrects = nrdraws;
	last.nimages = nidraws;
	last.cells = cells_over();
	last.look = look_now();
}

/* does what lies from y0 to y1 (of the pane) touch rows a..b? */
#define TOUCHES(y0, y1)	((y0) < b && (y1) > a)

static int run_in(const struct run *r, int dy, int a, int b)
{
	const struct wfont *f = face_font(r->attr, r->face | r->family << 8);
	int base = r->y + r->a + dy;

	return TOUCHES(base - f->ascent - 3, base + f->descent + 3);
}

static int same_text(const struct run *r, const struct run *o)
{
	return r->n == o->n && memcmp(rtext + r->off, last.text + o->off, r->n) == 0;
}

/* are rows a..b of this frame those of the last one, dy lower? */
static int moved_by(int dy, int a, int b)
{
	int i, j;

	for (i = j = 0; ; i++, j++) {
		struct run o;

		while (i < nruns && !run_in(&runs[i], 0, a, b))
			i++;
		while (j < last.nruns && !run_in(&last.runs[j], dy, a, b))
			j++;
		if (i == nruns || j == last.nruns)
			break;
		memcpy(&o, &last.runs[j], sizeof o);
		o.y = (short)(o.y + dy);
		if (!same_text(&runs[i], &o))
			return 0;
		o.off = runs[i].off;
		if (memcmp(&o, &runs[i], sizeof o) != 0)
			return 0;
	}
	if (i < nruns || j < last.nruns)
		return 0;
	for (i = j = 0; ; i++, j++) {
		struct rdraw o;

		while (i < nrdraws && !TOUCHES(rdraws[i].y, rdraws[i].y + rdraws[i].h))
			i++;
		while (j < last.nrects && !TOUCHES(last.rects[j].y + dy,
				last.rects[j].y + dy + last.rects[j].h))
			j++;
		if (i == nrdraws || j == last.nrects)
			break;
		memcpy(&o, &last.rects[j], sizeof o);
		o.y += dy;
		if (o.tile)
			o.ty += dy;
		if (memcmp(&o, &rdraws[i], sizeof o) != 0)
			return 0;
	}
	if (i < nrdraws || j < last.nrects)
		return 0;
	/* (a selected picture has a frame round it, two pixels) */
	for (i = j = 0; ; i++, j++) {
		struct idraw o;

		while (i < nidraws && !TOUCHES(idraws[i].y - 2, idraws[i].y + idraws[i].h + 2))
			i++;
		while (j < last.nimages && !TOUCHES(last.images[j].y + dy - 2,
				last.images[j].y + dy + last.images[j].h + 2))
			j++;
		if (i == nidraws || j == last.nimages)
			break;
		memcpy(&o, &last.images[j], sizeof o);
		o.y = (short)(o.y + dy);
		if (memcmp(&o, &idraws[i], sizeof o) != 0)
			return 0;
	}
	return i == nidraws && j == last.nimages;
}

#define EDGE	8		/* rows drawn again at each end of what was moved: a line
				 * just out of the frame may reach into it */

/* how far down this frame is the last one moved (up: < 0); 0: it isn't */
static int scrolled(void)
{
	int h = pane_hpx(), i, j, tried[6], n = 0, k, looked = 0;

	if (!last.ok || last.cells || cells_over() || last.look != look_now())
		return 0;
	/* text that was there too says how far; a few guesses are tried */
	for (i = 0; i < nruns && looked < 12; i++) {
		if (runs[i].n < 4)
			continue;
		looked++;
		for (j = 0; j < last.nruns; j++) {
			int dy = runs[i].y - last.runs[j].y;

			if (dy == 0 || dy > h * 9 / 10 || dy < -h * 9 / 10
				|| runs[i].x != last.runs[j].x || runs[i].face != last.runs[j].face
				|| !same_text(&runs[i], &last.runs[j]))
				continue;
			for (k = 0; k < n && tried[k] != dy; k++)
				;
			if (k < n)
				continue;
			if (n == (int)(sizeof tried / sizeof tried[0]))
				return 0;
			tried[n++] = dy;
			if (moved_by(dy, (dy > 0 ? dy : 0) + EDGE, (dy > 0 ? h : h + dy) - EDGE))
				return dy;
		}
	}
	return 0;
}

/* the pane again, as far as it changed (all: whatever it was) */
static void refresh_pane(int all)
{
	static unsigned long shown;
	unsigned long h = drawn_gen != pane_gen || all ? frame_hash() : shown;
	int i, dy = 0, pics = img_dirty;

	if (all || h != shown) {
		int p0 = pane_y(), p1 = pane_y() + pane_hpx();

		if (p1 > bb_h)
			p1 = bb_h;
		if (all || p0 != ry0 || p1 != ry1 || (dy = scrolled()) == 0) {
			ring = 0;
			ry0 = p0;
			ry1 = p1;
			paint_pane(0, 0, bb_w, bb_h);
			pics = 0;
		} else {
			/* what waits to be shown first, where it is now */
			show_dirty();
			ring = (ring - dy) % (ry1 - ry0);
			if (ring < 0)
				ring += ry1 - ry0;
			paint_pane(0, ry0, bb_w, ry0 + (dy > 0 ? dy : 0) + EDGE);
			paint_pane(0, ry1 + (dy < 0 ? dy : 0) - EDGE, bb_w, ry1);
			ndirty = 0;	/* (scroll_screen shows it) */
			scroll_screen(dy);
			dirt(0, ry0, win_w, ry0 + (dy > 0 ? dy : 0) + EDGE);
			dirt(0, ry1 + (dy < 0 ? dy : 0) - EDGE, win_w, ry1);
		}
		keep_frame();
	}
	if (pics) {
		/* only pictures' new rows: each where it is */
		for (i = 0; i < nrdraws; i++)
			if (rdraws[i].tile && rdraws[i].tile->new0 < rdraws[i].tile->new1)
				paint_pane(pane_x() + PANE_IN + rdraws[i].x, pane_y() + rdraws[i].y,
					pane_x() + PANE_IN + rdraws[i].x + rdraws[i].w,
					pane_y() + rdraws[i].y + rdraws[i].h);
		for (i = 0; i < nidraws; i++) {
			const struct wimg *im = idraws[i].im;
			int x = pane_x() + PANE_IN + idraws[i].x, y = pane_y() + idraws[i].y;

			if (im && im->new0 < im->new1)
				paint_pane(x, y + im->new0, x + idraws[i].w, y + im->new1);
		}
	}
	for (i = 0; i < nrdraws; i++)
		if (rdraws[i].tile)
			rdraws[i].tile->new0 = rdraws[i].tile->new1 = 0;
	for (i = 0; i < nidraws; i++)
		if (idraws[i].im)
			idraws[i].im->new0 = idraws[i].im->new1 = 0;
	shown = h;
	drawn_gen = pane_gen;
	img_dirty = 0;
}

void scr_flush(int full)
{
	int r;
	static int shown_w, shown_h;

	if (win < 0 || cur == NULL)
		return;
	clip_all();
	if (full) {
		ring = 0;
		fill(0, 0, bb_w, bb_h, c_bg);
		drawn_row = drawn_col = -1;
		controls_dirty = scroll_dirty = 1;
		dirt(0, 0, bb_w, bb_h);
	}
	if (controls_dirty)
		draw_controls();
	if (scroll_dirty)
		update_scrollbar();
	/* the old cursor's cell comes back as it is */
	if (drawn_row >= 0 && drawn_row < scr_rows && drawn_col >= 0 && drawn_col < scr_cols)
		cur[(size_t)drawn_row * (size_t)scr_cols + (size_t)drawn_col].a = 0xFF;
	if (px_mode) {
		/* the title and status rows as cells; the pane as a picture */
		if (full || drawn_gen != pane_gen || img_dirty
			|| shown_w != pane_wpx() || shown_h != pane_hpx()) {
			refresh_pane(full || shown_w != pane_wpx() || shown_h != pane_hpx());
			shown_w = pane_wpx();
			shown_h = pane_hpx();
		}
		for (r = 1; r < scr_rows - 1; r++)
			memcpy(cur + (size_t)r * (size_t)scr_cols,
				nxt + (size_t)r * (size_t)scr_cols,
				(size_t)scr_cols * sizeof *cur);
		flush_row(0, full);
		flush_row(scr_rows - 1, full);
	} else
		for (r = 0; r < scr_rows; r++)
			flush_row(r, full);
	drawn_row = drawn_col = -1;
	if (cur_row >= 0 && cur_row < scr_rows && cur_col >= 0 && cur_col < scr_cols) {
		draw_run(cur_row, cur_col,
			cur + (size_t)cur_row * (size_t)scr_cols + (size_t)cur_col, 1, 1);
		drawn_row = cur_row;
		drawn_col = cur_col;
	}
	show_dirty();
}

/* --- the window ------------------------------------------------------------- */

static int rows_fit(void) { return (win_h - gy - PAD) / ch; }
static int cols_fit(void) { return (win_w - 2 * PAD) / cw; }

int scr_check_size(void)
{
	int r, c;

	if (win < 0 || cw == 0 || ch == 0)
		return 0;
	r = rows_fit();
	c = cols_fit();
	if (r < 3)
		r = 3;
	if (c < 10)
		c = 10;
	if (r > 200)
		r = 200;
	if (c > 400)
		c = 400;
	sized = 0;
	if (r == scr_rows && c == scr_cols && cur)
		return 0;
	scr_rows = r;
	scr_cols = c;
	alloc_cells();
	controls_dirty = scroll_dirty = 1;
	return 1;
}

static void work_area(void)		/* where it is, and how big */
{
	GRECT r;

	wind_get_grect(win, WF_WORKXYWH, &r);
	win_x = r.g_x;
	win_y = r.g_y;
	if (r.g_w == win_w && r.g_h == win_h && bbits)
		return;
	win_w = r.g_w;
	win_h = r.g_h;
	make_backbuffer(win_w, win_h);
	controls_dirty = scroll_dirty = 1;
	sized = 1;
}

int scr_zoom(void)
{
	GRECT now, full, prev;

	if (win < 0)
		return -1;
	wind_get_grect(win, WF_CURRXYWH, &now);
	wind_get_grect(win, WF_FULLXYWH, &full);
	wind_get_grect(win, WF_PREVXYWH, &prev);
	if (prev.g_w < 320 || prev.g_h < 160)	/* the size of its icon, perhaps */
		prev = full;
	wind_set_grect((short)win, WF_CURRXYWH,
		memcmp(&now, &full, sizeof now) == 0 ? &prev : &full);
	work_area();
	return 0;
}

void scr_bell(void)
{
	Bconout(2, 7);
}

void scr_suspend(void)
{
}

void scr_resume(void)
{
	scr_flush(1);
}

/* --- the menu bar ------------------------------------------------------------- */

struct item { const char *text; int key; };	/* text NULL: the end; key 0: a line */
static const struct item m_manx[] = { { "  About Manx...   ", K_F1 }, { NULL, 0 } };
static const struct item m_file[] = {
	{ "  Open address...    ^L ", K_URL }, { "  Save page...       ^S ", K_SAVE },
	{ "  Page source        ^U ", K_SOURCE }, { "-", 0 },
	{ "  Quit               ^Q ", K_CLOSE }, { NULL, 0 } };
static const struct item m_edit[] = {
	{ "  Copy               ^C ", K_COPY }, { "  Paste              ^V ", K_PASTE },
	{ "  Select all         ^A ", K_SELALL }, { "-", 0 },
	{ "  Find...            ^F ", K_FIND }, { "  Find next          F3 ", K_FINDNEXT }, { NULL, 0 } };
static const struct item m_view[] = {
	{ "  Reload             F5 ", K_RELOAD }, { "  Stop                z ", 'z' }, { "-", 0 },
	{ "  Bigger text         + ", K_ZOOMIN }, { "  Smaller text        - ", K_ZOOMOUT },
	{ "  Normal text        ^0 ", K_ZOOM0 }, { "-", 0 },
	{ "  Whole screen        Z ", 'Z' }, { "  Page information    = ", '=' }, { NULL, 0 } };
static const struct item m_go[] = {
	{ "  Back           ^Left  ", K_BACK }, { "  Forward        ^Right ", K_FORWARD },
	{ "  Home page           ~ ", K_HOMEPAGE }, { "-", 0 },
	{ "  New tab            ^T ", K_NEWTAB }, { "  Close tab          ^W ", K_CLOSETAB },
	{ "  Next tab         ^Tab ", K_NEXTTAB }, { "-", 0 },
	{ "  Bookmark this page ^D ", K_BOOKMARK }, { "  Bookmarks           v ", 'v' },
	{ "  History            ^H ", K_HISTORY }, { NULL, 0 } };
static const struct { const char *title; const struct item *items; } menus[] = {
	{ " Manx ", m_manx }, { " File ", m_file }, { " Edit ", m_edit }, { " View ", m_view }, { " Go ", m_go } };
#define NMENUS ((int)(sizeof menus / sizeof menus[0]))

static OBJECT bar[80];
static short bar_key[80];
static int nbar, bar_on;

static int obj(int parent, int type, int state, long spec, int x, int y, int w, int h)
{
	int k = nbar++;
	OBJECT *o = &bar[k];

	memset(o, 0, sizeof *o);
	o->ob_next = o->ob_head = o->ob_tail = -1;
	o->ob_type = (unsigned short)type;
	o->ob_state = (unsigned short)state;
	o->ob_spec.index = spec;
	o->ob_x = (short)x;
	o->ob_y = (short)y;
	o->ob_width = (short)w;
	o->ob_height = (short)h;
	if (parent >= 0)
		objc_add(bar, (short)parent, (short)k);
	return k;
}

static void make_menu(int gw, int gh)
{
	static const char *acc[6] = { "  1 ", "  2 ", "  3 ", "  4 ", "  5 ", "  6 " };
	static const char lines[] = "-------------------------";
	int root, b, act, scr, i, k, x = 0, box, title_x[NMENUS], total = 0;

	nbar = 0;
	for (i = 0; i < NMENUS; i++) {
		title_x[i] = total;
		total += (int)strlen(menus[i].title) * gw;
	}
	root = obj(-1, G_IBOX, 0, 0, 0, 0, desk_w, desk_h);
	b = obj(root, G_BOX, 0, 0x1100L, 0, 0, desk_w, gh + 2);
	act = obj(b, G_IBOX, 0, 0, 2 * gw, 0, total, gh + 3);
	for (i = 0; i < NMENUS; i++)
		obj(act, G_TITLE, 0, (long)menus[i].title, title_x[i], 0,
			(int)strlen(menus[i].title) * gw, gh + 3);
	scr = obj(root, G_IBOX, 0, 0, 0, gh + 3, desk_w, desk_h - gh - 3);
	for (i = 0; i < NMENUS; i++) {
		const struct item *it = menus[i].items;
		int n = 0, w = 0, y = 0;

		for (k = 0; it[k].text; k++, n++)
			if ((int)strlen(it[k].text) > w)
				w = (int)strlen(it[k].text);
		if (i == 0)
			n += 7;
		x = 2 * gw + title_x[i];
		box = obj(scr, G_BOX, 0, 0xFF1100L, x, 0, w * gw, n * gh);
		for (k = 0; it[k].text; k++, y += gh) {
			bar_key[nbar] = (short)it[k].key;
			obj(box, G_STRING, it[k].key ? 0 : OS_DISABLED,
				(long)(it[k].key ? it[k].text : lines + 25 - w), 0, y, w * gw, gh);
		}
		if (i == 0) {
			obj(box, G_STRING, OS_DISABLED, (long)(lines + 25 - w), 0, y, w * gw, gh);
			for (k = 0; k < 6; k++)
				obj(box, G_STRING, 0, (long)acc[k], 0, y += gh, w * gw, gh);
		}
	}
	bar[nbar - 1].ob_flags |= OF_LASTOB;
}

/* x, y in the window: on the page's pane? Then scr_mouse_* say where. */
static int pane_point(int x, int y)
{
	if (y < gy || x < gx)
		return 0;
	scr_mouse_row = (y - gy) / ch;
	scr_mouse_col = (x - gx) / cw;
	scr_mouse_x = x - pane_x() - PANE_IN;
	scr_mouse_y = y - pane_y();
	return scr_mouse_row < scr_rows && scr_mouse_col < scr_cols;
}

/* the pointer at x, y (or gone: -1): K_HOVER queued when that is news
 * for the page (one at a time: a move's events melt into the last) */
static void hover_at(int x, int y)
{
	static int last_x = -2, last_y = -2;
	int in = x >= 0 && pane_point(x, y);

	if (!in) {
		x = y = -1;
		if (last_x == -1)
			return;
		scr_mouse_x = scr_mouse_y = -1;
		scr_mouse_row = scr_mouse_col = -1;
	} else if (x == last_x && y == last_y)
		return;
	last_x = x;
	last_y = y;
	if (kq_n && keyq[(kq_head + kq_n - 1) % (int)(sizeof keyq / sizeof keyq[0])]
			== K_HOVER)
		return;		/* (the one waiting reads the new place) */
	push_key(K_HOVER);
}

/* the pointer moved with button 1 down on the page: K_DRAG queued (one
 * at a time, like K_HOVER) once it has moved enough to mean it */
static void drag_to(int x, int y)
{
	if (!pane_moved && abs(x - press_x) + abs(y - press_y) < 4)
		return;
	pane_moved = 1;
	scr_mouse_row = y < gy ? -1 : (y - gy) / ch;
	scr_mouse_col = x < gx ? 0 : (x - gx) / cw;
	scr_mouse_x = x - pane_x() - PANE_IN;
	scr_mouse_y = y - pane_y();
	if (kq_n && keyq[(kq_head + kq_n - 1) % (int)(sizeof keyq / sizeof keyq[0])]
			== K_DRAG)
		return;
	push_key(K_DRAG);
}

/* button 1 let go: the click, or the selection's end */
static void on_button_up(void)
{
	if (pane_press <= 0)
		return;
	pane_press = -1;
	if (pane_moved) {
		push_key(K_DRAGEND);
		return;
	}
	scr_mouse_row = scr_drag_row;
	scr_mouse_col = scr_drag_col;
	scr_mouse_x = scr_drag_x;
	scr_mouse_y = scr_drag_y;
	push_key(K_MOUSE);
}

static int hand_on;		/* scr_pointer: a hand over the pane */

void scr_pointer(int hand)
{
	if (hand == hand_on)
		return;
	hand_on = hand;
	graf_mouse(hand ? POINT_HAND : ARROW, NULL);
}

static void on_button(int x, int y)
{
	int i;

	if (y < ctrl_h) {
		for (i = 0; i < NBUTTONS; i++)
			if (x >= buttons[i].x && x < buttons[i].x + buttons[i].w && buttons[i].on) {
				/* the field open: shut it (Esc), then the button */
				if (editing)
					push_key(27);
				push_key(buttons[i].key);
			}
		if (x < url_x)
			return;
		/* the field: a click opens it (G); once open, a click places
		 * the cursor and a double click selects it all */
		{
			unsigned long t = os_msec();

			scr_field_clicks = t - last_click < 400 ? 2 : 1;
			last_click = t;
		}
		if (!editing) {
			push_key('G');
			return;
		}
		scr_field_pos = field_hit(x);
		push_key(K_FIELD);
		return;
	}
	if (y < gy || x < gx || (y - gy) / ch >= scr_rows || (x - gx) / cw >= scr_cols)
		return;
	/* the page: a click when let go, a selection when moved */
	pane_press = 1;
	pane_moved = 0;
	press_x = x;
	press_y = y;
	scr_drag_row = (y - gy) / ch;
	scr_drag_col = (x - gx) / cw;
	scr_drag_x = x - pane_x() - PANE_IN;
	scr_drag_y = y - pane_y();
}

void scr_copy(const char *s, size_t n, int primary)
{
	/* (GEM has no primary selection: only what is copied) */
	if (!primary)
		clipboard_set(s, (int)n);
}

int scr_menu(const char *const *items, int n)
{
	static OBJECT t[34];
	static char text[33][64];
	MENU in, out;
	short gw, gh, d, mx, my, w = 0;
	int i;

	if (win < 0 || n <= 0 || n > 32 || aes_global[0] < 0x330)
		return -1;
	graf_handle(&gw, &gh, &d, &d);
	for (i = 0; i < n; i++) {
		int k;

		strcpy(text[i], "  ");
		k = 2 + to_atari(items[i], (int)strlen(items[i]), text[i] + 2, 58);
		strcpy(text[i] + k, "  ");
		if (k + 2 > w)
			w = (short)(k + 2);
	}
	memset(t, 0, sizeof t);
	for (i = 0; i <= n; i++) {
		OBJECT *o = &t[i];

		o->ob_head = o->ob_tail = -1;
		o->ob_next = (short)(i == n ? 0 : i + 1);
		o->ob_width = (short)(w * gw);
		o->ob_height = gh;
		if (i == 0) {
			o->ob_next = -1;
			o->ob_head = 1;
			o->ob_tail = (short)n;
			o->ob_type = G_BOX;
			o->ob_spec.index = 0xFF1100L;
			o->ob_height = (short)(n * gh);
			continue;
		}
		o->ob_type = G_STRING;
		o->ob_y = (short)((i - 1) * gh);
		if (!items[i - 1][0]) {
			memset(text[i - 1], '-', (size_t)w);
			text[i - 1][w] = '\0';
			o->ob_state = OS_DISABLED;
		}
		o->ob_spec.free_string = text[i - 1];
	}
	t[n].ob_flags |= OF_LASTOB;
	memset(&in, 0, sizeof in);
	in.mn_tree = t;
	in.mn_menu = 0;
	in.mn_item = 1;
	graf_mkstate(&mx, &my, &d, &d);
	graf_mouse(ARROW, NULL);
	hand_on = 0;
	i = menu_popup(&in, mx, my, &out);
	return i && out.mn_item > 0 && out.mn_item <= n && items[out.mn_item - 1][0]
		? out.mn_item - 1 : -1;
}

/* --- events -------------------------------------------------------------------- */

static void on_key(int kr, int ks)
{
	int scan = kr >> 8 & 255, c = kr & 255, k = -1, ctrl = ks & K_CTRL, alt = ks & K_ALT,
		shift = ks & (K_LSHIFT | K_RSHIFT);

	entropy_event();
	switch (scan) {
	case 0x48: k = K_UP; break;
	case 0x50: k = K_DOWN; break;
	case 0x4B: k = alt ? K_BACK : K_LEFT; break;
	case 0x4D: k = alt ? K_FORWARD : K_RIGHT; break;
	case 0x73: k = K_BACK; break;		/* Control and an arrow */
	case 0x74: k = K_FORWARD; break;
	case 0x47: k = alt ? K_HOMEPAGE : shift ? K_END : K_HOME; break;
	case 0x77: k = K_HOMEPAGE; break;
	case 0x4F: k = K_END; break;
	case 0x49: k = K_PGUP; break;
	case 0x51: k = K_PGDN; break;
	case 0x52: k = K_INS; break;
	case 0x53: k = K_DEL; break;
	case 0x62: k = K_PGUP; break;		/* Help and Undo: TOS/x86 has them on a PC's */
	case 0x61: k = K_PGDN; break;		/* Page Up and Page Down */
	case 0x3B: k = K_F1; break;
	case 0x3D: k = K_FINDNEXT; break;
	case 0x56: k = K_FINDPREV; break;	/* Shift F3 */
	case 0x3F: k = K_RELOAD; break;
	case 0x40: k = K_URL; break;
	}
	if (k >= 0 && !(c >= '0' && c <= '9' && !shift)) {
		push_key(k);
		return;
	}
	if (alt && scan >= 0x02 && scan <= 0x0A) {	/* Alt-1 to Alt-9: a tab */
		push_key(K_TAB1 + scan - 0x02);
		return;
	}
	if (ctrl)
		switch (scan) {
		case 0x13: k = K_RELOAD; break;		/* R */
		case 0x14: k = K_NEWTAB; break;		/* T */
		case 0x11: k = K_CLOSETAB; break;	/* W */
		case 0x0F: k = shift ? K_PREVTAB : K_NEXTTAB; break;	/* Tab */
		case 0x26: k = K_URL; break;		/* L */
		case 0x21: k = K_FIND; break;		/* F */
		case 0x22: k = shift ? K_FINDPREV : K_FINDNEXT; break;	/* G */
		case 0x20: k = K_BOOKMARK; break;	/* D */
		case 0x23: k = K_HISTORY; break;	/* H */
		case 0x16: k = K_SOURCE; break;		/* U */
		case 0x1F: k = K_SAVE; break;		/* S */
		case 0x10: k = K_CLOSE; closing = 1; break;	/* Q */
		case 0x1E: k = K_SELALL; break;		/* A */
		case 0x0B: k = K_ZOOM0; break;		/* 0 */
		case 0x2E:				/* C */
			if (editing && sel_a < sel_b) {
				clipboard_set(edit_text + sel_a, sel_b - sel_a);
				return;
			}
			k = K_COPY;
			break;
		case 0x2F:				/* V */
			if (clipboard_get())
				push_key(K_PASTE);
			return;
		}
	if (k >= 0) {
		push_key(k);
		return;
	}
	if (!editing && (c == '+' || c == '-')) {
		push_key(c == '+' ? K_ZOOMIN : K_ZOOMOUT);
		return;
	}
	if (c == '\t')
		push_key(shift ? K_BTAB : '\t');
	else if (c >= 128)
		push_utf8(atari[c - 128]);
	else if (c)
		push_key(c);
}

static void scroll_to(long t)
{
	if (t > max_top())
		t = max_top();
	if (t < 0)
		t = 0;
	scr_scroll_target = t;
	if (kq_n && keyq[(kq_head + kq_n - 1) % (int)(sizeof keyq / sizeof keyq[0])] == K_SCROLL)
		return;
	push_key(K_SCROLL);
}

static void on_message(const short *m)
{
	GRECT r;
	long page = sc_rows > 1 ? sc_rows - 1 : 1;

	if (m[0] == MN_SELECTED) {
		int k = m[4] >= 0 && m[4] < nbar ? bar_key[m[4]] : 0;

		menu_tnormal(bar, m[3], 1);
		if (k == K_CLOSE)
			closing = 1;
		else if (k == K_PASTE) {
			if (clipboard_get())
				push_key(k);
		} else if (k)
			push_key(k);
		return;
	}
	if (m[0] == AP_TERM) {
		closing = 1;
		return;
	}
	if (m[3] != win)
		return;
	r.g_x = m[4];
	r.g_y = m[5];
	r.g_w = m[6];
	r.g_h = m[7];
	switch (m[0]) {
	case WM_REDRAW:
		work_area();
		show(r.g_x > win_x ? r.g_x - win_x : 0, r.g_y > win_y ? r.g_y - win_y : 0,
			r.g_x + r.g_w - win_x, r.g_y + r.g_h - win_y);
		break;
	case WM_TOPPED:
		wind_set((short)win, WF_TOP, (short)win, 0, 0, 0);
		break;
	case WM_CLOSED:
		closing = 1;
		break;
	case WM_FULLED:
		scr_zoom();
		break;
	case WM_SIZED:
	case WM_MOVED:
		if (r.g_w < 320)
			r.g_w = 320;
		if (r.g_h < 160)
			r.g_h = 160;
		wind_set_grect((short)win, WF_CURRXYWH, &r);
		work_area();
		break;
	case WM_ARROWED:
		switch (m[4]) {
		case WA_UPPAGE: scroll_to(sc_top - page); break;
		case WA_DNPAGE: scroll_to(sc_top + page); break;
		case WA_UPLINE: scroll_to(sc_top - 2); break;
		case WA_DNLINE: scroll_to(sc_top + 2); break;
		}
		break;
	case WM_VSLID:
		scroll_to((long)((double)m[4] * max_top() / 1000.0 + 0.5));
		break;
	}
}

/* what the AES has for us, waiting up to ms (-1: until something comes) */
static void events(long ms)
{
	static int down;		/* buttons held: 0, 1 left, 2 another */
	static short lx = -1, ly = -1;	/* where the pointer was last */
	short msg[8], mx, my, mb, ks, kr, nc;
	int ev, in;

	ev = evnt_multi((short)(MU_KEYBD | MU_MESAG | MU_BUTTON | MU_M1 | (ms >= 0 ? MU_TIMER : 0)),
		(short)(down ? 1 : 0x101), 3, 0,
		MO_LEAVE, lx, ly, 1, 1, 0, 0, 0, 0, 0, msg,
		(unsigned long)(ms > 0 ? ms : 0), &mx, &my, &mb, &ks, &kr, &nc);
	if (ev & MU_MESAG)
		on_message(msg);
	if (ev & MU_KEYBD)
		on_key(kr, ks);
	in = wind_find(mx, my) == win && mx >= win_x && my >= win_y
		&& mx < win_x + win_w && my < win_y + win_h;
	if (ev & MU_BUTTON) {
		int x = mx - win_x, y = my - win_y;

		entropy_event();
		if (!down && mb) {
			down = mb & 1 ? 1 : 2;
			if (in && down == 1) {
				if ((ks & (K_LSHIFT | K_RSHIFT | K_CTRL)) && y >= gy) {
					if (pane_point(x, y))
						push_key(ks & K_CTRL ? K_MOUSETAB : K_MOUSE2);
				} else
					on_button(x, y);
			} else if (in && pane_point(x, y))
				push_key(K_MENU);
		} else if (down) {
			if (down == 1) {
				if (pane_press > 0)
					drag_to(x, y);
				on_button_up();
			}
			down = 0;
		} else if (in) {		/* down and up again already */
			on_button(x, y);
			on_button_up();
		}
	} else if (ev & MU_M1) {
		if (down == 1 && pane_press > 0)
			drag_to(mx - win_x, my - win_y);
		else if (!down)
			hover_at(in ? mx - win_x : -1, my - win_y);
	}
	lx = mx;
	ly = my;
}

int scr_getkey(int timeout_ms)
{
	unsigned long t0 = os_msec();
	static int told_c, told_r;	/* the size the caller has heard of */

	for (;;) {
		long left = -1;

		if (closing)
			return K_CLOSE;
		if (kq_n) {
			told_c = 0;
			return pop_key();
		}
		/* a size change: let the caller look, but once: a prompt
		   can't do anything about it, and asked again at once, for ever */
		if (sized && (cols_fit() != scr_cols || rows_fit() != scr_rows)) {
			if (told_c != cols_fit() || told_r != rows_fit()) {
				told_c = cols_fit();
				told_r = rows_fit();
				return -1;
			}
		} else {
			sized = 0;
			told_c = 0;
		}
		if (timeout_ms >= 0) {
			left = (long)timeout_ms - (long)(os_msec() - t0);
			if (left <= 0) {
				events(0);
				return closing ? K_CLOSE : kq_n ? pop_key() : -1;
			}
		}
		events(left);
	}
}

#define PARTS	(NAME | CLOSER | FULLER | MOVER | SIZER | UPARROW | DNARROW | VSLIDE)

int scr_open(const char *cs_env)
{
	short in[11], out[57], gw, gh, d, h;
	GRECT full, r;
	int i;

	(void)cs_env;
	if ((app = appl_init()) < 0)
		return -1;
	h = graf_handle(&gw, &gh, &d, &d);
	for (i = 0; i < 10; i++)
		in[i] = 1;
	in[10] = 2;
	v_opnvwk(in, &h, out);
	if (h == 0)
		return -1;
	vh = h;
	desk_w = out[0] + 1;
	desk_h = out[1] + 1;
	vq_extnd(h, 1, out);
	planes = out[4];
	b16 = planes == 16;
	if (planes < 15) {
		form_alert(1, "[3][Manx needs a screen with|32000 colours or more.][ Quit ]");
		return -1;
	}
	if (make_fonts() < 0) {
		form_alert(1, "[3][Manx can't find its fonts:|FONTS\\SANS.TTF and the others,|beside the program.][ Quit ]");
		return -1;
	}
	place_controls();

	/* the page in fonts, unless it's off */
	px_mode = scr_proportional;
	metrics.width = m_width;
	metrics.height = m_height;
	metrics.ctx = NULL;
	metrics.em = px_mode ? font_width(face_font(0, 0), "0", 1) : 1;

	wind_get_grect(0, WF_WORKXYWH, &full);
	r = full;
	if (scr_geometry) {
		int c = 0, rows = 0, x = -1, y = -1;

		if (sscanf(scr_geometry, "%dx%d+%d+%d", &c, &rows, &x, &y) >= 2
			&& c >= 40 && c <= 400 && rows >= 5 && rows <= 200) {
			r.g_w = (short)(2 * PAD + c * cw);
			r.g_h = (short)(gy + PAD + rows * ch);
			wind_calc_grect(WC_BORDER, PARTS, &r, &r);
			r.g_x = (short)(x >= 0 ? x : full.g_x);
			r.g_y = (short)(y >= full.g_y ? y : full.g_y);
			if (r.g_w > full.g_w)
				r.g_w = full.g_w;
			if (r.g_h > full.g_h)
				r.g_h = full.g_h;
		}
	}
	make_menu(gw, gh);
	if ((win = wind_create_grect(PARTS, &full)) < 0)
		return -1;
	wind_set_str((short)win, WF_NAME, "Manx");
	menu_bar(bar, 1);
	bar_on = 1;
	graf_mouse(ARROW, NULL);
	wind_open_grect((short)win, &r);
	win_w = win_h = 0;
	work_area();
	if (bbits == NULL || alloc_cells() < 0)
		return -1;
	scr_check_size();
	scr_flush(1);
	return 0;
}

void scr_close(void)
{
	if (app < 0)
		return;
	if (win >= 0) {
		wind_close((short)win);
		wind_delete((short)win);
		win = -1;
	}
	if (bar_on)
		menu_bar(bar, 0);
	bar_on = 0;
	if (vh)
		v_clsvwk((short)vh);
	vh = 0;
	graf_mouse(ARROW, NULL);
	appl_exit();
	app = -1;
}
