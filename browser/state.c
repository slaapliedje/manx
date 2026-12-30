/*
 * state.c - the browser's state, the front end's callbacks, and the
 * library's face (browser/manx.h): the run, what there is to show, the
 * commands.
 */
#include "internal.h"

struct brview V;
struct browser_cb CB;

/* the page on screen */
struct doc g_doc;
struct html_load g_load;
struct page g_page;
int g_have_page;
char g_url[URL_MAX];
struct url g_base;
char g_ctype[128];
long g_top;
long g_sel = -1;
int g_sel_shown = 1;
char g_find[128];
long g_find_line = -1, g_find_off;
char g_msg[300];
int g_msg_sticky;
long g_hover = -1;
long g_sel_a = -1, g_sel_b = -1;
int g_selecting;
const char *g_downloads;
char g_info[200];
struct forms g_forms;
int g_have_forms;
const char *g_search = SEARCH_URL;
const char *g_home = "about:start";
const char *g_reader;
#if !defined(_WIN32) && !defined(MANX_TOS)
const char *g_print;
#endif
struct chain_info g_chain;
int g_chain_tls;
int g_images = 1;
int g_img_busy, g_css_busy, g_font_busy, g_frm_busy;
char g_js_go[URL_MAX];
int g_js_replace;
nodeid g_js_submit;
int g_js_turn;
int g_js_class;
unsigned long g_js_class_at;
int g_js_hops, g_js_asks;
FILE *g_js_log;
int g_img_relayout;
unsigned long g_relay_ms, g_img_relaid;
char g_frag[128];

/* loading */
int g_loading, g_started, g_gopher, g_aborted, g_unsupported;
struct gophermap g_gmap;
struct feed g_feedc;
int g_feed;
unsigned long g_bytes, g_last_draw;
char g_refresh_url[URL_MAX];
unsigned long g_refresh_at;
int g_refresh_hops, g_refreshing;
char *g_frames;
const char *g_fchosen;

struct tab *g_tabs[TABS_MAX];
int g_ntabs, g_tab;
struct tab *T;
int g_restore;

const char *g_cafile;
int g_tls_ok, g_https_asked;

/* --- the front end asked ------------------------------------------------ */

void br_redraw(int full)
{
	if (CB.redraw)
		CB.redraw(CB.ctx, full);
}

int br_poll(int what)
{
	return CB.poll ? CB.poll(CB.ctx, what) : 0;
}

int br_prompt(const char *label, char *buf, size_t n, int flags)
{
	return CB.prompt ? CB.prompt(CB.ctx, label, buf, n, flags) : 0;
}

int br_confirm(const char *question)
{
	return CB.confirm ? CB.confirm(CB.ctx, question) : 0;
}

int br_menu(const char *title, char **items, int n, int cur)
{
	return CB.menu ? CB.menu(CB.ctx, title, items, n, cur) : -1;
}

void br_status_line(const char *s)
{
	if (CB.status)
		CB.status(CB.ctx, s);
}

void br_seed(void)
{
	if (CB.seed)
		CB.seed(CB.ctx);
}

void br_pointer(int hand)
{
	if (CB.pointer)
		CB.pointer(CB.ctx, hand);
}

void br_bell(void)
{
	if (CB.bell)
		CB.bell(CB.ctx);
}

void br_copy(const char *s, size_t n, int primary)
{
	if (CB.copy)
		CB.copy(CB.ctx, s, n, primary);
}

/* --- the run ------------------------------------------------------------- */

int browser_init(const struct browser_cb *cb, int update)
{
	char path[600];

	CB = *cb;
	g_home = config_str("home", "about:start");
	g_search = config_str("search", SEARCH_URL);
	g_images = config_bool("images", 1);
	g_downloads = config_str("downloads", NULL);
	/* (what a long page's pictures may take in the X server; a 16 MB
	 * server holds the default twice over) */
	pimg_limit((unsigned long)config_long("image_kb", 8192) * 1024UL);
	html_stylesheets = config_bool("stylesheets", 1);
	pagejs_on = config_bool("javascript", 0);
	{
		const char *dc = config_str("default_charset", NULL);
		enum charset cs = dc && *dc ? charset_from_label(dc) : CS_UNKNOWN;

		if (cs != CS_UNKNOWN && cs != CS_UTF8)
			html_default_cs = cs;
	}
	if (config_str("javascript_max_kb", NULL))
		pagejs_max_kb = atol(config_str("javascript_max_kb", "16384"));
	if (config_str("javascript_ms", NULL) && atol(config_str("javascript_ms", "15000")) > 0)
		pagejs_run_ms = atol(config_str("javascript_ms", "15000"));
	if (config_str("javascript_log", NULL))
		g_js_log = fopen(config_str("javascript_log", ""), "w");
	fetch_early_requests = config_bool("early_requests", 1);
	fetch_strip_tracking = config_bool("strip", 1);
	g_reader = config_str("reader", NULL);
#if !defined(_WIN32) && !defined(MANX_TOS)
	g_print = config_str("print", "lpr");
#endif
	g_restore = config_bool("restore", 0);
	{
		const char *px = config_str("proxy", NULL);
		const char *np = config_str("no_proxy", NULL);

		if (px == NULL)
			px = getenv("https_proxy");
		if (px == NULL)
			px = getenv("http_proxy");
		if (np == NULL)
			np = getenv("no_proxy");
		if (px != NULL && strcmp(px, "off") != 0 && strcmp(px, "none") != 0
			&& conn_set_proxy(px, np ? np : "localhost,127.0.0.1") < 0)
			fprintf(stderr, "manx: proxy %s: not HOST:PORT (none used)\n", px);
	}
	/* cookies: on (the page's own site's), all (other sites' pictures
	 * and sheets get and set them too), off */
	cookie_third_party = strcmp(config_str("cookies", "on"), "all") == 0;
	cookie_enabled = cookie_third_party || config_bool("cookies", 1);
	if (cookie_enabled)
		cookie_init(os_datapath(path, sizeof path, "cookies"));
	/* the advertising and tracking hosts never asked for */
	block_enabled = config_bool("block", 1);
	if (block_enabled)
		block_load(os_datapath(path, sizeof path, "block"));
	fetch_agent = config_str("agent", NULL);
	http_gpc = config_bool("gpc", 1);
	/* the cookie bars and ad boxes not shown */
	hide_enabled = config_bool("hide", 1);
	pfont_enabled = config_bool("webfonts", 1);
	pfrm_enabled = config_bool("frames", 1);
	if (hide_enabled)
		hide_load(os_datapath(path, sizeof path, "hide"));
	/* a site's own User-Agent, cookies (a browser's pass through a wall) */
	sites_load(os_datapath(path, sizeof path, "sites"));
	if (config_long("cache_kb", CACHE_KB) > 0)
		cache_init(os_datapath(path, sizeof path, "cache"),
			config_long("cache_kb", CACHE_KB) * 1024L);
	entropy_init(os_datapath(path, sizeof path, "seed"));
	dns_cache_init(os_datapath(path, sizeof path, "dns"));
	/* the trusted roots: the cafile setting, else a bundle where the
	 * system keeps one. A store not built yet waits for the first https
	 * page, which asks (it takes a minute on a 68030, and xmanx's window
	 * isn't up yet); a changed bundle rebuilds it here. */
	g_cafile = config_str("cafile", NULL);
	if (g_cafile == NULL || !g_cafile[0])
		g_cafile = tls_find_bundle();
	if (update) {
		tls_init(g_cafile, br_tls_note);
		return 0;
	}
	g_tls_ok = tls_init(br_have_store() ? g_cafile : NULL, br_tls_note) == 0;
	return doc_init(&g_doc, 0);
}

static int g_cli_over;		/* a progress line to write over */

static void cli_status(void *ctx, const char *msg)
{
	int over = g_cli_over, progress = strstr(msg, " KB") != NULL;

	(void)ctx;
	fflush(stdout);
	if (progress && !isatty(2))
		return;
	if (progress)
		fprintf(stderr, "\r%-60s", msg);
	else
		fprintf(stderr, "%s%s\n", over ? "\n" : "", msg);
	g_cli_over = progress;
}

/* manx --update: check, and install if there's newer (as about:update) */
int browser_update_cli(void)
{
	static struct update_info u;
	char err[600];
	int r;

	printf("Manx %s, for %s\n", update_version(), update_platform());
	r = update_check(NULL, &u, err, sizeof err, cli_status, NULL);
	if (r < 0) {
		fprintf(stderr, "manx: %s\n", err);
		return 1;
	}
	if (r == 0) {
		printf("That is the newest: the latest release is %s.\n",
			u.version);
		return 0;
	}
	printf("Manx %s%s%s%s is out.\n%s", u.version, u.date[0] ? " (" : "",
		u.date, u.date[0] ? ")" : "", u.notes);
	r = update_install(&u, err, sizeof err, cli_status, NULL);
	if (g_cli_over)
		fputc('\n', stderr);
	printf("%s\n", err);
	return r < 0;
}

void browser_view(int cols, int rows, enum term_cs cs, const struct lmetrics *m,
	int pane_w, int pane_h, int images)
{
	V.cols = cols;
	V.rows = rows;
	V.cs = cs;
	V.m = m;
	V.pane_w = pane_w;
	V.pane_h = pane_h;
	V.images = images;
	/* (boxes - backgrounds, borders, floats - only where they're drawn:
	 * a terminal's sheets keep none of that) */
	css_boxes = m != NULL;
}

void browser_resized(void)
{
	br_relayout_same_text();
}

int browser_start(const char *url)
{
	static char go[URL_MAX];
	const char *start = url;

	if (url == NULL)
		start = config_str("start", g_home);
	else if (!strstr(url, "://") && strncmp(url, "about:", 6)) {
		/* (a file here: file:// with its full path) */
		br_typed(url, go, sizeof go);
		start = go;
	}
	/* (restore = on: the last run's tabs, when no URL was given) */
	if (url != NULL || !br_session_restore()) {
		if ((g_tabs[0] = br_tab_alloc()) == NULL)
			return -1;
		g_ntabs = 1;
		T = g_tabs[0];
		br_visit(start);
	}
	return 0;
}

void browser_end(void)
{
	br_session_save();
	pagejs_end();			/* (its dump, if asked for) */
	conn_close_all();
	entropy_save();
}

/* --- between keys ------------------------------------------------------- */

int browser_pending(void)
{
	br_session_note();
	if (br_refresh_left() == 0) {
		br_do_refresh();
		return 1;
	}
	return br_js_wishes();
}

int browser_wait_ms(void)
{
	return br_until_due();
}

int browser_busy(void)
{
	return g_img_busy || g_css_busy || g_frm_busy || br_js_now();
}

void browser_work(void)
{
	br_img_work();
}

int browser_wants(void)
{
	return g_js_go[0] || g_js_submit;
}

int browser_scripts(void)
{
	return pagejs_running();
}

void browser_key(int k)
{
	if (k >= 0)
		g_js_hops = 0;
	if (!g_msg_sticky)
		g_msg[0] = '\0';
	g_msg_sticky = 0;
}

void browser_moved(void)
{
	g_frag[0] = '\0';	/* (the user has moved: stay put) */
}

/* --- what there is to show ---------------------------------------------- */

const struct browser_state *browser_state(void)
{
	static struct browser_state s;

	s.page = g_have_page ? &g_page : NULL;
	s.doc = &g_doc;
	s.url = g_url;
	s.title = g_have_page ? doc_title(&g_doc) : "";
	s.msg = g_msg;
	s.top = g_top;
	s.sel = g_sel;
	s.sel_shown = g_sel_shown;
	s.hover = g_hover;
	s.sel_lo = br_sel_any() ? br_sel_lo() : 0;
	s.sel_hi = br_sel_any() ? br_sel_hi() : 0;
	s.find = g_find;
	s.find_line = g_find_line;
	s.find_off = g_find_off;
	s.loading = g_loading;
	s.bytes = g_bytes;
	s.busy = browser_busy();
	s.truncated = g_doc.truncated || (g_have_page && g_page.truncated);
	s.ntabs = g_ntabs;
	s.tab = g_tab;
	s.can_back = T != NULL && T->hpos > 0;
	s.can_forward = T != NULL && T->hpos + 1 < T->nhist;
	s.tls = g_chain_tls;
	s.reader = g_reader != NULL && g_reader[0];
	return &s;
}

void browser_status(char *buf, size_t n)
{
	br_status_text(buf, n);
}

const char *browser_tab_label(int i)
{
	return i >= 0 && i < g_ntabs ? br_tab_label(g_tabs[i]) : "";
}

void browser_message(const char *s, int sticky)
{
	snprintf(g_msg, sizeof g_msg, "%s", s);
	g_msg_sticky = sticky;
}

int browser_lines_fit(long top)
{
	return br_lines_fit(top);
}

int browser_view_rows(void)
{
	return br_view_rows();
}

int browser_text_cols(const char *t, size_t n)
{
	return br_text_cols(t, n);
}

int browser_run_w(const struct page *p, const struct lspan *sp, const char *s, int n)
{
	return br_run_w(p, sp, s, n);
}

long browser_line_top(struct page *p, unsigned long ln)
{
	return br_line_top(p, ln);
}

long *browser_layer_order(const struct page *p)
{
	return br_layer_order(p);
}

long browser_layer_y(struct page *p, const struct llayer *ly, long y0, int h)
{
	return br_layer_y(p, ly, y0, h);
}

int browser_link_visible(long k)
{
	return br_link_visible(k);
}

long browser_link_under(int x, int y, int row, int col, int what)
{
	if (V.m)
		return br_link_at_px(x, y, what);
	return what ? -1 : br_link_at(row, col);
}

/* --- the commands ------------------------------------------------------- */

void browser_typed(const char *in, char *out, size_t n)
{
	br_typed(in, out, n);
}

void browser_go(const char *url)
{
	br_go_url(url);
}

const char *browser_home(void)
{
	return g_home;
}

void browser_back(void)
{
	br_back();
}

void browser_forward(void)
{
	br_forward();
}

void browser_reload(void)
{
	long t = g_top;

	br_hist_save_pos();
	if (T->hpos >= 0 && T->hist[T->hpos].post_body)
		br_reload_entry(&T->hist[T->hpos], L_RELOAD);
	else
		br_load(g_url, NULL, L_RELOAD, NULL);
	br_scroll_to(t);
}

int browser_stop(int esc)
{
	if (g_refresh_url[0]) {
		g_refresh_url[0] = '\0';
		br_message("Staying on this page.", NULL);
	} else if (esc && br_sel_any()) {
		br_sel_clear();
		return 1;
	} else if (!esc && (g_img_busy || g_css_busy)) {
		pcss_cancel();
		pfont_cancel();
		pfrm_cancel();
		pimg_cancel();
		br_message("No more images for this page.", NULL);
	} else if (!esc && br_js_now()) {
		pagejs_cancel();
		br_message("No more scripts for this page.", NULL);
	}
	return 0;
}

void browser_follow(void)
{
	br_follow();
}

void browser_select(long k)
{
	br_select_link(k);
}

void browser_show_sel(void)
{
	g_sel_shown = 1;
}

void browser_move_link(int dir)
{
	br_move_link(dir);
}

void browser_jump_link(int dir)
{
	br_jump_link(dir);
}

void browser_scroll_to(long top)
{
	br_scroll_to(top);
}

void browser_scroll_lines(long n)
{
	br_scroll_to(g_top + n);
}

void browser_scroll_page(int dir)
{
	br_scroll_to(dir > 0 ? br_page_down_from(g_top) : br_page_up_from(g_top));
}

void browser_scroll_end(int dir)
{
	br_scroll_to(dir < 0 ? 0 : br_max_top());
}

void browser_to_main(void)
{
	if (g_page.content_line >= 0)
		br_scroll_to(g_page.content_line);
	else if (g_page.main_line >= 0)
		br_scroll_to(g_page.main_line);
	else if (layout_anchor(&g_page, "content") >= 0)
		br_scroll_to(layout_anchor(&g_page, "content"));
	else
		br_message("This page doesn't mark its main content.", NULL);
}

int browser_hover(int x, int y, int row, int col)
{
	return br_hover_moved(x, y, row, col);
}

void browser_drag(int ax, int ay, int arow, int acol, int x, int y, int row,
	int col, int end)
{
	br_drag_moved(ax, ay, arow, acol, x, y, row, col, end);
}

void browser_select_all(void)
{
	br_select_all();
}

void browser_select_none(void)
{
	br_sel_clear();
}

void browser_copy_selection(void)
{
	br_sel_copy(0);
}

void browser_copy_key(void)
{
	br_copy_key();
}

void browser_copy_link(long k)
{
	static char buf[URL_MAX];

	if (br_link_url(k, buf, sizeof buf) >= 0) {
		if (fetch_strip_tracking)
			url_strip_tracking(buf);
		br_copy(buf, strlen(buf), 0);
		br_message("Copied the link's URL.", NULL);
	}
}

void browser_find(const char *text, int dir)
{
	if (text) {
		snprintf(g_find, sizeof g_find, "%s", text);
		g_find_line = -1;
	}
	br_find(dir);
}

void browser_info(void)
{
	br_show_info();
}

void browser_bookmark(void)
{
	br_add_bookmark();
}

void browser_bookmarks(void)
{
	br_show_bookmarks();
}

void browser_view_source(void)
{
	br_view_source();
}

void browser_save_page(void)
{
	br_save_page();
}

void browser_download_link(long k)
{
	static char buf[URL_MAX];

	if (k < 0)
		br_download_link();
	else if (br_link_url(k, buf, sizeof buf) >= 0)
		br_download(buf);
}

void browser_new_window(long k)
{
	br_link_new_window(k >= 0 ? k : br_link_visible(g_sel) ? g_sel : -1);
}

void browser_print(void)
{
	br_print_page();
}

void browser_reader(void)
{
	br_reader_view();
}

void browser_feed(void)
{
	static char go[URL_MAX];

	if (g_feed)
		br_message("This is a feed.", NULL);
	else if (br_page_feed(go, sizeof go) < 0)
		br_message("No feed for this page.", NULL);
	else
		br_go_url(go);
}

void browser_tab_new_link(long k)
{
	br_tab_new_link(k);
}

void browser_tab_new(const char *url)
{
	br_tab_new(url);
}

void browser_tab_step(int dir)
{
	br_tab_step(dir);
}

void browser_tab_switch(int n)
{
	br_tab_switch(n);
}

void browser_tab_close(int n)
{
	br_tab_close_n(n < 0 ? g_tab : n);
}

void browser_tab_menu(void)
{
	br_tab_menu();
}
