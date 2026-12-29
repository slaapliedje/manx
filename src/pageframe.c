/*
 * pageframe.c - the page's <iframe>s: see pageframe.h.
 *
 * A frame's document is fetched as pagefont.c fetches a font (whole,
 * through the disk cache, the server asked only whether a stale copy is
 * still good), then grafted under its <iframe> (html/frame.h). HTML
 * and plain text are documents; a picture is shown as one; anything
 * else (a PDF, a player's binary) leaves the link in place.
 */
#include <stdio.h>
#include <string.h>
#include <time.h>
#include "os.h"
#include "fetch.h"
#include "cache.h"
#include "tags.h"
#include "frame.h"
#include "pageframe.h"

#ifdef MANX_BIG
#define PFRM_MAX	32		/* a page's frames, at most */
#define PFRM_MAX_FILE	(1024UL * 1024)
#define PFRM_DEPTH	3		/* frames in frames in frames */
#else
#define PFRM_MAX	8
#define PFRM_MAX_FILE	(256UL * 1024)
#define PFRM_DEPTH	2
#endif

int pfrm_enabled = 1;

enum { S_NEW, S_DONE };

struct pframe {
	nodeid node;			/* the <iframe> */
	int state;
	int tries;			/* fetches that got no answer at all */
	int inline_doc;			/* srcdoc=: nothing to fetch */
};

static struct pframe g_f[PFRM_MAX];
static int g_n;
static struct doc *g_d;
static struct url g_base;
static int g_local;			/* the page is a file: its frames may be */
static char g_referer[URL_MAX];
static int g_cancel;
static nodeid g_last;
static unsigned long g_fetch_len;

struct fetching {
	unsigned char *buf;
	size_t len, cap;
	int status, too_big, stopped, answered;
	char cc[200], expires[64], date[64], etag[128], lastmod[64], ctype[128];
	char charset[32];
	int (*poll)(void *ctx, int shown);
	void *ctx;
};

static void on_head(void *ctx, int status, const char *ctype, const char *charset,
	const char *url)
{
	struct fetching *f = ctx;

	(void)url;
	f->status = status;
	f->answered = 1;
	snprintf(f->ctype, sizeof f->ctype, "%s", ctype ? ctype : "");
	snprintf(f->charset, sizeof f->charset, "%s", charset ? charset : "");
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
	if (f->len + n > PFRM_MAX_FILE) {
		f->too_big = 1;
		return -1;
	}
	if (f->len + n > f->cap) {
		size_t c = f->cap ? f->cap * 2 : 16384;
		unsigned char *q;

		while (c < f->len + n)
			c *= 2;
		if (c > PFRM_MAX_FILE)
			c = PFRM_MAX_FILE;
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
	g_fetch_len = f->len;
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

/* --- the page ------------------------------------------------------------------ */

void pfrm_begin(struct doc *d, const struct url *base, const char *page_url)
{
	pfrm_end();
	g_d = d;
	g_base = *base;
	snprintf(g_referer, sizeof g_referer, "%s", page_url ? page_url : "");
	g_local = strncmp(g_referer, "file:", 5) == 0;
}

void pfrm_end(void)
{
	g_d = NULL;
	g_n = 0;
	g_cancel = 0;
	g_last = 0;
	g_fetch_len = 0;
}

void pfrm_cancel(void)
{
	g_cancel = 1;
}

nodeid pfrm_last(void)
{
	return g_last;
}

unsigned long pfrm_fetching(void)
{
	return g_fetch_len;
}

void pfrm_count(int *total, int *done)
{
	int i;

	*total = g_n;
	*done = 0;
	for (i = 0; i < g_n; i++)
		if (g_f[i].state == S_DONE)
			(*done)++;
}

/* is v a source to fetch (not a script's, not nothing)? */
static int fetchable(const char *v)
{
	return v && *v && strncmp(v, "about:", 6) && strncmp(v, "javascript:", 11)
		&& strncmp(v, "blob:", 5) && strncmp(v, "data:", 5);
}

/* <iframe> id noted, if it is one to put in: 1 when newly so */
static int note(nodeid id)
{
	const char *src, *doc;
	int i;

	if (g_d->nodes[id].type != NODE_ELEM || g_d->nodes[id].tag != TAG_IFRAME
		|| (g_d->nodes[id].flags & NF_HOST))
		return 0;
	for (i = 0; i < g_n; i++)
		if (g_f[i].node == id)
			return 0;
	src = doc_attr(g_d, id, ATTR_SRC);
	doc = doc_attr(g_d, id, ATTR_SRCDOC);
	if ((doc == NULL && !fetchable(src)) || g_n == PFRM_MAX
		|| doc_frame_depth(g_d, id) >= PFRM_DEPTH
		|| (g_d->scripts && !doc_connected(g_d, id)))
		return 0;
	memset(&g_f[g_n], 0, sizeof g_f[0]);
	g_f[g_n].node = id;
	g_f[g_n].state = S_NEW;
	g_f[g_n].inline_doc = doc != NULL;
	g_n++;
	return 1;
}

int pfrm_sync(const struct page *p)
{
	unsigned long i;
	int any = 0;

	if (g_d == NULL || !pfrm_enabled || g_cancel)
		return 0;
	/* (the layout's links: an <iframe> shown has one to its source) */
	for (i = 0; i < p->nlinks; i++)
		if (p->links[i].kind == LK_HREF && note(p->links[i].node))
			any = 1;
	/* (an entry whose node is something else now: a script's doing) */
	for (i = 0; i < (unsigned long)g_n; i++)
		if (g_d->nodes[g_f[i].node].type != NODE_ELEM
			|| g_d->nodes[g_f[i].node].tag != TAG_IFRAME)
			g_f[i].state = S_DONE;
	return any;
}

/* what the Content-Type says the document is: 1 HTML, 2 plain text, 3 a
 * picture, 0 something else */
static int kind_of(const char *ctype)
{
	size_t n = strcspn(ctype, "; \t");

	if ((n == 9 && strncmp(ctype, "text/html", 9) == 0)
		|| (n == 21 && strncmp(ctype, "application/xhtml+xml", 21) == 0)
		|| n == 0)
		return 1;
	if (n == 10 && strncmp(ctype, "text/plain", 10) == 0)
		return 2;
	if (strncmp(ctype, "image/", 6) == 0)
		return 3;
	return 0;
}

/* the document fetched is in the page */
static int put_in(struct pframe *p, const char *url, struct fetching *f)
{
	nodeid root;
	int kind = kind_of(f->ctype);

	if (kind == 3)
		root = frame_graft_image(g_d, p->node, url);
	else if (kind)
		root = frame_graft(g_d, p->node, url, f->charset[0] ? f->charset : NULL,
			kind == 2, f->buf, f->len);
	else
		root = 0;
	xfree(f->buf);
	if (root == 0)
		return PFRM_WORKED;
	g_last = p->node;
	return PFRM_READ;
}

/* an inline document (srcdoc=): relative to the page */
static int put_inline(struct pframe *p)
{
	const char *doc = doc_attr(g_d, p->node, ATTR_SRCDOC);
	char url[URL_MAX];

	if (doc == NULL || url_format(&g_base, url, sizeof url, 0) != URL_OK
		|| frame_graft(g_d, p->node, url, "utf-8", 0, (const unsigned char *)doc,
		strlen(doc)) == 0)
		return PFRM_WORKED;
	g_last = p->node;
	return PFRM_READ;
}

static int fetch_frame(struct pframe *p, int (*poll)(void *ctx, int shown), void *ctx)
{
	static struct cache_meta m;
	struct fetching f;
	struct fetch_cb cb;
	struct fetch_opts opts;
	struct fetch_result *res;
	struct url u;
	char url[URL_MAX], final[URL_MAX], cond[400];
	const char *src = doc_attr(g_d, p->node, ATTR_SRC);
	int rc, cached = 0;

	if (src == NULL || url_resolve(&g_base, src, &u) != URL_OK
		|| url_format(&u, url, sizeof url, 0) != URL_OK
		|| (strncmp(url, "http://", 7) && strncmp(url, "https://", 8)
		&& (strncmp(url, "file:", 5) || !g_local)))
		return PFRM_WORKED;
	memset(&f, 0, sizeof f);
	f.status = 200;
	f.poll = poll;
	f.ctx = ctx;
	memset(&opts, 0, sizeof opts);
	opts.page_host = g_local ? NULL : g_base.host;
	if (strncmp(url, "file:", 5) != 0 && cache_lookup(url, &m)) {
		cached = 1;
		if (m.fresh_until > (long)time(NULL)
			&& cache_read(url, &m, cached_body, &f) == 0 && f.len > 0) {
			snprintf(f.ctype, sizeof f.ctype, "%s", m.type);
			return put_in(p, m.location[0] ? m.location : url, &f);
		}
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
		return PFRM_WORKED;
	g_fetch_len = 0;
	rc = fetch_ex(url, "GET", &opts, &cb, res);
	g_fetch_len = 0;
	snprintf(final, sizeof final, "%s", res->url[0] ? res->url : url);
	if (f.stopped) {
		xfree(f.buf);
		xfree(res);
		p->state = S_NEW;	/* (from the start next time) */
		return PFRM_STOPPED;
	}
	if (res->blocked) {
		/* an ad or tracker host: its link stays */
		xfree(f.buf);
		xfree(res);
		return PFRM_WORKED;
	}
	if (rc < 0 && !f.answered && ++p->tries < 3) {
		/* no answer at all: again later, not given up */
		xfree(f.buf);
		xfree(res);
		p->state = S_NEW;
		return PFRM_WORKED;
	}
	xfree(res);
	if (rc == 0 && f.status == 304 && cached) {
		/* not changed: the cached copy, good for longer */
		f.len = 0;
		if (cache_read(url, &m, cached_body, &f) == 0 && f.len > 0) {
			keep(url, m.location[0] ? m.location : final, &f);
			snprintf(f.ctype, sizeof f.ctype, "%s", m.type);
			snprintf(final, sizeof final, "%s", m.location[0] ? m.location : url);
		} else
			rc = -1;
	} else if (f.too_big || f.status != 200)
		rc = -1;
	else if (rc == 0 && strncmp(url, "file:", 5) != 0)
		keep(url, final, &f);
	if (rc < 0) {
		xfree(f.buf);
		return PFRM_WORKED;
	}
	return put_in(p, final, &f);
}

int pfrm_step(int (*poll)(void *ctx, int shown), void *ctx)
{
	struct pframe *p = NULL;
	int i, r;

	if (g_d == NULL || g_cancel || !pfrm_enabled)
		return PFRM_IDLE;
	for (i = 0; i < g_n && !p; i++)
		if (g_f[i].state == S_NEW)
			p = &g_f[i];
	if (p == NULL)
		return PFRM_IDLE;
	p->state = S_DONE;
	r = p->inline_doc ? put_inline(p) : fetch_frame(p, poll, ctx);
	return r;
}
