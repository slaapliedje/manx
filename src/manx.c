/*
 * manx.c - the terminal and X11 front end of Manx: the browser library
 * (browser/manx.h) put on a screen (frontend/screen.h). This file draws
 * the page the library lays out, reads the keys and the mouse and turns
 * them into the library's commands, and answers the library's questions
 * on the status line.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <unistd.h>
#include "os.h"
#include "doc.h"
#include "layout.h"
#include "screen.h"
#include "entropy.h"
#include "url.h"
#include "config.h"
#include "update.h"
#include "pageimg.h"
#include "utf8.h"
#include "manx.h"

#define PANE_OUT	8		/* the page's background goes this far
					 * out to the pane's sides (its inset) */
#define PM_URL		2		/* prompt_mask: in the window's URL field,
					 * if there is one */
#define DRAW_EVERY_MS	300		/* while pictures and style sheets come */

/* what the library shows: refreshed (fresh) on the way into each function
 * that reads it */
static const struct browser_state *st;

/* keys read while something else was going on, for the main loop */
static int g_keyq[16], g_nkeyq;
static int g_tab_w;			/* the title row's tabs: each one's width */
/* pictures coming in: when the page was last drawn, when the status (and
 * an image's new rows) last went out, and whether the frame has the image
 * being decoded */
static unsigned long g_img_drawn, g_img_flushed;
static int g_img_framed;

static void fresh(void)
{
	st = browser_state();
}

/* the screen's shape to the library */
static void tell_view(void)
{
	browser_view(scr_cols, scr_rows, scr_cs, scr_metrics(), scr_pane_w(),
		scr_pane_h(), scr_pixels() != NULL);
	browser_resized();
}

/* the link under the pointer (-1: none) */
static long link_under(void)
{
	return browser_link_under(scr_mouse_x, scr_mouse_y, scr_mouse_row,
		scr_mouse_col, 0);
}

static void draw(int full);
static void draw_status(void);
static size_t ch_prev(const char *b, size_t pos);
static int prompt_mask(const char *label, char *buf, size_t n, int flags);

/* the pointer has moved (K_HOVER): the link under it in the status line */
static void hover(void)
{
	if (browser_hover(scr_mouse_x, scr_mouse_y, scr_mouse_row, scr_mouse_col))
		draw(0);	/* (:hover: the page changed) */
	else {
		draw_status();
		scr_flush(0);
	}
}

/* the button held and moved (K_DRAG; end: K_DRAGEND): text selected */
static void drag(int end)
{
	browser_drag(scr_drag_x, scr_drag_y, scr_drag_row, scr_drag_col,
		scr_mouse_x, scr_mouse_y, scr_mouse_row, scr_mouse_col, end);
}

static const char help_html[] =
	"<title>Manx help</title><h1>Keys</h1><pre>"
	"Up/Down        previous/next link\n"
	"Right, Enter   follow the link\n"
	"Left, u, BkSp  back             f         forward\n"
	"~              the home page (xmanx: the Home button, Alt-Home)\n"
	"Tab/Shift-Tab  next/previous link anywhere\n"
	"Space, PgDn    page down        b, PgUp   page up\n"
	"j/k            line down/up     Home/End  top/bottom\n"
	"m              where the reading starts (past the site's menus)\n"
	"g              go to a URL, or search for words\n"
	"G              edit the current URL\n"
	"/              find             n/N       next/previous match\n"
	"=              page and link information\n"
	"r              reload           ^L        redraw\n"
	"a              bookmark this page  v      the bookmarks\n"
	"H              the pages of this run (history)\n"
	"F              the page's feed (or the site's, when its pages are\n"
	"               walled off or need JavaScript)\n"
	"\\              the page's source   s      save the page\n"
	"d              save the link's file (a file that isn't a page is\n"
	"               saved when followed: PDFs, archives...)\n"
	"w              xmanx: the link in a new window (also the middle\n"
	"               button, or Shift and a click)\n"
	"t              the link in a new tab (none selected: the home page)\n"
	"x              close the tab       { }      the tab before, after\n"
	"T              the tabs as a list\n"
	"R              the page through the reader service (reader = URL)\n"
	"p              print the page's text (print = lpr; else a file)\n"
	"C              the page's certificate: who vouched for the server\n"
	"z, Esc         stop loading, or stay when a page would go on\n"
	"q              quit\n"
	"Z              xmanx: the window fills the screen, or back\n"
	"</pre><p>In xmanx, a desktop browser's keys work too: F5 or ^R "
	"reloads, ^L or F6 edits the URL, ^F finds and F3 finds again, "
	"Alt-Left and Alt-Right (or the mouse's back and forward buttons) "
	"go back and forward, Alt-Home goes to the home page, ^T opens a tab, "
	"^W closes it, ^Tab and ^Shift-Tab (or ^PgDn, ^PgUp) move among the "
	"tabs, Alt-1 to Alt-9 pick one, and Ctrl and a click opens the link "
	"in a new tab (a click on a tab's name in the title row shows it, "
	"the middle button there closes it), ^D bookmarks, ^H is the history, ^U the "
	"source, ^S saves, ^+ and ^- change the text's size (^0: as it "
	"was), ^Q quits. The pointer over a link shows where it goes; "
	"dragging over text selects it (the middle button pastes it under "
	"X), ^C copies it (with nothing selected, the link's URL, or the "
	"page's), ^A selects the page, Esc lets the selection go. The "
	"right button (or the Menu key, Shift-F10) opens a menu of what "
	"can be done with the link under the pointer, the selection and "
	"the page.</p>"
	"<h1>Forms</h1><p>Select a field (Up/Down, Tab) and press Enter: "
	"type in a text field (Enter moves to the next; in the last one it "
	"sends the form), tick a checkbox, choose from a list, or press a "
	"button. A text area opens in $EDITOR (vi).</p>"
	"<h1>Settings</h1><p>In ~/.manx/config, one <i>key = value</i> a line "
	"(or as MANX_KEY in the environment):</p><pre>"
	"home = URL             the home page (~, the Home button; about:start;\n"
	"                       MANX_HOMEPAGE in the environment: MANX_HOME is\n"
	"                       the directory the files are in)\n"
	"start = URL            the start page (the home page)\n"
	"search = URL           where g sends words (DuckDuckGo Lite)\n"
	"charset = utf-8        the terminal's: utf-8, latin1, ascii\n"
	"color = off            no colours\n"
	"link_color = blue      links' colour (cyan; blue suits white)\n"
	"proportional = off     xmanx: the page in a fixed font\n"
	"xft = off              xmanx: the server's bitmap fonts, not TrueType\n"
	"cookies = off          no cookies\n"
	"cookies = all          cookies for other sites' pictures and sheets too\n"
	"                       (on: only the page's own site gets and sets them)\n"
	"block = off            ask the known advertising and tracking hosts too\n"
	"                       (~/.manx/block lists more, a host a line)\n"
	"agent = STRING         the User-Agent sent (Manx/VERSION (PLATFORM))\n"
	"gpc = off              don't send Sec-GPC: 1, the do-not-sell signal\n"
	"strip = off            keep utm_*, fbclid, gclid and the like in URLs\n"
	"proxy = HOST:PORT      an HTTP proxy for every page (http_proxy in the\n"
	"                       environment counts; off ignores it); no_proxy =\n"
	"                       NAMES are reached directly (localhost)\n"
	"reader = URL           R sends the page through a reader service, its\n"
	"                       URL on the end (http://frogfind.com/read.php?a=)\n"
	"print = COMMAND        p prints the page's text with it (lpr)\n"
	"restore = on           a run started without a URL opens the last\n"
	"                       run's tabs again\n"
	"default_charset = X    a page that says nothing and isn't UTF-8 is read as X\n"
	"                       (windows-1252; koi8-r, windows-1251, iso-8859-7, ...)\n"
	"hide = off             show the cookie bars and ad boxes the hide list\n"
	"                       hides (~/.manx/hide lists more, EasyList's ##)\n"
	"geometry = 120x40+0+0  xmanx: the window's columns, rows (and place;\n"
	"                       or: xmanx -geometry 120x40 URL)\n"
	"images = off           xmanx: no pictures, only their alt text\n"
	"downloads = DIR        where d and s save files (~/Downloads, or\n"
	"                       ~/.manx/downloads)\n"
	"image_kb = 8192        xmanx: pictures the X server holds at once; the\n"
	"                       farthest off the screen go first (0: all)\n"
	"stylesheets = off      ignore pages' &lt;style&gt; (what they hide shows)\n"
	"frames = off           don't fetch what an &lt;iframe&gt; shows: its source\n"
	"                       as a link\n"
	"javascript = on        run pages' scripts (new: many pages, not all)\n"
	"javascript_max_kb = N  no script larger than N KB (16384)\n"
	"javascript_ms = N      no script runs longer than N ms at once (15000)\n"
	"javascript_log = FILE  what they say and what goes wrong in them\n"
	"cache_kb = " CACHE_KB_TEXT "       the disk cache's size (0: none)\n"
	"cafile = FILE          the PEM bundle of trusted roots\n"
	"early_requests = off   send nothing before the certificate is "
	"checked\n"
	"transputer = off       don't share certificate checks with the "
	"ATW800/2's T425\n"
	"transputer_program = FILE  its program (tpsig.btl in ~/.manx)\n"
	"update_check = off     never ask once a day whether there's a newer "
	"Manx\n"
	"</pre><p>Start pages: <a href=\"about:start\">about:start</a>. "
	"A newer Manx: <a href=\"about:update\">about:update</a>.";



/* --- text for the terminal ---------------------------------------------- */

/* UTF-8 to the terminal's character set, into buf */
static void to_term(const char *s, char *buf, size_t n)
{
	size_t o = 0;

	while (*s && o + 5 < n) {
		if ((unsigned char)*s < 0x80 || scr_cs == TCS_UTF8) {
			buf[o++] = *s++;
			continue;
		}
		{
			unsigned long cp = utf8_get(&s);

			o += (size_t)translit(cp, scr_cs == TCS_LATIN1, buf + o);
		}
	}
	buf[o] = '\0';
}


/* --- drawing ------------------------------------------------------------ */

static int cell_attr(int sa, int link)
{
	int a = 0;

	if (sa & SA_BOLD)
		a |= CA_BOLD;
	if (sa & (SA_UNDER | SA_FIELD))
		a |= CA_UNDER;
	if (sa & SA_ONDARK)
		a |= CA_ONDARK;
	if (sa & SA_FIELD)
		a |= CA_FIELD;
	if (link) {
		/* (what a script alone makes of it looks as the page says) */
		if ((unsigned long)link > st->page->nlinks || st->page->links[link - 1].kind != LK_CLICK)
			a |= CA_LINK;
		if (link - 1 == st->sel && st->sel_shown)
			a |= CA_REV;
	}
	return a;
}


static void draw_line(int row, long ln)
{
	const struct page *p = st->page;
	const struct lline *l = &p->lines[ln];
	unsigned long off = l->off, end = l->off + l->len, s = l->span;
	int col = l->indent;

	while (off < end && col < scr_cols) {
		unsigned long next = end;
		const struct lspan *sp;

		s = layout_span_at(p, s, off);
		sp = &p->spans[s];
		if (s + 1 < p->nspans && p->spans[s + 1].off < end)
			next = p->spans[s + 1].off;
		col += scr_put(row, col, p->text + off, (int)(next - off),
			cell_attr(sp->attr, sp->link) | CA_FG(sp->color));
		off = next;
	}
	/* the selection's part of this line: reversed */
	if ((st->sel_lo < st->sel_hi) && st->sel_lo < end && st->sel_hi > l->off) {
		unsigned long lo = st->sel_lo, hi = st->sel_hi;

		off = l->off;
		s = l->span;
		col = l->indent;
		while (off < end && col < scr_cols) {
			unsigned long next = end, a, e;

			s = layout_span_at(p, s, off);
			if (s + 1 < p->nspans && p->spans[s + 1].off < end)
				next = p->spans[s + 1].off;
			a = off > lo ? off : lo;
			e = next < hi ? next : hi;
			if (a < e)
				scr_put(row, col + browser_text_cols(p->text + off, a - off),
					p->text + a, (int)(e - a), CA_REV);
			col += browser_text_cols(p->text + off, next - off);
			off = next;
		}
	}
	/* a find match on this line */
	if (ln == st->find_line && st->find[0]) {
		unsigned long m = (unsigned long)st->find_off;
		size_t k = strlen(st->find);
		int c = l->indent;
		const char *t = p->text + l->off;

		if (m >= l->off && m + k <= end) {
			/* its column: count the characters before it */
			if (scr_cs == TCS_UTF8) {
				const char *q = t;

				while (q < p->text + m) {
					unsigned long cp = utf8_get(&q);

					c += ucs_width(cp);
				}
			} else
				c += (int)(m - l->off);
			scr_put(row, c, p->text + m, (int)k, CA_MARK | CA_REV);
		}
	}
}


/* the images n bytes at s stand for, x across, sitting on the baseline
 * base */
static void draw_images(const struct page *p, int x, int base, const char *s, int n,
	int attr)
{
	for (; n >= LAYOUT_IMG_BYTES; s += LAYOUT_IMG_BYTES, n -= LAYOUT_IMG_BYTES) {
		long k = layout_image(p, s);

		if (k < 0) {
			int sw = layout_spacer_w(s);	/* (a grid's gap, a float's) */

			if (sw != LAYOUT_NO_SPACER)
				x += sw;
			continue;
		}
		scr_image_draw(pimg_screen(p, k), x, base - p->images[k].lift - p->images[k].h,
			p->images[k].w, p->images[k].h, attr);
		x += p->images[k].w;
	}
}


/* how wide text of line ln is, from byte off for n bytes, in its spans'
 * looks (fonts) */
static int text_w_px(const struct lline *l, unsigned long s, unsigned long off,
	unsigned long n)
{
	const struct page *p = st->page;
	unsigned long end = off + n;
	int w = 0;

	(void)l;
	while (off < end) {
		unsigned long next = end;
		const struct lspan *sp;

		s = layout_span_at(p, s, off);
		sp = &p->spans[s];
		if (s + 1 < p->nspans && p->spans[s + 1].off < end)
			next = p->spans[s + 1].off;
		w += browser_run_w(p, sp, p->text + off, (int)(next - off));
		off = next;
	}
	return w;
}


/* line ln of page p (the page, or a layer of it) in fonts, its top at y
 * in the pane, x0 across */
static void draw_line_px(const struct page *p, int x0, int y, long ln)
{
	const struct lline *l = &p->lines[ln];
	const struct lheight *lh = &p->heights[ln];
	unsigned long off = l->off, end = l->off + l->len, s = l->span;
	int x = x0 + l->indent;

	while (off < end) {
		unsigned long next = end;
		const struct lspan *sp;
		int a;

		s = layout_span_at(p, s, off);
		sp = &p->spans[s];
		if (s + 1 < p->nspans && p->spans[s + 1].off < end)
			next = p->spans[s + 1].off;
		/* (in fonts, italics and headings look like what they are:
		 * no underline standing in for them, as on a terminal) */
		/* (a grid cell's line keeps its own baseline) */
		a = sp->asc ? sp->asc : lh->ascent;

		if (sp->face & LF_IMAGE)
			draw_images(p, x, y + a, p->text + off, (int)(next - off),
				cell_attr(sp->attr, sp->link));	/* (pictures: no colour) */
		else
			scr_text(x, y, a, p->text + off, (int)(next - off),
				cell_attr(sp->attr & (sp->face & (LF_ITALIC | LF_HMASK) ?
				~SA_UNDER : 0xFF), sp->link) | CA_FG(sp->color),
				sp->face | sp->family << 8);
		x += browser_run_w(p, sp, p->text + off, (int)(next - off));
		off = next;
	}
	/* the selection's part of this line: its text again, reversed
	 * (pictures stay as they are) */
	if (p == st->page && (st->sel_lo < st->sel_hi) && st->sel_lo < end && st->sel_hi > l->off) {
		unsigned long lo = st->sel_lo, hi = st->sel_hi;

		off = l->off;
		s = l->span;
		x = x0 + l->indent;
		while (off < end) {
			unsigned long next = end, a, e;
			const struct lspan *sp;

			s = layout_span_at(p, s, off);
			sp = &p->spans[s];
			if (s + 1 < p->nspans && p->spans[s + 1].off < end)
				next = p->spans[s + 1].off;
			a = off > lo ? off : lo;
			e = next < hi ? next : hi;
			if (a < e && !(sp->face & LF_IMAGE))
				scr_text(x + browser_run_w(p, sp, p->text + off, (int)(a - off)),
					y, sp->asc ? sp->asc : lh->ascent, p->text + a,
					(int)(e - a), (cell_attr(sp->attr, 0)
					& ~(CA_UNDER | CA_FIELD)) | CA_REV, sp->face | sp->family << 8);
			x += browser_run_w(p, sp, p->text + off, (int)(next - off));
			off = next;
		}
	}
	/* a find match on this line */
	if (p == st->page && ln == st->find_line && st->find[0]) {
		unsigned long mo = (unsigned long)st->find_off;
		size_t k = strlen(st->find);

		if (mo >= l->off && mo + k <= end) {
			unsigned long ms = layout_span_at(p, l->span, mo);

			scr_text(l->indent + text_w_px(l, l->span, l->off, mo - l->off),
				y, p->spans[ms].asc ? p->spans[ms].asc : lh->ascent,
				p->text + mo, (int)k, CA_MARK | CA_REV,
				p->spans[ms].face | p->spans[ms].family << 8);
		}
	}
}


/* background picture k of the page (lbox.bgi) over a box whose border
 * box is at x, y of the pane, w x h, and out more to each side */
static void draw_bg_pic(unsigned k, int x, long y, int w, long h, int out)
{
	const struct lbgimg *g;
	void *img;
	int iw, ih;
	long ax, ay, aw, ah, tx, ty;

	if (k == 0 || k > st->page->nbgimgs || (img = pimg_bg_screen(st->page, k, &iw, &ih)) == NULL)
		return;
	g = &st->page->bgimgs[k - 1];
	/* placed in its padding box, or the window (fixed) */
	if (g->fixed) {
		ax = ay = 0;
		aw = scr_pane_w();
		ah = scr_pane_h();
	} else {
		ax = x + g->in[3];
		ay = y + g->in[0];
		aw = w - g->in[1] - g->in[3];
		ah = h - g->in[0] - g->in[2];
	}
	tx = ax + (g->pct[0] ? g->pos[0] * (aw - iw) / 1000 : g->pos[0]);
	ty = ay + (g->pct[1] ? g->pos[1] * (ah - ih) / 1000 : g->pos[1]);
	scr_tile(x - out, (int)y, w + 2 * out, (int)h, img, (int)tx, (int)ty, g->rep);
}


/* page p's layers (positioned elements), its line 0's top at y0 in the
 * pane, x0 across, in z order, each one's boxes, then its lines, then its
 * own layers; h: the pane's height */
static void draw_layers(struct page *p, int x0, long y0, int h)
{
	unsigned long i, n = p->nlayers;
	long *ord = browser_layer_order(p);

	if (ord == NULL)
		return;
	for (i = 0; i < n; i++) {
		struct llayer *ly = &p->layers[ord[i]];
		struct page *lp = &ly->pg;
		long ly0 = browser_layer_y(p, ly, y0, h), top;
		int lx = (ly->fixed ? 0 : x0) + ly->x;
		unsigned long b, ln;

		for (b = 0; b < lp->nboxes * LBOX_KINDS; b++) {
			const struct lbox *bx = &lp->boxes[b % lp->nboxes];
			long by = ly0 + browser_line_top(lp, bx->line) + bx->dy;

			if (bx->kind == b / lp->nboxes && by < h && by + bx->h > 0) {
				if (bx->side)
					scr_side(lx + bx->x, (int)by, bx->w, (int)bx->h, bx->bg,
						bx->side, bx->cut[0], bx->cut[1]);
				else
					scr_rect(lx + bx->x, (int)by, bx->w, (int)bx->h, bx->bg,
						bx->border, bx->border_rgb);
				draw_bg_pic(bx->bgi, lx + bx->x, by, bx->w, bx->h, 0);
			}
		}
		if (lp->heights)
			for (ln = 0; ln < lp->nlines; ln++) {
				top = ly0 + browser_line_top(lp, ln);
				if (top >= h)
					break;
				if (top + lp->heights[ln].height + lp->heights[ln].over > 0)
					draw_line_px(lp, lx, (int)top, (long)ln);
			}
		draw_layers(lp, lx, ly0, h);
	}
	xfree(ord);
}


/* the tabs on the title row, in width columns: each one's number and
 * title, the current one plain among the reversed others */
static void draw_tabs(int width)
{
	int i, col = 0;
	char lab[200], buf[220];

	g_tab_w = width / st->ntabs;
	if (g_tab_w < 4)
		g_tab_w = 4;
	for (i = 0; i < st->ntabs && col < width; i++) {
		int a = i == st->tab ? CA_BOLD : CA_REV;
		size_t n;

		to_term(browser_tab_label(i), lab, sizeof lab);
		snprintf(buf, sizeof buf, " %d %s", i + 1, lab);
		n = strlen(buf);
		while (n > 0 && browser_text_cols(buf, n) > g_tab_w - 1)
			n = ch_prev(buf, n);
		scr_fill(0, col, g_tab_w, ' ', a);
		scr_put(0, col, buf, (int)n, a);
		col += g_tab_w;
	}
}


/* the status line: the library's text, the message in the terminal's set */
static void draw_status(void)
{
	char raw[512], buf[512];
	int r = scr_rows - 1;

	fresh();
	scr_fill(r, 0, scr_cols, ' ', 0);
	browser_status(raw, sizeof raw);
	if (st->msg[0])
		to_term(raw, buf, sizeof buf);
	else
		snprintf(buf, sizeof buf, "%s", raw);
	scr_put(r, 0, buf, (int)strlen(buf), 0);
}


static void draw(int full)
{
	char title[300], pos[40];
	const char *t;
	int i, n, rows = browser_view_rows();

	fresh();
	scr_erase();
	/* the page's colours, as the screen shows them */
	scr_palette(st->page ? st->page->palette : NULL, st->page ? st->page->npalette : 0);
	/* the title bar: title, and where we are */
	t = st->title;
	to_term(*t ? t : st->url, title, sizeof title);
	if (st->page == NULL || st->page->nlines <= (unsigned long)rows)
		pos[0] = '\0';
	else
		sprintf(pos, " %ld%%%s", (st->top + rows >= (long)st->page->nlines ?
			100L : (st->top + rows) * 100 / (long)st->page->nlines),
			st->truncated ? " (truncated)" : "");
	if (st->loading)
		snprintf(pos, sizeof pos, " loading %lu KB", st->bytes / 1024);
	scr_fill(0, 0, scr_cols, ' ', CA_REV);
	n = (int)strlen(pos);
	if (st->ntabs > 1)
		draw_tabs(scr_cols - n);
	else
		scr_put(0, 0, title, (int)strlen(title), CA_REV | CA_BOLD);
	scr_put(0, scr_cols - n, pos, n, CA_REV);
	scr_title(title);
	if (st->page && scr_metrics() && st->page->heights) {
		/* in fonts: lines as tall as they are, down to the pane's
		 * bottom, the last one cut off there (a line with a tall
		 * picture in it would otherwise show nothing until the whole
		 * picture fits) */
		int y = 0, h = scr_pane_h();
		long ln;
		const long *tops = layout_tops(st->page);

		if (tops) {
			long y0 = tops[st->top];
			unsigned long b;

			/* the page's background, then the boxes under the text:
			 * blocks', tables' and cells' backgrounds and borders */
			/* (the page's background: the page's, scrolled with
			 * it, so that only the strip a scroll uncovers is
			 * painted again; out to the pane's sides) */
			long ph = tops[st->page->nlines] + h;

			if (st->page->page_bg != LBOX_NONE)
				scr_rect(-PANE_OUT, (int)-y0, scr_pane_w() + 2 * PANE_OUT, (int)ph,
					st->page->page_bg, 0, 0);
			if (st->page->page_bgi)
				draw_bg_pic(st->page->page_bgi, 0, -y0, scr_pane_w(), ph, PANE_OUT);
			/* (blocks', then floats', then inline boxes') */
			for (b = 0; b < st->page->nboxes * LBOX_KINDS; b++) {
				const struct lbox *bx = &st->page->boxes[b % st->page->nboxes];
				long by;

				if (bx->line > st->page->nlines || bx->kind != b / st->page->nboxes)
					continue;
				by = tops[bx->line] - y0 + bx->dy;
				if (by < h && by + bx->h > 0) {
					if (bx->side)
						scr_side(bx->x, (int)by, bx->w, (int)bx->h, bx->bg,
							bx->side, bx->cut[0], bx->cut[1]);
					else
						scr_rect(bx->x, (int)by, bx->w, (int)bx->h, bx->bg,
							bx->border, bx->border_rgb);
					draw_bg_pic(bx->bgi, bx->x, by, bx->w, bx->h, 0);
				}
			}
			/* lines above whose tall content (a cell's picture)
			 * reaches down into view */
			for (ln = st->top; ln > 0 && y0 - tops[ln] < st->page->max_over; ln--)
				;
			for (; ln < st->top; ln++)
				if (tops[ln + 1] + st->page->heights[ln].over > y0)
					draw_line_px(st->page, 0, (int)(tops[ln] - y0), ln);
		}
		for (ln = st->top; ln < (long)st->page->nlines && y < h; ln++) {
			draw_line_px(st->page, 0, y, ln);
			y += st->page->heights[ln].height;
		}
		/* positioned elements, over it all */
		if (tops)
			draw_layers(st->page, 0, -tops[st->top], h);
	} else if (st->page)
		for (i = 0; i < rows; i++) {
			long ln = st->top + i;

			if (ln >= (long)st->page->nlines)
				break;
			draw_line(1 + i, ln);
		}
	draw_status();
	/* the window's controls, where there are any */
	scr_url(st->url);
	scr_scroll(st->top, rows, st->page ? (long)st->page->nlines : 0);
	scr_state(st->can_back, st->can_forward, st->loading || st->busy);
	scr_cursor(-1, -1);
	scr_flush(full);
}


/* a click on the title row's tabs (col): the tab there shown, or (the
 * middle button) closed */
static void tab_click(int col, int close)
{
	int n = g_tab_w > 0 ? col / g_tab_w : -1;

	fresh();
	if (n < 0 || n >= st->ntabs)
		return;
	if (close)
		browser_tab_close(n);
	else
		browser_tab_switch(n);
}


/* a menu over the page: the chosen item, or -1 */
static int menu(const char *title, char **items, int n, int cur)
{
	int rows = scr_rows - 4, w = (int)strlen(title), i, top = 0, k;

	if (rows > n)
		rows = n;
	for (i = 0; i < n; i++)
		if ((int)strlen(items[i]) > w)
			w = (int)strlen(items[i]);
	if (w > scr_cols - 6)
		w = scr_cols - 6;
	if (cur < 0 || cur >= n)
		cur = 0;
	for (;;) {
		int r0 = 1 + (scr_rows - 2 - rows - 2) / 2, c0 = (scr_cols - w - 4) / 2;

		if (cur < top)
			top = cur;
		if (cur >= top + rows)
			top = cur - rows + 1;
		draw(0);
		scr_fill(r0, c0, w + 4, ' ', CA_REV);
		scr_put(r0, c0 + 2, title, (int)strlen(title) > w ? w
			: (int)strlen(title), CA_REV | CA_BOLD);
		for (i = 0; i < rows; i++) {
			char buf[400];
			int a = top + i == cur ? CA_REV : 0;

			to_term(items[top + i], buf, sizeof buf);
			scr_fill(r0 + 1 + i, c0, w + 4, ' ', CA_REV);
			scr_fill(r0 + 1 + i, c0 + 1, w + 2, ' ', a ? 0 : 0);
			scr_put(r0 + 1 + i, c0 + 2, buf, (int)strlen(buf) > w ? w
				: (int)strlen(buf), a ? CA_REV : 0);
		}
		scr_fill(r0 + 1 + rows, c0, w + 4, ' ', CA_REV);
		scr_flush(0);
		k = scr_getkey(-1);
		switch (k) {
		case K_UP: case 'k':
			if (cur > 0)
				cur--;
			break;
		case K_DOWN: case 'j':
			if (cur + 1 < n)
				cur++;
			break;
		case K_PGUP: case 'b':
			cur = cur > rows ? cur - rows : 0;
			break;
		case K_PGDN: case ' ':
			cur = cur + rows < n ? cur + rows : n - 1;
			break;
		case K_HOME:
			cur = 0;
			break;
		case K_END:
			cur = n - 1;
			break;
		case '\r': case K_RIGHT:
			return cur;
		case 27: case 7: case 3: case K_LEFT: case 'q': case K_CLOSE:
			return -1;
		}
	}
}


/* a click: on a link, follow it */
static void click(int row, int col)
{
	long k;

	(void)row;
	(void)col;
	fresh();
	k = link_under();
	if (k < 0)
		return;
	browser_select(k);
	browser_show_sel();	/* (a field clicked into: marked as it's used) */
	draw(0);
	browser_follow();
}


/* --- prompt ----------------------------------------------------------- */

/* a yes/no question on the status line; a key answers it, not the mouse
 * (in a window, the click that gives it the keyboard would say no) */
static int confirm(const char *question)
{
	int k;

	draw(0);
	do {
		int r = scr_rows - 1;

		scr_fill(r, 0, scr_cols, ' ', 0);
		scr_put(r, 0, question, (int)strlen(question), CA_BOLD);
		scr_cursor(r, (int)strlen(question) < scr_cols ?
			(int)strlen(question) : scr_cols - 1);
		scr_flush(0);
		k = scr_getkey(-1);
	} while (k < 0 || (k >= K_MOUSE && k != K_CLOSE));
	scr_cursor(-1, -1);
	return k == 'y' || k == 'Y';
}


static void status_line(const char *s)
{
	int r = scr_rows - 1, n = (int)strlen(s);

	scr_fill(r, 0, scr_cols, ' ', 0);
	scr_put(r, 0, s, n < scr_cols ? n : scr_cols, CA_BOLD);
	scr_flush(0);
}


/*
 * The random seed from the timing of keys typed now, as `manxtrust seed`
 * makes it: the gap before each key, two bits; none for a held key's
 * repeats, which come evenly, or for keys read together (their timing is
 * lost: over telnet one read can bring several, which is also why the
 * screen's entropy_event, counting reads, isn't counted on). Esc stops.
 */
static void seed_keys(void)
{
	unsigned long t0, t;
	int k, prev = -1, bits = 0, keys = 0;
	char buf[120];

	/* (keys typed while the store was built) */
	while ((k = scr_getkey(0)) >= 0 && k != K_CLOSE)
		;
	t0 = os_usec();
	while (bits < ENTROPY_NEEDED) {
		int i, n;

		n = snprintf(buf, sizeof buf, "Type random keys, unevenly: [");
		for (i = 0; i < 30; i++)
			buf[n++] = i < bits * 30 / ENTROPY_NEEDED ? '#' : '.';
		snprintf(buf + n, sizeof buf - (size_t)n, "] %d  (Esc: stop)", keys);
		status_line(buf);
		k = scr_getkey(-1);
		if (k == 27 || k == K_CLOSE)
			break;
		if (k < 0 || k >= K_MOUSE)	/* (the mouse, the window) */
			continue;
		t = os_usec() - t0;
		t0 += t;
		entropy_add(&k, sizeof k, 0);
		if (t < 20000UL || (k == prev && t < 150000UL))
			continue;
		entropy_add(&t, sizeof t, 2);
		bits += 2;
		keys++;
		prev = k;
	}
	if (bits >= ENTROPY_NEEDED) {
		entropy_save();
		/* keys still coming as the bar fills are typing, not commands
		 * (a q would quit): they go by until a second and a half
		 * passes without one */
		status_line("Seeded: HTTPS is ready.");
		while ((k = scr_getkey(1500)) >= 0 && k != K_CLOSE)
			;
	}
}


static int prompt(const char *label, char *buf, size_t n)
{
	return prompt_mask(label, buf, n, 0);
}


/* What's typed is in the terminal's charset: on a UTF-8 terminal a
 * character is several bytes, moved over and deleted whole, and a column
 * or two wide (none for a combining mark) */
static size_t ch_prev(const char *b, size_t pos)
{
	if (pos == 0)
		return 0;
	pos--;
	if (scr_cs == TCS_UTF8)
		while (pos > 0 && ((unsigned char)b[pos] & 0xC0) == 0x80)
			pos--;
	return pos;
}


static size_t ch_next(const char *b, size_t pos, size_t len)
{
	if (pos >= len)
		return len;
	pos++;
	if (scr_cs == TCS_UTF8)
		while (pos < len && ((unsigned char)b[pos] & 0xC0) == 0x80)
			pos++;
	return pos;
}


static int ch_cols(const char *b, size_t n)
{
	const char *s = b, *e = b + n;
	int w = 0;

	if (scr_cs != TCS_UTF8)
		return (int)n;
	while (s < e) {
		if ((unsigned char)*s < 0x80) {
			s++;
			w++;
		} else {
			int k = ucs_width(utf8_get(&s));

			w += k > 0 ? k : 0;
		}
	}
	return w;
}


/* A line editor on the status line (or, with PM_URL, in the window's URL
 * field): 1 when Enter was pressed. */
static int prompt_mask(const char *label, char *buf, size_t n, int flags)
{
	size_t len = strlen(buf), pos = len;
	size_t sa = 0, sb = 0;		/* xmanx: a selection, sa < sb */
	int r = scr_rows - 1, lw = (int)strlen(label), skip = 0;
	static char stars[1024];

	for (;;) {
		int k, avail = scr_cols - lw - 1, start = 0;

		/* show the part around the cursor */
		if (ch_cols(buf, pos) > avail) {
			size_t st = 0;

			while (st < pos && ch_cols(buf + st, pos - st) > avail)
				st = ch_next(buf, st, len);
			start = (int)st;
		}
		draw_status();
		if ((flags & PM_URL) && scr_url_edit(buf, (int)pos)) {
			scr_url_sel((int)sa, (int)sb);
			scr_cursor(-1, -1);
		}
		else {
			scr_fill(r, 0, scr_cols, ' ', 0);
			scr_put(r, 0, label, lw, CA_BOLD);
			if (flags & BROWSER_PROMPT_MASK) {
				memset(stars, '*', len < sizeof stars ? len
					: sizeof stars - 1);
				scr_put(r, lw, stars + start, (int)len - start, 0);
			} else
				scr_put(r, lw, buf + start, (int)len - start, 0);
			scr_cursor(r, lw + ch_cols(buf + start, pos - (size_t)start));
		}
		scr_flush(0);
		k = scr_getkey(-1);
		switch (k) {
		case K_HOVER: case K_MOUSE2:	/* (the pointer: nothing here) */
		case K_DRAG: case K_DRAGEND: case K_MENU:
			continue;
		case K_COPY:			/* the selection, else all of it */
			if (sa < sb)
				scr_copy(buf + sa, sb - sa, 0);
			else
				scr_copy(buf, len, 0);
			continue;
		case K_SELALL:
			sa = 0;
			sb = pos = len;
			scr_url_sel((int)sa, (int)sb);
			continue;
		case K_FIND: k = 6; break;	/* a window's chords, as the
		case K_BOOKMARK: k = 4; break;	 * editing keys they are here */
		case K_SOURCE: k = 21; break;
		case K_HISTORY: k = 8; break;
		}
		/* a selection: typing, pasting or deleting replaces it; any
		 * other key lets it go */
		if (sa < sb && k >= 0) {
			int del = k == 8 || k == 127 || k == K_DEL || k == 4;

			if (del || k == K_PASTE || (k >= 32 && k < 256)) {
				memmove(buf + sa, buf + sb, len - sb + 1);
				len -= sb - sa;
				pos = sa;
			}
			sa = sb = 0;
			if (del)
				continue;
		}
		switch (k) {
		case K_FIELD:			/* xmanx: a click in the field */
			if (scr_field_clicks >= 2) {
				sa = 0;
				sb = pos = len;
			} else {
				size_t p = 0;

				while (p < len && p < (size_t)scr_field_pos)
					p = ch_next(buf, p, len);
				pos = p;
			}
			break;
		case K_PASTE: {			/* xmanx: a middle click */
			const unsigned char *s = (const unsigned char *)scr_paste;

			for (; *s && len + 1 < n; s++) {
				if (*s < 32 || *s == 127)
					continue;	/* (a newline, a tab) */
				/* (a UTF-8 character that won't fit whole stops it) */
				if (*s >= 0xC0 && len + 1 + (*s >= 0xF0 ? 3
					: *s >= 0xE0 ? 2 : 1) >= n)
					break;
				memmove(buf + pos + 1, buf + pos, len - pos + 1);
				buf[pos++] = (char)*s;
				len++;
			}
			break;
		}
		case '\r':
			scr_cursor(-1, -1);
			if (flags & PM_URL)
				scr_url_edit(NULL, 0);
			return 1;
		case 27: case 7: case 3: case K_CLOSE:
			scr_cursor(-1, -1);
			if (flags & PM_URL)
				scr_url_edit(NULL, 0);
			return 0;
		case 8: case 127:
			if (pos) {
				size_t p0 = ch_prev(buf, pos);

				memmove(buf + p0, buf + pos, len - pos + 1);
				len -= pos - p0;
				pos = p0;
			}
			break;
		case K_DEL: case 4:
			if (pos < len) {
				size_t p1 = ch_next(buf, pos, len);

				memmove(buf + pos, buf + p1, len - p1 + 1);
				len -= p1 - pos;
			}
			break;
		case K_LEFT: case 2:
			pos = ch_prev(buf, pos);
			break;
		case K_RIGHT: case 6:
			pos = ch_next(buf, pos, len);
			break;
		case K_HOME: case 1:
			pos = 0;
			break;
		case K_END: case 5:
			pos = len;
			break;
		case 21:			/* ^U */
			buf[0] = '\0';
			len = pos = 0;
			break;
		case 11:			/* ^K */
			buf[pos] = '\0';
			len = pos;
			break;
		default:
			if (k < 32 || k >= 256 || k == 127)
				break;
			/* (a UTF-8 character that won't fit whole isn't begun) */
			if (scr_cs == TCS_UTF8 && (k & 0xC0) == 0x80 && skip) {
				skip--;
				break;
			}
			if (scr_cs == TCS_UTF8 && k >= 0xC0) {
				int more = k >= 0xF0 ? 3 : k >= 0xE0 ? 2 : 1;

				if (len + 1 + (size_t)more >= n) {
					skip = more;
					break;
				}
			}
			if (len + 1 < n) {
				memmove(buf + pos + 1, buf + pos, len - pos + 1);
				buf[pos++] = (char)k;
				len++;
			}
		}
	}
}


/* the middle button, or Shift and a click: the link there in a new window */
static void click2(void)
{
	long k;

	fresh();
	k = link_under();
	if (k >= 0)
		browser_new_window(k);
}


/* a key that only moves the view (scrolling, the selected link): done,
 * 1; else 0 */
static int view_key(int k)
{
	if (k >= 0)
		browser_moved();	/* (the user has moved: stay put) */
	switch (k) {
	case K_WHEELUP:
		browser_scroll_lines(-3);
		return 1;
	case K_WHEELDN:
		browser_scroll_lines(3);
		return 1;
	case K_SCROLL:
		browser_scroll_to(scr_scroll_target);
		return 1;
	case K_DOWN:
		browser_move_link(1);
		return 1;
	case K_UP:
		browser_move_link(-1);
		return 1;
	case '\t':
		browser_jump_link(1);
		return 1;
	case K_BTAB:
		browser_jump_link(-1);
		return 1;
	case ' ': case K_PGDN: case 6:
		browser_scroll_page(1);
		return 1;
	case 'b': case K_PGUP: case 2:
		browser_scroll_page(-1);
		return 1;
	case 'j': case 5:
		browser_scroll_lines(1);
		return 1;
	case 'k': case 25:
		browser_scroll_lines(-1);
		return 1;
	case K_HOME: case '<':
		browser_scroll_end(-1);
		return 1;
	case K_END: case '>':
		browser_scroll_end(1);
		return 1;
	case 'm':
		browser_to_main();
		return 1;
	case 12:
		draw(1);
		return 1;
	}
	return 0;
}


/* --- the pop-up menu (button 3, the Menu key, Shift-F10) ----------------- */

enum { M_OPEN = 1, M_NEWWIN, M_SAVELINK, M_COPYURL, M_COPY, M_SELALL, M_BACK,
	M_FORWARD, M_RELOAD, M_HOME, M_BOOKMARK, M_SOURCE, M_SAVE, M_READER,
	M_PRINT, M_CERT, M_NEWTAB, M_TABNEW, M_TABCLOSE };

/* what can be done with the link under the pointer (or the selected
 * one, from the keyboard), the selection and the page, in a menu the
 * window shows; then doing it */
static void context_menu(void)
{
	const char *items[24];
	int acts[24], n = 0, c;
	long k = -1;

	fresh();
	if (st->page == NULL)
		return;
	if (scr_mouse_x >= 0 || scr_mouse_row >= 0)
		k = link_under();
	else if (browser_link_visible(st->sel) && st->sel_shown)
		k = st->sel;
	if (k >= 0 && st->page->links[k].kind != LK_HREF)
		k = -1;
#define ITEM(s, a) (items[n] = (s), acts[n++] = (a))
	if (k >= 0) {
		ITEM("Open the link", M_OPEN);
		ITEM("Open it in a new tab", M_NEWTAB);
		ITEM("Open it in a new window", M_NEWWIN);
		ITEM("Save the link's file", M_SAVELINK);
		ITEM("Copy the link's URL", M_COPYURL);
		ITEM("", 0);
	}
	if ((st->sel_lo < st->sel_hi))
		ITEM("Copy", M_COPY);
	ITEM("Select all", M_SELALL);
	ITEM("", 0);
	if (st->can_back)
		ITEM("Back", M_BACK);
	if (st->can_forward)
		ITEM("Forward", M_FORWARD);
	ITEM("Reload", M_RELOAD);
	ITEM("Home", M_HOME);
	ITEM("", 0);
	ITEM("New tab", M_TABNEW);
	if (st->ntabs > 1)
		ITEM("Close this tab", M_TABCLOSE);
	ITEM("", 0);
	ITEM("Bookmark this page", M_BOOKMARK);
	ITEM("View the source", M_SOURCE);
	ITEM("Save the page", M_SAVE);
	ITEM("Print", M_PRINT);
	if (st->reader)
		ITEM("Reader view", M_READER);
	if (st->tls)
		ITEM("The certificate", M_CERT);
#undef ITEM
	c = scr_menu(items, n);
	if (c < 0)
		return;
	switch (acts[c]) {
	case M_OPEN:
		browser_select(k);
		browser_show_sel();
		draw(0);
		browser_follow();
		break;
	case M_NEWWIN:
		browser_new_window(k);
		break;
	case M_NEWTAB:
		browser_tab_new_link(k);
		break;
	case M_TABNEW:
		browser_tab_new(NULL);
		break;
	case M_TABCLOSE:
		browser_tab_close(-1);
		break;
	case M_SAVELINK:
		browser_download_link(k);
		break;
	case M_COPYURL:
		browser_copy_link(k);
		break;
	case M_COPY:
		browser_copy_selection();
		break;
	case M_SELALL:
		browser_select_all();
		break;
	case M_BACK:
		browser_back();
		break;
	case M_FORWARD:
		browser_forward();
		break;
	case M_RELOAD: case M_HOME:	/* (the main loop's r, ~: queued as keys) */
		if (g_nkeyq < (int)(sizeof g_keyq / sizeof g_keyq[0]))
			g_keyq[g_nkeyq++] = acts[c] == M_HOME ? K_HOMEPAGE : K_RELOAD;
		break;
	case M_BOOKMARK:
		browser_bookmark();
		break;
	case M_SOURCE:
		browser_view_source();
		break;
	case M_SAVE:
		browser_save_page();
		break;
	case M_PRINT:
		browser_print();
		break;
	case M_READER:
		browser_reader();
		break;
	case M_CERT:
		browser_go("about:certificate");
		break;
	}
}


static int next_key(int timeout)
{
	int k;

	if (g_nkeyq == 0)
		return scr_getkey(timeout);
	k = g_keyq[0];
	memmove(g_keyq, g_keyq + 1, (size_t)--g_nkeyq * sizeof g_keyq[0]);
	return k;
}


/*
 * The library's turn-taking: while a page loads (FETCH) or a script runs
 * (SCRIPT), z, Esc, ^C, ^G, q and the window closing stop it; the other
 * keys wait for the main loop (not a click or the scrollbar: where they
 * were may move). While an image is fetched or decoded (WORK, SHOWN),
 * keys that only move the view are done there and then; any other stops
 * the image (it goes on later) and waits. What has come of the image is
 * shown now and then.
 */
static int poll(void *ctx, int what)
{
	unsigned long now;
	int k;

	(void)ctx;
	if (what == BROWSER_POLL_FETCH || what == BROWSER_POLL_SCRIPT) {
		while ((k = scr_getkey(0)) >= 0) {
			if (k == 'z' || k == 27 || k == 3 || k == 7 || k == 'q'
				|| k == K_CLOSE)
				return -1;
			if (k != K_MOUSE && k != K_SCROLL && k != K_HOVER && k != K_MOUSE2
				&& k != K_DRAG && k != K_DRAGEND
				&& g_nkeyq < (int)(sizeof g_keyq / sizeof g_keyq[0]))
				g_keyq[g_nkeyq++] = k;
		}
		return 0;
	}
	while ((k = scr_getkey(0)) >= 0) {
		if (k == K_HOVER) {
			hover();
			continue;
		}
		if (view_key(k)) {
			draw(0);
			g_img_framed = 1;
			continue;
		}
		if (g_nkeyq < (int)(sizeof g_keyq / sizeof g_keyq[0]))
			g_keyq[g_nkeyq++] = k;
		return -1;
	}
	now = os_msec();
	if (what == BROWSER_POLL_SHOWN) {
		/* the image's rows as they come: a frame once it is in one,
		 * then only the new rows go out (a frame is the whole page
		 * again: a slow machine's decoding would be mostly that) */
		if ((!g_img_framed && now - g_img_drawn > DRAW_EVERY_MS)
			|| now - g_img_drawn > 3000) {
			g_img_drawn = g_img_flushed = now;
			g_img_framed = 1;
			draw(0);
		} else if (g_img_framed && now - g_img_flushed > 400) {
			g_img_flushed = now;
			draw_status();
			scr_flush(0);
		}
	} else if (now - g_img_flushed > 1000) {
		/* a fetch: how far it is (the page itself stays as it is) */
		g_img_flushed = now;
		draw_status();
		scr_flush(0);
	}
	return 0;
}


/* --- the library's callbacks --------------------------------------------- */

static void cb_redraw(void *ctx, int full)
{
	(void)ctx;
	draw(full);
}

static int cb_prompt(void *ctx, const char *label, char *buf, size_t n, int flags)
{
	(void)ctx;
	return prompt_mask(label, buf, n, flags);
}

static int cb_confirm(void *ctx, const char *question)
{
	(void)ctx;
	return confirm(question);
}

static int cb_menu(void *ctx, const char *title, char **items, int n, int cur)
{
	(void)ctx;
	return menu(title, items, n, cur);
}

static void cb_status(void *ctx, const char *s)
{
	(void)ctx;
	status_line(s);
}

static void cb_seed(void *ctx)
{
	(void)ctx;
	seed_keys();
}

static void cb_copy(void *ctx, const char *s, size_t n, int primary)
{
	(void)ctx;
	scr_copy(s, n, primary);
}

static void cb_pointer(void *ctx, int hand)
{
	(void)ctx;
	scr_pointer(hand);
}

static void cb_bell(void *ctx)
{
	(void)ctx;
	scr_bell();
}

#ifndef MANX_TOS
/* a textarea's text in $VISUAL/$EDITOR (vi; Windows: notepad): the new
 * text, or NULL (no editor: it is asked for on the status line) */
static char *cb_edit(void *ctx, const char *text)
{
	const char *ed = getenv("VISUAL");
	char path[600], cmd[800];
	unsigned char *got;
	size_t n;

	(void)ctx;
	if (ed == NULL || !*ed)
		ed = getenv("EDITOR");
	if (ed == NULL || !*ed)
#ifdef _WIN32
		ed = "notepad";
#else
		ed = "vi";
#endif
	if (os_datapath(path, sizeof path, "textarea.txt") == NULL
		|| os_write_file(path, text, strlen(text), 0600) < 0)
		return NULL;
	snprintf(cmd, sizeof cmd, "%s %s", ed, path);
	scr_suspend();
	n = (size_t)system(cmd);
	scr_resume();
	(void)n;
	if ((got = os_read_file(path, &n)) != NULL) {
		char *t = (char *)got;

		t[n] = '\0';
		while (n && (t[n - 1] == '\n' || t[n - 1] == '\r'))
			t[--n] = '\0';
	} else
		got = (unsigned char *)xstrdup(text);	/* (unchanged) */
	remove(path);
	return (char *)got;
}
#endif

#if !defined(_WIN32) && !defined(MANX_TOS)
/* a command with the screen left to it (print) */
static int cb_run(void *ctx, const char *command)
{
	int rc;

	(void)ctx;
	scr_suspend();
	rc = system(command);
	scr_resume();
	return rc;
}
#endif

static const struct browser_cb callbacks = {
	NULL, cb_redraw, poll, cb_prompt, cb_confirm, cb_menu, cb_status, cb_seed,
#ifndef MANX_TOS
	cb_edit,
#else
	NULL,
#endif
#if !defined(_WIN32) && !defined(MANX_TOS)
	cb_run,
#else
	NULL,
#endif
	cb_copy, cb_pointer, cb_bell, help_html
};


int main(int argc, char **argv)
{
	char path[600], in[URL_MAX], go[URL_MAX];
	const char *geometry = NULL, *err = NULL;
	int quit = 0, a = 1;

#ifdef _WIN32
	os_console_attach();
#endif
#ifdef SIGPIPE
	signal(SIGPIPE, SIG_IGN);
#endif
	update_init(argv[0]);
	if (argc == 2 && (strcmp(argv[1], "--version") == 0
			|| strcmp(argv[1], "-version") == 0)) {
		printf("Manx %s (%s%s%s)\n", update_version(), update_platform(),
			update_packaged()[0] ? ", from " : "", update_packaged());
		return 0;
	}
	/* settings: ~/.manx/config, MANX_<KEY> overriding */
	if (config_load(os_datapath(path, sizeof path, "config"), &err) < 0)
		fprintf(stderr, "manx: %s\n", err);
	/* -geometry COLSxROWS[+X+Y], as X programs take it (xmanx) */
	while (a + 1 < argc && (strcmp(argv[a], "-geometry") == 0
			|| strcmp(argv[a], "-g") == 0)) {
		geometry = argv[a + 1];
		a += 2;
	}
	scr_color = config_bool("color", 1);
	scr_font = config_str("font", NULL);
	scr_geometry = geometry ? geometry : config_str("geometry", NULL);
	scr_proportional = config_bool("proportional", 1);
	scr_xft = config_bool("xft", 1);
	{
		/* link_color: a colour name, or 0-7 (unset: the screen's own,
		 * cyan on a terminal, blue in a window) */
		static const char *const names[] = { "black", "red", "green",
			"yellow", "blue", "magenta", "cyan", "white" };
		const char *lc = config_str("link_color", NULL);
		int i;

		for (i = 0; lc && i < 8; i++)
			if (strcmp(lc, names[i]) == 0 || (lc[0] == '0' + i && !lc[1]))
				scr_link_color = i;
	}
	if (argc == 2 && strcmp(argv[1], "--update") == 0) {
		browser_init(&callbacks, 1);
		return browser_update_cli();
	}
	if (browser_init(&callbacks, 0) < 0) {
		fprintf(stderr, "manx: out of memory\n");
		return 1;
	}
	/* (the daily check's child where there is no fork: Windows) */
	if (argc == 2 && strcmp(argv[1], "--update-bg") == 0)
		return update_bg_child();
	/* (before the screen: the child has none of it) */
	update_bg_start();
	if (scr_open(config_str("charset", NULL)) < 0) {
		fprintf(stderr, "manx: needs %s\n", scr_needs);
		return 1;
	}
	browser_view(scr_cols, scr_rows, scr_cs, scr_metrics(), scr_pane_w(),
		scr_pane_h(), scr_pixels() != NULL);
	if (browser_start(a < argc ? argv[a] : NULL) < 0) {
		scr_close();
		fprintf(stderr, "manx: out of memory\n");
		return 1;
	}
	while (!quit) {
		int k;

		if (browser_pending())
			continue;
		if (update_bg_poll()) {
			char m[200];

			snprintf(m, sizeof m, "Manx %s is out: about:update has it.",
				update_known());
			browser_message(m, 1);
		}
		if (scr_check_size()) {
			tell_view();
			draw(1);
		} else
			draw(0);
		if (browser_busy() && g_nkeyq == 0) {
			if ((k = scr_getkey(0)) < 0) {
				/* nothing typed: on with the images, a few
				 * small ones before the page is drawn again */
				g_img_drawn = os_msec();
				do {
					g_img_framed = 0;
					browser_work();
				} while (browser_busy() && g_nkeyq == 0
					&& !browser_wants()
					&& os_msec() - g_img_drawn < DRAW_EVERY_MS
					&& (k = scr_getkey(0)) < 0);
				if (k >= 0)
					g_keyq[g_nkeyq++] = k;
				continue;
			}
		} else
			k = next_key(browser_wait_ms());	/* (-1: no refresh, wait) */
		/* the pointer moving: the link under it, no key */
		while (k == K_HOVER) {
			hover();
			k = next_key(browser_wait_ms());
		}
		if (k < 0 && browser_scripts())
			continue;	/* (a timer of the page's: nothing typed) */
		browser_key(k);
		fresh();
		/* in a window, a page's selected link unmarked until keys
		 * move among the links: the first of them marks it */
		if (!st->sel_shown && st->sel >= 0 && (k == K_DOWN || k == K_UP || k == '\t'
			|| k == K_BTAB || k == K_RIGHT || k == '\r')) {
			browser_show_sel();
			continue;
		}
		if (k == K_DOWN || k == K_UP || k == '\t' || k == K_BTAB)
			browser_show_sel();
		if (view_key(k))	/* (any key: the fragment dropped there) */
			continue;
		switch (k) {
		case 'q': case 'Q': case K_CLOSE:
			quit = 1;
			break;
		case K_MOUSE:
			if (st->ntabs > 1 && scr_mouse_row == 0) {
				tab_click(scr_mouse_col, 0);
				break;
			}
			if (st->sel_lo < st->sel_hi) {
				browser_select_none();
				draw(0);
			}
			click(scr_mouse_row, scr_mouse_col);
			break;
		case K_MOUSE2:
			if (st->ntabs > 1 && scr_mouse_row == 0) {
				tab_click(scr_mouse_col, 1);
				break;
			}
			click2();
			break;
		case K_MOUSETAB: {
			long lk = link_under();

			if (lk >= 0)
				browser_tab_new_link(lk);
			break;
		}
		case K_DRAG:
			drag(0);
			break;
		case K_DRAGEND:
			drag(1);
			break;
		case K_COPY:
			browser_copy_key();
			break;
		case K_SELALL:
			browser_select_all();
			break;
		case K_MENU:
			context_menu();
			break;
		case K_RIGHT: case '\r':
			browser_follow();
			break;
		case K_LEFT: case 'u': case 8: case 127: case K_BACK:
			browser_back();
			break;
		case 'f': case K_FORWARD:
			browser_forward();
			break;
		case '~': case K_HOMEPAGE:
			browser_go(browser_home());
			break;
		case 'g': case 'G': case K_URL:
			in[0] = '\0';
			if (k != 'g')
				snprintf(in, sizeof in, "%s", st->url);
			if (prompt_mask("URL or search: ", in, sizeof in, PM_URL)
				&& in[0]) {
				browser_typed(in, go, sizeof go);
				browser_go(go);
			}
			break;
		case '/': case K_FIND:
			snprintf(in, sizeof in, "%s", st->find);
			if (prompt("Find: ", in, 128))
				browser_find(in, 1);
			break;
		case 'n': case K_FINDNEXT:
			browser_find(NULL, 1);
			break;
		case 'N': case K_FINDPREV:
			browser_find(NULL, -1);
			break;
		case 'r': case K_RELOAD:
			browser_reload();
			break;
		case '=':
			browser_info();
			break;
		case 'a': case K_BOOKMARK:
			browser_bookmark();
			break;
		case 'H': case K_HISTORY:
			browser_go("about:history");
			break;
		case '\\': case K_SOURCE:
			browser_view_source();
			break;
		case 's': case K_SAVE:
			browser_save_page();
			break;
		case 'd':
			browser_download_link(-1);
			break;
		case 'w':
			browser_new_window(-1);
			break;
		case K_ZOOMIN: case K_ZOOMOUT: case K_ZOOM0:
			if (scr_zoom_text(k == K_ZOOMIN ? 1 : k == K_ZOOMOUT ? -1 : 0) == 0) {
				tell_view();
				draw(1);
			} else
				browser_message(scr_metrics() ? "The text is at the end of its sizes."
					: "Text sizes are xmanx's (^+, ^-).", 0);
			break;
		case 't':
			browser_tab_new_link(browser_link_visible(st->sel) && st->sel_shown ? st->sel : -1);
			break;
		case K_NEWTAB:
			browser_tab_new(NULL);
			break;
		case 'x': case K_CLOSETAB:
			browser_tab_close(-1);
			break;
		case '}': case K_NEXTTAB:
			browser_tab_step(1);
			break;
		case '{': case K_PREVTAB:
			browser_tab_step(-1);
			break;
		case 'T':
			browser_tab_menu();
			break;
		case 'R':
			browser_reader();
			break;
		case 'C':
			browser_go("about:certificate");
			break;
		case 'p':
			browser_print();
			break;
		case 'F':
			browser_feed();
			break;
		case 'v':
			browser_bookmarks();
			break;
		case '?': case 'h': case K_F1:
			browser_go("about:help");
			break;
		case 'Z':
			if (scr_zoom() < 0)
				browser_message("Z zooms xmanx's window.", 0);
			break;
		case 'z': case 27:
			if (browser_stop(k == 27))
				draw(0);
			break;
		case -1:
			break;
		default:
			if (k >= K_TAB1 && k <= K_TAB9)
				browser_tab_switch(k - K_TAB1);
			break;
		}
	}
	browser_end();
	scr_close();
	return 0;
}
