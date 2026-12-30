/*
 * work.c - what goes on between keys: the page's pictures, style sheets,
 * fonts and frames fetched a piece at a time, its scripts run and what
 * they ask for, HTTPS set up the first time it is needed.
 */
#include "internal.h"


/* --- setting up HTTPS ------------------------------------------------ */

int br_have_store(void)
{
	char path[600];
	long size, mtime;

	return os_datapath(path, sizeof path, "roots.bin") != NULL
		&& os_file_info(path, &size, &mtime) == 0;
}


/* Asked once a run, at the first https page while the trust store or the
 * random seed is missing: make them now? */
void br_https_setup(void)
{
	int roots = !g_tls_ok && g_cafile, seed = !entropy_ready();

	if (g_https_asked || (!roots && !seed))
		return;
	g_https_asked = 1;
#if defined MANX_TOS || defined _WIN32
	if (roots && !seed) {		/* a blink, nothing to ask */
		g_tls_ok = tls_init(g_cafile, NULL) == 0;
		return;
	}
#endif
	if (!br_confirm(roots && seed ? "Set up HTTPS now: the certificates, then a "
			"seed from your typing? (y/n) " : roots ? "Build the "
			"certificate store for HTTPS now? (y/n) " : "HTTPS needs a "
			"random seed, once, from your typing. Make it now? (y/n) "))
		return;
	if (roots) {
		br_status_line("Building the certificate store (a minute on a 68030)...");
		g_tls_ok = tls_init(g_cafile, NULL) == 0;
	}
	if (seed)
		br_seed();
}


void br_tls_note(const char *msg)
{
	fprintf(stderr, "%s\n", msg);
}


/* --- the page's scripts ------------------------------------------------------ */

void br_js_flag(void)
{
	/* (pages from the network and files; not Manx's own) */
	g_doc.scripts = pagejs_on && !g_gopher && !g_feed && strncmp(g_url, "about:", 6) != 0;
	if (g_doc.scripts)
		g_doc.byte_cap = 8UL * 1024 * 1024;
}


/* has the page something for its scripts to do at once? */
int br_js_now(void)
{
	return pagejs_running() && pagejs_wait() == 0;
}


void br_h_log(void *ctx, const char *line)
{
	if (g_js_log) {
		fprintf(g_js_log, "%s\n", line);
		fflush(g_js_log);
	}
}


void br_h_go(void *ctx, const char *url, int replace)
{
	snprintf(g_js_go, sizeof g_js_go, "%s", url);
	g_js_replace = replace;
}


void br_h_submit(void *ctx, nodeid form)
{
	g_js_submit = form;
}


int br_h_ask(void *ctx, int kind, const char *text, char *buf, size_t n)
{
	char q[300];

	if (++g_js_asks > 8)		/* (enough of them) */
		return 0;
	if (kind == 'p') {
		snprintf(q, sizeof q, "%.200s: ", text);
		return br_prompt(q, buf, n, 0);
	}
	snprintf(q, sizeof q, "%.250s  %s", text, kind == 'c' ? "(y/n) " : "(a key)");
	return br_confirm(q);
}


const char *br_h_field(void *ctx, nodeid id, int what)
{
	static char b[12];
	struct field *f = g_have_forms ? forms_field(&g_forms, id) : NULL;

	if (f == NULL)
		return NULL;
	if (f->type == FT_CHECKBOX || f->type == FT_RADIO)
		return what == 'v' ? NULL : f->checked ? "1" : "";
	if (f->type == FT_SELECT) {
		if (what == 'v')
			return NULL;
		snprintf(b, sizeof b, "%u", (unsigned)f->selected);
		return f->selected ? b : "";
	}
	return what == 'v' && f->type != FT_FILE ? f->value ? f->value : "" : NULL;
}


void br_h_set_field(void *ctx, nodeid id, int what, const char *v)
{
	struct field *f = g_have_forms ? forms_field(&g_forms, id) : NULL;

	if (f == NULL)
		return;
	if (f->type == FT_CHECKBOX || f->type == FT_RADIO) {
		if (what == 'c' && (f->checked != 0) != (*v != '\0')) {
			if (f->type == FT_RADIO && !*v)
				f->checked = 0;
			else
				forms_click(&g_forms, f);
			br_field_changed();
		}
	} else if (f->type == FT_SELECT) {
		if (what == 'c')
			forms_choose(f, (nodeid)atoi(v));
	} else if (what == 'v')
		forms_set_text(f, v);
}


long br_page_y(void)
{
	const long *tops = g_have_page ? layout_tops(&g_page) : NULL;

	return tops && g_top >= 0 && g_top < (long)g_page.nlines ? tops[g_top] : 0;
}


void br_h_window(void *ctx, int *w, int *h, long *top)
{
	if (V.m) {
		*w = V.pane_w;
		*h = V.pane_h;
		*top = br_page_y();
	}
}


/* does node id show, as the page's styles have it now? */
int br_node_shows(nodeid id)
{
	struct style s;
	nodeid k;

	for (k = id; k > 1; k = g_doc.nodes[k].parent) {
		const char *css = doc_attr(&g_doc, k, ATTR_STYLE), *nid = doc_attr(&g_doc, k, ATTR_ID);

		if (g_doc.nodes[k].type != NODE_ELEM)
			continue;
		style_for(g_doc.nodes[k].tag, doc_hidden(&g_doc, k), css, nid, &s);
		if (s.display == D_NONE)
			return 0;
		if (g_doc.sheet && (css_style(g_doc.sheet, &g_doc, k, nid, doc_attr(&g_doc, k, ATTR_CLASS),
			V.pane_w, NULL) & CSS_HIDDEN) && !css_inline_shows(css))
			return 0;
	}
	return k == 1;
}


/* where it is: only roughly, its line's top and the page's width (the layout
 * doesn't remember elements); 0 when it doesn't show */
int br_h_box(void *ctx, nodeid id, long *b)
{
	const long *tops = g_have_page ? layout_tops(&g_page) : NULL;
	const char *nid = doc_attr(&g_doc, id, ATTR_ID);
	long ln = -1, k = br_link_of(id);

	if (!br_node_shows(id))
		return 0;
	if (k >= 0)
		ln = (long)g_page.links[k].line;
	else if (nid && *nid)
		ln = layout_anchor(&g_page, nid);
	b[0] = 0;
	b[1] = (tops && ln >= 0 && ln < (long)g_page.nlines ? tops[ln] : 0) - br_page_y();
	b[2] = V.m ? V.pane_w : 800;
	b[3] = 20;
	return 1;
}


void br_h_scroll(void *ctx, long y)
{
	const long *tops = g_have_page ? layout_tops(&g_page) : NULL;
	long i = 0;

	if (tops == NULL)
		return;
	while (i + 1 < (long)g_page.nlines && tops[i + 1] <= y)
		i++;
	br_scroll_to(i);
}


void br_h_focus(void *ctx, nodeid id)
{
	br_select_link(br_link_of(id));
}


/* while a script runs: the front end's turn; it may say to stop */
int br_h_stop(void *ctx)
{
	(void)ctx;
	if (br_poll(BROWSER_POLL_SCRIPT) < 0) {
		br_message("The page's script was stopped.", NULL);
		return 1;
	}
	return 0;
}


void br_js_begin(void)
{
	static const struct js_host h = { NULL, br_h_log, br_h_go, br_h_submit, NULL, br_h_ask, NULL, NULL,
		br_h_field, br_h_set_field, br_h_window, br_h_box, br_h_scroll, br_h_focus, NULL, NULL, NULL, NULL, NULL,
		NULL, NULL, br_h_stop, 0 };

	g_js_asks = 0;
	if (g_doc.scripts)
		pagejs_begin(&g_doc, &g_base, g_url, &h);
}


/* a script ran: what it changed taken in, and shown (now, or when there's time) */
/* The style sheets read again for the class names scripts have brought: that takes a
 * while, so once for all of them, when the scripts are quiet or it has been long. */
int br_js_classes(int now)
{
	int total, done;

	if (!g_js_class || (!now && br_js_now() && os_msec() - g_js_class_at < 12000))
		return 0;
	g_js_class = 0;
	g_js_class_at = os_msec();
	pcss_sync(1);
	pcss_count(&total, &done);
	if (done < total)
		g_css_busy = 1;
	return done < total;
}


void br_js_sync(int now)
{
	int what = pagejs_changed(), total, done;

	if (what & JS_DRAWN) {
		if (pimg_drawn())
			g_img_busy = 1;
		what &= ~JS_DRAWN;
	}
	if (what == 0)
		return;
	if (what & JS_NODES) {
		if (g_have_forms)
			forms_sync(&g_forms);
		else
			br_make_forms();
		pimg_sync();
		g_img_busy = 1;
		pagejs_synced();
		pagejs_changed();	/* (fields given their values) */
	} else
		pimg_moved();
	if (html_stylesheets) {
		pcss_sync(0);
		if (what & JS_CLASS) {
			if (!g_js_class && br_js_now())
				g_js_class_at = os_msec();
			g_js_class = 1;
		}
		br_js_classes(now);
		pcss_count(&total, &done);
		if (done < total)
			g_css_busy = 1;
	}
	if (now && !g_css_busy)
		br_relayout_same_text();
	else
		g_img_relayout = 1;
}


/* an event at node id: 1 when the page wants nothing more done */
int br_js_event(nodeid id, const char *type, const char *arg)
{
	int r;

	if (!pagejs_running())
		return 0;
	r = pagejs_event(id, type, arg);
	br_js_sync(1);
	return r;
}


/* what scripts asked for: 1 when the page has changed for another */
int br_js_wishes(void)
{
	static char url[URL_MAX];
	nodeid f = g_js_submit;

	if (f) {
		g_js_submit = 0;
		br_submit_now(f, 0);
		return 1;
	}
	if (!g_js_go[0])
		return 0;
	snprintf(url, sizeof url, "%s", g_js_go);
	g_js_go[0] = '\0';
	if (++g_js_hops > 6) {
		br_message("The page keeps going on to others: stopped.", NULL);
		return 0;
	}
	if (g_js_replace && !(br_same_doc(url, g_url) && strchr(url, '#'))) {
		snprintf(g_refresh_url, sizeof g_refresh_url, "%s", url);
		br_do_refresh();
	} else
		br_go_url(url);
	return 1;
}


/* the front end's turn while a picture, sheet, font or frame is fetched or
 * decoded (shown: its rows are drawn as they come): -1 to stop the piece
 * of work (it goes on later) */
static int work_poll(void *ctx, int shown)
{
	(void)ctx;
	return br_poll(shown ? BROWSER_POLL_SHOWN : BROWSER_POLL_WORK);
}

/* a piece of the page's image work, while no key waits */
/* a frame's document is in the page, under <iframe> host: what the page
 * has anew (forms, pictures, sheets), the page laid out again */
void br_frame_landed(nodeid host)
{
	int total, done;

	if (g_doc.sheet)
		css_touch(g_doc.sheet);
	if (g_have_forms)
		forms_sync(&g_forms);
	else
		br_make_forms();
	pimg_sync();
	g_img_busy = 1;
	if (html_stylesheets) {
		pcss_sync(0);
		pcss_count(&total, &done);
		if (done < total)
			g_css_busy = 1;
	}
	br_relayout_same_text();
	br_redraw(0);
	if (host)
		br_js_event(host, "load", NULL);
}


void br_img_work(void)
{
	unsigned long now;
	int r;

	/* (one piece of work: a fetch, or one image's decoding) */
	if (g_css_busy) {
		/* the style sheets first: they say what is laid out at all,
		 * images included */
		r = pcss_step(work_poll, NULL);
		if (r == PCSS_READ)
			g_img_relayout = 1;
		if (r == PCSS_IDLE)
			g_css_busy = 0;
		now = os_msec();
		/* (not again before eight times what it took has gone by) */
		if (g_img_relayout && (r == PCSS_IDLE
			|| now - g_img_relaid > (g_relay_ms > 250 ? 8 * g_relay_ms : 2000))) {
			g_img_relayout = 0;
			br_relayout_same_text();
			g_img_relaid = os_msec();
			g_relay_ms = g_img_relaid - now;
			if (g_frag[0]) {
				long ln = layout_anchor(&g_page, g_frag);

				if (ln >= 0)
					br_scroll_to(ln);
			}
		}
		return;
	}
	/* then its frames' documents (those the sheets leave shown) */
	if (g_frm_busy && !g_css_busy) {
		r = pfrm_step(work_poll, NULL);
		if (r == PFRM_IDLE)
			g_frm_busy = 0;
		else {
			if (r == PFRM_READ)
				br_frame_landed(pfrm_last());
			return;
		}
	}
	/* then its web fonts (what the sheets asked for), one at a time */
	if (g_font_busy && !g_css_busy) {
		r = pfont_step(work_poll, NULL);
		if (r == PFONT_IDLE)
			g_font_busy = 0;
		else {
			if (r == PFONT_READ)
				br_relayout_same_text();
			return;
		}
	}
	/* (a module's many files take turns with the pictures: neither waits long) */
	if ((br_js_now() || (!g_img_busy && pagejs_running()))
		&& !(g_img_busy && !g_img_relayout && pagejs_fetching() && (g_js_turn ^= 1))) {
		/* then its scripts (the pictures after, but for what waits for
		 * them); the page laid out when they are through, or now and then */
		r = pagejs_step(!g_img_busy, work_poll, NULL);
		if (r == PJS_RAN)
			br_js_sync(0);
		if (g_js_go[0] || g_js_submit || r == PJS_STOPPED)
			return;
		if (br_js_classes(0)) {
			g_img_relayout = 1;
			return;
		}
		now = os_msec();
		if (g_img_relayout && !g_css_busy && (!br_js_now()
			|| now - g_img_relaid > (g_relay_ms > 250 ? 8 * g_relay_ms : 2000))) {
			g_img_relayout = 0;
			br_relayout_same_text();
			g_img_relaid = os_msec();
			g_relay_ms = g_img_relaid - now;
		}
		if (r != PJS_IDLE || !g_img_busy)
			return;
	}
	if (!g_img_busy)
		return;
	/* (the line cut off at the bottom is shown too) */
	r = pimg_step(&g_page, g_top, br_view_rows() + 1, work_poll, NULL);
	now = os_msec();
	if (r == PIMG_SIZED)
		g_img_relayout = 1;
	if (r == PIMG_IDLE)
		g_img_busy = 0;
	/* new sizes: lay out again, but not more often than every 2 s (this
	 * makes g_img_busy again: what the new layout shows may need work) */
	if (g_img_relayout && (r == PIMG_IDLE
		|| now - g_img_relaid > (g_relay_ms > 250 ? 8 * g_relay_ms : 2000))) {
		g_img_relayout = 0;
		g_img_relaid = now;
		br_relayout_same_text();
		if (g_frag[0]) {
			/* opened at a #fragment: the images above it have
			 * moved it */
			long ln = layout_anchor(&g_page, g_frag);

			if (ln >= 0)
				br_scroll_to(ln);
		}
	}
	if (!g_img_busy)
		g_frag[0] = '\0';
}
