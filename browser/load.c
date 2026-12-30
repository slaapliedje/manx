/*
 * load.c - a page fetched and made a document: the fetch callbacks, files
 * saved as they come, HTTP authentication, the cache, frames, the pages
 * Manx makes itself (errors, about:...).
 */
#include "internal.h"


/* --- loading ------------------------------------------------------------- */

void br_on_status(void *ctx, const char *msg)
{
	(void)ctx;
	br_message("%s", msg);
	br_redraw(0);
}


void br_feed_html(void *ctx, const char *s, size_t n)
{
	(void)ctx;
	html_load_feed(&g_load, (const unsigned char *)s, n);
}


int br_is_html(const char *ct)
{
	return !*ct || strcmp(ct, "text/html") == 0
		|| strcmp(ct, "application/xhtml+xml") == 0;
}


/* --- downloads ------------------------------------------------------------ */

static char h_cdisp[300];		/* the response's Content-Disposition */

struct dlstate g_dl;

const char *br_downloads_dir(void)
{
	return g_downloads && g_downloads[0] ? g_downloads : os_downloads_dir();
}


/* the extension a type's files have, or "" */
const char *br_type_ext(const char *ct)
{
	static const struct { const char *type, *ext; } t[] = {
		{ "text/html", ".html" }, { "application/xhtml+xml", ".html" },
		{ "text/plain", ".txt" }, { "text/css", ".css" },
		{ "application/pdf", ".pdf" }, { "application/zip", ".zip" },
		{ "application/gzip", ".gz" }, { "application/x-gzip", ".gz" },
		{ "application/x-tar", ".tar" }, { "application/x-bzip2", ".bz2" },
		{ "application/x-xz", ".xz" }, { "application/json", ".json" },
		{ "application/javascript", ".js" }, { "text/javascript", ".js" },
		{ "image/png", ".png" }, { "image/jpeg", ".jpg" },
		{ "image/gif", ".gif" }, { "image/webp", ".webp" },
		{ "image/svg+xml", ".svg" }, { "image/avif", ".avif" },
		{ "audio/mpeg", ".mp3" }, { "video/mp4", ".mp4" },
		{ "application/rss+xml", ".xml" }, { "application/atom+xml", ".xml" },
		{ "text/xml", ".xml" }, { "application/xml", ".xml" },
	};
	size_t i;

	for (i = 0; i < sizeof t / sizeof t[0]; i++)
		if (strcmp(ct, t[i].type) == 0)
			return t[i].ext;
	return "";
}


/* a name for the file url sends (type ct; cd its Content-Disposition, or
 * ""): the header's, else the URL's last part, made safe for a directory */
void br_dl_name(const char *url, const char *ct, const char *cd, char *out,
	size_t n)
{
	char raw[300];
	const char *p, *e;
	size_t i, o = 0;

	raw[0] = '\0';
	if ((p = strstr(cd, "filename*=")) != NULL) {
		/* RFC 5987: charset'language'percent-encoded */
		p += 10;
		if ((e = strstr(p, "''")) != NULL)
			p = e + 2;
		snprintf(raw, sizeof raw, "%.*s", (int)strcspn(p, ";"), p);
	} else if ((p = strstr(cd, "filename=")) != NULL) {
		p += 9;
		if (*p == '"')
			snprintf(raw, sizeof raw, "%.*s", (int)strcspn(p + 1, "\""), p + 1);
		else
			snprintf(raw, sizeof raw, "%.*s", (int)strcspn(p, "; "), p);
	}
	if (!raw[0]) {
		/* the URL's path's last part */
		p = strstr(url, "://");
		p = p ? strchr(p + 3, '/') : NULL;
		if (p) {
			e = p + strcspn(p, "?#");
			while (e > p && e[-1] == '/')
				e--;
			for (i = (size_t)(e - p); i > 0 && p[i - 1] != '/'; i--)
				;
			snprintf(raw, sizeof raw, "%.*s", (int)(e - (p + i)), p + i);
		}
	}
	/* percent-decoded, then no path parts or oddities */
	for (i = 0; raw[i] && o + 1 < n && o < 120; i++) {
		unsigned char c = (unsigned char)raw[i];

		if (c == '%' && isxdigit((unsigned char)raw[i + 1])
			&& isxdigit((unsigned char)raw[i + 2])) {
			char h[3] = { raw[i + 1], raw[i + 2], 0 };

			c = (unsigned char)strtol(h, NULL, 16);
			i += 2;
		}
		if (c < 32 || c == 127 || strchr("/\\:*?\"<>|", c))
			c = '_';
		out[o++] = (char)c;
	}
	while (o > 0 && ((unsigned char)out[o - 1] & 0xC0) == 0x80)
		o--;			/* (not inside a UTF-8 character) */
	out[o] = '\0';
	while (out[0] == '.' || out[0] == ' ')
		memmove(out, out + 1, strlen(out));
	while ((o = strlen(out)) > 0 && (out[o - 1] == ' ' || out[o - 1] == '.'))
		out[o - 1] = '\0';
	if (!out[0])
		snprintf(out, n, "download");
	if (strrchr(out, '.') == NULL && strlen(out) + strlen(br_type_ext(ct)) + 1 <= n)
		strcat(out, br_type_ext(ct));
}


/* open the file url's (type ct) bytes go to: 0, or -1 with a message */
int br_dl_open(const char *url, const char *ct, const char *cd)
{
	const char *dir = br_downloads_dir();
	char *dot;
	int k;
	long sz, mt;

	if (dir == NULL) {
		br_message("No place for downloads (the downloads setting).", NULL);
		return -1;
	}
	br_dl_name(url, ct, cd, g_dl.name, sizeof g_dl.name);
	/* a name not taken: "name (2).ext" ... */
	for (k = 1; k < 100; k++) {
		char stem[160], ext[40];

		snprintf(stem, sizeof stem, "%s", g_dl.name);
		ext[0] = '\0';
		if ((dot = strrchr(stem, '.')) != NULL && dot > stem) {
			snprintf(ext, sizeof ext, "%.39s", dot);
			*dot = '\0';
		}
		if (k == 1)
			snprintf(g_dl.path, sizeof g_dl.path, "%s/%s%s", dir, stem, ext);
		else
			snprintf(g_dl.path, sizeof g_dl.path, "%s/%s (%d)%s", dir, stem,
				k, ext);
		if (os_file_info(g_dl.path, &sz, &mt) != 0)
			break;
	}
	if ((g_dl.f = fopen(g_dl.path, "wb")) == NULL) {
		snprintf(g_msg, sizeof g_msg, "Can't write in %.200s.", dir);
		return -1;
	}
	snprintf(g_dl.name, sizeof g_dl.name, "%.159s", strrchr(g_dl.path, '/') + 1);
	g_dl.bytes = 0;
	g_dl.shown = os_msec();
	return 0;
}


/* a download's head (d): the file is opened, or an error noted */
void br_dl_head(void *ctx, int status, const char *ctype,
	const char *charset, const char *url)
{
	(void)ctx;
	(void)charset;
	if (status >= 400) {
		snprintf(g_msg, sizeof g_msg, "HTTP %d: nothing saved.", status);
		g_dl.failed = 1;
		return;
	}
	br_dl_open(url && *url ? url : "download", ctype, h_cdisp);
}


/* bytes of the file: written; the status line says how far it is */
int br_dl_body(void *ctx, const unsigned char *d, size_t n)
{
	unsigned long now;

	(void)ctx;
	if (g_dl.f == NULL)
		return -1;
	if (fwrite(d, 1, n, g_dl.f) != n) {
		g_dl.failed = 1;
		return -1;
	}
	g_dl.bytes += n;
	now = os_msec();
	if (now - g_dl.shown > 500) {
		g_dl.shown = now;
		snprintf(g_msg, sizeof g_msg, "Saving %.100s  %lu KB  (z: stop)",
			g_dl.name, g_dl.bytes / 1024);
		br_redraw(0);
	}
	if (br_stop_asked()) {
		g_dl.stopped = 1;
		return -1;
	}
	return 0;
}


/* the transfer starts over (a broken one retried): from the top */
void br_dl_reset(void *ctx)
{
	(void)ctx;
	if (g_dl.f) {
		fclose(g_dl.f);
		g_dl.f = fopen(g_dl.path, "wb");
		g_dl.bytes = 0;
	}
}


/* the file is complete (ok), or not: then it is removed. err: the
 * fetch's error, or NULL. The message says what happened. */
void br_dl_finish(int ok, const char *err)
{
	const char *dir = br_downloads_dir();

	if (g_dl.f == NULL) {
		if (err && *err)
			br_message("%s", err);
		else if (!g_msg[0])
			br_message("Nothing saved.", NULL);
		return;
	}
	if (fclose(g_dl.f) != 0)
		ok = 0;
	g_dl.f = NULL;
	if (ok) {
		snprintf(g_msg, sizeof g_msg, "Saved %.100s (%lu KB) in %.150s",
			g_dl.name, (g_dl.bytes + 1023) / 1024, dir ? dir : "");
		g_msg_sticky = 1;
	} else {
		remove(g_dl.path);
		if (g_dl.stopped)
			br_message("Stopped: %.100s not kept.", g_dl.name);
		else if (err && *err)
			br_message("%s", err);
		else
			br_message("Can't save %.100s.", g_dl.name);
	}
}


/* --- HTTP Basic authentication -------------------------------------------- */

static int g_auth_tries;		/* 401s answered for this page so far */

/* does a WWW-Authenticate challenge offer Basic? */
int br_auth_basic(const char *challenge)
{
	char low[300];
	size_t i;

	for (i = 0; challenge[i] && i < sizeof low - 1; i++)
		low[i] = challenge[i] >= 'A' && challenge[i] <= 'Z' ?
			(char)(challenge[i] + 32) : challenge[i];
	low[i] = '\0';
	return strncmp(low, "basic", 5) == 0 || strstr(low, " basic") != NULL
		|| strstr(low, ",basic") != NULL;
}


/* ask for the name and password url's server wants (challenge names the
 * realm), and keep them for its pages: 1, or 0 when the user won't */
int br_auth_prompt(const char *url, const char *challenge)
{
	static char user[120];
	char pass[120], label[300], realm[120], host[URL_HOST_MAX + 8];
	static struct url u;
	const char *p;

	realm[0] = '\0';
	if ((p = strstr(challenge, "realm=")) != NULL) {
		p += 6;
		if (*p == '"')
			snprintf(realm, sizeof realm, "%.*s", (int)strcspn(p + 1, "\""), p + 1);
		else
			snprintf(realm, sizeof realm, "%.*s", (int)strcspn(p, ", "), p);
	}
	if (url_parse(url, &u) == URL_OK)
		snprintf(host, sizeof host, "%s", u.host);
	else
		snprintf(host, sizeof host, "%.250s", url);
	if (realm[0])
		snprintf(label, sizeof label, "Name for \"%.60s\" at %.100s: ", realm, host);
	else
		snprintf(label, sizeof label, "Name for %.100s: ", host);
	if (!br_prompt(label, user, sizeof user, 0) || !user[0])
		return 0;
	pass[0] = '\0';
	if (!br_prompt("Password: ", pass, sizeof pass, BROWSER_PROMPT_MASK)) {
		memset(pass, 0, sizeof pass);
		return 0;
	}
	fetch_auth_set(url, user, pass);
	memset(pass, 0, sizeof pass);
	return 1;
}


/* a picture Manx's decoders take: shown on a page of its own instead */
int br_image_type(const char *ct)
{
	return strcmp(ct, "image/gif") == 0 || strcmp(ct, "image/png") == 0
		|| strcmp(ct, "image/jpeg") == 0 || strcmp(ct, "image/jpg") == 0
		|| strcmp(ct, "image/pjpeg") == 0 || strcmp(ct, "image/webp") == 0
#ifdef MANX_SVG
		|| strcmp(ct, "image/svg+xml") == 0
#endif
		;
}


/* the response's cache headers (of the final response) */
static char h_cc[200], h_expires[64], h_date[64], h_etag[128], h_lastmod[64];
static char h_refresh[URL_MAX + 40];
static char h_wwwauth[300];		/* a 401's WWW-Authenticate */

void br_on_header(void *ctx, const char *name, const char *value)
{
	char *dst = NULL;
	size_t n = 0, i;
	char low[32];

	(void)ctx;
	for (i = 0; name[i] && i < sizeof low - 1; i++)
		low[i] = name[i] >= 'A' && name[i] <= 'Z' ? (char)(name[i] + 32)
			: name[i];
	low[i] = '\0';
	if (strcmp(low, "cache-control") == 0)
		dst = h_cc, n = sizeof h_cc;
	else if (strcmp(low, "expires") == 0)
		dst = h_expires, n = sizeof h_expires;
	else if (strcmp(low, "date") == 0)
		dst = h_date, n = sizeof h_date;
	else if (strcmp(low, "etag") == 0)
		dst = h_etag, n = sizeof h_etag;
	else if (strcmp(low, "last-modified") == 0)
		dst = h_lastmod, n = sizeof h_lastmod;
	else if (strcmp(low, "refresh") == 0)
		dst = h_refresh, n = sizeof h_refresh;
	else if (strcmp(low, "content-disposition") == 0)
		dst = h_cdisp, n = sizeof h_cdisp;
	else if (strcmp(low, "www-authenticate") == 0)
		dst = h_wwwauth, n = sizeof h_wwwauth;
	if (dst)
		snprintf(dst, n, "%s", value);
}


/* the cache entry this load writes (g_caching), or revalidates */
static char g_ckey[URL_MAX + 40];
static int g_caching, g_status;
static struct cache_meta g_cmeta;	/* the cached copy being checked */
static int g_revalidating;

int br_cacheable_type(const char *ct)
{
	return br_is_html(ct) || strncmp(ct, "text/", 5) == 0 || feed_type(ct);
}


void br_on_head(void *ctx, int status, const char *ctype,
	const char *charset, const char *url)
{
	(void)ctx;
	if (g_started)
		return;
	g_status = status;
	if (status == 304 && g_revalidating)
		return;			/* the cached copy is still good */
	snprintf(g_ctype, sizeof g_ctype, "%s", ctype);
	if (url && *url)
		snprintf(g_url, sizeof g_url, "%s", url);
	g_gopher = strcmp(ctype, "text/x-gopher-menu") == 0;
	g_feed = !g_gopher && feed_type(ctype);
	g_unsupported = !g_gopher && !g_feed && !br_is_html(ctype)
		&& strncmp(ctype, "text/", 5) != 0;
	/* (sent as a file to keep, whatever it is: Content-Disposition) */
	if (!g_unsupported && status < 400 && strncmp(h_cdisp, "attachment", 10) == 0
		&& (h_cdisp[10] == '\0' || h_cdisp[10] == ';' || h_cdisp[10] == ' '))
		g_unsupported = 1;
	if (g_unsupported) {
		/* not a page: a picture gets a page of its own (load);
		 * anything else is saved as it comes */
		if (status < 400 && (!br_image_type(ctype) || h_cdisp[0]))
			br_dl_open(url && *url ? url : g_url, ctype, h_cdisp);
		return;
	}
	g_doc.img_w = V.images ? V.pane_w : 0;	/* (srcset) */
	br_js_flag();
	html_load_begin(&g_load, &g_doc, charset,
		!g_gopher && !g_feed && !br_is_html(ctype));
	if (g_gopher)
		gophermap_begin(&g_gmap, br_feed_html, NULL);
	if (g_feed)
		feed_begin(&g_feedc, br_feed_html, NULL);
	g_started = 1;
	/* keep it on disk, if it's a page worth keeping */
	g_caching = g_ckey[0] && status == 200 && br_cacheable_type(ctype)
		&& cache_begin(g_ckey) == 0;
}


/* the front end's turn while the page comes: 1 when it says to stop */
int br_stop_asked(void)
{
	return br_poll(BROWSER_POLL_FETCH) < 0;
}


void br_feed_body(const unsigned char *d, size_t n)
{
	if (g_gopher)
		gophermap_feed(&g_gmap, d, n);
	else if (g_feed)
		feed_feed(&g_feedc, d, n);
	else
		html_load_feed(&g_load, d, n);
}


int br_on_body(void *ctx, const unsigned char *d, size_t n)
{
	unsigned long now;

	if (g_dl.f)
		return br_dl_body(ctx, d, n);
	if (!g_started && !g_unsupported)
		br_on_head(ctx, 200, "text/html", "", NULL);
	if (g_unsupported)
		return -1;
	if (g_caching)
		cache_write(d, n);
	br_feed_body(d, n);
	g_bytes += n;
	if (br_stop_asked()) {
		g_aborted = 1;
		return -1;
	}
	/* show the top of the page as it arrives (only the lines on
	 * screen are laid out, so this stays cheap) */
	now = os_msec();
	if (now - g_last_draw > 800) {
		g_last_draw = now;
		br_relayout(br_view_rows());
		g_top = 0;
		g_sel = -1;
		snprintf(g_msg, sizeof g_msg, "Loading %lu KB  (z: stop)",
			g_bytes / 1024);
		br_redraw(0);
	}
	return 0;
}


void br_on_reset(void *ctx)
{
	(void)ctx;
	pimg_end();
	pcss_end();
	pfont_end();
	pfrm_end();
	g_frm_busy = 0;
	g_css_busy = 0;
	doc_free(&g_doc);
	doc_init(&g_doc, 0);
	g_started = 0;
	g_bytes = 0;
	if (g_caching)
		cache_abort();
	g_caching = 0;
}


void br_drop_forms(void)
{
	if (g_have_forms)
		forms_free(&g_forms);
	g_have_forms = 0;
}


void br_make_forms(void)
{
	br_drop_forms();
	g_have_forms = forms_init(&g_forms, &g_doc) == 0;
}


/* show a page made here (errors, help) */
void br_load_text(const unsigned char *s, size_t n, const char *url,
	const char *charset, int plain)
{
	br_drop_forms();
	if (g_have_page) {
		layout_free(&g_page);
		g_have_page = 0;
	}
	pimg_end();
	pcss_end();
	pfont_end();
	pfrm_end();
	g_frm_busy = 0;
	g_img_busy = g_css_busy = 0;
	g_refresh_url[0] = '\0';
	g_hover = -1;
	g_sel_a = g_sel_b = -1;
	g_selecting = 0;
	br_pointer(0);
	xfree(g_frames);
	g_frames = NULL;
	doc_free(&g_doc);
	doc_init(&g_doc, 0);
	g_doc.img_w = V.images ? V.pane_w : 0;	/* (srcset) */
	html_load_begin(&g_load, &g_doc, charset, plain);
	html_load_feed(&g_load, s, n);
	html_load_end(&g_load);
	snprintf(g_url, sizeof g_url, "%s", url);
	url_parse(url, &g_base);
	g_ctype[0] = '\0';
	/* (not what the page before came with) */
	snprintf(g_info, sizeof g_info, "%s",
		strncmp(url, "about:", 6) == 0 ? "Manx's own page" : "");
	br_make_forms();
	br_relayout(0);
	g_top = 0;
	g_sel = br_first_visible();
}


void br_load_string(const char *html, const char *url)
{
	br_load_text((const unsigned char *)html, strlen(html), url, "utf-8", 0);
}


static const char start_html[] =
#ifdef MANX_TOS
	"<title>Manx</title><h1>Manx - a web browser for TOS/%s</h1>"
#else
	"<title>Manx</title><h1>Manx - a web browser for %s Unix</h1>"
#endif
	"<p>Press <b>g</b> and type a URL, or words to search for. "
	"<b>?</b> lists the keys.</p><ul>"
	"<li><a href=\"https://lite.duckduckgo.com/lite/\">DuckDuckGo Lite</a>"
	"<li><a href=\"https://en.m.wikipedia.org/\">Wikipedia</a>"
	"<li><a href=\"https://news.ycombinator.com/\">Hacker News</a>"
	"<li><a href=\"https://text.npr.org/\">NPR text</a>"
	"<li><a href=\"gopher://gopher.floodgap.com/\">Floodgap gopher</a>"
	"<li><a href=\"http://example.com/\">example.com</a></ul>";

void br_html_escape(const char *s, char *out, size_t n)
{
	size_t o = 0;

	for (; *s && o + 6 < n; s++) {
		const char *e = *s == '<' ? "&lt;" : *s == '&' ? "&amp;"
			: *s == '>' ? "&gt;" : NULL;

		if (e) {
			strcpy(out + o, e);
			o += strlen(e);
		} else
			out[o++] = *s;
	}
	out[o] = '\0';
}


void br_error_page(const char *url, const char *why)
{
	static char html[URL_MAX * 2 + 600];
	static char eu[URL_MAX + 200], ew[400];

	br_html_escape(url, eu, sizeof eu);
	br_html_escape(why, ew, sizeof ew);
	snprintf(html, sizeof html, "<title>Can't load the page</title>"
		"<h1>Can't load the page</h1><p>%.1000s</p><p><b>%.300s</b></p>"
		"<p>r tries again, Left goes back.</p>", eu, ew);
	br_load_string(html, url);
	g_msg[0] = '\0';
}


/* the page's host is on the block list (block.h): say so, and offer
 * the way there anyway */
void br_blocked_page(const char *url)
{
	static char html[URL_MAX * 3 + 800];
	static char eu[URL_MAX + 200];
	static struct url u;

	br_html_escape(url, eu, sizeof eu);
	if (url_parse(url, &u) != URL_OK)
		u.host[0] = '\0';
	snprintf(html, sizeof html, "<title>Blocked</title><h1>Blocked</h1>"
		"<p>%.1000s</p><p><b>%.250s</b> is on the block list: an "
		"advertising or tracking host (the built-in list, and "
		"~/.manx/block).</p><p><a href=\"about:unblock?%.1000s\">Go "
		"there anyway</a>, for the rest of the run. Left goes back.</p>",
		eu, u.host, eu);
	br_load_string(html, url);
	g_msg[0] = '\0';
}


void br_doc_reset(void)
{
	pagejs_end();
	g_js_go[0] = '\0';
	g_js_submit = 0;
	g_js_class = 0;
	br_drop_forms();
	if (g_have_page) {
		layout_free(&g_page);
		g_have_page = 0;
	}
	pimg_end();
	pcss_end();
	pfont_end();
	pfrm_end();
	g_frm_busy = 0;
	g_img_busy = g_css_busy = 0;
	g_img_relayout = 0;
	g_refresh_url[0] = '\0';
	xfree(g_frames);
	g_frames = NULL;
	doc_free(&g_doc);
	doc_init(&g_doc, 0);
	g_started = g_gopher = g_feed = g_aborted = g_unsupported = 0;
	g_bytes = 0;
	g_top = 0;
	g_sel = -1;
	g_hover = -1;
	g_sel_a = g_sel_b = -1;
	g_selecting = 0;
	br_pointer(0);
	g_sel_shown = !V.images;
	g_info[0] = '\0';
}


/* frames_get: a frame's document, fetched whole */
struct fgot {
	struct frame_bytes *out;
	size_t cap;
};

void br_fr_head(void *ctx, int status, const char *ctype,
	const char *charset, const char *url)
{
	struct fgot *g = ctx;

	(void)status;
	(void)ctype;
	snprintf(g->out->charset, sizeof g->out->charset, "%s", charset);
	snprintf(g->out->url, sizeof g->out->url, "%s", url ? url : "");
}


int br_fr_body(void *ctx, const unsigned char *d, size_t n)
{
	struct fgot *g = ctx;
	struct frame_bytes *o = g->out;

	if (o->len + n > g->cap) {
		size_t cap = g->cap ? g->cap * 2 : 16384;
		unsigned char *p;

		while (cap < o->len + n)
			cap *= 2;
		if ((p = xrealloc(o->data, cap)) == NULL)
			return -1;
		o->data = p;
		g->cap = cap;
	}
	memcpy(o->data + o->len, d, n);
	o->len += n;
	return br_stop_asked() ? -1 : 0;
}


void br_fr_reset(void *ctx)
{
	struct fgot *g = ctx;

	g->out->len = 0;
}


int br_get_frame(void *ctx, const char *url, struct frame_bytes *out)
{
	static struct fetch_result res;
	struct fetch_opts o;
	struct fetch_cb cb;
	struct fgot g;

	(void)ctx;
	/* (a page from the network gets no local files, as for its
	 * pictures and style sheets) */
	if (strncmp(url, "file:", 5) == 0 && strncmp(g_url, "file:", 5) != 0) {
		snprintf(out->error, sizeof out->error, "a local file");
		return -1;
	}
	memset(&g, 0, sizeof g);
	g.out = out;
	memset(&cb, 0, sizeof cb);
	cb.ctx = &g;
	cb.status = br_on_status;
	cb.head = br_fr_head;
	cb.body = br_fr_body;
	cb.reset = br_fr_reset;
	memset(&o, 0, sizeof o);
	o.referer = g_url;
	br_message("Loading frame %.250s", url);
	br_redraw(0);
	if (fetch_ex(url, "GET", &o, &cb, &res) < 0) {
		snprintf(out->error, sizeof out->error, "%s", res.error);
		return -1;
	}
	return 0;
}


/* the page is frames: make them one page, in its place */
void br_frames_page(void)
{
	char *state, *html;

	html = frames_compose(&g_doc, g_load.tree.frameset, &g_base,
		g_fchosen ? g_fchosen : "", br_get_frame, NULL, &state);
	if (html == NULL)
		return;			/* (the frame links stay) */
	doc_free(&g_doc);
	doc_init(&g_doc, 0);
	g_doc.img_w = V.images ? V.pane_w : 0;	/* (srcset) */
	html_load_begin(&g_load, &g_doc, "utf-8", 0);
	html_load_feed(&g_load, (const unsigned char *)html, strlen(html));
	html_load_end(&g_load);
	xfree(html);
	xfree(g_frames);
	g_frames = state;
}


/* the hide list's sheet (hide.h) for this page: its cookie bars and ad
 * boxes, last in the cascade, whatever the page's own sheets say */
void br_hide_page(void)
{
	size_t n;
	char *css = hide_sheet(g_base.host, &n);

	if (css == NULL)
		return;
	if (g_doc.sheet == NULL)
		g_doc.sheet = css_new();
	if (g_doc.sheet != NULL) {
		css_begin(g_doc.sheet, NULL, (nodeid)0xffff);
		css_feed(g_doc.sheet, css, n);
		css_end(g_doc.sheet);
	}
	xfree(css);
}


/* the document is complete: its base URL, forms, layout, the fragment */
void br_finish_doc(const char *frag)
{
	if (g_gopher)
		gophermap_end(&g_gmap);
	if (g_feed)
		feed_end(&g_feedc);
	html_load_end(&g_load);
	/* a fragment asked for survives redirects */
	if (frag[0] && !strchr(g_url, '#')
		&& strlen(g_url) + strlen(frag) + 2 < sizeof g_url) {
		strcat(g_url, "#");
		strcat(g_url, frag);
	}
	/* links are relative to <base href>, else to the page */
	url_parse(g_url, &g_base);
	if (g_load.tree.base_href[0]) {
		static struct url b;

		if (url_resolve(&g_base, g_load.tree.base_href, &b) == URL_OK)
			g_base = b;
	}
	if (g_load.tree.frameset && !g_gopher && !g_feed)
		br_frames_page();
	br_make_forms();
	pimg_begin(&g_doc, &g_base, g_url);
	if (html_stylesheets) {
		pcss_begin(&g_doc, &g_base, g_url);
		g_css_busy = 1;
	}
	pfont_begin(&g_doc, &g_base, g_url);
	g_font_busy = 1;
	pfrm_begin(&g_doc, &g_base, g_url);
	br_hide_page();
	br_js_begin();
	br_relayout(0);
	g_top = 0;
	snprintf(g_frag, sizeof g_frag, "%s", frag);
	if (frag[0]) {
		long ln = layout_anchor(&g_page, frag);

		if (ln >= 0)
			g_top = ln;
	}
	br_scroll_to(g_top);
	g_sel = br_first_visible();
}


int br_cached_body(void *ctx, const unsigned char *d, size_t n)
{
	(void)ctx;
	br_feed_body(d, n);
	g_bytes += n;
	return 0;
}


/* the page from the cache: 0, or -1 (then nothing has changed) */
int br_load_cached(const char *key, const struct cache_meta *m,
	const char *frag)
{
	static struct cache_meta mm;
	long age;

	if (!cache_lookup(key, &mm))
		return -1;
	br_doc_reset();
	snprintf(g_ctype, sizeof g_ctype, "%s", m->type);
	g_gopher = strcmp(m->type, "text/x-gopher-menu") == 0;
	g_feed = !g_gopher && feed_type(m->type);
	g_doc.img_w = V.images ? V.pane_w : 0;	/* (srcset) */
	br_js_flag();
	html_load_begin(&g_load, &g_doc, m->charset,
		!g_gopher && !g_feed && !br_is_html(m->type));
	if (g_gopher)
		gophermap_begin(&g_gmap, br_feed_html, NULL);
	if (g_feed)
		feed_begin(&g_feedc, br_feed_html, NULL);
	g_started = 1;
	if (cache_read(key, &mm, br_cached_body, NULL) < 0) {
		html_load_end(&g_load);
		return -1;
	}
	snprintf(g_url, sizeof g_url, "%s", mm.location[0] ? mm.location : mm.url);
	br_finish_doc(frag);
	age = ((long)time(NULL) - mm.stored) / 60;
	snprintf(g_info, sizeof g_info, "from the cache (%ld min old)  %lu KB",
		age < 0 ? 0L : age, g_bytes / 1024);
	g_msg[0] = '\0';
	br_refresh_plan(g_load.tree.meta_refresh);
	return 0;
}


/* store what just loaded (or not) */
void br_cache_finish(int ok, const char *final_url)
{
	static struct cache_meta m;
	int no_store;
	long now = (long)time(NULL);

	if (!g_caching)
		return;
	g_caching = 0;
	memset(&m, 0, sizeof m);
	m.fresh_until = cache_freshness(h_cc[0] ? h_cc : NULL,
		h_expires[0] ? h_expires : NULL, h_date[0] ? h_date : NULL, now,
		&no_store);
	if (!ok || no_store) {
		cache_abort();
		if (no_store)
			cache_remove(g_ckey);
		return;
	}
	snprintf(m.url, sizeof m.url, "%s", g_ckey);
	snprintf(m.location, sizeof m.location, "%.*s",
		(int)strcspn(final_url, "#"), final_url);
	snprintf(m.type, sizeof m.type, "%s", g_ctype);
	snprintf(m.charset, sizeof m.charset, "%s", charset_name(g_load.cs));
	m.stored = now;
	snprintf(m.etag, sizeof m.etag, "%s", h_etag);
	snprintf(m.last_modified, sizeof m.last_modified, "%s", h_lastmod);
	cache_commit(&m);
}


/* about:update: the newest release, and (about:update?install, followed
 * from that page only) putting it in place of this one */
void br_update_page(const char *url)
{
	static struct update_info u;
	static char html[UPDATE_NOTES * 2 + 2400];
	char err[400], why[600], e[UPDATE_NOTES * 2];
	int r, install = strcmp(url, "about:update?install") == 0
		&& strncmp(g_url, "about:update", 12) == 0;
	size_t n;

	br_message("Asking what the newest Manx is", NULL);
	br_redraw(0);
	r = update_check(NULL, &u, err, sizeof err, br_on_status, NULL);
	snprintf(html, sizeof html, "<title>Updating Manx</title>"
		"<h1>Updating Manx</h1><p>This is Manx %s, for %s.</p>",
		update_version(), update_platform());
	n = strlen(html);
	if (r < 0) {
		br_html_escape(err, e, sizeof e);
		snprintf(html + n, sizeof html - n, "<p>What the newest is "
			"can't be told: <b>%s</b></p><p>r tries again.</p>", e);
	} else if (r == 0) {
		snprintf(html + n, sizeof html - n, "<p>That is the newest: the "
			"latest release is Manx %s.</p>", u.version);
	} else {
		const char *nl, *t;

		snprintf(html + n, sizeof html - n, "<p><b>Manx %s</b>%s%s%s is "
			"out.</p>", u.version, u.date[0] ? " (" : "", u.date,
			u.date[0] ? ")" : "");
		/* what's new, a line an item */
		for (t = u.notes; (nl = strchr(t, '\n')) != NULL; t = nl + 1) {
			char one[400];

			snprintf(one, sizeof one, "%.*s", (int)(nl - t), t);
			br_html_escape(one, e, sizeof e);
			n = strlen(html);
			snprintf(html + n, sizeof html - n, "%s<li>%s",
				t == u.notes ? "<ul>" : "", e);
		}
		n = strlen(html);
		if (u.notes[0])
			snprintf(html + n, sizeof html - n, "</ul>");
		n = strlen(html);
		if (install) {
			int ok = update_install(&u, why, sizeof why, br_on_status,
				NULL) == 0;

			br_html_escape(why, e, sizeof e);
			snprintf(html + n, sizeof html - n, "<p><b>%s</b></p>%s", e,
				ok ? "" : "<p><a href=\"about:update?install\">"
				"Try again</a></p>");
		} else if (update_can_install(why, sizeof why)) {
			br_html_escape(update_self(), e, sizeof e);
			snprintf(html + n, sizeof html - n, "<p><a href=\""
				"about:update?install\">Install it</a>, in place of %s "
				"(and of the other Manx programs beside it).</p>", e);
		} else {
			br_html_escape(why, e, sizeof e);
			snprintf(html + n, sizeof html - n, "<p>%s</p>", e);
		}
	}
	n = strlen(html);
	snprintf(html + n, sizeof html - n, "<p>Each release's list of files is "
		"signed, and Manx installs only what that list names. It asks "
		"once a day whether there is a newer one; update_check = off in "
		"~/.manx/config stops that.</p>");
	br_load_string(html, install ? "about:update" : url);
	g_msg[0] = '\0';
}


/*
 * Get url into the page: with opts, a form's POST (key: where its answer
 * is kept, or NULL). mode: how the cache may be used. 0, or -1 (the old
 * page is gone either way).
 */
int br_load(const char *url_in, const struct fetch_opts *opts, int mode,
	const char *key)
{
	static struct fetch_result res;
	static char url[URL_MAX], cond[400];
	static struct fetch_opts co;
	struct fetch_cb cb;
	char frag[256];
	const char *h;
	int rc;

	/* (a copy: the caller may pass g_url, which this rewrites) */
	snprintf(url, sizeof url, "%s", url_in);
	/* about:unblock?URL, from about:blocked: URL's host is let through
	 * for the rest of the run, and the page is URL */
	if (strncmp(url, "about:unblock?", 14) == 0) {
		static struct url bu;

		if (url_parse(url + 14, &bu) == URL_OK)
			block_allow(bu.host);
		memmove(url, url + 14, strlen(url + 14) + 1);
	}
	block_reset_hits();
	g_msg[0] = '\0';
	frag[0] = '\0';
	h_refresh[0] = '\0';
	if (!g_refreshing)
		g_refresh_hops = 0;	/* (the user went somewhere) */
	if ((h = strchr(url, '#')) != NULL)
		snprintf(frag, sizeof frag, "%.250s", h + 1);
	if (strcmp(url, "about:help") == 0) {
		br_load_string(CB.help_html ? CB.help_html
			: "<title>Manx help</title><p>This front end has no help page.</p>", url);
		return 0;
	}
	if (strcmp(url, "about:start") == 0 || strcmp(url, "about:") == 0
		|| strcmp(url, "about:blank") == 0) {
		/* (the heading names the processor it runs on) */
		static char start[sizeof start_html + 200];

		snprintf(start, sizeof start, start_html, os_cpu());
		if (update_known()[0])
			snprintf(start + strlen(start), sizeof start - strlen(start),
				"<p><b>Manx %s is out:</b> <a href=\"about:update\">"
				"about:update</a></p>", update_known());
		br_load_string(start, url);
		return 0;
	}
	if (strncmp(url, "about:update", 12) == 0) {
		br_update_page(url);
		return 0;
	}
	if (strcmp(url, "about:history") == 0) {
		br_history_page(url);
		return 0;
	}
	if (strcmp(url, "about:certificate") == 0) {
		br_certificate_page(url);
		return 0;
	}
	if (strncmp(url, "view-source:", 12) == 0)
		return br_source_page(url + 12, url);
	/* a page on a blocked host: said now, before HTTPS is set up for it
	 * or anything is sent (fetch_ex would refuse it too) */
	if (strncmp(url, "http:", 5) == 0 || strncmp(url, "https:", 6) == 0
		|| strncmp(url, "gopher:", 7) == 0) {
		static struct url pu;

		if (url_parse(url, &pu) == URL_OK && block_host(pu.host)) {
			br_blocked_page(url);
			return -1;
		}
	}
	/* the first https page of a run without the trust store or the seed
	 * offers to make them */
	if (strncmp(url, "https:", 6) == 0)
		br_https_setup();

	/* the cache: a GET is kept under its URL (no fragment), a POST's
	 * answer under the key it's given; local files aren't */
	g_ckey[0] = '\0';
	g_revalidating = 0;
	g_caching = 0;
	if (key)
		snprintf(g_ckey, sizeof g_ckey, "%s", key);
	else if (!opts && strncmp(url, "file:", 5) != 0)
		snprintf(g_ckey, sizeof g_ckey, "%.*s", (int)strcspn(url, "#"), url);
	if (g_ckey[0] && !opts && mode != L_RELOAD
		&& cache_lookup(g_ckey, &g_cmeta)) {
		if ((mode == L_HISTORY || g_cmeta.fresh_until > (long)time(NULL))
			&& br_load_cached(g_ckey, &g_cmeta, frag) == 0)
			return 0;
		/* stale: ask the server whether it changed */
		cond[0] = '\0';
		if (g_cmeta.etag[0])
			snprintf(cond, sizeof cond, "If-None-Match: %s\r\n",
				g_cmeta.etag);
		else if (g_cmeta.last_modified[0])
			snprintf(cond, sizeof cond, "If-Modified-Since: %s\r\n",
				g_cmeta.last_modified);
		if (cond[0]) {
			memset(&co, 0, sizeof co);
			co.extra = cond;
			g_revalidating = 1;
		}
	}

	br_doc_reset();
	snprintf(g_url, sizeof g_url, "%s", url);
	g_loading = 1;
	g_last_draw = os_msec();
	g_status = 0;
	h_cc[0] = h_expires[0] = h_date[0] = h_etag[0] = h_lastmod[0] = '\0';
	h_cdisp[0] = h_wwwauth[0] = '\0';
	memset(&g_dl, 0, sizeof g_dl);
	memset(&cb, 0, sizeof cb);
	cb.status = br_on_status;
	cb.head = br_on_head;
	cb.body = br_on_body;
	cb.reset = br_on_reset;
	cb.header = br_on_header;
	br_message("Loading %.250s", url);
	br_redraw(0);
	rc = fetch_ex(url, opts ? "POST" : "GET", opts ? opts
		: g_revalidating ? &co : NULL, &cb, &res);
	g_loading = 0;
	cookie_save();
	/* a page that wants a name and password (HTTP Basic): asked for,
	 * then the page again with them (three tries) */
	if (rc == 0 && res.status == 401 && !g_aborted && g_auth_tries < 3
		&& br_auth_basic(h_wwwauth)) {
		static char again[URL_MAX];

		snprintf(again, sizeof again, "%s", url);	/* (url: load's own) */
		if (br_auth_prompt(res.url[0] ? res.url : again, h_wwwauth)) {
			g_auth_tries++;
			rc = br_load(again, opts, mode, key);
			g_auth_tries = 0;
			return rc;
		}
		if (g_auth_tries)
			fetch_auth_forget(again);	/* (the wrong ones, dropped) */
		g_auth_tries = 0;
	}
	if (rc == 0 && g_status == 304 && g_revalidating
		&& br_load_cached(g_ckey, &g_cmeta, frag) == 0) {
		snprintf(g_info + strlen(g_info), sizeof g_info - strlen(g_info),
			", unchanged");
		return 0;
	}
	br_cache_finish(rc == 0 && !g_aborted && !g_unsupported,
		res.url[0] ? res.url : url);
	if (g_dl.f || g_dl.bytes || g_dl.stopped) {
		/* a file, saved: the page that was here comes back, with
		 * the word on the file (1: no history entry) */
		char said[sizeof g_msg];

		br_dl_finish(rc == 0 && !g_dl.stopped && !g_dl.failed, res.error);
		snprintf(said, sizeof said, "%s", g_msg);
		if (T->hpos >= 0) {
			struct hist *h = &T->hist[T->hpos];

			br_reload_entry(h, L_HISTORY);
			br_scroll_to(h->top);
			if (br_link_visible(h->sel))
				g_sel = h->sel;
		} else
			br_load("about:start", NULL, L_NORMAL, NULL);
		snprintf(g_msg, sizeof g_msg, "%s", said);
		g_msg_sticky = 1;
		return 1;
	}
	if (res.blocked) {
		br_blocked_page(url);
		return -1;
	}
	if (g_unsupported) {
		static char why[300];

		if (br_image_type(g_ctype) && g_status < 400) {
			br_image_page(res.url[0] ? res.url : url);
			return 0;
		}
		snprintf(why, sizeof why, "It is %s, which Manx can't show yet.",
			g_ctype);
		br_error_page(res.url[0] ? res.url : url, why);
		return -1;
	}
	if (rc < 0 && !g_aborted && !g_started) {
		br_error_page(url, res.error);
		return -1;
	}
	if (!g_started)
		br_on_head(NULL, 200, "text/html", "", NULL);
	if (res.url[0])
		snprintf(g_url, sizeof g_url, "%s", res.url);
	br_finish_doc(frag);
	g_chain_tls = res.tls;
	if (res.tls)
		g_chain = res.chain;
	g_msg[0] = '\0';
	snprintf(g_info, sizeof g_info, "%s%s  %lu KB%s%s",
		res.tls ? "TLS" : strncmp(g_url, "gopher:", 7) == 0 ? "gopher"
		: strncmp(g_url, "file:", 5) == 0 ? "a local file"
		: "HTTP (not encrypted)", res.tls_resumed ? " (resumed)" : "",
		(unsigned long)res.body_bytes / 1024, "",
		g_doc.truncated || g_page.truncated ? "  truncated" : "");
	if (res.wire_bytes && res.wire_bytes < res.body_bytes)
		snprintf(g_info + strlen(g_info), sizeof g_info - strlen(g_info),
			"  (%lu KB compressed)", (unsigned long)res.wire_bytes / 1024);
	if (g_aborted)
		br_message("Stopped.", NULL);
	else if (rc < 0)
		br_message("%s", res.error);
	else if (res.status >= 400)
		snprintf(g_msg, sizeof g_msg, "HTTP %d", res.status);
	if (!g_aborted && rc == 0) {
		br_refresh_plan(h_refresh[0] ? h_refresh : g_load.tree.meta_refresh);
		br_feed_hint(res.status);
	}
	return 0;
}


/* s appended to html (cap bytes), its <, > and & escaped */
void br_esc_cat(char *html, size_t cap, const char *s)
{
	size_t n = strlen(html);

	for (; *s && n + 6 < cap; s++) {
		if (*s == '<' || *s == '>' || *s == '&') {
			sprintf(html + n, *s == '<' ? "&lt;" : *s == '>' ? "&gt;" : "&amp;");
			n = strlen(html);
		} else
			html[n++] = *s;
	}
	html[n] = '\0';
}


/* about:certificate (C): the page's certificates - who the server said
 * it was, who vouched for that, until when */
void br_certificate_page(const char *url)
{
	static char html[4096];
	char line[300];
	int i;

	snprintf(html, sizeof html, "<title>The certificate</title>"
		"<h1>The certificate</h1>");
	if (!g_chain_tls)
		strcat(html, "<p>The page didn't come over TLS: there is no "
			"certificate.</p>");
	else if (g_chain.sent == 0)
		strcat(html, "<p>The session was resumed: the server sent no "
			"certificate this time. It was checked when the session "
			"began.</p>");
	else {
		for (i = 0; i < g_chain.ncert; i++) {
			const struct cert_summary *c = &g_chain.cert[i];

			snprintf(line, sizeof line, "<h2>%s</h2><p>",
				i == 0 ? "The server's" : "An intermediate");
			strcat(html, line);
			br_esc_cat(html, sizeof html, c->subject[0] ? c->subject : "(no name)");
			strcat(html, "<br>Issued by ");
			br_esc_cat(html, sizeof html, c->issuer[0] ? c->issuer : "(no name)");
			snprintf(line, sizeof line, "<br>Valid %s to %s<br>Key %s</p>",
				c->from, c->until, c->key[0] ? c->key : "?");
			strcat(html, line);
		}
		if (g_chain.sent > g_chain.ncert) {
			snprintf(line, sizeof line, "<p>%d more certificate%s came "
				"with them.</p>", g_chain.sent - g_chain.ncert,
				g_chain.sent - g_chain.ncert == 1 ? "" : "s");
			strcat(html, line);
		}
		if (g_chain.root[0]) {
			strcat(html, "<h2>Vouched for by</h2><p>");
			br_esc_cat(html, sizeof html, g_chain.root);
			strcat(html, ", a root Manx trusts (manxtrust roots lists "
				"them).</p>");
		} else if (g_chain.anchor_at < 0)
			strcat(html, "<p>The server's certificate was validated on an "
				"earlier visit and remembered; the chain was not "
				"checked again this time.</p>");
		else
			strcat(html, "<p>The root that vouched for it isn't among "
				"Manx's own anchors.</p>");
	}
	br_load_string(html, url);
}


/* save what url sends as a file, whatever it is (the page stays) */
void br_download(const char *url)
{
	static struct fetch_result res;
	struct fetch_cb cb;
	int rc;

	if (strncmp(url, "about:", 6) == 0 || strncmp(url, "view-source:", 12) == 0) {
		br_message("That is Manx's own page.", NULL);
		return;
	}
	memset(&g_dl, 0, sizeof g_dl);
	h_cdisp[0] = '\0';
	memset(&cb, 0, sizeof cb);
	cb.status = br_on_status;
	cb.header = br_on_header;
	cb.head = br_dl_head;
	cb.body = br_dl_body;
	cb.reset = br_dl_reset;
	br_message("Fetching %.250s", url);
	br_redraw(0);
	rc = fetch(url, "GET", &cb, &res);
	br_dl_finish(rc == 0 && !g_dl.stopped && !g_dl.failed, res.error);
	memset(&g_dl, 0, sizeof g_dl);
}


/* s: the page's source as a file, from the cache when it is there */
void br_save_page(void)
{
	static struct cache_meta m;

	if (strncmp(g_url, "about:", 6) == 0 || strncmp(g_url, "view-source:", 12) == 0) {
		br_message("This page is Manx's own.", NULL);
		return;
	}
	if (g_ckey[0] && cache_lookup(g_ckey, &m)) {
		memset(&g_dl, 0, sizeof g_dl);
		if (br_dl_open(g_url, m.type, "") < 0)
			return;
		g_dl.shown = os_msec() + 100000UL;	/* (no progress: it's quick) */
		br_dl_finish(cache_read(g_ckey, &m, br_dl_body, NULL) == 0, NULL);
		memset(&g_dl, 0, sizeof g_dl);
		return;
	}
	br_download(g_url);
}


/* the source collected for view-source: */
#define SRC_MAX		(512UL * 1024)
struct srcbuf {
	unsigned char *d;
	size_t n, cap;
	int trunc;
	char charset[32];
};

int br_src_body(void *ctx, const unsigned char *d, size_t n)
{
	struct srcbuf *b = ctx;

	if (b->n + n > SRC_MAX) {
		n = SRC_MAX - b->n;
		b->trunc = 1;
	}
	if (b->n + n > b->cap) {
		b->cap = b->cap ? b->cap * 2 : 16384;
		while (b->cap < b->n + n)
			b->cap *= 2;
		b->d = xrealloc(b->d, b->cap);
	}
	memcpy(b->d + b->n, d, n);
	b->n += n;
	return b->trunc || br_stop_asked() ? -1 : 0;
}


void br_src_head(void *ctx, int status, const char *ctype,
	const char *charset, const char *url)
{
	struct srcbuf *b = ctx;

	(void)status;
	(void)ctype;
	(void)url;
	snprintf(b->charset, sizeof b->charset, "%s", charset ? charset : "");
}


/* the source of target, as text, under url (view-source:target): from
 * the cache, else fetched. 0, or -1 with an error page. */
int br_source_page(const char *target, const char *url)
{
	static struct cache_meta m;
	static struct fetch_result res;
	struct srcbuf b;
	struct fetch_cb cb;
	const char *key = g_ckey[0] && strcmp(target, g_url) == 0 ? g_ckey : target;
	static const char note[] = "\n[Manx shows the first 512 KB of the source.]\n";

	memset(&b, 0, sizeof b);
	if (cache_lookup(key, &m)) {
		cache_read(key, &m, br_src_body, &b);
		snprintf(b.charset, sizeof b.charset, "%s", m.charset);
	}
	if (b.n == 0) {
		memset(&cb, 0, sizeof cb);
		cb.ctx = &b;
		cb.status = br_on_status;
		cb.head = br_src_head;
		cb.body = br_src_body;
		br_message("Loading %.250s", target);
		br_redraw(0);
		if (fetch(target, "GET", &cb, &res) < 0 && b.n == 0) {
			br_error_page(url, res.error);
			xfree(b.d);
			return -1;
		}
	}
	if (b.trunc)
		br_src_body(&b, (const unsigned char *)note, sizeof note - 1);
	br_load_text(b.d ? b.d : (const unsigned char *)"", b.n, url,
		b.charset[0] ? b.charset : "utf-8", 1);
	xfree(b.d);
	return 0;
}


/* about:history: the pages of this run, the latest first */
void br_history_page(const char *url)
{
	size_t n = 400, o = 0;
	char *html, *eu, *et;
	int i;

	for (i = 0; i < T->nhist; i++)
		n += 6 * (strlen(T->hist[i].url) + (T->hist[i].title ?
			strlen(T->hist[i].title) : 0)) + 120;
	html = xmalloc(n);
	eu = xmalloc(6 * URL_MAX + 8);
	et = xmalloc(6 * URL_MAX + 8);
	o += (size_t)sprintf(html + o, "<title>History</title><h1>History</h1>"
		"<p>The pages of this tab, the latest first.</p><ol>");
	for (i = T->nhist - 1; i >= 0; i--) {
		const struct hist *h = &T->hist[i];
		const char *t = h->title && h->title[0] ? h->title : h->url;

		br_html_escape(h->url, eu, 6 * URL_MAX + 8);
		br_html_escape(t, et, 6 * URL_MAX + 8);
		o += (size_t)sprintf(html + o, "<li><a href=\"%s\">%s</a>%s<br>"
			"<small>%s</small></li>", eu, et,
			i == T->hpos ? " (this page)" : "", eu);
	}
	sprintf(html + o, "</ol>");
	br_load_string(html, url);
	xfree(et);
	xfree(eu);
	xfree(html);
}


/* a picture that was asked for by itself: a page with it on */
void br_image_page(const char *url)
{
	static char html[URL_MAX * 2 + 400], eu[URL_MAX + 200], en[400];
	char name[160];
	const char *b = strrchr(url, '/');

	snprintf(name, sizeof name, "%.*s", (int)strcspn(b && b[1] ? b + 1 : url,
		"?#"), b && b[1] ? b + 1 : url);
	br_html_escape(url, eu, sizeof eu);
	br_html_escape(name, en, sizeof en);
	snprintf(html, sizeof html, "<title>%s</title><p><img src=\"%s\" "
		"alt=\"%s\"></p>", en, eu, en);
	br_load_string(html, url);
	g_msg[0] = '\0';		/* (not the fetch's last word) */
}
