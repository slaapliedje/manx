/*
 * nav.c - going places: the history and the tabs, the session kept for
 * the next run, links followed, refreshes, feeds, bookmarks, what was typed
 * at g, the page printed, saved or shown as source.
 */
#include "internal.h"


/* the attribute a link's URL is in: an <a>'s href; a frame's, a media
 * element's or source's src */
int br_link_attr(nodeid node)
{
	switch (node ? g_doc.nodes[node].tag : 0) {
	case TAG_FRAME: case TAG_IFRAME: case TAG_VIDEO: case TAG_AUDIO:
	case TAG_SOURCE: case TAG_EMBED:
		return ATTR_SRC;
	default:
		return ATTR_HREF;
	}
}


/* --- history -------------------------------------------------------------- */

void br_hist_save_pos(void)
{
	if (T && T->hpos >= 0) {
		T->hist[T->hpos].top = g_top;
		T->hist[T->hpos].sel = g_sel;
	}
}


void br_hist_free(struct hist *h)
{
	xfree(h->url);
	xfree(h->title);
	xfree(h->post_body);
	xfree(h->post_key);
	xfree(h->frames);
}


void br_hist_push(const char *url)
{
	int i;

	/* forward history is dropped when a new page is visited */
	for (i = T->hpos + 1; i < T->nhist; i++)
		br_hist_free(&T->hist[i]);
	T->nhist = T->hpos + 1;
	if (T->nhist == HIST_MAX) {
		br_hist_free(&T->hist[0]);
		memmove(T->hist, T->hist + 1, (HIST_MAX - 1) * sizeof T->hist[0]);
		T->nhist--;
	}
	memset(&T->hist[T->nhist], 0, sizeof T->hist[0]);
	T->hist[T->nhist].url = xstrdup(url);
	T->hist[T->nhist].title = xstrdup(g_have_page ? doc_title(&g_doc) : "");
	T->hist[T->nhist].frames = g_frames ? xstrdup(g_frames) : NULL;
	T->hist[T->nhist].sel = -1;
	T->hpos = T->nhist++;
}


/* go to a new URL */
void br_visit(const char *url)
{
	/* (the tracking parameters go before the URL is fetched or kept) */
	if (fetch_strip_tracking) {
		static char clean[URL_MAX];

		snprintf(clean, sizeof clean, "%s", url);
		if (url_strip_tracking(clean))
			url = clean;
	}
	br_hist_save_pos();
	if (br_load(url, NULL, L_NORMAL, NULL) == 1)
		return;			/* (a file, saved: the page stays) */
	br_hist_push(g_url);
}


/* a link aimed at one of the page's frames: the page again, with url in
 * that frame */
void br_visit_frame(const char *name, const char *url)
{
	char *chosen = frames_choose(g_frames, name, url);
	static char page[URL_MAX];
	int rc;

	if (chosen == NULL)
		return;
	snprintf(page, sizeof page, "%.*s", (int)strcspn(g_url, "#"), g_url);
	br_hist_save_pos();
	g_fchosen = chosen;
	rc = br_load(page, NULL, L_NORMAL, NULL);
	g_fchosen = NULL;
	xfree(chosen);
	if (rc == 1)
		return;
	br_hist_push(g_url);
}


/* send a form with POST: the answer is a new page, which remembers what
 * was sent (going back to it asks before sending it again) */
void br_visit_post(const char *url, char *body, size_t len,
	const char *type)
{
	static unsigned long seq;
	struct fetch_opts o;
	char ref[URL_MAX], key[URL_MAX + 40];

	snprintf(ref, sizeof ref, "%s", g_url);
	/* the answer is kept in the cache under a name of its own */
	snprintf(key, sizeof key, "post:%lu.%lu:%.2000s", (unsigned long)time(NULL),
		++seq, url);
	memset(&o, 0, sizeof o);
	o.body = body;
	o.body_len = len;
	o.body_type = type;
	o.referer = ref;
	br_hist_save_pos();
	if (br_load(url, &o, L_NORMAL, key) == 1) {
		xfree(body);		/* (the answer was a file, saved) */
		return;
	}
	br_hist_push(g_url);
	T->hist[T->hpos].post_key = xstrdup(key);
	T->hist[T->hpos].post_body = body;	/* the history keeps it */
	T->hist[T->hpos].post_len = len;
	snprintf(T->hist[T->hpos].post_type, sizeof T->hist[T->hpos].post_type,
		"%s", type);
}


/* load history entry h again (mode: L_HISTORY going back, L_RELOAD for
 * r): a form's answer from the cache, or sent again only when the user
 * says so */
void br_reload_entry(struct hist *h, int mode)
{
	struct fetch_opts o;
	static struct cache_meta m;

	if (h->post_body == NULL) {
		g_fchosen = h->frames;
		br_load(h->url, NULL, mode, NULL);
		g_fchosen = NULL;
		return;
	}
	if (mode == L_HISTORY && h->post_key && cache_lookup(h->post_key, &m)
		&& br_load_cached(h->post_key, &m, "") == 0)
		return;
	if (!br_confirm("This page was the answer to a form. Send the form "
		"again? (y/n) ")) {
		static const char html[] = "<title>Form answer</title>"
			"<h1>The answer to a form</h1><p>This page came from sending "
			"a form, which wasn't sent again. <b>r</b> sends it again.";

		br_load_string(html, h->url);
		return;
	}
	memset(&o, 0, sizeof o);
	o.body = h->post_body;
	o.body_len = h->post_len;
	o.body_type = h->post_type;
	br_load(h->url, &o, L_NORMAL, h->post_key);
}


void br_back(void)
{
	struct hist *h;

	if (T->hpos <= 0) {
		br_message("Already at the first page.", NULL);
		return;
	}
	br_hist_save_pos();
	T->hpos--;
	h = &T->hist[T->hpos];
	br_reload_entry(h, L_HISTORY);
	br_scroll_to(h->top);
	if (br_link_visible(h->sel))
		g_sel = h->sel;
}


void br_forward(void)
{
	struct hist *h;

	if (T->hpos + 1 >= T->nhist) {
		br_message("No page to go forward to.", NULL);
		return;
	}
	br_hist_save_pos();
	T->hpos++;
	h = &T->hist[T->hpos];
	br_reload_entry(h, L_HISTORY);
	br_scroll_to(h->top);
	if (br_link_visible(h->sel))
		g_sel = h->sel;
}


/* --- tabs ------------------------------------------------------------- */

struct tab *br_tab_alloc(void)
{
	struct tab *t = xmalloc(sizeof *t);

	if (t) {
		memset(t, 0, sizeof *t);
		t->hpos = -1;
	}
	return t;
}


/* the current tab's page is in: its history entry's title is the page's
 * (what the title row calls the tab while it sleeps) */
void br_tab_note_title(void)
{
	struct hist *h;

	if (T == NULL || T->hpos < 0 || !g_have_page)
		return;
	h = &T->hist[T->hpos];
	xfree(h->title);
	h->title = xstrdup(doc_title(&g_doc));
}


/* show tab n: its page again, as going back shows one */
void br_tab_switch(int n)
{
	struct hist *h;

	if (n < 0 || n >= g_ntabs || g_tabs[n] == T)
		return;
	br_hist_save_pos();
	br_tab_note_title();
	g_tab = n;
	T = g_tabs[n];
	if (T->hpos < 0) {
		br_visit(g_home);
		return;
	}
	h = &T->hist[T->hpos];
	br_reload_entry(h, L_HISTORY);
	br_scroll_to(h->top);
	if (br_link_visible(h->sel))
		g_sel = h->sel;
	br_tab_note_title();
}


/* the tab after this one (dir 1) or before it, round the end */
void br_tab_step(int dir)
{
	if (g_ntabs < 2) {
		br_message("One tab (t opens another).", NULL);
		return;
	}
	br_tab_switch((g_tab + dir + g_ntabs) % g_ntabs);
}


/* a new tab after this one, showing url (the home page when NULL) */
void br_tab_new(const char *url)
{
	struct tab *t;
	int i;

	if (g_ntabs >= TABS_MAX) {
		br_message("No more tabs (x closes this one).", NULL);
		return;
	}
	if ((t = br_tab_alloc()) == NULL)
		return;
	br_hist_save_pos();
	br_tab_note_title();
	for (i = g_ntabs; i > g_tab + 1; i--)
		g_tabs[i] = g_tabs[i - 1];
	g_tabs[++g_tab] = t;
	g_ntabs++;
	T = t;
	br_visit(url && *url ? url : g_home);
	if (T->hpos < 0)		/* (a file, saved: the page shown all the same) */
		br_hist_push(g_url);
}


/* link k (the selected one, or the one clicked) in a new tab; none: the
 * home page */
void br_tab_new_link(long k)
{
	static char buf[URL_MAX];

	if (k < 0 || (unsigned long)k >= g_page.nlinks
		|| g_page.links[k].kind != LK_HREF) {
		br_tab_new(NULL);
		return;
	}
	if (br_link_url(k, buf, sizeof buf) < 0) {
		br_message("That link's URL is not usable.", NULL);
		return;
	}
	br_tab_new(buf);
}


/* close tab n; the current one closed, the one to its right takes its
 * place, else the left */
void br_tab_close_n(int n)
{
	struct tab *t;
	int i, cur = n == g_tab;

	if (n < 0 || n >= g_ntabs)
		return;
	if (g_ntabs <= 1) {
		br_message("This is the only tab (q quits).", NULL);
		return;
	}
	t = g_tabs[n];
	for (i = 0; i < t->nhist; i++)
		br_hist_free(&t->hist[i]);
	xfree(t);
	for (i = n; i + 1 < g_ntabs; i++)
		g_tabs[i] = g_tabs[i + 1];
	g_tabs[--g_ntabs] = NULL;
	if (cur) {
		T = NULL;
		g_tab = -1;
		br_tab_switch(n < g_ntabs ? n : g_ntabs - 1);
	} else if (n < g_tab)
		g_tab--;
}


/* T: the tabs as a list to choose from */
void br_tab_menu(void)
{
	char *items[TABS_MAX];
	char line[160];
	int i, n, pick;

	if (g_ntabs < 2) {
		br_message("One tab (t opens another).", NULL);
		return;
	}
	for (n = 0; n < g_ntabs; n++) {
		snprintf(line, sizeof line, "%d  %.120s", n + 1, br_tab_label(g_tabs[n]));
		if ((items[n] = xstrdup(line)) == NULL)
			break;
	}
	if (n == 0)
		return;
	pick = br_menu("Tabs:", items, n, g_tab < n ? g_tab : 0);
	for (i = 0; i < n; i++)
		xfree(items[i]);
	if (pick >= 0)
		br_tab_switch(pick);
}


/* --- the session: the tabs, kept for the next run (restore = on) -------- */

/* the tabs' pages into ~/.manx/session: the current tab's number, then
 * a URL a line */
void br_session_save(void)
{
	char path[600], *buf;
	size_t cap = 32, n;
	int i;

	if (!g_restore || os_datapath(path, sizeof path, "session") == NULL)
		return;
	for (i = 0; i < g_ntabs; i++)
		if (g_tabs[i]->hpos >= 0)
			cap += strlen(g_tabs[i]->hist[g_tabs[i]->hpos].url) + 2;
	if ((buf = xmalloc(cap)) == NULL)
		return;
	n = (size_t)sprintf(buf, "%d\n", g_tab + 1);
	for (i = 0; i < g_ntabs; i++) {
		const struct tab *t = g_tabs[i];

		if (t->hpos >= 0)
			n += (size_t)sprintf(buf + n, "%s\n", t->hist[t->hpos].url);
	}
	os_write_file(path, buf, n, 0600);
	xfree(buf);
}


/* between keys: the session file again when the tabs or the page changed */
void br_session_note(void)
{
	static char last[URL_MAX + 40];
	char now[URL_MAX + 40];

	if (!g_restore)
		return;
	snprintf(now, sizeof now, "%d/%d %s", g_tab, g_ntabs, g_url);
	if (strcmp(now, last) == 0)
		return;
	strcpy(last, now);
	br_session_save();
}


/* the last run's tabs, from the session file: 1 when there were any
 * (the current one's page is shown, the others sleep) */
int br_session_restore(void)
{
	char path[600], *p, *e;
	unsigned char *data;
	size_t n;
	int cur;

	if (!g_restore || os_datapath(path, sizeof path, "session") == NULL
		|| (data = os_read_file(path, &n)) == NULL)
		return 0;
	p = (char *)data;
	p[n] = '\0';
	cur = atoi(p);
	p = strchr(p, '\n');
	for (p = p ? p + 1 : ""; *p && g_ntabs < TABS_MAX; p = e ? e + 1 : "") {
		struct tab *t;

		if ((e = strchr(p, '\n')) != NULL)
			*e = '\0';
		if (*p == '\0' || (strncmp(p, "http://", 7) && strncmp(p, "https://", 8)
				&& strncmp(p, "gopher://", 9) && strncmp(p, "file:", 5)
				&& strncmp(p, "about:", 6)))
			continue;
		if ((t = br_tab_alloc()) == NULL)
			break;
		t->hist[0].url = xstrdup(p);
		t->hist[0].title = xstrdup("");
		t->hist[0].sel = -1;
		t->nhist = 1;
		t->hpos = 0;
		g_tabs[g_ntabs++] = t;
	}
	xfree(data);
	if (g_ntabs == 0)
		return 0;
	g_tab = cur >= 1 && cur <= g_ntabs ? cur - 1 : 0;
	T = g_tabs[g_tab];
	br_reload_entry(&T->hist[0], L_HISTORY);
	br_tab_note_title();
	return 1;
}


/* --- links ----------------------------------------------------------- */

/* the same document, apart from the fragment? */
int br_same_doc(const char *a, const char *b)
{
	size_t la = strcspn(a, "#"), lb = strcspn(b, "#");

	return la == lb && strncmp(a, b, la) == 0;
}


void br_go_url(const char *target)
{
	static char buf[URL_MAX];
	const char *f;

	/* a jump within the page */
	if (g_have_page && br_same_doc(target, g_url)
		&& (f = strchr(target, '#')) != NULL) {
		long ln = layout_anchor(&g_page, f + 1);

		br_hist_save_pos();
		br_hist_push(target);
		snprintf(g_url, sizeof g_url, "%s", target);
		if (ln >= 0) {
			g_top = ln;
			br_scroll_to(g_top);
			g_sel = br_first_visible();
		} else
			br_message("No anchor \"%s\" on this page.", f + 1);
		return;
	}
	/* a gopher search item: ask for the words */
	if (strncmp(target, "gopher://", 9) == 0) {
		const char *p = strchr(target + 9, '/');

		if (p && p[1] == '7' && !strchr(p, '?')) {
			char words[200], *o;
			size_t i;

			words[0] = '\0';
			if (!br_prompt("Search: ", words, sizeof words, 0) || !words[0])
				return;
			snprintf(buf, sizeof buf, "%s?", target);
			o = buf + strlen(buf);
			for (i = 0; words[i] && o < buf + sizeof buf - 4; i++) {
				unsigned char c = (unsigned char)words[i];

				if (c == ' ')
					*o++ = '+';
				else if (c < 0x21 || c > 0x7E || c == '#'
					|| c == '%' || c == '+' || c == '&') {
					sprintf(o, "%%%02X", c);
					o += 3;
				} else
					*o++ = (char)c;
			}
			*o = '\0';
			target = buf;
		}
	}
	if (strncmp(target, "telnet:", 7) == 0 || strncmp(target, "mailto:", 7) == 0
		|| strncmp(target, "javascript:", 11) == 0) {
		br_message("Manx can't follow %s links.", target);
		return;
	}
	br_visit(target);
}


/* --- refresh ----------------------------------------------------------- */

/*
 * The page asks to go on to another: a Refresh header or <meta
 * http-equiv=refresh> ("2; url=/next"). Done after the seconds it gives,
 * from the main loop, unless z or Esc says to stay (Anubis's check for
 * browsers without JavaScript is one: wait, then go on). A refresh of the
 * page itself isn't done: news pages ask for one every few minutes, and
 * on a 68030 each costs seconds and the reader's place.
 */
void br_refresh_plan(const char *content)
{
	static struct url u;
	static char ref[URL_MAX];
	long secs;

	g_refresh_url[0] = '\0';
	if (!content[0] || http_refresh(content, &secs, ref, sizeof ref) < 0
		|| !ref[0] || url_resolve(&g_base, ref, &u) != URL_OK
		|| url_format(&u, g_refresh_url, sizeof g_refresh_url, 1) != URL_OK) {
		g_refresh_url[0] = '\0';
		return;
	}
	if ((strcmp(u.scheme, "http") && strcmp(u.scheme, "https")
			&& strcmp(u.scheme, "gopher")
			&& (strcmp(u.scheme, "file") || strncmp(g_url, "file:", 5)))
		|| br_same_doc(g_refresh_url, g_url)) {
		g_refresh_url[0] = '\0';
		return;
	}
	if (g_refresh_hops >= REFRESH_HOPS_MAX) {
		/* round and round (a check that never passes, say) */
		snprintf(g_msg, sizeof g_msg, "Not going on again (%d times in a "
			"row): %s", g_refresh_hops, g_refresh_url);
		g_refresh_url[0] = '\0';
		return;
	}
	g_refresh_at = os_msec() + (unsigned long)secs * 1000UL;
	if (secs > 0 && !g_msg[0])
		snprintf(g_msg, sizeof g_msg, "Going on in %ld s (z: stay here): %s",
			secs, g_refresh_url);
}


/* ms until the page's refresh is due (0: now), or -1: there's none */
int br_refresh_left(void)
{
	long left;

	if (!g_refresh_url[0])
		return -1;
	left = (long)(g_refresh_at - os_msec());
	return left <= 0 ? 0 : left > 3600000L ? 3600000 : (int)left;
}


/* ms to wait for a key: until a refresh or a script's timer is due */
int br_until_due(void)
{
	int r = br_refresh_left();
	long t = pagejs_wait();

	if (t < 0 || (r >= 0 && r < t))
		return r;
	return t > 3600000L ? 3600000 : (int)t;
}


/* go on: the new page takes the place of the one that asked, as a
 * redirect would (Back doesn't land on it, to be sent on again) */
void br_do_refresh(void)
{
	static char url[URL_MAX];
	struct hist *h;

	snprintf(url, sizeof url, "%s", g_refresh_url);
	g_refresh_url[0] = '\0';
	g_refresh_hops++;
	g_refreshing = 1;
	br_load(url, NULL, L_NORMAL, NULL);
	g_refreshing = 0;
	if (T->hpos < 0) {
		br_hist_push(g_url);
		return;
	}
	h = &T->hist[T->hpos];
	br_hist_free(h);
	memset(h, 0, sizeof *h);
	h->url = xstrdup(g_url);
	h->title = xstrdup(g_have_page ? doc_title(&g_doc) : "");
	h->frames = g_frames ? xstrdup(g_frames) : NULL;
	h->sel = -1;
}


/* --- feeds ------------------------------------------------------------- */

int br_ends_with(const char *s, const char *tail)
{
	size_t a = strlen(s), b = strlen(tail);

	return a >= b && strcmp(s + a - b, tail) == 0;
}


/* a space-separated list (rel="alternate") has word */
int br_has_word(const char *s, const char *w)
{
	size_t n = strlen(w);

	while (*s) {
		while (*s == ' ')
			s++;
		if (strncmp(s, w, n) == 0 && (s[n] == ' ' || s[n] == '\0'))
			return 1;
		while (*s && *s != ' ')
			s++;
	}
	return 0;
}


/* where sites whose pages are walled off (Cloudflare) or need JavaScript
 * keep a feed that isn't: into url, 0; or -1 */
int br_known_feed(const struct url *u, char *url, size_t n)
{
	const char *h = strncmp(u->host, "www.", 4) == 0 ? u->host + 4 : u->host;
	const char *p = u->path;
	unsigned long id;
	size_t k;

	/* Stack Exchange: a question, with its answers */
	if ((strcmp(h, "stackoverflow.com") == 0 || strcmp(h, "superuser.com") == 0
			|| strcmp(h, "serverfault.com") == 0
			|| strcmp(h, "askubuntu.com") == 0
			|| strcmp(h, "mathoverflow.net") == 0
			|| br_ends_with(h, ".stackexchange.com"))
		&& (sscanf(p, "/questions/%lu", &id) == 1
			|| sscanf(p, "/q/%lu", &id) == 1)) {
		snprintf(url, n, "https://%s/feeds/question/%lu", u->host, id);
		return 0;
	}
	/* Reddit: any listing or thread, with .rss on the end (what its login
	 * wall was sent to, dest=, if that's where this is) */
	if (strcmp(h, "reddit.com") == 0 || br_ends_with(h, ".reddit.com")) {
		static char dest[URL_MAX];
		static struct url du;
		const char *d = strstr(u->query, "dest=");

		if (strncmp(p, "/login", 6) == 0 && d) {
			size_t i, o = 0;
			unsigned c;

			for (i = 5; d[i] && d[i] != '&' && o + 1 < sizeof dest; i++)
				if (d[i] == '%' && sscanf(d + i + 1, "%2x", &c) == 1) {
					dest[o++] = (char)c;
					i += 2;
				} else
					dest[o++] = d[i];
			dest[o] = '\0';
			if (url_parse(dest, &du) == URL_OK)
				p = du.path;
		}
		k = strlen(p);
		if (k > 1900)
			return -1;
		snprintf(url, n, "https://www.reddit.com%.1900s%s.rss", k ? p : "/",
			k && p[k - 1] == '/' ? "" : "/");
		return 0;
	}
	/* Invision Community (AtariAge): a forum's newest topics, from
	 * /forum/12-name/ */
	if (strncmp(p, "/forum/", 7) == 0 && p[7] >= '0' && p[7] <= '9') {
		k = strcspn(p + 7, "/");
		if (strchr(p + 7, '-') && strchr(p + 7, '-') < p + 7 + k) {
			snprintf(url, n, "%s://%s/forum/%.*s.xml/", u->scheme, u->host,
				(int)k, p + 7);
			return 0;
		}
	}
	/* Medium: a writer's or a publication's */
	if (strcmp(h, "medium.com") == 0 && p[0] == '/' && p[1]) {
		k = strcspn(p + 1, "/");
		snprintf(url, n, "https://medium.com/feed/%.*s", (int)k, p + 1);
		return 0;
	}
	return -1;
}


/* This page's feed into url: the one it names (<link rel=alternate
 * type=application/rss+xml...>), else known_feed's. 0, or -1: none. */
int br_page_feed(char *url, size_t n)
{
	static struct url u;
	unsigned long id;

	if (g_feed)
		return -1;
	for (id = 2; id < g_doc.nnodes; id++) {
		const char *rel, *type, *href;

		if (g_doc.nodes[id].type != NODE_ELEM
			|| g_doc.nodes[id].tag != TAG_LINK)
			continue;
		rel = doc_attr(&g_doc, (nodeid)id, ATTR_REL);
		type = doc_attr(&g_doc, (nodeid)id, ATTR_TYPE);
		href = doc_attr(&g_doc, (nodeid)id, ATTR_HREF);
		if (rel && type && href && *href && br_has_word(rel, "alternate")
			&& feed_type(type) && url_resolve(&g_base, href, &u) == URL_OK
			&& url_format(&u, url, n, 0) == URL_OK)
			return 0;
	}
	if (url_parse(g_url, &u) != URL_OK)
		return -1;
	return br_known_feed(&u, url, n);
}


/* a page that came walled off or all but empty, with a feed to offer:
 * say so */
void br_feed_hint(int status)
{
	static char url[URL_MAX];
	size_t k = strlen(g_msg);

	if (g_feed || g_refresh_url[0]
		|| (status < 400 && g_have_page && g_page.nlines > 12)
		|| br_page_feed(url, sizeof url) < 0)
		return;
	snprintf(g_msg + k, sizeof g_msg - k, "%sF: its feed", k ? "  " : "");
}


/* link k's URL, resolved, in buf: 0, or -1 (not a link, or unusable) */
int br_link_url(long k, char *buf, size_t n)
{
	const struct llink *l;
	const char *h;
	static struct url u;

	if (k < 0 || (unsigned long)k >= g_page.nlinks)
		return -1;
	l = &g_page.links[k];
	if (l->kind != LK_HREF)
		return -1;
	h = doc_attr(&g_doc, l->node, br_link_attr(l->node));
	if (h == NULL || url_resolve(&g_base, h, &u) != URL_OK
		|| url_format(&u, buf, n, 1) != URL_OK)
		return -1;
	return 0;
}


void br_follow(void)
{
	const struct llink *k;
	const char *h;
	static char buf[URL_MAX];

	if (!br_link_visible(g_sel)) {
		br_message("No link selected (Up/Down or Tab select one).", NULL);
		return;
	}
	k = &g_page.links[g_sel];
	if (k->kind == LK_CLICK) {
		nodeid at = k->node, f;

		if (br_js_event(at, "click", NULL) || (f = doc_fold_of(&g_doc, at)) == 0)
			return;
		doc_set(&g_doc, f, "open", doc_open(&g_doc, f) ? NULL : "");
		if (g_doc.sheet)
			css_touch(g_doc.sheet);
		br_relayout_keep();
		br_js_event(f, "toggle", NULL);
		return;
	}
	if (k->kind != LK_HREF) {
		br_field_action(k->node);
		return;
	}
	if (pagejs_running()) {
		nodeid at = k->node;
		long i;

		if (br_js_event(at, "click", NULL) || g_js_go[0])
			return;
		/* (the page may have been laid out again) */
		if ((i = br_link_of(at)) < 0)
			return;
		g_sel = i;
		k = &g_page.links[g_sel];
	}
	if (br_link_url(g_sel, buf, sizeof buf) < 0) {
		br_message("That link's URL is not usable.", NULL);
		return;
	}
	if (g_frames && g_doc.nodes[k->node].tag == TAG_A
		&& (h = doc_attr(&g_doc, k->node, ATTR_TARGET)) != NULL
		&& frames_has(g_frames, h)) {
		br_visit_frame(h, buf);
		return;
	}
	br_go_url(buf);
}


/* a path on this machine as a file: URL in out: 1, or 0 when in isn't
 * one (~ is $HOME; a relative path must exist, being otherwise a host) */
/* a full path as a file: URL (Windows: file:///C:/dir/file) */
void br_file_url(const char *path, char *out, size_t n)
{
#ifdef _WIN32
	size_t i;

	snprintf(out, n, "file:///%s", path);
	for (i = 0; out[i]; i++)
		if (out[i] == '\\')
			out[i] = '/';
#else
	snprintf(out, n, "file://%s", path);
#endif
}


int br_local_url(const char *in, char *out, size_t n)
{
	char cwd[URL_MAX / 2];
	const char *home;
	long sz, mt;

#ifdef _WIN32
	/* C:\dir\file, \dir\file, ~\file, or a file here */
	if ((in[0] == '~' && (in[1] == '/' || in[1] == '\\' || in[1] == '\0'))
		&& (home = getenv("USERPROFILE")) != NULL) {
		snprintf(cwd, sizeof cwd, "%s%s", home, in + 1);
		br_file_url(cwd, out, n);
		return 1;
	}
	if (!(((in[0] | 0x20) >= 'a' && (in[0] | 0x20) <= 'z' && in[1] == ':')
		|| in[0] == '\\' || in[0] == '/' || strncmp(in, "./", 2) == 0
		|| strncmp(in, ".\\", 2) == 0) && os_file_info(in, &sz, &mt) != 0)
		return 0;
	if (_fullpath(cwd, in, sizeof cwd) == NULL)
		return 0;
	br_file_url(cwd, out, n);
	return 1;
#else
	if ((in[0] == '~' && (in[1] == '/' || in[1] == '\0'))
		&& (home = getenv("HOME")) != NULL) {
		snprintf(out, n, "file://%s%s", strcmp(home, "/") ? home : "", in + 1);
		return 1;
	}
	if (in[0] == '/') {
		br_file_url(in, out, n);
		return 1;
	}
	if (strncmp(in, "./", 2) != 0 && os_file_info(in, &sz, &mt) != 0)
		return 0;
	if (getcwd(cwd, sizeof cwd) == NULL)
		return 0;
	if (strncmp(in, "./", 2) == 0)
		in += 2;
	snprintf(out, n, "file://%s/%s", strcmp(cwd, "/") ? cwd : "", in);
	return 1;
#endif
}


/* what was typed at g: a URL, a file, or words to search for */
void br_typed(const char *in, char *out, size_t n)
{
	const char *p;

	while (*in == ' ')
		in++;
	if (strstr(in, "://") || strncmp(in, "about:", 6) == 0
		|| strncmp(in, "file:", 5) == 0)
		snprintf(out, n, "%s", in);
	else if (br_local_url(in, out, n))
		;
	else if (!strchr(in, ' ') && strchr(in, '.'))
		snprintf(out, n, "https://%s", in);
	else {
		char *o;

		snprintf(out, n, "%s", g_search);
		o = out + strlen(out);
		for (p = in; *p && o < out + n - 4; p++) {
			unsigned char c = (unsigned char)*p;

			if (c == ' ')
				*o++ = '+';
			else if (c < 0x21 || c > 0x7E || strchr("#%&+?=", c)) {
				sprintf(o, "%%%02X", c);
				o += 3;
			} else
				*o++ = (char)c;
		}
		*o = '\0';
	}
}


/* link k in a new window: xmanx again, with its URL (w, the middle
 * button, Shift and a click) */
void br_link_new_window(long k)
{
	static char buf[URL_MAX];
	const char *prog;

	if (k < 0 || (unsigned long)k >= g_page.nlinks
		|| g_page.links[k].kind != LK_HREF) {
		br_message("No link selected (w opens the link in a new window).", NULL);
		return;
	}
	if (br_link_url(k, buf, sizeof buf) < 0) {
		br_message("That link's URL is not usable.", NULL);
		return;
	}
	if (V.m == NULL) {
		br_message("New windows are xmanx's (t: the link in a new tab).", NULL);
		return;
	}
	prog = update_self();
	if (prog == NULL || !prog[0])
		prog = "xmanx";
	if (os_spawn(prog, buf) < 0)
		br_message("Can't start another xmanx.", NULL);
	else
		br_message("In a new window: %.200s", buf);
}


/* p: the page's text, as laid out, to the print command (print = lpr),
 * or, with none, into a file in Downloads */
void br_print_page(void)
{
	char *buf;
	size_t cap, n;

	if (!g_have_page) {
		br_message("No page.", NULL);
		return;
	}
	cap = g_page.text_len + g_page.nlines + 2;
	if ((buf = xmalloc(cap)) == NULL)
		return;
	n = br_page_text(buf, cap, 0, g_page.text_len + 1);
	if (n && buf[n - 1] != '\n' && n + 1 < cap)
		buf[n++] = '\n';
#if !defined(_WIN32) && !defined(MANX_TOS)
	if (g_print && *g_print && CB.run) {
		char path[600], cmd[800], what[200];
		int rc;

		if (os_datapath(path, sizeof path, "print.txt") == NULL
			|| os_write_file(path, buf, n, 0600) < 0) {
			br_message("Can't write the text to print.", NULL);
			xfree(buf);
			return;
		}
		snprintf(cmd, sizeof cmd, "%s < %s", g_print, path);
		rc = CB.run(CB.ctx, cmd);
		remove(path);
		if (rc == 0)
			snprintf(what, sizeof what, "Printed %lu lines with %.100s.",
				g_page.nlines, g_print);
		else
			snprintf(what, sizeof what, "%.100s failed (%d).", g_print, rc);
		br_message("%s", what);
		xfree(buf);
		return;
	}
#endif
	{
		char cd[200], stem[100];
		const char *p = g_url, *e;
		size_t k;

		/* the page's name, with .txt */
		e = p + strcspn(p, "?#");
		for (k = (size_t)(e - p); k > 0 && p[k - 1] != '/' && p[k - 1] != ':'; k--)
			;
		snprintf(stem, sizeof stem, "%.*s", (int)(e - p - (long)k), p + k);
		if ((p = strrchr(stem, '.')) != NULL && p > stem)
			stem[p - stem] = '\0';
		if (!stem[0])
			strcpy(stem, "page");
		snprintf(cd, sizeof cd, "attachment; filename=\"%s.txt\"", stem);
		memset(&g_dl, 0, sizeof g_dl);
		if (br_dl_open(g_url, "text/plain", cd) < 0) {
			xfree(buf);
			return;
		}
	}
	g_dl.shown = os_msec() + 100000UL;	/* (no progress: it's quick) */
	fwrite(buf, 1, n, g_dl.f);
	g_dl.bytes = n;
	br_dl_finish(1, NULL);
	memset(&g_dl, 0, sizeof g_dl);
	xfree(buf);
}


/* s percent-encoded (RFC 3986's unreserved characters as they are) into
 * out, up to its fragment; the bytes written */
size_t br_url_encode_into(char *out, size_t cap, const char *s)
{
	size_t n = 0;

	for (; *s && *s != '#' && n + 4 < cap; s++) {
		unsigned char c = (unsigned char)*s;

		if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')
			|| (c >= '0' && c <= '9') || c == '-' || c == '.' || c == '_'
			|| c == '~')
			out[n++] = (char)c;
		else {
			sprintf(out + n, "%%%02X", c);
			n += 3;
		}
	}
	out[n] = '\0';
	return n;
}


/* R: the page through the reader service (reader = URL in the config
 * file: FrogFind's read.php?a=, or the gateway's), which sends it back
 * as text that fits a small machine; the page's URL goes on the end,
 * or where %s is */
void br_reader_view(void)
{
	static char buf[URL_MAX];
	const char *at, *p;
	size_t n = 0;

	if (g_reader == NULL || !*g_reader) {
		br_message("No reader service set (reader = URL in the config file).", NULL);
		return;
	}
	if (!g_have_page || !g_url[0] || strncmp(g_url, "about:", 6) == 0) {
		br_message("This page is Manx's own.", NULL);
		return;
	}
	at = strstr(g_reader, "%s");
	if (strncmp(g_url, g_reader, at ? (size_t)(at - g_reader)
		: strlen(g_reader)) == 0) {
		br_message("This is the reader's page already.", NULL);
		return;
	}
	for (p = g_reader; *p && n + 4 < sizeof buf; p++) {
		if (at && p == at) {
			n += br_url_encode_into(buf + n, sizeof buf - n, g_url);
			p++;
			continue;
		}
		buf[n++] = *p;
	}
	buf[n] = '\0';
	if (at == NULL)
		br_url_encode_into(buf + n, sizeof buf - n, g_url);
	br_go_url(buf);
}


/* Ctrl-C: the selection; without one, the link under the pointer's
 * URL, the selected link's, or the page's */
void br_copy_key(void)
{
	static char buf[URL_MAX];
	long k = g_hover >= 0 ? g_hover : g_sel_shown ? g_sel : -1;

	if (br_sel_any()) {
		br_sel_copy(0);
		return;
	}
	if (k >= 0 && (unsigned long)k < g_page.nlinks && br_link_url(k, buf, sizeof buf) >= 0) {
		if (fetch_strip_tracking)
			url_strip_tracking(buf);
		br_copy(buf, strlen(buf), 0);
		br_message("Copied the link's URL.", NULL);
		return;
	}
	if (!g_url[0])
		return;
	br_copy(g_url, strlen(g_url), 0);
	br_message("Copied the page's URL.", NULL);
}


/* d: the selected link's file */
void br_download_link(void)
{
	static char buf[URL_MAX];

	if (!br_link_visible(g_sel) || g_page.links[g_sel].kind != LK_HREF) {
		br_message("No link selected (d saves a link's file; s saves this page).",
			NULL);
		return;
	}
	if (br_link_url(g_sel, buf, sizeof buf) < 0) {
		br_message("That link's URL is not usable.", NULL);
		return;
	}
	br_download(buf);
}


/* \: the page's source, as a page of text (view-source:URL) */
void br_view_source(void)
{
	static char buf[URL_MAX + 16];

	if (strncmp(g_url, "about:", 6) == 0 || strncmp(g_url, "view-source:", 12) == 0) {
		br_message("This page is Manx's own.", NULL);
		return;
	}
	snprintf(buf, sizeof buf, "view-source:%.*s", (int)strcspn(g_url, "#"), g_url);
	br_go_url(buf);
}


/* --- bookmarks ------------------------------------------------------- */

/* the bookmarks are a page: $MANX_HOME/bookmarks.html, one link a line */
void br_add_bookmark(void)
{
	char path[600], title[300], line[URL_MAX * 2 + 800], eu[URL_MAX + 200],
		et[700];
	const char *t = g_have_page ? doc_title(&g_doc) : "";
	long size, mtime;
	FILE *f;

	if (strncmp(g_url, "about:", 6) == 0) {
		br_message("Nothing to keep here.", NULL);
		return;
	}
	snprintf(title, sizeof title, "%.250s", *t ? t : g_url);
	if (!br_prompt("Bookmark as: ", title, sizeof title, 0) || !title[0])
		return;
	if (os_datapath(path, sizeof path, "bookmarks.html") == NULL) {
		br_message("No place for bookmarks ($HOME or $MANX_HOME).", NULL);
		return;
	}
	br_html_escape(g_url, eu, sizeof eu);
	br_html_escape(title, et, sizeof et);
	{
		/* (quotes too, for the attribute) */
		char *q;

		while ((q = strchr(eu, '"')) != NULL)
			*q = '\'';
	}
	if (os_file_info(path, &size, &mtime) < 0) {
		f = fopen(path, "w");
		if (f)
			fputs("<title>Bookmarks</title>\n<h1>Bookmarks</h1>\n"
				"<p>(Manx adds a line with a; the file is " "bookmarks.html in "
				"~/.manx: edit it to change or remove them.)\n<ul>\n", f);
	} else
		f = fopen(path, "a");
	if (f == NULL) {
		br_message("Can't write the bookmarks file.", NULL);
		return;
	}
	chmod(path, 0600);
	snprintf(line, sizeof line, "<li><a href=\"%s\">%s</a>\n", eu, et);
	fputs(line, f);
	fclose(f);
	br_message("Bookmarked: %.250s", title);
}


void br_show_bookmarks(void)
{
	char path[600], url[700];
	long size, mtime;

	if (os_datapath(path, sizeof path, "bookmarks.html") == NULL
		|| os_file_info(path, &size, &mtime) < 0) {
		br_message("No bookmarks yet (a adds this page).", NULL);
		return;
	}
	br_file_url(path, url, sizeof url);
	br_visit(url);
}


/* --- main ------------------------------------------------------------- */

void br_show_info(void)
{
	snprintf(g_msg, sizeof g_msg, "%.160s  %.40s  %.60s  %lu lines, %lu links",
		g_url, g_ctype[0] ? g_ctype : "", g_info, g_page.nlines,
		g_page.nlinks);
	g_msg_sticky = 1;
}
