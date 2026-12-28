/*
 * pagefont.c - the page's web fonts (@font-face): see pagefont.h.
 *
 * The sheets' faces (css_face) are gone through in order; each is
 * fetched as pagecss.c fetches a sheet (through the disk cache, with
 * the server asked only whether a stale copy is still good), unpacked
 * when it is a WOFF, checked to be a font file, and handed to the screen
 * (scr_webfont), which has it from then on.
 */
#include <stdio.h>
#include <string.h>
#include <time.h>
#include "os.h"
#include "fetch.h"
#include "cache.h"
#include "tags.h"
#include "css.h"
#include "screen.h"
#include "sfnt.h"
#include "woff.h"
#include "pagefont.h"

#define PFONT_MAX_FACES	12		/* a page's, at most */
#define PFONT_MAX_FILE	(2048UL * 1024)

int pfont_enabled = 1;

static const struct doc *g_d;
static struct url g_base;
static int g_local;			/* the page is a file: its fonts may be */
static char g_referer[URL_MAX];
static unsigned char g_done[PFONT_MAX_FACES];
static int g_cancel;

struct fetching {
	unsigned char *buf;
	size_t len, cap;
	int status, too_big, stopped, answered;
	char cc[200], expires[64], date[64], etag[128], lastmod[64], ctype[128];
	int (*poll)(void *ctx, int shown);
	void *ctx;
};

static void on_head(void *ctx, int status, const char *ctype, const char *charset,
	const char *url)
{
	struct fetching *f = ctx;

	(void)charset;
	(void)url;
	f->status = status;
	f->answered = 1;
	snprintf(f->ctype, sizeof f->ctype, "%s", ctype ? ctype : "");
}

static void on_header(void *ctx, const char *name, const char *value)
{
	struct fetching *f = ctx;
	char low[32];
	size_t i;

	for (i = 0; name[i] && i < sizeof low - 1; i++)
		low[i] = (char)(name[i] >= 'A' && name[i] <= 'Z' ? name[i] + 32 : name[i]);
	low[i] = '\0';
	if (strcmp(low, "cache-control") == 0)
		snprintf(f->cc, sizeof f->cc, "%s", value);
	else if (strcmp(low, "expires") == 0)
		snprintf(f->expires, sizeof f->expires, "%s", value);
	else if (strcmp(low, "date") == 0)
		snprintf(f->date, sizeof f->date, "%s", value);
	else if (strcmp(low, "etag") == 0)
		snprintf(f->etag, sizeof f->etag, "%s", value);
	else if (strcmp(low, "last-modified") == 0)
		snprintf(f->lastmod, sizeof f->lastmod, "%s", value);
}

static int add_bytes(struct fetching *f, const unsigned char *b, size_t n)
{
	if (f->len + n > PFONT_MAX_FILE) {
		f->too_big = 1;
		return -1;
	}
	if (f->len + n > f->cap) {
		size_t c = f->cap ? f->cap * 2 : 65536;
		unsigned char *q;

		while (c < f->len + n)
			c *= 2;
		if (c > PFONT_MAX_FILE)
			c = PFONT_MAX_FILE;
		if ((q = xrealloc(f->buf, c)) == NULL) {
			f->too_big = 1;
			return -1;
		}
		f->buf = q;
		f->cap = c;
	}
	memcpy(f->buf + f->len, b, n);
	f->len += n;
	return 0;
}

static int on_body(void *ctx, const unsigned char *b, size_t n)
{
	struct fetching *f = ctx;

	if (add_bytes(f, b, n) < 0)
		return -1;
	if (f->poll && f->poll(f->ctx, 0) < 0) {
		f->stopped = 1;
		return -1;
	}
	return 0;
}

static void on_reset(void *ctx)
{
	struct fetching *f = ctx;

	f->len = 0;
}

/* a cached copy's bytes */
static int cached_body(void *ctx, const unsigned char *b, size_t n)
{
	return add_bytes(ctx, b, n);
}

static void keep(const char *key, const char *final_url, struct fetching *f)
{
	static struct cache_meta m;
	int no_store;
	long now = (long)time(NULL);

	memset(&m, 0, sizeof m);
	m.fresh_until = cache_freshness(f->cc[0] ? f->cc : NULL,
		f->expires[0] ? f->expires : NULL, f->date[0] ? f->date : NULL, now,
		&no_store);
	if (no_store)
		return;
	snprintf(m.url, sizeof m.url, "%s", key);
	snprintf(m.location, sizeof m.location, "%s", final_url);
	snprintf(m.type, sizeof m.type, "%s", f->ctype);
	m.stored = now;
	snprintf(m.etag, sizeof m.etag, "%s", f->etag);
	snprintf(m.last_modified, sizeof m.last_modified, "%s", f->lastmod);
	m.size = (long)f->len;
	cache_put(&m, f->buf, f->len);
}

void pfont_begin(const struct doc *d, const struct url *base, const char *page_url)
{
	pfont_end();
	g_d = d;
	g_base = *base;
	snprintf(g_referer, sizeof g_referer, "%s", page_url ? page_url : "");
	g_local = strncmp(g_referer, "file:", 5) == 0;
	memset(g_done, 0, sizeof g_done);
	g_cancel = 0;
}

void pfont_end(void)
{
	if (g_d)
		scr_webfonts_clear();
	g_d = NULL;
}

void pfont_cancel(void)
{
	g_cancel = 1;
}

/* the file fetched is a font: the screen's now */
static int use_font(const struct css_face *fc, unsigned char *data, size_t n)
{
	if (woff_is(data, n)) {
		unsigned char *o;
		size_t on;

		if (woff_unpack(data, n, &o, &on) < 0) {
			xfree(data);
			return PFONT_WORKED;
		}
		xfree(data);
		data = o;
		n = on;
	}
	if (!sfnt_is(data, n)) {
		xfree(data);
		return PFONT_WORKED;
	}
	return scr_webfont(fc->index, fc->bold, fc->italic, data, n) ? PFONT_READ : PFONT_WORKED;
}

static int fetch_face(const struct css_face *fc, int (*poll)(void *ctx, int shown), void *ctx)
{
	static struct cache_meta m;
	static struct url b;
	struct fetching f;
	struct fetch_cb cb;
	struct fetch_opts opts;
	struct fetch_result *res;
	struct url u;
	char url[URL_MAX], final[URL_MAX], cond[400];
	int rc, cached = 0;

	/* (relative to its sheet, or to the page) */
	if (fc->base == NULL || url_parse(fc->base, &b) != URL_OK)
		b = g_base;
	if (url_resolve(&b, fc->url, &u) != URL_OK
		|| url_format(&u, url, sizeof url, 0) != URL_OK
		|| (strncmp(url, "http://", 7) && strncmp(url, "https://", 8)
		&& (strncmp(url, "file:", 5) || !g_local)))
		return PFONT_WORKED;
	memset(&f, 0, sizeof f);
	f.status = 200;
	f.poll = poll;
	f.ctx = ctx;
	memset(&opts, 0, sizeof opts);
	opts.page_host = g_local ? NULL : g_base.host;
	if (strncmp(url, "file:", 5) != 0 && cache_lookup(url, &m)) {
		cached = 1;
		if (m.fresh_until > (long)time(NULL)
			&& cache_read(url, &m, cached_body, &f) == 0 && f.len > 0)
			return use_font(fc, f.buf, f.len);
		xfree(f.buf);
		f.buf = NULL;
		f.len = f.cap = 0;
		cond[0] = '\0';
		if (m.etag[0])
			snprintf(cond, sizeof cond, "If-None-Match: %s\r\n", m.etag);
		else if (m.last_modified[0])
			snprintf(cond, sizeof cond, "If-Modified-Since: %s\r\n", m.last_modified);
		if (cond[0])
			opts.extra = cond;
	}
	memset(&cb, 0, sizeof cb);
	cb.ctx = &f;
	cb.head = on_head;
	cb.header = on_header;
	cb.body = on_body;
	cb.reset = on_reset;
	opts.referer = g_referer[0] ? g_referer : NULL;
	if ((res = xmalloc(sizeof *res)) == NULL)
		return PFONT_WORKED;
	rc = fetch_ex(url, "GET", &opts, &cb, res);
	snprintf(final, sizeof final, "%s", res->url[0] ? res->url : url);
	xfree(res);
	if (f.stopped) {
		xfree(f.buf);
		return PFONT_STOPPED;
	}
	if (rc == 0 && f.status == 304 && cached) {
		/* not changed: the cached copy, good for longer */
		f.len = 0;
		if (cache_read(url, &m, cached_body, &f) == 0 && f.len > 0)
			keep(url, m.location[0] ? m.location : final, &f);
		else
			rc = -1;
	} else if (f.too_big || f.status != 200)
		rc = -1;
	else if (rc == 0 && strncmp(url, "file:", 5) != 0)
		keep(url, final, &f);
	if (rc < 0 || f.len == 0) {
		xfree(f.buf);
		return PFONT_WORKED;
	}
	return use_font(fc, f.buf, f.len);
}

int pfont_step(int (*poll)(void *ctx, int shown), void *ctx)
{
	struct css_face face;
	int i;

	if (g_d == NULL || g_d->sheet == NULL || g_cancel || !pfont_enabled
		|| !scr_webfonts())
		return PFONT_IDLE;
	for (i = 0; i < PFONT_MAX_FACES; i++)
		if (!g_done[i] && css_face(g_d->sheet, i, &face))
			break;
	if (i == PFONT_MAX_FACES)
		return PFONT_IDLE;
	g_done[i] = 1;
	return fetch_face(&face, poll, ctx);
}
