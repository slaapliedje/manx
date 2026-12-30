/*
 * manx.h - the browser as a library: pages fetched, laid out and kept in
 * tabs with their history, and the commands a user gives, for a front end
 * to put a screen in front of. The front end draws the page (the layout
 * it gets from browser_state()), reads the keys and the mouse, and turns
 * them into the commands here; what the library needs of it while it
 * works (a question, a line of text, a menu, a redraw as a page loads) it
 * asks through struct browser_cb. One browser a process: the engine's
 * helpers (pictures, style sheets, scripts) are process-wide.
 *
 * The terminal and X11 program (src/manx.c) is the first front end; it
 * uses the screen of frontend/screen.h for its primitives.
 */
#ifndef MANX_BROWSER_H
#define MANX_BROWSER_H

#include <stddef.h>
#include "doc.h"
#include "layout.h"
#include "utf8.h"

/* browser_cb.poll: what the library is doing while it asks */
enum {
	BROWSER_POLL_FETCH,	/* a page or file coming in: its layout moves */
	BROWSER_POLL_WORK,	/* a picture, sheet, font or frame being fetched */
	BROWSER_POLL_SHOWN,	/* a picture being decoded: its rows are drawn */
	BROWSER_POLL_SCRIPT	/* a script running */
};

/* the disk cache's size when the cache_kb setting is unset, in KB, and as
 * text for a help page */
#ifdef MANX_BIG
#define CACHE_KB	65536		/* (one page's scripts and styles: 6 MB) */
#define CACHE_KB_TEXT	"65536"
#else
#define CACHE_KB	2048
#define CACHE_KB_TEXT	"2048"
#endif

/* browser_cb.prompt flags */
#define BROWSER_PROMPT_MASK	1	/* a password: show * for each character */

/* The front end's side. ctx first; the ones marked may be NULL. */
struct browser_cb {
	void *ctx;
	/* the page and status as they are now (while a page loads, now and
	 * then; full: everything) */
	void (*redraw)(void *ctx, int full);
	/* the front end's turn while the library works (what, BROWSER_POLL_*):
	 * its events read; -1 stops the work (z, Esc, the window closing).
	 * While the page itself loads (FETCH) or a script runs (SCRIPT) the
	 * keys that only move the view are best kept for later: the page is
	 * changing under them. */
	int (*poll)(void *ctx, int what);
	/* a line of text under label, buf (n bytes) holding what is suggested:
	 * 1 when it was given, 0 when not; flags BROWSER_PROMPT_* */
	int (*prompt)(void *ctx, const char *label, char *buf, size_t n, int flags);
	/* a yes/no question: 1 yes */
	int (*confirm)(void *ctx, const char *question);
	/* one of n items (cur suggested) under title: its number, or -1 */
	int (*menu)(void *ctx, const char *title, char **items, int n, int cur);
	/* a word shown at once, while something long is done (may be NULL) */
	void (*status)(void *ctx, const char *s);
	/* the random seed for HTTPS from the user (the timing of keys typed):
	 * entropy_add until entropy_ready, entropy_save (may be NULL: the seed
	 * is left wanting) */
	void (*seed)(void *ctx);
	/* a textarea's text in an editor: the new text (xmalloc'd; the
	 * library frees it), or NULL (nothing changed, or no editor: the text
	 * is asked for as a line instead). May be NULL. */
	char *(*edit)(void *ctx, const char *text);
	/* a command run with the screen left to it (print = COMMAND): its
	 * exit status. May be NULL: the text goes to a file instead. */
	int (*run)(void *ctx, const char *command);
	/* n bytes of text for other programs: the primary selection (dragged
	 * over) or the clipboard. May be NULL. */
	void (*copy)(void *ctx, const char *s, size_t n, int primary);
	/* the pointer a hand (over a link) or not. May be NULL. */
	void (*pointer)(void *ctx, int hand);
	void (*bell)(void *ctx);		/* may be NULL */
	/* about:help: the front end's keys. May be NULL. */
	const char *help_html;
};

/* --- the run ------------------------------------------------------------- */

/* The settings read (config.h: config_load first), the files in the data
 * directory opened (cookies, the block and hide lists, the sites file, the
 * cache, the seed, the DNS cache), the trusted roots found. With update:
 * the trust store is built now from the bundle (manx --update). 0, or -1
 * (no memory). */
int browser_init(const struct browser_cb *cb, int update);
/* manx --update: say what the newest is, and install it; the exit status */
int browser_update_cli(void);
/* The screen's shape: cols x rows of cells, the terminal's character set,
 * and, where the page is drawn in fonts, the metrics (NULL: cells only),
 * the pane's size in their units and whether pictures are shown. Before
 * the first page, and whenever it changes (then browser_resized()). */
void browser_view(int cols, int rows, enum term_cs cs, const struct lmetrics *m,
	int pane_w, int pane_h, int images);
/* the page laid out again for the new shape, the same text kept at the top */
void browser_resized(void);
/* The first page: url (a URL, a file, or words to search for), or NULL:
 * the last run's tabs (restore = on), else the start page. 0, or -1 (no
 * memory). */
int browser_start(const char *url);
/* at the end: the session kept, the scripts' dump, the connections closed */
void browser_end(void);

/* --- between keys ------------------------------------------------------- */

/* What waits: a refresh due, what a script asked for, the session file:
 * done; 1 when the page changed (draw it, then come again). */
int browser_pending(void);
/* ms until a refresh or a script's timer is due; -1: nothing is */
int browser_wait_ms(void);
/* has the page pictures, sheets, fonts, frames or scripts to come? */
int browser_busy(void);
/* one piece of that work (a fetch, a picture decoded, a script run);
 * browser_cb.poll is asked between */
void browser_work(void);
/* have the scripts asked for a page or a form sent (browser_pending does it)? */
int browser_wants(void);
/* are the page's scripts running (its timers may wake it)? */
int browser_scripts(void);
/* a key was read (k, or -1 for none): the status message goes unless it is
 * to stay, scripts' hops are forgotten */
void browser_key(int k);
/* the user has moved the view: the #fragment opened at is let go */
void browser_moved(void);

/* --- what there is to show ---------------------------------------------- */

struct browser_state {
	struct page *page;		/* the page laid out, or NULL (to read;
					 * layout's helpers take it non-const) */
	const struct doc *doc;
	const char *url;		/* what the page is */
	const char *title;		/* what it calls itself ("" none) */
	const char *msg;		/* the status line's message ("" none) */
	long top;			/* the first line shown */
	long sel;			/* the selected link, or -1 */
	int sel_shown;			/* ... marked */
	long hover;			/* the link under the pointer, or -1 */
	unsigned long sel_lo, sel_hi;	/* text selected: bytes of page->text
					 * (equal: none) */
	const char *find;		/* the words found ("" none) */
	long find_line, find_off;	/* where ("" or -1: nowhere) */
	int loading;			/* the page is coming in */
	unsigned long bytes;		/* ... how much so far */
	int busy;			/* browser_busy() */
	int truncated;			/* the page is cut short (its cap) */
	int ntabs, tab;			/* the tabs, and which this is */
	int can_back, can_forward;
	int tls;			/* the page came over TLS (C: its certificate) */
	int reader;			/* a reader service is set (R) */
};
const struct browser_state *browser_state(void);
/* the status line's text: the message, the link's URL, how far the pictures
 * are... */
void browser_status(char *buf, size_t n);
/* what the title row calls tab i: its page's title, else its URL */
const char *browser_tab_label(int i);
/* a message for the status line (sticky: kept until the next key) */
void browser_message(const char *s, int sticky);
/* the lines that fit on the screen from line top; from the top shown */
int browser_lines_fit(long top);
int browser_view_rows(void);
/* the columns n bytes of text take (the screen's character set) */
int browser_text_cols(const char *t, size_t n);
/* the width of n bytes at s in span sp's look (fonts): text in its font,
 * or the pictures the bytes stand for */
int browser_run_w(const struct page *p, const struct lspan *sp, const char *s, int n);
/* the top of line ln of page p (the page or a layer), below its first's */
long browser_line_top(struct page *p, unsigned long ln);
/* p's layers in the order they're drawn (xmalloc'd; NULL: none) */
long *browser_layer_order(const struct page *p);
/* where layer ly of p goes in the pane: its line 0's top, p's at y0; h
 * the pane's height */
long browser_layer_y(struct page *p, const struct llayer *ly, long y0, int h);
/* is link k on screen? */
int browser_link_visible(long k);
/* the link under x, y of the pane (fonts) or row, col (cells), or -1;
 * what 1: the element there (its node) instead */
long browser_link_under(int x, int y, int row, int col, int what);

/* --- the commands ------------------------------------------------------- */

/* what was typed at g (a URL, a file, or words to search for) as a URL */
void browser_typed(const char *in, char *out, size_t n);
void browser_go(const char *url);
const char *browser_home(void);
void browser_back(void);
void browser_forward(void);
void browser_reload(void);
/* z or Esc: stay where a page would go on, let a selection go (Esc; 1:
 * it did, draw), stop the pictures or the scripts (z) */
int browser_stop(int esc);
/* the selected link followed (a field: used) */
void browser_follow(void);
/* link k selected and marked */
void browser_select(long k);
void browser_show_sel(void);		/* the selected link marked */
void browser_move_link(int dir);	/* the next link on screen (1), previous */
void browser_jump_link(int dir);	/* the next link anywhere */
void browser_scroll_to(long top);
void browser_scroll_lines(long n);
void browser_scroll_page(int dir);
void browser_scroll_end(int dir);	/* the top (-1) or the end */
void browser_to_main(void);		/* m: where the reading starts */
/* the pointer at x, y of the pane (row, col; x -1: it left): the link
 * under it noted; 1 when the page changed (:hover) and is to be drawn */
int browser_hover(int x, int y, int row, int col);
/* the button held and moved (end: let go) from ax, ay (arow, acol) to
 * x, y (row, col): the selection */
void browser_drag(int ax, int ay, int arow, int acol, int x, int y, int row,
	int col, int end);
void browser_select_all(void);
void browser_select_none(void);		/* the selection let go */
void browser_copy_selection(void);	/* ^C with one */
/* ^C: the selection; without one, the link under the pointer's URL, the
 * selected link's, or the page's */
void browser_copy_key(void);
void browser_copy_link(long k);		/* link k's URL to the clipboard */
/* find text (NULL: the last again) forward (1) or back */
void browser_find(const char *text, int dir);
void browser_info(void);		/* =: page and link information */
void browser_bookmark(void);		/* a: this page */
void browser_bookmarks(void);		/* v: the bookmarks page */
void browser_view_source(void);
void browser_save_page(void);
/* d: link k's file saved (k -1: the selected link's) */
void browser_download_link(long k);
/* w: link k in a new window (k -1: the selected link's) */
void browser_new_window(long k);
void browser_print(void);
void browser_reader(void);
void browser_feed(void);		/* F: the page's feed */
/* tabs: a new one with link k (-1: the home page), the next (1) or
 * previous, number n (0-based), close n (-1: this one), as a list */
void browser_tab_new_link(long k);
void browser_tab_new(const char *url);
void browser_tab_step(int dir);
void browser_tab_switch(int n);
void browser_tab_close(int n);
void browser_tab_menu(void);

#endif /* MANX_BROWSER_H */
