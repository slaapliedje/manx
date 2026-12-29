/*
 * wscreen.c - the screen of screen.h in a Windows window: the same cells,
 * in a fixed-pitch font, plus the mouse, the page in proportional fonts
 * (the pane), and the window's controls as Windows has them: Back,
 * Forward, Reload and Stop as buttons, the address in a field, the
 * window's own scrollbar. Win32 and GDI alone, no toolkit, as xscreen.c
 * is raw Xlib.
 *
 * Everything is drawn into a bitmap the size of the window (a DIB, whose
 * pixels the code reaches directly for the pictures) and copied onto the
 * window where it changed; the frame-to-frame diffing xscreen.c does to
 * spare a 68030's X server has no call here. Text is UTF-8 (scr_cs
 * TCS_UTF8): GDI's fonts have the world's glyphs.
 */
#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <uxtheme.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "os.h"
#include "entropy.h"
#include "style.h"
#include "css.h"
#include "sfnt.h"
#include "screen.h"
#include "pixels.h"
#include "utf8.h"

#ifndef EP_EDITBORDER_NOSCROLL
#define EP_EDITBORDER_NOSCROLL	6
#define EPSN_NORMAL		1
#endif
#ifndef WM_DPICHANGED
#define WM_DPICHANGED		0x02E0
#endif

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
const char *scr_font;			/* the cells' font: "Face" or "Face:PX" */
const char *scr_geometry;
const char *scr_needs = "a Windows desktop";

#define PAD	2			/* pixels around the cells */
#define CPAD	4			/* around the control area's buttons */
#define PANE_IN	3			/* the page's left inset */
#define CELL_NONE 0xFE			/* cell.n: nothing written (the pane shows) */

struct cell {
	unsigned char b[4];		/* UTF-8 */
	unsigned char n;		/* bytes; 0: right half of a wide char */
	unsigned char a;
	unsigned char fg;		/* the page's colour (scr_palette), 0: none */
};

static HINSTANCE hinst;
static HWND hwnd;
static HDC mdc;				/* the back buffer's */
static HBITMAP bb;
static unsigned char *bbits;		/* its pixels: BGRX, top-down */
static int bb_w, bb_h;
static int win_w, win_h;		/* the client area */
static int dpi = 96;
static int closing;
static int sized;			/* the client area changed size */

/* where things are: the control area (0..ctrl_h), the cells (from gx, gy) */
static int ctrl_h, bh, gx, gy;
static int gx_at = -1, gy_at = -1;	/* where geometry asked to be put */

static struct cell *cur, *nxt;		/* in the window / being built */
static unsigned pane_gen, drawn_gen = (unsigned)-1;
static int img_dirty;			/* an image gained rows since the pane was painted */
static int px_mode;			/* the page in fonts, in a pane */
static struct lmetrics metrics;
static int cur_row = -1, cur_col = -1;
static int drawn_row = -1, drawn_col = -1;
static RECT dirty;			/* what the window hasn't got yet */
static int dirty_any;

static int scale(int px) { return MulDiv(px, dpi, 96); }

/* --- fonts ---------------------------------------------------------------- */

struct wfont {
	HFONT h;
	wchar_t face[32];
	int px, bold, italic;
	int web;			/* of a web font: goes with the page */
	int ascent, descent;
	short w[256];			/* advance widths of U+0000..U+00FF */
};

static struct wfont fonts[96];
static int nfonts;
static struct wfont *cellf, *cellb;	/* the cells' font, and its bold */
static int cw, ch, ascent;		/* cell size, baseline */
static struct wfont *uif;		/* the controls' (the system's message font) */
static struct wfont *faces[2][256];	/* fonts by look: [bold][face, but LF_IMAGE] */

static struct wfont *get_font(const wchar_t *face, int px, int bold, int italic)
{
	LOGFONTW lf;
	struct wfont *f;
	TEXTMETRICW tm;
	HFONT old;
	int w[256], i;

	for (i = 0; i < nfonts; i++)
		if (fonts[i].px == px && fonts[i].bold == bold && fonts[i].italic == italic
			&& wcscmp(fonts[i].face, face) == 0)
			return &fonts[i];
	for (i = 0; i < nfonts && fonts[i].h != NULL; i++)
		;			/* (a slot freed of a web font) */
	if (i == nfonts && nfonts == (int)(sizeof fonts / sizeof fonts[0]))
		return &fonts[0];
	f = &fonts[i];
	memset(f, 0, sizeof *f);
	memset(&lf, 0, sizeof lf);
	lf.lfHeight = -px;
	lf.lfWeight = bold ? FW_BOLD : FW_NORMAL;
	lf.lfItalic = (BYTE)italic;
	lf.lfCharSet = DEFAULT_CHARSET;
	lf.lfOutPrecision = OUT_TT_PRECIS;
	lf.lfQuality = CLEARTYPE_QUALITY;
	lf.lfPitchAndFamily = DEFAULT_PITCH | FF_DONTCARE;
	wcsncpy(lf.lfFaceName, face, 31);
	if ((f->h = CreateFontIndirectW(&lf)) == NULL)
		return nfonts ? &fonts[0] : NULL;
	wcsncpy(f->face, face, 31);
	f->px = px;
	f->bold = bold;
	f->italic = italic;
	old = SelectObject(mdc, f->h);
	GetTextMetricsW(mdc, &tm);
	f->ascent = tm.tmAscent;
	f->descent = tm.tmDescent;
	if (GetCharWidth32W(mdc, 0, 255, w))
		for (i = 0; i < 256; i++)
			f->w[i] = (short)w[i];
	f->w[0xA0] = f->w[' '];
	SelectObject(mdc, old);
	if (f == &fonts[nfonts])
		nfonts++;
	return f;
}

/* UTF-8 to UTF-16 (a no-break space as a space, which looks the same and
 * is counted as one) */
static int to_w(const char *s, int n, wchar_t *out, int cap)
{
	int k = MultiByteToWideChar(CP_UTF8, 0, s, n, out, cap), i;

	if (k <= 0)
		return 0;
	for (i = 0; i < k; i++)
		if (out[i] == 0xA0)
			out[i] = ' ';
	return k;
}

static wchar_t wbuf[4096];

/* how wide n bytes of text are in f */
static int font_width(struct wfont *f, const char *s, int n)
{
	const char *p = s, *e = s + n;
	int x = 0, k;
	SIZE sz;
	HFONT old;

	while (p < e) {
		unsigned long cp = utf8_get(&p);

		if (cp >= 256)
			break;
		x += f->w[cp];
	}
	if (p >= e)
		return x;
	if ((k = to_w(s, n, wbuf, (int)(sizeof wbuf / sizeof wbuf[0]))) == 0)
		return 0;
	old = SelectObject(mdc, f->h);
	GetTextExtentPoint32W(mdc, wbuf, k, &sz);
	SelectObject(mdc, old);
	return sz.cx;
}

static const wchar_t *sans_face = L"Segoe UI";
static const wchar_t *mono_face = L"Consolas";	/* (or the cells' face) */

/* the page's text size, in percent of the look's own (scr_zoom_text) */
static int zoom_pct = 100;

/* --- web fonts (@font-face) --------------------------------------------- */

#define WEBF_MAX 32			/* families (CSS_MAX_FAMILIES) */
static struct webf {
	HANDLE h;			/* AddFontMemResourceEx's */
	wchar_t face[32];		/* the file's own family name, which GDI
					 * knows it by */
} webf[WEBF_MAX + 1][2][2];		/* [family][bold][italic] */

int scr_webfonts(void)
{
	return 1;
}

/* MANX_FONTLOG set: what becomes of the web fonts, on stderr */
static int fontlog(void)
{
	static int on = -1;

	if (on < 0)
		on = getenv("MANX_FONTLOG") != NULL;
	return on;
}

int scr_webfont(int family, int bold, int italic, unsigned char *data, size_t n)
{
	char name[96];
	wchar_t wname[32];
	DWORD cnt = 0;
	HANDLE h;
	struct webf *w;

	bold = bold != 0;
	italic = italic != 0;
	if (family < 1 || family > WEBF_MAX || !sfnt_family(data, n, name, sizeof name)) {
		if (fontlog())
			fprintf(stderr, "webfont %d: no family name in %lu bytes\n", family, (unsigned long)n);
		xfree(data);
		return 0;
	}
	w = &webf[family][bold][italic];
	if (w->h) {			/* (one is enough) */
		xfree(data);
		return 1;
	}
	if (!MultiByteToWideChar(CP_UTF8, 0, name, -1, wname, 32)) {
		xfree(data);
		return 0;
	}
	wname[31] = 0;
	h = AddFontMemResourceEx(data, (DWORD)n, NULL, &cnt);
	xfree(data);			/* (GDI keeps its own copy) */
	if (fontlog())
		fprintf(stderr, "webfont %d%s%s: \"%s\" %lu bytes: %s, %lu font(s)\n", family,
			bold ? " bold" : "", italic ? " italic" : "", name, (unsigned long)n,
			h ? "added" : "refused", (unsigned long)cnt);
	if (h == NULL || cnt == 0)
		return 0;
	w->h = h;
	wcscpy(w->face, wname);
	return 1;
}

void scr_webfonts_clear(void)
{
	int f, b, i;

	for (f = 1; f <= WEBF_MAX; f++)
		for (b = 0; b < 2; b++)
			for (i = 0; i < 2; i++)
				if (webf[f][b][i].h) {
					RemoveFontMemResourceEx(webf[f][b][i].h);
					webf[f][b][i].h = NULL;
					webf[f][b][i].face[0] = 0;
				}
	/* the fonts made of them go too: their slots are used again */
	for (i = 0; i < nfonts; i++)
		if (fonts[i].web > 0 && fonts[i].h) {
			DeleteObject(fonts[i].h);
			fonts[i].h = NULL;
			fonts[i].px = 0;
			fonts[i].web = 0;
			fonts[i].face[0] = 0;
		}
}

/* family fam's web font at px, bold and italic as asked, or the nearest
 * style it has (GDI makes bold and italics of the rest); NULL: none */
static struct wfont *web_font(int fam, int b, int i, int px)
{
	static const int order[4][2] = { { 0, 0 }, { 0, 1 }, { 1, 0 }, { 1, 1 } };
	int k;

	if (fam < 1 || fam > WEBF_MAX)
		return NULL;
	for (k = 0; k < 4; k++) {
		const struct webf *w = &webf[fam][b ^ order[k][0]][i ^ order[k][1]];
		struct wfont *f;

		if (w->h == NULL)
			continue;
		f = get_font(w->face, px, b, i);
		if (f == NULL || wcscmp(f->face, w->face) != 0)
			continue;
		if (f->web == 0) {
			/* (once: is it the face asked for? GDI substitutes one it
			 * hasn't got without a word) */
			HFONT old = SelectObject(mdc, f->h);
			wchar_t got[32];

			f->web = GetTextFaceW(mdc, 32, got) && _wcsicmp(got, w->face) == 0 ? 1 : -1;
			SelectObject(mdc, old);
			if (fontlog())
				fprintf(stderr, "webfont %d at %d px: got \"%ls\" for \"%ls\"\n", fam, px,
					got, w->face);
		}
		if (f->web > 0)
			return f;
	}
	return NULL;
}

static struct wfont *face_font(int attr, int face)
{
	int b = (attr & CA_BOLD) != 0, k = face & ~LF_IMAGE & 0xFF, h = face & LF_HMASK;
	int fam = (face >> 8) & 0xFF;
	/* headings: bigger and bold; 12 pixels otherwise; the page's size (a
	 * class of LF_SIZE_PX) over both; all at this screen's density */
	static const int sizes[4] = { 12, 18, 14, 12 };
	static const int csize[8] = LF_SIZE_PX;
	int px = face & LF_SMASK ? csize[(face & LF_SMASK) >> 5] : sizes[h];

	px = (scale(px) * zoom_pct + 50) / 100;
	if (fam) {
		/* a web font (@font-face) of the family the page asked for */
		struct wfont *f = web_font(fam, b, (face & LF_ITALIC) != 0, px);

		if (f)
			return f;
	}
	if (faces[b][k] == NULL) {
		faces[b][k] = get_font(face & LF_MONO ? mono_face : sans_face, px, b,
			(face & LF_ITALIC) != 0);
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

/* is face, at px pixels, there and fixed-pitch? GDI substitutes a face
 * it hasn't got without a word, so look at what comes */
static int fixed_face(const wchar_t *face, int px)
{
	LOGFONTW lf;
	HFONT h, old;
	TEXTMETRICW tm;
	wchar_t got[32];
	int ok;

	memset(&lf, 0, sizeof lf);
	lf.lfHeight = -px;
	lf.lfCharSet = DEFAULT_CHARSET;
	lf.lfOutPrecision = OUT_TT_PRECIS;
	wcsncpy(lf.lfFaceName, face, 31);
	if ((h = CreateFontIndirectW(&lf)) == NULL)
		return 0;
	old = SelectObject(mdc, h);
	ok = GetTextMetricsW(mdc, &tm) && !(tm.tmPitchAndFamily & TMPF_FIXED_PITCH)
		&& GetTextFaceW(mdc, 32, got) && _wcsicmp(got, face) == 0;
	SelectObject(mdc, old);
	DeleteObject(h);
	return ok;
}

/* the cells' font: scr_font's face and size ("Consolas:16"), else the
 * first of Windows' fixed-pitch faces that is there, at 14 pixels, both
 * at this screen's density */
static void make_fonts(void)
{
	static const wchar_t *const fixed[] = {
		L"Consolas", L"Cascadia Mono", L"Lucida Console", L"Courier New",
		L"DejaVu Sans Mono", L"Liberation Mono", NULL
	};
	wchar_t face[32] = L"Consolas";
	int px = 14, i;
	NONCLIENTMETRICSW ncm;

	nfonts = 0;
	memset(faces, 0, sizeof faces);
	if (scr_font && *scr_font) {
		const char *colon = strchr(scr_font, ':');
		int n = colon ? (int)(colon - scr_font) : (int)strlen(scr_font);

		if (n > 0 && n < 31) {
			MultiByteToWideChar(CP_UTF8, 0, scr_font, n, face, 31);
			face[n] = 0;
		}
		if (colon && atoi(colon + 1) >= 6 && atoi(colon + 1) <= 72)
			px = atoi(colon + 1);
	}
	if (!fixed_face(face, scale(px)))
		for (i = 0; fixed[i]; i++)
			if (fixed_face(fixed[i], scale(px))) {
				wcscpy(face, fixed[i]);
				break;
			}
	cellf = get_font(face, scale(px), 0, 0);
	cellb = get_font(face, scale(px), 1, 0);
	if (cellf == NULL)
		return;
	mono_face = cellf->face;
	{
		HFONT old = SelectObject(mdc, cellf->h);
		TEXTMETRICW tm;

		GetTextMetricsW(mdc, &tm);
		cw = tm.tmAveCharWidth;
		ch = tm.tmHeight;
		ascent = tm.tmAscent;
		SelectObject(mdc, old);
	}
	/* a bold face of another width would break the grid */
	if (cellb && cellb->w['M'] != cellf->w['M'])
		cellb = NULL;
	memset(&ncm, 0, sizeof ncm);
	ncm.cbSize = sizeof ncm;
	if (SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof ncm, &ncm, 0,
			(UINT)dpi) && ncm.lfMessageFont.lfFaceName[0])
		uif = get_font(ncm.lfMessageFont.lfFaceName,
			ncm.lfMessageFont.lfHeight < 0 ? -ncm.lfMessageFont.lfHeight
			: scale(12), 0, 0);
	else
		uif = get_font(sans_face, scale(12), 0, 0);
	if (uif == NULL)
		uif = cellf;
}

static void delete_fonts(void)
{
	int i;

	for (i = 0; i < nfonts; i++)
		DeleteObject(fonts[i].h);
	nfonts = 0;
	memset(faces, 0, sizeof faces);
	cellf = cellb = uif = NULL;
}

/* --- colours --------------------------------------------------------------- */

static COLORREF c_fg, c_bg, c_face, c_shadow, c_mark, c_link[8];
static COLORREF text_px[256], text_raw[256];	/* the page's (scr_palette) */
static unsigned char text_ok[256];

/* ANSI colours 0-7 for links, darkened for a white page */
static const unsigned long ansi_rgb[8] = {
	0x000000, 0xb00000, 0x007000, 0x806000,
	0x0000c0, 0xa000a0, 0x007878, 0x606060
};

static COLORREF cref(unsigned long rgb)
{
	return RGB(rgb >> 16 & 255, rgb >> 8 & 255, rgb & 255);
}

static void make_colors(void)
{
	int i;

	c_fg = GetSysColor(COLOR_WINDOWTEXT);
	c_bg = GetSysColor(COLOR_WINDOW);
	c_face = GetSysColor(COLOR_3DFACE);
	c_shadow = GetSysColor(COLOR_3DSHADOW);
	c_mark = RGB(255, 255, 96);
	for (i = 0; i < 8; i++)
		c_link[i] = cref(ansi_rgb[i]);
}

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

/* --- the back buffer -------------------------------------------------------- */

static void fill(int x0, int y0, int x1, int y1, COLORREF c)
{
	RECT r;
	HBRUSH b;

	if (x0 >= x1 || y0 >= y1)
		return;
	r.left = x0;
	r.top = y0;
	r.right = x1;
	r.bottom = y1;
	b = CreateSolidBrush(c);
	FillRect(mdc, &r, b);
	DeleteObject(b);
}

static void dirt(int x0, int y0, int x1, int y1)
{
	if (x0 >= x1 || y0 >= y1)
		return;
	if (!dirty_any) {
		dirty.left = x0;
		dirty.top = y0;
		dirty.right = x1;
		dirty.bottom = y1;
		dirty_any = 1;
		return;
	}
	if (x0 < dirty.left)
		dirty.left = x0;
	if (y0 < dirty.top)
		dirty.top = y0;
	if (x1 > dirty.right)
		dirty.right = x1;
	if (y1 > dirty.bottom)
		dirty.bottom = y1;
}

static int make_backbuffer(int w, int h)
{
	BITMAPINFO bi;
	HBITMAP nb;
	HDC ndc;
	void *bits = NULL;

	if (w < 1)
		w = 1;
	if (h < 1)
		h = 1;
	if (mdc && w == bb_w && h == bb_h)
		return 0;
	memset(&bi, 0, sizeof bi);
	bi.bmiHeader.biSize = sizeof bi.bmiHeader;
	bi.bmiHeader.biWidth = w;
	bi.bmiHeader.biHeight = -h;
	bi.bmiHeader.biPlanes = 1;
	bi.bmiHeader.biBitCount = 32;
	bi.bmiHeader.biCompression = BI_RGB;
	if ((nb = CreateDIBSection(NULL, &bi, DIB_RGB_COLORS, &bits, NULL, 0)) == NULL)
		return -1;
	if ((ndc = CreateCompatibleDC(NULL)) == NULL) {
		DeleteObject(nb);
		return -1;
	}
	SelectObject(ndc, nb);
	SetBkMode(ndc, TRANSPARENT);
	if (mdc) {
		/* what was there stays until it is drawn again */
		BitBlt(ndc, 0, 0, w < bb_w ? w : bb_w, h < bb_h ? h : bb_h, mdc, 0, 0, SRCCOPY);
		DeleteDC(mdc);
		DeleteObject(bb);
	}
	mdc = ndc;
	bb = nb;
	bbits = bits;
	if (w > bb_w)
		fill(bb_w, 0, w, h, c_bg);
	if (h > bb_h)
		fill(0, bb_h, w, h, c_bg);
	bb_w = w;
	bb_h = h;
	return 0;
}

static unsigned char *bb_px(int x, int y)
{
	return bbits + ((size_t)y * (size_t)bb_w + (size_t)x) * 4;
}

/* the back buffer onto the window, where it is dirty */
static void show_dirty(void)
{
	HDC dc;

	if (!dirty_any || hwnd == NULL)
		return;
	dc = GetDC(hwnd);
	BitBlt(dc, dirty.left, dirty.top, dirty.right - dirty.left,
		dirty.bottom - dirty.top, mdc, dirty.left, dirty.top, SRCCOPY);
	ReleaseDC(hwnd, dc);
	dirty_any = 0;
}

/* --- the controls' state ------------------------------------------------- */

struct button {
	const wchar_t *label;
	int key;
	int x, w;
	int on;				/* it can act now */
	HWND h;
};

static struct button buttons[] = {
	{ L"Back", 'u', 0, 0, 0, NULL },
	{ L"Forward", 'f', 0, 0, 0, NULL },
	{ L"Reload", 'r', 0, 0, 1, NULL },
	{ L"Stop", 'z', 0, 0, 0, NULL },
	{ L"Home", '~', 0, 0, 1, NULL },
};
#define NBUTTONS ((int)(sizeof buttons / sizeof buttons[0]))
#define ID_BUTTON0 100

static int url_x;			/* the address field: from url_x */
static char url_text[512];
static char edit_text[1024];		/* a URL being typed into the field */
static int editing, edit_pos;
static int field_start;			/* the field's first byte shown */
static int sel_a, sel_b;		/* the highlighted part of edit_text */
static DWORD last_click;		/* button 1 in the field: a double? */
static int pane_press = -1, pane_moved;	/* button 1 down on the pane: where */
static int press_x, press_y;
static long sc_top, sc_rows, sc_total;	/* the page, for the scrollbar */
static int controls_dirty = 1, scroll_dirty = 1;
static HTHEME edit_theme;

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

/* --- the clipboard ---------------------------------------------------------- */

/* the clipboard's text into paste_buf: 1 when there is some */
static int clipboard_get(void)
{
	HANDLE h;
	const wchar_t *w;
	int n, i, o;

	paste_buf[0] = '\0';
	if (!IsClipboardFormatAvailable(CF_UNICODETEXT) || !OpenClipboard(hwnd))
		return 0;
	if ((h = GetClipboardData(CF_UNICODETEXT)) != NULL
		&& (w = GlobalLock(h)) != NULL) {
		n = WideCharToMultiByte(CP_UTF8, 0, w, -1, paste_buf,
			(int)sizeof paste_buf - 1, NULL, NULL);
		GlobalUnlock(h);
		if (n <= 0)
			paste_buf[0] = '\0';
		paste_buf[sizeof paste_buf - 1] = '\0';
		/* (Windows' line ends: no returns) */
		for (i = o = 0; paste_buf[i]; i++)
			if (paste_buf[i] != '\r')
				paste_buf[o++] = paste_buf[i];
		paste_buf[o] = '\0';
	}
	CloseClipboard();
	return paste_buf[0] != '\0';
}

static void clipboard_set(const char *s, int n)
{
	HGLOBAL h;
	wchar_t *w;
	int k = MultiByteToWideChar(CP_UTF8, 0, s, n, NULL, 0);

	if (k <= 0 || !OpenClipboard(hwnd))
		return;
	EmptyClipboard();
	if ((h = GlobalAlloc(GMEM_MOVEABLE, ((size_t)k + 1) * sizeof *w)) != NULL
		&& (w = GlobalLock(h)) != NULL) {
		MultiByteToWideChar(CP_UTF8, 0, s, n, w, k);
		w[k] = 0;
		GlobalUnlock(h);
		SetClipboardData(CF_UNICODETEXT, h);
	}
	CloseClipboard();
}

/* --- the controls ----------------------------------------------------------- */

static void place_controls(void)
{
	int i, x = scale(6);
	HFONT old = SelectObject(mdc, uif->h);

	bh = uif->ascent + uif->descent + scale(8);
	for (i = 0; i < NBUTTONS; i++) {
		SIZE sz;

		GetTextExtentPoint32W(mdc, buttons[i].label, (int)wcslen(buttons[i].label), &sz);
		buttons[i].x = x;
		buttons[i].w = sz.cx + scale(24);
		x += buttons[i].w + scale(6);
		if (buttons[i].h)
			MoveWindow(buttons[i].h, buttons[i].x, CPAD, buttons[i].w, bh, TRUE);
	}
	SelectObject(mdc, old);
	url_x = x + scale(4);
	ctrl_h = bh + 2 * CPAD + 1;
	gx = PAD;
	gy = ctrl_h + PAD;
}

/* the field's text and its box */
static const char *field_text(void) { return editing ? edit_text : url_text; }
static int field_x0(void) { return url_x + scale(4); }
static int field_x1(void) { return win_w - scale(6) - scale(4); }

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

static void draw_controls(void)
{
	RECT r;
	const char *t = field_text();
	int y = CPAD, fx = url_x, fw = win_w - scale(6) - fx, tx, ty, n, k;
	HFONT old;

	fill(0, 0, win_w, ctrl_h, c_face);
	fill(0, ctrl_h - 1, win_w, ctrl_h, c_shadow);
	if (fw < 4 * cw) {
		controls_dirty = 0;
		dirt(0, 0, win_w, ctrl_h);
		return;
	}
	r.left = fx;
	r.top = y;
	r.right = fx + fw;
	r.bottom = y + bh;
	fill(fx, y, fx + fw, y + bh, c_bg);
	if (edit_theme == NULL)
		edit_theme = OpenThemeData(hwnd, L"EDIT");
	if (edit_theme == NULL || FAILED(DrawThemeBackground(edit_theme, mdc,
			EP_EDITBORDER_NOSCROLL, EPSN_NORMAL, &r, NULL)))
		DrawEdge(mdc, &r, EDGE_SUNKEN, BF_RECT);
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
	ty = y + (bh - (uif->ascent + uif->descent)) / 2;
	r.left = tx;
	r.right = field_x1();
	r.top = y + 1;
	r.bottom = y + bh - 1;
	n = (int)strlen(t + field_start);
	old = SelectObject(mdc, uif->h);
	SetTextColor(mdc, c_fg);
	if ((k = to_w(t + field_start, n, wbuf, (int)(sizeof wbuf / sizeof wbuf[0]))) > 0)
		ExtTextOutW(mdc, tx, ty, ETO_CLIPPED, &r, wbuf, k, NULL);
	/* a selection (a double click): highlighted */
	if (editing && sel_a < sel_b) {
		int a = sel_a > field_start ? sel_a : field_start, b = sel_b;
		int x0 = tx + font_width(uif, edit_text + field_start, a - field_start);
		int x1 = x0 + font_width(uif, edit_text + a, b - a);
		RECT s = r;

		if (x0 < s.right && x1 > s.left) {
			s.left = x0 > s.left ? x0 : s.left;
			s.right = x1 < s.right ? x1 : s.right;
			fill(s.left, s.top, s.right, s.bottom, GetSysColor(COLOR_HIGHLIGHT));
			SetTextColor(mdc, GetSysColor(COLOR_HIGHLIGHTTEXT));
			if ((k = to_w(edit_text + a, b - a, wbuf, (int)(sizeof wbuf / sizeof wbuf[0]))) > 0)
				ExtTextOutW(mdc, x0, ty, ETO_CLIPPED, &s, wbuf, k, NULL);
		}
	}
	if (editing) {
		int cx = tx + font_width(uif, edit_text + field_start, edit_pos - field_start);

		if (cx < field_x1())
			fill(cx, ty, cx + (scale(1) > 1 ? scale(1) : 1),
				ty + uif->ascent + uif->descent, c_fg);
	}
	SelectObject(mdc, old);
	controls_dirty = 0;
	dirt(0, 0, win_w, ctrl_h);
}

static long max_top(void) { return sc_total > sc_rows ? sc_total - sc_rows : 0; }

static void update_scrollbar(void)
{
	SCROLLINFO si;

	memset(&si, 0, sizeof si);
	si.cbSize = sizeof si;
	si.fMask = SIF_RANGE | SIF_PAGE | SIF_POS | SIF_DISABLENOSCROLL;
	si.nMin = 0;
	si.nMax = sc_total > 0 ? (int)(sc_total - 1) : 0;
	si.nPage = (UINT)(sc_rows > 0 ? sc_rows : 1);
	si.nPos = (int)sc_top;
	SetScrollInfo(hwnd, SB_VERT, &si, TRUE);
	scroll_dirty = 0;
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
			if (buttons[i].h) {
				if (!on[i] && GetFocus() == buttons[i].h)
					SetFocus(hwnd);
				EnableWindow(buttons[i].h, on[i]);
			}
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
	static char last[200];
	char b[sizeof last + 8];

	if (hwnd == NULL || title == NULL || strncmp(title, last, sizeof last - 1) == 0)
		return;
	strncpy(last, title, sizeof last - 1);
	last[sizeof last - 1] = '\0';
	if (*last)
		sprintf(b, "%s - Manx", last);
	else
		strcpy(b, "Manx");
	if (to_w(b, (int)strlen(b), wbuf, 255) > 0) {
		wbuf[to_w(b, (int)strlen(b), wbuf, 255)] = 0;
		SetWindowTextW(hwnd, wbuf);
	}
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
	static const int steps[] = { 50, 67, 80, 90, 100, 110, 125, 150, 175, 200 };
	int i, was = zoom_pct;

	if (!px_mode)
		return -1;
	for (i = 0; i < (int)(sizeof steps / sizeof steps[0]) && steps[i] != zoom_pct; i++)
		;
	if (dir == 0)
		zoom_pct = 100;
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

/* a checkbox or radio button (r, its field t) at x, w wide: a white box
 * or disc, ticked or dotted, framed in hi when it is the selected link;
 * 0 when t is not one */
static int paint_toggle(const struct run *r, const char *t, int x, int base,
	struct wfont *f, COLORREF hi)
{
	int k = 0, kind, radio, on, d, y;
	HPEN pen, oldpen;
	HBRUSH br, oldbr;

	while (k < (int)r->n && t[k] == ' ')
		k++;
	if ((kind = toggle_of(t + k, (int)r->n - k)) == 0)
		return 0;
	radio = kind == 2;
	on = t[k + 1] == '*' || t[k + 1] == 'x';
	d = toggle_d(f);
	x += look_width(r->attr, r->face | r->family << 8, t, k) + 3;
	y = base - d;
	pen = CreatePen(PS_SOLID, 1, c_fg);
	br = CreateSolidBrush(c_bg);
	oldpen = SelectObject(mdc, pen);
	oldbr = SelectObject(mdc, br);
	if (radio) {
		Ellipse(mdc, x, y, x + d, y + d);
		if (on) {
			int i = d / 4 + 1;
			HBRUSH fb = CreateSolidBrush(c_fg);

			SelectObject(mdc, fb);
			Ellipse(mdc, x + i, y + i, x + d - i, y + d - i);
			SelectObject(mdc, br);
			DeleteObject(fb);
		}
	} else {
		Rectangle(mdc, x, y, x + d, y + d);
		if (on) {
			/* a tick, two pixels thick */
			int i;

			for (i = 0; i < 2; i++) {
				MoveToEx(mdc, x + 2, y + d / 2 + i, NULL);
				LineTo(mdc, x + d / 2 - 1, y + d - 3 + i);
				LineTo(mdc, x + d - 2, y + 1 + i);
			}
		}
	}
	SelectObject(mdc, oldpen);
	SelectObject(mdc, oldbr);
	DeleteObject(pen);
	DeleteObject(br);
	if (r->attr & CA_REV) {
		RECT fr;
		HBRUSH hb = CreateSolidBrush(hi);

		fr.left = x - 2;
		fr.top = y - 2;
		fr.right = x + d + 2;
		fr.bottom = y + d + 2;
		FrameRect(mdc, &fr, hb);
		DeleteObject(hb);
	}
	return 1;
}

/* one run (its text in text), onto the back buffer */
static void paint_run(const struct run *r, const char *text)
{
	struct wfont *f = face_font(r->attr, r->face | r->family << 8);
	int x = pane_x() + PANE_IN + r->x, base = pane_y() + r->y + r->a;
	const char *t = text + r->off;
	int w = look_width(r->attr, r->face | r->family << 8, t, (int)r->n), k;
	COLORREF fg = c_fg, bg = c_bg;
	int fillbg = 0;
	HFONT old;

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
	if ((k = to_w(t, (int)r->n, wbuf, (int)(sizeof wbuf / sizeof wbuf[0]))) > 0) {
		old = SelectObject(mdc, f->h);
		SetTextColor(mdc, fg);
		SetBkMode(mdc, TRANSPARENT);
		ExtTextOutW(mdc, x, base - f->ascent, 0, NULL, wbuf, k, NULL);
		SelectObject(mdc, old);
	}
	if ((r->attr & CA_UNDER) || ((r->attr & CA_LINK) && !(r->attr & CA_MARK)))
		hline(x, x + w, base + 1, fg);
}

/* --- images ----------------------------------------------------------------- */

struct wimg {
	int w, h;
	unsigned char *px;		/* w x h BGRX */
	unsigned char *mask;		/* (w + 7) / 8 x h bits, or NULL: all shown */
	unsigned char *rgba;		/* w x h RGBA: rows to blend (NULL: none) */
	unsigned char *blend;		/* h: row y is in rgba */
};

#define WIMG_BLEND_MAX	(16L * 1024 * 1024)	/* pixels: no bigger image blends */

/* an image's place on the window freed under it (scr_image_free): never
 * the same as a new one's, and painted as a frame */
static struct wimg gone;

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
	img_dirty = 1;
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

	if (im->rgba && im->blend[sy]) {
		unsigned a;

		s = im->rgba + ((size_t)sy * (size_t)im->w + (size_t)sx) * 4;
		a = s[3];
		if (a == 0)
			return;
		if (a == 255) {
			d[0] = s[2];
			d[1] = s[1];
			d[2] = s[0];
			return;
		}
		d[0] = (unsigned char)((s[2] * a + d[0] * (255 - a) + 127) / 255);
		d[1] = (unsigned char)((s[1] * a + d[1] * (255 - a) + 127) / 255);
		d[2] = (unsigned char)((s[0] * a + d[2] * (255 - a) + 127) / 255);
		return;
	}
	if (!mask_bit(im, sx, sy))
		return;
	s = im->px + ((size_t)sy * (size_t)im->w + (size_t)sx) * 4;
	d[0] = s[0];
	d[1] = s[1];
	d[2] = s[2];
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
	GdiFlush();
	for (j = y0; j < y1; j++)
		for (i = x0; i < x1; i++)
			put_pixel(im, i - x, j - y, i, j);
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
	GdiFlush();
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
	static int dx[1024];
	int a = c->a, x = gx + col * cw, y = gy + row * ch, i, nw = 0;
	COLORREF fg, bg;
	struct wfont *f;
	RECT r;
	HFONT old;

	if (n > 512)
		n = 512;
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
	for (i = 0; i < n; i++) {
		int w = cw, k;

		if (c[i].n == 0)
			continue;	/* (a wide char's right half: its left's) */
		if (i + 1 < n && c[i + 1].n == 0)
			w = 2 * cw;
		if (c[i].n == CELL_NONE)
			k = to_w(" ", 1, wbuf + nw, 4);
		else
			k = to_w((const char *)c[i].b, c[i].n, wbuf + nw, 4);
		if (k <= 0) {
			wbuf[nw] = ' ';
			k = 1;
		}
		/* a base with combining marks: all at the base's place */
		while (k > 1) {
			dx[nw++] = 0;
			k--;
		}
		dx[nw++] = w;
	}
	r.left = x;
	r.top = y;
	r.right = x + n * cw;
	r.bottom = y + ch;
	old = SelectObject(mdc, f->h);
	SetTextColor(mdc, fg);
	SetBkColor(mdc, bg);
	ExtTextOutW(mdc, x, y, ETO_OPAQUE | ETO_CLIPPED, &r, wbuf, nw, dx);
	SelectObject(mdc, old);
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

/* the pane of this frame onto the back buffer, afresh */
static void paint_pane(void)
{
	int i;
	HRGN clip;

	cx0 = pane_x();
	cy0 = pane_y();
	cx1 = cx0 + pane_wpx();
	cy1 = cy0 + pane_hpx();
	if (cx1 > bb_w)
		cx1 = bb_w;
	if (cy1 > bb_h)
		cy1 = bb_h;
	if (cx0 >= cx1 || cy0 >= cy1)
		return;
	clip = CreateRectRgn(cx0, cy0, cx1, cy1);
	SelectClipRgn(mdc, clip);
	DeleteObject(clip);
	fill(cx0, cy0, cx1, cy1, c_bg);
	for (i = 0; i < nrdraws; i++)
		paint_rect(&rdraws[i]);
	for (i = 0; i < nruns; i++)
		paint_run(&runs[i], rtext);
	for (i = 0; i < nidraws; i++)
		paint_image(&idraws[i]);
	paint_cells();
	SelectClipRgn(mdc, NULL);
	dirt(cx0, cy0, cx1, cy1);
}

void scr_flush(int full)
{
	int r;
	static int shown_w, shown_h;

	if (hwnd == NULL || cur == NULL)
		return;
	if (full) {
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
			paint_pane();
			drawn_gen = pane_gen;
			img_dirty = 0;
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

	if (hwnd == NULL || cw == 0 || ch == 0)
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

int scr_zoom(void)
{
	if (hwnd == NULL)
		return -1;
	ShowWindow(hwnd, IsZoomed(hwnd) ? SW_RESTORE : SW_MAXIMIZE);
	return 0;
}

void scr_bell(void)
{
	MessageBeep(MB_OK);
}

void scr_suspend(void)
{
}

void scr_resume(void)
{
	scr_flush(1);
}

static int wheel_acc;
static wchar_t hi_surrogate;

static int eat_char;		/* a chord was taken: its WM_CHAR isn't */

/* a key down (alt: with Alt, from WM_SYSKEYDOWN): the keys that aren't
 * characters, and a desktop browser's chords. Returns 1 when taken. */
static int on_key(WPARAM vk, int alt)
{
	int k = -1, ctrl = GetKeyState(VK_CONTROL) < 0,
		shift = GetKeyState(VK_SHIFT) < 0;

	if (alt) {
		switch (vk) {
		case VK_LEFT: k = K_BACK; break;
		case VK_RIGHT: k = K_FORWARD; break;
		case VK_HOME: k = K_HOMEPAGE; break;
		case 'D': k = K_URL; break;
		default:
			if (vk >= '1' && vk <= '9')
				k = K_TAB1 + (int)(vk - '1');
		}
	} else if (ctrl) {
		switch (vk) {
		case 'R': k = K_RELOAD; break;
		case 'T': k = K_NEWTAB; break;
		case 'W': k = K_CLOSETAB; break;
		case VK_TAB: k = shift ? K_PREVTAB : K_NEXTTAB; break;
		case VK_PRIOR: k = K_PREVTAB; break;
		case VK_NEXT: k = K_NEXTTAB; break;
		case 'L': k = K_URL; break;
		case 'F': k = K_FIND; break;
		case 'G': k = shift ? K_FINDPREV : K_FINDNEXT; break;
		case 'D': k = K_BOOKMARK; break;
		case 'H': k = K_HISTORY; break;
		case 'U': k = K_SOURCE; break;
		case 'S': k = K_SAVE; break;
		case 'Q': k = K_CLOSE; break;
		case 'C': k = K_COPY; break;
		case 'A': k = K_SELALL; break;
		case VK_OEM_PLUS: case VK_ADD: k = K_ZOOMIN; break;
		case VK_OEM_MINUS: case VK_SUBTRACT: k = K_ZOOMOUT; break;
		case '0': case VK_NUMPAD0: k = K_ZOOM0; break;
		}
		if (k >= 0)
			eat_char = 1;	/* (the control character it also makes) */
	}
	if (k < 0)
		switch (vk) {
		case VK_UP: k = K_UP; break;
		case VK_DOWN: k = K_DOWN; break;
		case VK_LEFT: k = K_LEFT; break;
		case VK_RIGHT: k = K_RIGHT; break;
		case VK_PRIOR: k = K_PGUP; break;
		case VK_NEXT: k = K_PGDN; break;
		case VK_HOME: k = K_HOME; break;
		case VK_END: k = K_END; break;
		case VK_DELETE: k = K_DEL; break;
		case VK_INSERT: k = K_INS; break;
		case VK_F1: k = K_F1; break;
		case VK_F3: k = shift ? K_FINDPREV : K_FINDNEXT; break;
		case VK_F5: k = K_RELOAD; break;
		case VK_F6: k = K_URL; break;
		case VK_F11: k = 'Z'; break;
		}
	if (k < 0)
		return 0;
	entropy_event();
	push_key(k);
	return 1;
}

static void on_char(wchar_t wc)
{
	unsigned long cp;

	entropy_event();
	if (eat_char) {
		eat_char = 0;
		if (wc < 32)
			return;
	}
	if (wc >= 0xD800 && wc < 0xDC00) {
		hi_surrogate = wc;
		return;
	}
	if (wc >= 0xDC00 && wc < 0xE000) {
		if (hi_surrogate == 0)
			return;
		cp = 0x10000 + (((unsigned long)hi_surrogate - 0xD800) << 10) + (wc - 0xDC00);
		hi_surrogate = 0;
		push_utf8(cp);
		return;
	}
	hi_surrogate = 0;
	switch (wc) {
	case '\t':
		push_key(GetKeyState(VK_SHIFT) < 0 ? K_BTAB : '\t');
		return;
	case 3:		/* Ctrl+C: the highlighted part of the address */
		if (editing && sel_a < sel_b) {
			clipboard_set(edit_text + sel_a, sel_b - sel_a);
			return;
		}
		break;
	case 22:	/* Ctrl+V: a paste */
		if (clipboard_get())
			push_key(K_PASTE);
		return;
	}
	push_utf8(wc);
}

static void on_vscroll(WPARAM wp)
{
	SCROLLINFO si;
	long page = sc_rows > 1 ? sc_rows - 1 : 1, t = sc_top;

	memset(&si, 0, sizeof si);
	si.cbSize = sizeof si;
	si.fMask = SIF_TRACKPOS;
	GetScrollInfo(hwnd, SB_VERT, &si);
	switch (LOWORD(wp)) {
	case SB_LINEUP: t = sc_top - 1; break;
	case SB_LINEDOWN: t = sc_top + 1; break;
	case SB_PAGEUP: t = sc_top - page; break;
	case SB_PAGEDOWN: t = sc_top + page; break;
	case SB_TOP: t = 0; break;
	case SB_BOTTOM: t = max_top(); break;
	case SB_THUMBTRACK: case SB_THUMBPOSITION: t = si.nTrackPos; break;
	default: return;
	}
	if (t < 0)
		t = 0;
	if (t > max_top())
		t = max_top();
	if (t != sc_top) {
		scr_scroll_target = t;
		push_key(K_SCROLL);
	}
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

static int tracking;		/* WM_MOUSELEAVE asked for */
static int hand_on;		/* scr_pointer: a hand over the pane */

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

void scr_pointer(int hand)
{
	if (hand == hand_on)
		return;
	hand_on = hand;
	if (hwnd)
		SendMessageW(hwnd, WM_SETCURSOR, (WPARAM)hwnd, MAKELPARAM(HTCLIENT, WM_MOUSEMOVE));
}

static void on_button(int x, int y)
{
	entropy_event();
	SetFocus(hwnd);
	if (y < ctrl_h) {
		if (x < url_x)
			return;
		/* the field: a click opens it (G); once open, a click places
		 * the cursor and a double click selects it all */
		{
			DWORD t = GetMessageTime();

			scr_field_clicks = t - last_click < GetDoubleClickTime() ? 2 : 1;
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
	SetCapture(hwnd);
}

/* the pointer moved with button 1 down on the page: K_DRAG queued (one
 * at a time, like K_HOVER) once it has moved enough to mean it */
static void drag_to(int x, int y)
{
	if (!pane_moved && abs(x - press_x) + abs(y - press_y) < scale(4))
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
	ReleaseCapture();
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

void scr_copy(const char *s, size_t n, int primary)
{
	/* (Windows has no primary selection: only what is copied) */
	if (!primary && hwnd)
		clipboard_set(s, (int)n);
}

int scr_buttons(const char *const *labels, const int *keys, int n)
{
	(void)labels;
	(void)keys;
	(void)n;
	return 0;
}

void scr_button_on(int i, int on)
{
	(void)i;
	(void)on;
}

int scr_menu(const char *const *items, int n)
{
	HMENU m;
	POINT pt;
	int i, r;

	if (hwnd == NULL || n <= 0 || (m = CreatePopupMenu()) == NULL)
		return -1;
	for (i = 0; i < n; i++) {
		if (!items[i][0]) {
			AppendMenuW(m, MF_SEPARATOR, 0, NULL);
			continue;
		}
		r = to_w(items[i], (int)strlen(items[i]), wbuf,
			(int)(sizeof wbuf / sizeof wbuf[0]) - 1);
		wbuf[r] = 0;
		AppendMenuW(m, MF_STRING, (UINT_PTR)(i + 1), wbuf);
	}
	GetCursorPos(&pt);
	SetForegroundWindow(hwnd);
	r = (int)TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_LEFTALIGN
		| TPM_TOPALIGN, pt.x, pt.y, 0, hwnd, NULL);
	PostMessageW(hwnd, WM_NULL, 0, 0);
	DestroyMenu(m);
	return r > 0 ? r - 1 : -1;
}

static LRESULT CALLBACK wndproc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
	switch (msg) {
	case WM_PAINT: {
		PAINTSTRUCT ps;
		HDC dc = BeginPaint(h, &ps);

		if (mdc)
			BitBlt(dc, ps.rcPaint.left, ps.rcPaint.top,
				ps.rcPaint.right - ps.rcPaint.left,
				ps.rcPaint.bottom - ps.rcPaint.top, mdc,
				ps.rcPaint.left, ps.rcPaint.top, SRCCOPY);
		EndPaint(h, &ps);
		return 0;
	}
	case WM_ERASEBKGND:
		return 1;
	case WM_SIZE:
		if (LOWORD(lp) > 0 && HIWORD(lp) > 0) {
			win_w = LOWORD(lp);
			win_h = HIWORD(lp);
			make_backbuffer(win_w, win_h);
			controls_dirty = scroll_dirty = 1;
			sized = 1;
		}
		return 0;
	case WM_GETMINMAXINFO: {
		MINMAXINFO *mm = (MINMAXINFO *)lp;

		mm->ptMinTrackSize.x = scale(320);
		mm->ptMinTrackSize.y = scale(200);
		return 0;
	}
	case WM_DPICHANGED: {
		const RECT *r = (const RECT *)lp;

		dpi = HIWORD(wp);
		delete_fonts();
		make_fonts();
		place_controls();
		metrics.em = px_mode ? font_width(face_font(0, 0), "0", 1) : 1;
		for (int i = 0; i < NBUTTONS; i++)
			SendMessageW(buttons[i].h, WM_SETFONT, (WPARAM)uif->h, TRUE);
		SetWindowPos(h, NULL, r->left, r->top, r->right - r->left,
			r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
		controls_dirty = scroll_dirty = 1;
		sized = 1;
		return 0;
	}
	case WM_KEYDOWN:
		on_key(wp, 0);
		break;
	case WM_SYSKEYDOWN:
		if (on_key(wp, 1))
			return 0;
		break;
	case WM_CHAR:
		on_char((wchar_t)wp);
		return 0;
	case WM_LBUTTONDOWN:
		/* (Shift and a click: the link in a new window; Ctrl: a tab) */
		if ((GetKeyState(VK_SHIFT) < 0 || GetKeyState(VK_CONTROL) < 0)
			&& GET_Y_LPARAM(lp) >= gy) {
			if (pane_point(GET_X_LPARAM(lp), GET_Y_LPARAM(lp)))
				push_key(GetKeyState(VK_CONTROL) < 0 ? K_MOUSETAB : K_MOUSE2);
			return 0;
		}
		on_button(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
		return 0;
	case WM_LBUTTONUP:
		on_button_up();
		return 0;
	case WM_CONTEXTMENU:
		/* button 3 let go on the page, or the Menu key or Shift-F10
		 * (then there is no place): the menu */
		if (lp == (LPARAM)-1) {
			scr_mouse_x = scr_mouse_y = -1;
			scr_mouse_row = scr_mouse_col = -1;
			push_key(K_MENU);
		} else {
			POINT pt;

			pt.x = GET_X_LPARAM(lp);
			pt.y = GET_Y_LPARAM(lp);
			ScreenToClient(h, &pt);
			if (pane_point(pt.x, pt.y))
				push_key(K_MENU);
		}
		return 0;
	case WM_CAPTURECHANGED:
		if (pane_press > 0 && (HWND)lp != h) {
			pane_press = -1;
			if (pane_moved)
				push_key(K_DRAGEND);
		}
		return 0;
	case WM_MBUTTONDOWN:
		/* a middle click in the field pastes, as under X; on the
		 * page it opens a link in a new window */
		if (editing && GET_Y_LPARAM(lp) < ctrl_h && GET_X_LPARAM(lp) >= url_x
			&& clipboard_get())
			push_key(K_PASTE);
		else if (pane_point(GET_X_LPARAM(lp), GET_Y_LPARAM(lp)))
			push_key(K_MOUSE2);
		return 0;
	case WM_XBUTTONDOWN:
		/* a mouse's back and forward buttons */
		push_key(GET_XBUTTON_WPARAM(wp) == XBUTTON1 ? K_BACK : K_FORWARD);
		return TRUE;
	case WM_MOUSEMOVE:
		if (!tracking) {
			TRACKMOUSEEVENT tme;

			tme.cbSize = sizeof tme;
			tme.dwFlags = TME_LEAVE;
			tme.hwndTrack = h;
			tme.dwHoverTime = 0;
			tracking = TrackMouseEvent(&tme);
		}
		if (pane_press > 0 && (wp & MK_LBUTTON))
			drag_to(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
		else if (!(wp & (MK_LBUTTON | MK_MBUTTON | MK_RBUTTON)))
			hover_at(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
		return 0;
	case WM_MOUSELEAVE:
		tracking = 0;
		hover_at(-1, -1);
		return 0;
	case WM_SETCURSOR:
		if (LOWORD(lp) == HTCLIENT && hand_on) {
			POINT pt;

			GetCursorPos(&pt);
			ScreenToClient(h, &pt);
			if (pane_point(pt.x, pt.y)) {
				SetCursor(LoadCursorW(NULL, (LPCWSTR)IDC_HAND));
				return TRUE;
			}
		}
		break;
	case WM_MOUSEWHEEL:
		entropy_event();
		wheel_acc += GET_WHEEL_DELTA_WPARAM(wp);
		while (wheel_acc >= WHEEL_DELTA) {
			push_key(K_WHEELUP);
			wheel_acc -= WHEEL_DELTA;
		}
		while (wheel_acc <= -WHEEL_DELTA) {
			push_key(K_WHEELDN);
			wheel_acc += WHEEL_DELTA;
		}
		return 0;
	case WM_VSCROLL:
		on_vscroll(wp);
		return 0;
	case WM_COMMAND:
		if (HIWORD(wp) == BN_CLICKED && LOWORD(wp) >= ID_BUTTON0
			&& LOWORD(wp) < ID_BUTTON0 + NBUTTONS) {
			const struct button *b = &buttons[LOWORD(wp) - ID_BUTTON0];

			SetFocus(h);
			if (b->on) {
				/* the field open: shut it (Esc), then the button */
				if (editing)
					push_key(27);
				push_key(b->key);
			}
			return 0;
		}
		break;
	case WM_CLOSE:
		closing = 1;
		return 0;
	}
	return DefWindowProcW(h, msg, wp, lp);
}

static void pump(void)
{
	MSG m;

	while (PeekMessageW(&m, NULL, 0, 0, PM_REMOVE)) {
		TranslateMessage(&m);
		DispatchMessageW(&m);
	}
}

int scr_getkey(int timeout_ms)
{
	unsigned long t0 = os_msec();

	for (;;) {
		long left = -1;
		DWORD r;

		pump();
		if (closing)
			return K_CLOSE;
		if (kq_n)
			return pop_key();
		/* a size change: let the caller look */
		if (sized && (cols_fit() != scr_cols || rows_fit() != scr_rows))
			return -1;
		sized = 0;
		if (timeout_ms >= 0) {
			left = (long)timeout_ms - (long)(os_msec() - t0);
			if (left <= 0)
				return -1;
		}
		r = MsgWaitForMultipleObjectsEx(0, NULL, left < 0 ? INFINITE : (DWORD)left,
			QS_ALLINPUT, MWMO_INPUTAVAILABLE);
		if (r == WAIT_TIMEOUT)
			return -1;
	}
}

int scr_open(const char *cs_env)
{
	WNDCLASSW wc;
	RECT r;
	int i, x = CW_USEDEFAULT, y = CW_USEDEFAULT;
	INITCOMMONCONTROLSEX icc;

	(void)cs_env;
	hinst = GetModuleHandleW(NULL);
	icc.dwSize = sizeof icc;
	icc.dwICC = ICC_STANDARD_CLASSES;
	InitCommonControlsEx(&icc);
	dpi = (int)GetDpiForSystem();
	if (dpi <= 0)
		dpi = 96;
	make_colors();
	if (make_backbuffer(1, 1) < 0)
		return -1;
	make_fonts();
	if (cellf == NULL || cw <= 0 || ch <= 0)
		return -1;
	place_controls();

	/* the page in fonts, unless it's off */
	px_mode = scr_proportional;
	metrics.width = m_width;
	metrics.height = m_height;
	metrics.ctx = NULL;
	metrics.em = px_mode ? font_width(face_font(0, 0), "0", 1) : 1;

	/* the size asked for: columns and rows of cells, as xterm takes it */
	if (scr_geometry) {
		int c = 0, rows = 0;
		char sx = '+', sy = '+';

		if (sscanf(scr_geometry, "%dx%d%c%d%c%d", &c, &rows, &sx, &gx_at, &sy, &gy_at) >= 2
			&& c >= 40 && c <= 400 && rows >= 5 && rows <= 200) {
			scr_cols = c;
			scr_rows = rows;
		}
		if (sx == '-' || sy == '-')
			gx_at = gy_at = -1;	/* (only +X+Y) */
		if (gx_at >= 0 && gy_at >= 0) {
			x = gx_at;
			y = gy_at;
		}
	}
	win_w = 2 * PAD + scr_cols * cw;
	win_h = gy + PAD + scr_rows * ch;
	r.left = 0;
	r.top = 0;
	r.right = win_w;
	r.bottom = win_h;
	AdjustWindowRectEx(&r, WS_OVERLAPPEDWINDOW, FALSE, 0);
	r.right += GetSystemMetrics(SM_CXVSCROLL);

	memset(&wc, 0, sizeof wc);
	wc.lpfnWndProc = wndproc;
	wc.hInstance = hinst;
	wc.hIcon = LoadIconW(hinst, MAKEINTRESOURCEW(1));
	wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
	wc.lpszClassName = L"ManxWindow";
	RegisterClassW(&wc);
	hwnd = CreateWindowExW(0, L"ManxWindow", L"Manx",
		WS_OVERLAPPEDWINDOW | WS_VSCROLL | WS_CLIPCHILDREN, x, y,
		r.right - r.left, r.bottom - r.top, NULL, NULL, hinst, NULL);
	if (hwnd == NULL)
		return -1;
	{
		int d = (int)GetDpiForWindow(hwnd);

		if (d > 0 && d != dpi) {
			dpi = d;
			delete_fonts();
			make_fonts();
			place_controls();
			metrics.em = px_mode ? font_width(face_font(0, 0), "0", 1) : 1;
		}
	}
	for (i = 0; i < NBUTTONS; i++) {
		buttons[i].h = CreateWindowW(L"BUTTON", buttons[i].label,
			WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, buttons[i].x, CPAD,
			buttons[i].w, bh, hwnd, (HMENU)(INT_PTR)(ID_BUTTON0 + i), hinst, NULL);
		SendMessageW(buttons[i].h, WM_SETFONT, (WPARAM)uif->h, TRUE);
		EnableWindow(buttons[i].h, buttons[i].on);
	}
	GetClientRect(hwnd, &r);
	win_w = r.right;
	win_h = r.bottom;
	make_backbuffer(win_w, win_h);
	if (alloc_cells() < 0)
		return -1;
	ShowWindow(hwnd, SW_SHOWNORMAL);
	pump();
	scr_check_size();
	scr_flush(1);
	return 0;
}

void scr_close(void)
{
	if (hwnd == NULL)
		return;
	DestroyWindow(hwnd);
	hwnd = NULL;
}
