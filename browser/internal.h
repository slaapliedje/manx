/*
 * internal.h - the browser library's own: its state (the page shown, the
 * tabs' histories, what is loading), the front end's callbacks, and the
 * functions its files share. Not for front ends: browser/manx.h is.
 */
#ifndef MANX_BROWSER_INTERNAL_H
#define MANX_BROWSER_INTERNAL_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <time.h>
#include <unistd.h>
#include <sys/stat.h>
#include "os.h"
#include "tags.h"
#include "doc.h"
#include "load.h"
#include "gophermap.h"
#include "feed.h"
#include "layout.h"
#include "entropy.h"
#include "tls.h"
#include "conn.h"
#include "dns.h"
#include "url.h"
#include "fetch.h"
#include "http.h"
#include "utf8.h"
#include "forms.h"
#include "cookie.h"
#include "sites.h"
#include "block.h"
#include "hide.h"
#include "config.h"
#include "cache.h"
#include "pageimg.h"
#include "pagecss.h"
#include "pagefont.h"
#include "pageframe.h"
#include "pagejs.h"
#include "frames.h"
#include "css.h"
#include "update.h"
#include "manx.h"

#define HIST_MAX	64
#define SEARCH_URL	"https://lite.duckduckgo.com/lite/?q="
#define REFRESH_HOPS_MAX	5	/* refreshes followed in a row */
#define TABS_MAX	8

/* the screen's shape, as the front end gave it (browser_view) */
struct brview {
	int cols, rows;
	enum term_cs cs;
	const struct lmetrics *m;	/* NULL: cells only */
	int pane_w, pane_h;
	int images;			/* pictures are shown */
};
extern struct brview V;
extern struct browser_cb CB;

/* the page on screen */
extern struct doc g_doc;
extern struct html_load g_load;
extern struct page g_page;
extern int g_have_page;
extern char g_url[URL_MAX];		/* what the page is (final URL) */
extern struct url g_base;		/* what its links are relative to */
extern char g_ctype[128];
extern long g_top;			/* first line shown */
extern long g_sel;			/* selected link, 0-based */
extern int g_sel_shown;			/* ... marked: always in a terminal;
					 * in a window (with a mouse) only once
					 * keys have moved among the links */
extern char g_find[128];
extern long g_find_line, g_find_off;
extern char g_msg[300];			/* the status line's message */
extern int g_msg_sticky;		/* ... kept until the next key */
extern long g_hover;			/* xmanx: the link under the pointer */
extern long g_sel_a, g_sel_b;		/* xmanx: text dragged over: where the
					 * button went down and where it is,
					 * bytes of g_page.text; -1: none */
extern int g_selecting;			/* ... the button still down */
extern const char *g_downloads;		/* the downloads setting (NULL: the OS's) */
extern char g_info[200];		/* how the page came (TLS etc.) */
extern struct forms g_forms;		/* its form fields */
extern int g_have_forms;
extern const char *g_search;
extern const char *g_home;		/* ~, the Home button */
extern const char *g_reader;		/* R: the reader service's URL */
#if !defined(_WIN32) && !defined(MANX_TOS)
extern const char *g_print;		/* p: the command the page's text goes to */
#endif
extern struct chain_info g_chain;	/* C: the page's certificates */
extern int g_chain_tls;			/* the page came over TLS */
extern int g_images;			/* config images: show them (X11) */
extern int g_img_busy;			/* the page's images aren't all in */
extern int g_css_busy;			/* nor its linked style sheets */
extern int g_font_busy;			/* web fonts to fetch (after the sheets) */
extern int g_frm_busy;			/* frames' documents to fetch (after the sheets) */
/* what a page's script asked for while it ran: done from the main loop */
extern char g_js_go[URL_MAX];		/* another page */
extern int g_js_replace;		/* ... in this one's place */
extern nodeid g_js_submit;		/* a form sent */
extern int g_js_turn;			/* whose it is: a picture's, a module's */
extern int g_js_class;			/* new class names: sheets to read again */
extern unsigned long g_js_class_at;	/* since when, or when last */
extern int g_js_hops;			/* pages gone on to so since a key */
extern int g_js_asks;			/* questions the page has asked */
extern FILE *g_js_log;			/* config javascript_log */
extern int g_img_relayout;		/* sizes came in: lay out again */
extern unsigned long g_relay_ms;	/* what laying out took, with style sheets */
extern unsigned long g_img_relaid;	/* when last laid out */
/* the #fragment the page was opened at: gone back to as images come in
 * and the lines above it grow, until the user moves */
extern char g_frag[128];

/* loading */
extern int g_loading, g_started, g_gopher, g_aborted, g_unsupported;
extern struct gophermap g_gmap;
extern struct feed g_feedc;		/* an RSS or Atom feed, made a page */
extern int g_feed;
extern unsigned long g_bytes, g_last_draw;

/* where the page asked to go on to (a Refresh header, <meta
 * http-equiv=refresh>), and when (os_msec) */
extern char g_refresh_url[URL_MAX];
extern unsigned long g_refresh_at;
extern int g_refresh_hops, g_refreshing;

/* a page of frames (html/frames.h): which document each frame shows,
 * "name\turl" lines; and what the next load is to show in them */
extern char *g_frames;
extern const char *g_fchosen;

struct hist {
	char *url;
	char *title;			/* what the page called itself */
	long top, sel;
	/* the answer to a form sent with POST: what was sent */
	char *post_body;
	size_t post_len;
	char post_type[80];
	char *post_key;			/* its answer in the cache */
	char *frames;			/* a page of frames: what each showed */
};
/* a tab: a history of its own. The page shown is the current tab's;
 * the others sleep, holding only their history, and a tab switched to
 * gets its page back as going back does (from the cache when it is
 * there), so that a small machine pays for one page at a time. */
struct tab {
	struct hist hist[HIST_MAX];
	int nhist, hpos;
};
extern struct tab *g_tabs[TABS_MAX];
extern int g_ntabs, g_tab;
extern struct tab *T;			/* the current tab */
extern int g_restore;			/* config restore: last run's tabs again */

/* the trusted roots' PEM bundle (the cafile setting, or one where the
 * system keeps one), whether TLS has anchors, and whether this run has
 * asked to set HTTPS up */
extern const char *g_cafile;
extern int g_tls_ok, g_https_asked;

/* a file being saved: what a link points at that isn't a page (d, or
 * followed), or the page itself (s) */
struct dlstate {
	FILE *f;
	char path[700];			/* where it goes */
	char name[160];			/* its name there */
	unsigned long bytes, shown;	/* so far; when the status last said */
	int failed, stopped;		/* an HTTP error; z or Esc */
};
extern struct dlstate g_dl;

/* how load() may use the cache */
enum {
	L_NORMAL,		/* a fresh copy, else ask the server if it changed */
	L_HISTORY,		/* any copy (going back) */
	L_RELOAD		/* the server's, always */
};

/* the front end asked (state.c) */
void br_redraw(int full);
int br_poll(int what);
int br_prompt(const char *label, char *buf, size_t n, int flags);
int br_confirm(const char *question);
int br_menu(const char *title, char **items, int n, int cur);
void br_status_line(const char *s);
void br_seed(void);
void br_pointer(int hand);
void br_bell(void);
void br_copy(const char *s, size_t n, int primary);

int br_h_checked(void *ctx, nodeid node);
void br_field_changed(void);
void br_choose_option(struct field *f);
int br_has_password(nodeid form);
void br_submit(nodeid form, nodeid submitter);
void br_submit_now(nodeid form, nodeid submitter);
void br_after_text(struct field *f);
void br_edit_text(struct field *f);
void br_edit_area(struct field *f);
void br_field_action(nodeid node);
void br_on_status(void *ctx, const char *msg);
void br_feed_html(void *ctx, const char *s, size_t n);
int br_is_html(const char *ct);
const char *br_downloads_dir(void);
const char *br_type_ext(const char *ct);
void br_dl_name(const char *url, const char *ct, const char *cd, char *out, size_t n);
int br_dl_open(const char *url, const char *ct, const char *cd);
void br_dl_head(void *ctx, int status, const char *ctype, const char *charset, const char *url);
int br_dl_body(void *ctx, const unsigned char *d, size_t n);
void br_dl_reset(void *ctx);
void br_dl_finish(int ok, const char *err);
int br_auth_basic(const char *challenge);
int br_auth_prompt(const char *url, const char *challenge);
int br_image_type(const char *ct);
void br_on_header(void *ctx, const char *name, const char *value);
int br_cacheable_type(const char *ct);
void br_on_head(void *ctx, int status, const char *ctype, const char *charset, const char *url);
int br_stop_asked(void);
void br_feed_body(const unsigned char *d, size_t n);
int br_on_body(void *ctx, const unsigned char *d, size_t n);
void br_on_reset(void *ctx);
void br_drop_forms(void);
void br_make_forms(void);
void br_load_text(const unsigned char *s, size_t n, const char *url, const char *charset, int plain);
void br_load_string(const char *html, const char *url);
void br_html_escape(const char *s, char *out, size_t n);
void br_error_page(const char *url, const char *why);
void br_blocked_page(const char *url);
void br_doc_reset(void);
void br_fr_head(void *ctx, int status, const char *ctype, const char *charset, const char *url);
int br_fr_body(void *ctx, const unsigned char *d, size_t n);
void br_fr_reset(void *ctx);
int br_get_frame(void *ctx, const char *url, struct frame_bytes *out);
void br_frames_page(void);
void br_hide_page(void);
void br_finish_doc(const char *frag);
int br_cached_body(void *ctx, const unsigned char *d, size_t n);
int br_load_cached(const char *key, const struct cache_meta *m, const char *frag);
void br_cache_finish(int ok, const char *final_url);
void br_update_page(const char *url);
int br_load(const char *url_in, const struct fetch_opts *opts, int mode, const char *key);
void br_esc_cat(char *html, size_t cap, const char *s);
void br_certificate_page(const char *url);
void br_download(const char *url);
void br_save_page(void);
int br_src_body(void *ctx, const unsigned char *d, size_t n);
void br_src_head(void *ctx, int status, const char *ctype, const char *charset, const char *url);
int br_source_page(const char *target, const char *url);
void br_history_page(const char *url);
void br_image_page(const char *url);
int br_link_attr(nodeid node);
void br_hist_save_pos(void);
void br_hist_free(struct hist *h);
void br_hist_push(const char *url);
void br_visit(const char *url);
void br_visit_frame(const char *name, const char *url);
void br_visit_post(const char *url, char *body, size_t len, const char *type);
void br_reload_entry(struct hist *h, int mode);
void br_back(void);
void br_forward(void);
struct tab *br_tab_alloc(void);
void br_tab_note_title(void);
void br_tab_switch(int n);
void br_tab_step(int dir);
void br_tab_new(const char *url);
void br_tab_new_link(long k);
void br_tab_close_n(int n);
void br_tab_menu(void);
void br_session_save(void);
void br_session_note(void);
int br_session_restore(void);
int br_same_doc(const char *a, const char *b);
void br_go_url(const char *target);
void br_refresh_plan(const char *content);
int br_refresh_left(void);
int br_until_due(void);
void br_do_refresh(void);
int br_ends_with(const char *s, const char *tail);
int br_has_word(const char *s, const char *w);
int br_known_feed(const struct url *u, char *url, size_t n);
int br_page_feed(char *url, size_t n);
void br_feed_hint(int status);
int br_link_url(long k, char *buf, size_t n);
void br_follow(void);
void br_file_url(const char *path, char *out, size_t n);
int br_local_url(const char *in, char *out, size_t n);
void br_typed(const char *in, char *out, size_t n);
void br_link_new_window(long k);
void br_print_page(void);
size_t br_url_encode_into(char *out, size_t cap, const char *s);
void br_reader_view(void);
void br_copy_key(void);
void br_download_link(void);
void br_view_source(void);
void br_add_bookmark(void);
void br_show_bookmarks(void);
void br_show_info(void);
int br_plain_h(void);
int br_lines_fit(long top);
int br_view_rows(void);
void br_message(const char *fmt, const char *arg);
int br_run_w(const struct page *p, const struct lspan *sp, const char *s, int n);
long br_line_top(struct page *p, unsigned long ln);
long *br_layer_order(const struct page *p);
long br_layer_y(struct page *p, const struct llayer *ly, long y0, int h);
void br_describe_field(nodeid node, char *buf, size_t n);
void br_link_status(long k, char *buf, size_t n);
void br_status_text(char *buf, size_t n);
const char *br_tab_label(const struct tab *t);
int br_image_size(void *ctx, nodeid node, int *w, int *h);
const struct lmetrics *br_page_metrics(void);
void br_relayout(long max_lines);
long br_max_top(void);
long br_page_down_from(long top);
long br_page_up_from(long top);
int br_link_visible(long k);
long br_first_visible(void);
void br_scroll_to(long top);
void br_relayout_keep(void);
long br_link_of(nodeid node);
void br_select_link(long k);
int br_text_cols(const char *t, size_t n);
long br_link_at(int row, int col);
long br_link_on_line(const struct page *p, long ln, int x, long yr, int what);
long br_layer_link_at(struct page *p, int x0, long y0, int x, int y, int h, int what);
long br_link_at_px(int x, int y, int what);
void br_move_link(int dir);
void br_jump_link(int dir);
int br_hover_moved(int x, int y, int row, int col);
int br_sel_any(void);
unsigned long br_sel_lo(void);
unsigned long br_sel_hi(void);
int br_sel_w(const struct page *p, const struct lspan *sp, const char *s, int n);
long br_sel_byte_on_line(long ln, int x);
long br_sel_point(int x, int y, int row, int col, int *dir);
size_t br_page_text(char *buf, size_t n, unsigned long lo, unsigned long hi);
size_t br_sel_text(char *buf, size_t n);
void br_sel_copy(int primary);
void br_sel_clear(void);
void br_drag_moved(int ax, int ay, int arow, int acol, int x, int y, int row,
	int col, int end);
void br_select_all(void);
int br_lower(int c);
void br_find(int dir);
void br_relayout_same_text(void);
int br_have_store(void);
void br_https_setup(void);
void br_tls_note(const char *msg);
void br_js_flag(void);
int br_js_now(void);
void br_h_log(void *ctx, const char *line);
void br_h_go(void *ctx, const char *url, int replace);
void br_h_submit(void *ctx, nodeid form);
int br_h_ask(void *ctx, int kind, const char *text, char *buf, size_t n);
const char *br_h_field(void *ctx, nodeid id, int what);
void br_h_set_field(void *ctx, nodeid id, int what, const char *v);
long br_page_y(void);
void br_h_window(void *ctx, int *w, int *h, long *top);
int br_node_shows(nodeid id);
int br_h_box(void *ctx, nodeid id, long *b);
void br_h_scroll(void *ctx, long y);
void br_h_focus(void *ctx, nodeid id);
int br_h_stop(void *ctx);
void br_js_begin(void);
int br_js_classes(int now);
void br_js_sync(int now);
int br_js_event(nodeid id, const char *type, const char *arg);
int br_js_wishes(void);
void br_frame_landed(nodeid host);
void br_img_work(void);

#endif /* MANX_BROWSER_INTERNAL_H */
