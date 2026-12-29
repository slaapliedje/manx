/*
 * screen.h - a screen of character cells: raw keyboard, a cell buffer,
 * and flushes that send only what changed. Two implementations: the text
 * screen through terminfo (screen.c; it matters at 9600 baud and over
 * telnet; not curses: SVR4 curses counts bytes as columns, which breaks
 * on UTF-8 terminals), and an X11 window (x11/xscreen.c), which adds the
 * mouse.
 */
#ifndef MANX_SCREEN_H
#define MANX_SCREEN_H

#include "layout.h"

/* keys besides plain bytes */
enum {
	K_UP = 0x101, K_DOWN, K_LEFT, K_RIGHT, K_PGUP, K_PGDN, K_HOME, K_END,
	K_BTAB, K_DEL, K_INS, K_F1,
	K_MOUSE,		/* button 1 at scr_mouse_row/col */
	K_WHEELUP, K_WHEELDN,	/* the scroll wheel */
	K_CLOSE,		/* the window is being closed; repeats */
	K_SCROLL,		/* the scrollbar: show from line scr_scroll_target */
	K_FIELD,		/* xmanx: button 1 in the URL field being edited,
				 * at scr_field_pos; scr_field_clicks 2: double */
	K_PASTE,		/* xmanx: text to insert, scr_paste */
	/* a window's keys a desktop browser has (the letters do the same),
	 * and its mouse */
	K_RELOAD,		/* F5, ^R */
	K_URL,			/* ^L, Alt-D, F6: edit the URL */
	K_FIND,			/* ^F */
	K_FINDNEXT, K_FINDPREV,	/* F3, Shift-F3 */
	K_BACK, K_FORWARD,	/* Alt-Left/Right, the mouse's back and forward */
	K_HOMEPAGE,		/* Alt-Home: the home page */
	K_BOOKMARK,		/* ^D */
	K_HISTORY,		/* ^H */
	K_SOURCE,		/* ^U */
	K_SAVE,			/* ^S */
	K_ZOOMIN, K_ZOOMOUT, K_ZOOM0,	/* ^+, ^-, ^0: the text's size */
	K_HOVER,		/* the pointer moved: it is over the pane at
				 * scr_mouse_x/y (and row/col), or scr_mouse_x
				 * is -1: it left */
	K_MOUSE2,		/* the middle button, or Shift and button 1, at
				 * scr_mouse_row/col: a link in a new window */
	K_DRAG,			/* button 1 held and moved on the pane: a
				 * selection from scr_drag_x/y (row/col), where
				 * it went down, to scr_mouse_x/y (row/col),
				 * which may be above or below the pane */
	K_DRAGEND,		/* ... and let go */
	K_COPY,			/* Ctrl-C: the selection to the clipboard */
	K_SELALL,		/* Ctrl-A: select the page */
	K_MENU,			/* button 3 on the pane at scr_mouse_x/y
				 * (row/col), or the Menu key or Shift-F10
				 * with scr_mouse_x -1: the pop-up menu */
	K_NEWTAB,		/* ^T: a new tab */
	K_CLOSETAB,		/* ^W: close the tab */
	K_NEXTTAB, K_PREVTAB,	/* ^Tab, ^PgDn; ^Shift-Tab, ^PgUp */
	K_MOUSETAB,		/* Ctrl and button 1 on the pane: the link
				 * there in a new tab */
	K_TAB1, K_TAB2, K_TAB3, K_TAB4, K_TAB5, K_TAB6, K_TAB7, K_TAB8,
	K_TAB9			/* Alt-1 to Alt-9: that tab */
};

/* cell attributes */
#define CA_BOLD		0x01
#define CA_UNDER	0x02
#define CA_REV		0x04
#define CA_LINK		0x08	/* a link's colour (underline without colour) */
#define CA_MARK		0x10	/* a find match's colour (reverse without) */
#define CA_ONDARK	0x20	/* on a dark box (scr_rect): colours as given */
#define CA_FIELD	0x40	/* a form's field (xmanx: [ ] and ( ) as boxes) */
#define CA_FG(i)	((i) << 8)	/* the page's colour i (scr_palette) */
#define CA_FG_OF(a)	(((a) >> 8) & 255)

extern int scr_rows, scr_cols;
extern enum term_cs scr_cs;
extern int scr_color;			/* 0: no colours even if available */
extern int scr_link_color;		/* ANSI colour 0-7 for links (6: cyan) */
extern int scr_mouse_row, scr_mouse_col;	/* where K_MOUSE was */
extern int scr_mouse_x, scr_mouse_y;	/* ... in the page's pane, in units */
extern int scr_drag_row, scr_drag_col;	/* where a K_DRAG's button went down */
extern int scr_drag_x, scr_drag_y;
extern int scr_proportional;		/* X11: draw the page in fonts (1) */
extern int scr_xft;			/* X11: TrueType through Xft, where built
					 * in and the server has RENDER (1) */
extern long scr_scroll_target;		/* where K_SCROLL goes */
extern int scr_field_pos, scr_field_clicks;	/* where K_FIELD was */
extern const char *scr_paste;		/* what K_PASTE inserts */
extern const char *scr_font;		/* X11: the font (NULL: "fixed") */
extern const char *scr_geometry;	/* X11: "COLSxROWS[+X+Y]" (NULL: 80x25) */
extern const char *scr_needs;		/* what scr_open needs, for errors */

/*
 * Take over the terminal: raw mode, terminfo, the alternate screen.
 * cs_env: "utf-8", "latin1", "ascii" or NULL to ask the terminal (a
 * cursor-position probe) and the locale. 0, or -1 (not a terminal).
 */
int scr_open(const char *cs_env);
void scr_close(void);

/* Check the window size: 1 when it changed (everything will be redrawn). */
int scr_check_size(void);

/* xmanx: fill the screen with the window, or (zoomed) put it back as it
 * was. 0, or -1 where there is no window to zoom. */
int scr_zoom(void);

/* the pointer over the pane: a hand (1) over a link, else the arrow.
 * Nothing on a terminal. */
void scr_pointer(int hand);

/* n bytes of text (in the screen's charset) for other programs: as the
 * primary selection (X11: what the middle button pastes; dragged over
 * text) or as the clipboard (copied). A terminal has neither. */
void scr_copy(const char *s, size_t n, int primary);

/* A pop-up menu of n items at the pointer ("" is a separating line):
 * the one chosen, or -1 (a terminal: always). */
int scr_menu(const char *const *items, int n);

/* the page's text bigger (dir 1), smaller (-1) or as it was (0): the
 * metrics change, and the caller lays the page out again. -1 when it
 * can't (a terminal, the end of the range). */
int scr_zoom_text(int dir);

/*
 * The page's text colours, 0xRRGGBB, for CA_FG(1..n): each screen shows
 * them as it can (a terminal: clear colours in its own eight, greys as
 * its text; X: the colour, darkened if too pale to read on white). The
 * array is the caller's and must stay until the next call.
 */
void scr_palette(const unsigned long *rgb, int n);

/* Build the next frame: */
void scr_erase(void);
/* text in the terminal's character set at row/col; returns the columns
 * used (it stops at the right edge) */
int scr_put(int row, int col, const char *s, int n, int attr);
void scr_fill(int row, int col, int ncols, int ch, int attr);
/* where the cursor is left (-1: hidden) */
void scr_cursor(int row, int col);
/* ... and send the differences. full: redraw everything. */
void scr_flush(int full);

/* The next key, waiting up to timeout_ms (-1: forever); -1 on timeout. */
int scr_getkey(int timeout_ms);

void scr_bell(void);

/* What the window is called (X11; a no-op on a terminal). */
void scr_title(const char *title);

/*
 * The window's own controls (X11; a terminal has none, and these do
 * nothing there): Back, Forward, Reload and Stop buttons, which send u,
 * f, r and z, a URL field, which sends G when clicked, and a scrollbar,
 * which sends K_SCROLL.
 */
void scr_url(const char *url);
void scr_scroll(long top, long rows, long total);
void scr_state(int can_back, int can_forward, int loading);

/*
 * The control area's buttons as the program's own, in place of a browser's
 * and its URL field (X11): n of them (8 at most), labels[i] sending
 * keys[i] when clicked; the labels must stay. Before scr_open. 1, or 0
 * where the screen has no buttons (a terminal): which also tells a
 * program whether it is in a window of its own. scr_button_on(): button
 * i can act (1) or is greyed.
 */
int scr_buttons(const char *const *labels, const int *keys, int n);
void scr_button_on(int i, int on);

/*
 * A URL being typed, with the cursor at pos, shown in the URL field: 1, or
 * 0 when the screen has no field (the caller shows it itself). NULL ends
 * the editing.
 */
int scr_url_edit(const char *text, int pos);
/* xmanx: highlight bytes from..to of the text being edited (none when
 * from == to), and offer them as the X PRIMARY selection. */
void scr_url_sel(int from, int to);

/*
 * The page in proportional fonts (X11): the layout measures with
 * scr_metrics(), and the page is drawn with scr_text() into a pane
 * scr_pane_w() x scr_pane_h() units (pixels) between the title row and
 * the status row; cells written over the pane (menus) lie on top of it.
 * NULL from scr_metrics(): a screen of cells only, where the page goes
 * through scr_put() like everything else.
 */
const struct lmetrics *scr_metrics(void);	/* (layout.h) */
int scr_pane_w(void);
int scr_pane_h(void);
/* A box under the page's text (X11; nothing on a terminal): at x, y of
 * the pane, w x h, filled with fill (0xRRGGBB; LBOX_NONE: not filled), a
 * border border units wide in border_rgb. Drawn before the text. */
void scr_rect(int x, int y, int w, int h, unsigned long fill, int border,
	unsigned long border_rgb);
/* ... one side of a box's border, x, y, w x h, in rgb (0xRRGGBB): side 1
 * + top, right, bottom, left, its corners cut on the diagonal to where
 * it meets the sides c0 and c1 wide (left and right of a top or bottom,
 * top and bottom of a side) */
void scr_side(int x, int y, int w, int h, unsigned long rgb, int side, int c0,
	int c1);
/* A picture (an image of scr_image_new) repeated as a box's background
 * (X11): its copies' top left corners at tx, ty of the pane and every
 * w x h of the picture from there, across and down (rep CSS_BR_*: or
 * only one row, column, copy), inside x, y, w x h. */
void scr_tile(int x, int y, int w, int h, void *img, int tx, int ty, int rep);
/* page text at x, y (the top of its line, whose baseline is ascent
 * below): attr CA_*, face LF_* */
void scr_text(int x, int y, int ascent, const char *s, int n, int attr,
	int face);

/*
 * Web fonts (@font-face), on the screens that draw TrueType (Windows,
 * TOS/x86): scr_webfonts() says whether this one does. scr_webfont():
 * the font of family k (css_text.family, 1-based; it comes in face's
 * bits 8-15 to scr_text and the metrics), bold and italic as said, from
 * data (a TrueType or OpenType file, n bytes, xmalloc'd: the screen's
 * from now on, freed by it): 1 when it is in use, 0 when it can't be.
 * scr_webfonts_clear(): the page's fonts go.
 */
int scr_webfonts(void);
int scr_webfont(int family, int bold, int italic, unsigned char *data, size_t n);
void scr_webfonts_clear(void);

/*
 * Images (X11; a terminal shows none). scr_pixels(): the format an
 * image's rows are to come in (image/pixels.h), or NULL when the screen
 * shows no images. scr_image_new(): an image w x h, with a mask if
 * masked, filled a row at a time by scr_image_row() (mask: a bit a pixel,
 * 1 shown; NULL: all of the row shown); NULL when it can't be made. Rows
 * not yet sent show as the background. scr_image_draw(): at x, y of the
 * pane, its top left, w x h; img NULL: a frame where one will be. attr:
 * CA_* (CA_REV: a selected link's highlight).
 */
#ifndef MANX_PIXELS_H		/* (C89 lets it be declared again; Helios C does not) */
struct px_format;
#endif
const struct px_format *scr_pixels(void);
void *scr_image_new(int w, int h, int masked);
void scr_image_row(void *img, int y, const unsigned char *px,
	const unsigned char *mask);
void scr_image_draw(void *img, int x, int y, int w, int h, int attr);
void scr_image_free(void *img);
/* What an image takes in the X server: its pixmap at the screen's depth
 * and its mask; what one w x h would take, before it is made. */
unsigned long scr_image_bytes(const void *img);
unsigned long scr_image_size(int w, int h, int masked);
/* Row y of an image again as RGBA, after scr_image_row: its pixels
 * partly transparent are blended with what's under them (a small
 * image's; others' stay all or nothing). */
void scr_image_alpha(void *img, int y, const unsigned char *rgba);

/* Leave the screen for a moment (e.g. to show a long message) and come
 * back. */
void scr_suspend(void);
void scr_resume(void);

#endif /* MANX_SCREEN_H */
