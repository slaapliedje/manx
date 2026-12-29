/*
 * pagejs.c - see pagejs.h.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <time.h>
#include "bearssl.h"
#include "os.h"
#include "tags.h"
#include "fetch.h"
#include "cache.h"
#include "cookie.h"
#include "block.h"
#include "ws.h"
#include "entropy.h"
#include "pagejs.h"
#include "pageimg.h"

int pagejs_on;
long pagejs_max_kb = 16384;		/* (bundles run to 10 MB now) */
long pagejs_run_ms = 15000;		/* no script goes on longer than this at once */

#define ANSWER_MAX	(2UL * 1024 * 1024)
#define REQ_MAX		32		/* requests waiting at once */
#define WS_MAX		8		/* a page's WebSockets at once */
#define WS_BURST	16		/* messages taken from one at a step */
#define WS_POLL_MS	100		/* how often an open one is looked at */

static struct js_page *g_p;
static struct doc *g_d;
static struct js_host g_host;
static struct url g_base, g_page;
static char g_url[URL_MAX];
static int g_local;			/* the page is a file: its scripts may be */
static enum { ST_SCRIPTS, ST_PICTURES, ST_LIVE, ST_OFF } g_state;
static size_t g_bytes;			/* scripts read so far */
static int g_total, g_done;
static nodeid g_next;			/* the script to fetch or run next, 0 */
static char *g_src;
static unsigned long g_due;		/* os_msec() of the next timer */
static int g_timed;
static int (*g_poll)(void *ctx, int shown);
static void *g_poll_ctx;
static unsigned long g_polled;

/* a page's WebSockets: opened in a step (the handshake waits, as a request
 * does), then looked at between keys for what came */
static struct sock {
	int id;
	struct ws *w;			/* NULL: to be opened */
	char *url, *protocols;
	int cancelled;			/* closed by the script before it opened */
} g_ws[WS_MAX];
static int g_nws, g_ws_pending;		/* (how many are to be opened) */
static unsigned long g_ws_polled;

static struct req {
	int id;
	char method[12];
	char *url, *headers, *body;
	size_t len;
} g_r[REQ_MAX];
static int g_nr;

/* --- a file for a script --------------------------------------------------------- */

struct got {
	char *b;
	size_t n, cap, max;
	int status, bad, stopped;
	char *head;			/* its header lines, if wanted */
	size_t hn, hcap;
	int want_head;
	char type[128], cc[200], expires[64], date[64], etag[128], lastmod[64], allow[300];
	char allow_methods[200], allow_headers[600];
	long max_age;
	int (*poll)(void *ctx, int shown);
	void *ctx;
};

static int grow(char **b, size_t *cap, size_t need)
{
	size_t c = *cap ? *cap : 4096;
	char *q;

	if (need <= *cap)
		return 0;
	while (c < need)
		c *= 2;
	if ((q = xrealloc(*b, c)) == NULL)
		return -1;
	*b = q;
	*cap = c;
	return 0;
}

static void on_head(void *ctx, int status, const char *type, const char *charset,
	const char *url)
{
	struct got *g = ctx;

	g->status = status;
	snprintf(g->type, sizeof g->type, "%s", type ? type : "");
}

static void on_header(void *ctx, const char *name, const char *value)
{
	struct got *g = ctx;
	char low[40];
	size_t i;

	for (i = 0; name[i] && i < sizeof low - 1; i++)
		low[i] = (char)(name[i] >= 'A' && name[i] <= 'Z' ? name[i] + 32 : name[i]);
	low[i] = '\0';
	if (strcmp(low, "cache-control") == 0)
		snprintf(g->cc, sizeof g->cc, "%s", value);
	else if (strcmp(low, "expires") == 0)
		snprintf(g->expires, sizeof g->expires, "%s", value);
	else if (strcmp(low, "date") == 0)
		snprintf(g->date, sizeof g->date, "%s", value);
	else if (strcmp(low, "etag") == 0)
		snprintf(g->etag, sizeof g->etag, "%s", value);
	else if (strcmp(low, "last-modified") == 0)
		snprintf(g->lastmod, sizeof g->lastmod, "%s", value);
	else if (strcmp(low, "access-control-allow-origin") == 0)
		snprintf(g->allow, sizeof g->allow, "%s", value);
	else if (strcmp(low, "access-control-allow-methods") == 0)
		snprintf(g->allow_methods, sizeof g->allow_methods, "%s", value);
	else if (strcmp(low, "access-control-allow-headers") == 0)
		snprintf(g->allow_headers, sizeof g->allow_headers, "%s", value);
	else if (strcmp(low, "access-control-max-age") == 0)
		g->max_age = atol(value);
	/* (cookies aren't a script's to see) */
	if (g->want_head && strncmp(low, "set-cookie", 10) != 0
		&& grow(&g->head, &g->hcap, g->hn + strlen(low) + strlen(value) + 4) == 0)
		g->hn += (size_t)sprintf(g->head + g->hn, "%s: %s\n", low, value);
}

static int on_body(void *ctx, const unsigned char *b, size_t n)
{
	struct got *g = ctx;

	if (g->n + n > g->max || grow(&g->b, &g->cap, g->n + n + 1) < 0) {
		g->bad = 1;
		return -1;
	}
	memcpy(g->b + g->n, b, n);
	g->n += n;
	if (g->poll && g->poll(g->ctx, 0) < 0) {
		g->stopped = 1;
		return -1;
	}
	return 0;
}

static void on_reset(void *ctx)
{
	((struct got *)ctx)->n = 0;
}

static void drop(struct got *g)
{
	xfree(g->b);
	xfree(g->head);
}

/* url into g (its max, poll, want_head set), by opts; the final URL to final.
 * 0, -1 it didn't come (whole) */
static int get(const char *url, const char *method, const struct fetch_opts *o,
	struct got *g, char *final)
{
	struct fetch_cb cb;
	struct fetch_result *res = xmalloc(sizeof *res);
	int rc;

	if (res == NULL)
		return -1;
	memset(&cb, 0, sizeof cb);
	cb.ctx = g;
	cb.head = on_head;
	cb.header = on_header;
	cb.body = on_body;
	cb.reset = on_reset;
	g->status = 200;
	rc = fetch_ex(url, method, o, &cb, res);
	if (rc == 0 && res->status)
		g->status = res->status;
	snprintf(final, URL_MAX, "%s", res->url[0] ? res->url : url);
	xfree(res);
	if (rc == 0 && !g->bad && grow(&g->b, &g->cap, g->n + 1) == 0) {
		g->b[g->n] = '\0';	/* (QuickJS wants a NUL past the end) */
		return 0;
	}
	return -1;
}

static int same_origin(const struct url *a, const struct url *b)
{
	return strcmp(a->scheme, b->scheme) == 0 && strcmp(a->host, b->host) == 0
		&& url_port(a) == url_port(b);
}

/* the page's site, as Origin: has it */
static void make_origin(char *b, size_t n)
{
	if (url_port(&g_page) == (strcmp(g_page.scheme, "https") == 0 ? 443U : 80U))
		snprintf(b, n, "%s://%.250s", g_page.scheme, g_page.host);
	else
		snprintf(b, n, "%s://%.240s:%u", g_page.scheme, g_page.host, url_port(&g_page));
}

/* src's script, from the cache or the network, into g: 0, 1 stopped (again
 * later), -1 it can't be had */
/* a data: URL's script, as g's bytes: 0; -1 when it isn't one that can be */
static int data_script(const char *src, struct got *g)
{
	char *b;
	size_t n;

	if (js_data_url(src, g->max, &b, &n) < 0) {
		g->bad = 1;
		return -1;
	}
	xfree(g->b);
	g->b = b;
	g->n = n;
	g->cap = n + 1;
	g->status = 200;
	return 0;
}

static int script(const char *src, struct got *g, int module)
{
	static struct cache_meta m;
	static struct url u;
	static char url[URL_MAX], final[URL_MAX];
	static char origin[300];
	struct fetch_opts o;
	int no_store, own;
	long now = (long)time(NULL);

	if (strncmp(src, "data:", 5) == 0)
		return data_script(src, g);
	if (url_resolve(&g_base, src, &u) < 0 || url_format(&u, url, sizeof url, 0) < 0
		|| (strncmp(url, "http://", 7) && strncmp(url, "https://", 8)
		&& (strncmp(url, "file:", 5) || !g_local))
		|| (strncmp(url, "http://", 7) == 0 && strcmp(g_page.scheme, "https") == 0))
		return -1;		/* (nor one anybody could have changed on the
					 * way, on a page nobody could) */
	if (strncmp(url, "file:", 5) != 0 && cache_lookup(url, &m) && m.fresh_until > now) {
		g->status = 200;
		if (cache_read(url, &m, on_body, g) == 0 && !g->bad
			&& grow(&g->b, &g->cap, g->n + 1) == 0) {
			g->b[g->n] = '\0';
			return 0;
		}
		return g->stopped ? 1 : -1;
	}
	memset(&o, 0, sizeof o);
	o.referer = g_url;
	/* (a module of another site only if that site lets this one have it) */
	own = !module || g_local || same_origin(&u, &g_page);
	if (!own) {
		char line[320];

		make_origin(origin, sizeof origin);
		snprintf(line, sizeof line, "Origin: %s\r\n", origin);
		o.extra = line;
		o.no_cookies = 1;
		if (get(url, "GET", &o, g, final) < 0)
			return g->stopped ? 1 : -1;
		if (strcmp(g->allow, "*") && strcmp(g->allow, origin))
			return -1;
	} else if (get(url, "GET", &o, g, final) < 0)
		return g->stopped ? 1 : -1;
	if (g->status != 200 || (module && strncmp(url, "file:", 5) != 0
		&& strstr(g->type, "javascript") == NULL && strstr(g->type, "ecmascript") == NULL))
		return -1;
	if (strncmp(url, "file:", 5) != 0) {
		memset(&m, 0, sizeof m);
		m.fresh_until = cache_freshness(g->cc[0] ? g->cc : NULL,
			g->expires[0] ? g->expires : NULL, g->date[0] ? g->date : NULL, now,
			&no_store);
		if (!no_store) {
			snprintf(m.url, sizeof m.url, "%s", url);
			snprintf(m.location, sizeof m.location, "%s", final);
			snprintf(m.type, sizeof m.type, "%s", g->type);
			m.stored = now;
			snprintf(m.etag, sizeof m.etag, "%s", g->etag);
			snprintf(m.last_modified, sizeof m.last_modified, "%s", g->lastmod);
			m.size = (long)g->n;
			cache_put(&m, (unsigned char *)g->b, g->n);
		}
	}
	return 0;
}

/* --- requests ------------------------------------------------------------------------ */

static void forget(struct req *r)
{
	xfree(r->url);
	xfree(r->headers);
	xfree(r->body);
	memset(r, 0, sizeof *r);
}

static int h_request(void *ctx, int id, const char *method, const char *url,
	const char *headers, const char *body, size_t len)
{
	struct req *r;
	size_t i;

	if (g_nr == REQ_MAX || strlen(url) >= URL_MAX || strlen(method) >= sizeof r->method)
		return -1;
	for (i = 0; method[i]; i++)
		if (method[i] < 'A' || method[i] > 'Z')
			return -1;
	r = &g_r[g_nr];
	memset(r, 0, sizeof *r);
	r->id = id;
	strcpy(r->method, method);
	r->url = xstrdup(url);
	r->headers = xstrdup(headers);
	if (body && (r->body = xmalloc(len + 1)) != NULL) {
		memcpy(r->body, body, len);
		r->body[len] = '\0';
		r->len = len;
	}
	if (!r->url || !r->headers || (body && !r->body)) {
		forget(r);
		return -1;
	}
	g_nr++;
	return 0;
}

/* The headers a script gave, those it may (out, n bytes): 0; 1 there was one a
 * request to another site needs leave for; the body's type to type. */
/* name onto a comma-separated list, lower case */
static void add_name(char *names, size_t nn, const char *name)
{
	size_t o = strlen(names), i;

	if (o + strlen(name) + 2 >= nn)
		return;
	if (o)
		names[o++] = ',';
	for (i = 0; name[i]; i++)
		names[o++] = (char)(name[i] >= 'A' && name[i] <= 'Z' ? name[i] + 32 : name[i]);
	names[o] = '\0';
}

/* the first k of a and b the same, case folded (ASCII, as header names are) */
static int same_fold(const char *a, const char *b, size_t k)
{
	size_t i;

	for (i = 0; i < k; i++) {
		int x = a[i], y = b[i];

		if (x >= 'A' && x <= 'Z')
			x += 32;
		if (y >= 'A' && y <= 'Z')
			y += 32;
		if (x != y || x == 0)
			return 0;
	}
	return 1;
}

/* is word (case folded) in the comma-separated list, or is the list "*" */
static int listed(const char *list, const char *word)
{
	size_t k = strlen(word);

	if (strcmp(list, "*") == 0)
		return 1;
	while (*list) {
		while (*list == ' ' || *list == ',')
			list++;
		if (same_fold(list, word, k) && (list[k] == '\0' || list[k] == ','
			|| list[k] == ' '))
			return 1;
		while (*list && *list != ',')
			list++;
	}
	return 0;
}

/* The Fetch standard's asking for leave first: a request to another site that a
 * form couldn't make (its method, its headers) goes only when that site has said,
 * to an OPTIONS, that it takes such. What it said is kept as long as it allowed. */
struct leave {
	char site[URL_HOST_MAX + 40], method[16], names[256];
	unsigned long until;
};
static struct leave g_leave[8];
static int g_nleave;

static int preflight(const char *url, const struct url *u, const char *method,
	const char *names, const char *origin, struct got *g)
{
	static char extra[700], final[URL_MAX];
	struct fetch_opts o;
	struct leave *l;
	char site[URL_HOST_MAX + 40];
	unsigned long now = os_msec();
	int i, ok;

	snprintf(site, sizeof site, "%s://%s:%u", u->scheme, u->host, url_port(u));
	for (i = 0; i < g_nleave; i++) {
		l = &g_leave[i];
		if (strcmp(l->site, site) == 0 && strcmp(l->method, method) == 0
			&& strcmp(l->names, names) == 0 && (long)(l->until - now) > 0)
			return 1;
	}
	memset(&o, 0, sizeof o);
	memset(g, 0, sizeof *g);
	g->max = 4096;
	snprintf(extra, sizeof extra, "Origin: %s\r\nAccess-Control-Request-Method: %s\r\n%s%s%s",
		origin, method, names[0] ? "Access-Control-Request-Headers: " : "", names,
		names[0] ? "\r\n" : "");
	o.referer = g_url;
	o.extra = extra;
	o.no_cookies = 1;
	o.secret = 1;
	g->poll = g_poll;
	g->ctx = g_poll_ctx;
	ok = get(url, "OPTIONS", &o, g, final) == 0 && g->status >= 200 && g->status < 300
		&& (strcmp(g->allow, "*") == 0 || strcmp(g->allow, origin) == 0)
		&& (listed(g->allow_methods, method) || strcmp(method, "GET") == 0
			|| strcmp(method, "POST") == 0 || strcmp(method, "HEAD") == 0);
	if (ok && names[0]) {
		char one[64];
		const char *p = names;

		while (ok && *p) {
			const char *e = strchr(p, ',');
			size_t k = e ? (size_t)(e - p) : strlen(p);

			snprintf(one, sizeof one, "%.*s", (int)(k < sizeof one ? k : sizeof one - 1), p);
			ok = listed(g->allow_headers, one);
			p += k + (e != NULL);
		}
	}
	if (g->stopped)
		return 0;
	if (ok) {
		long age = g->max_age <= 0 ? 5 : g->max_age > 86400 ? 86400 : g->max_age;

		l = &g_leave[g_nleave < 8 ? g_nleave++ : 7];
		snprintf(l->site, sizeof l->site, "%s", site);
		snprintf(l->method, sizeof l->method, "%s", method);
		snprintf(l->names, sizeof l->names, "%s", names);
		l->until = now + (unsigned long)age * 1000;
	} else if (g_host.log)
		g_host.log(g_host.ctx, "a request to another site, of a kind it doesn't "
			"take from this page");
	return ok;
}

static int their_headers(const char *h, char *out, size_t n, char *type, size_t tn,
	char *names, size_t nn)
{
	static const char *const never[] = { "cookie", "host", "origin", "referer", "user-agent",
		"connection", "content-length", "transfer-encoding", "te", "upgrade", "via", "expect",
		"keep-alive", "date", "dnt", "trailer", "accept-encoding", "accept-charset", NULL };
	size_t o = 0;
	int special = 0, i;

	out[0] = type[0] = names[0] = '\0';
	while (*h) {
		const char *e = strstr(h, "\r\n"), *c = strchr(h, ':');
		size_t k;
		char name[64];

		if (e == NULL)
			break;
		if (c && c < e && c > h && (k = (size_t)(c - h)) < sizeof name
			&& memchr(h, '\n', (size_t)(e - h)) == NULL
			&& memchr(h, '\r', (size_t)(e - h)) == NULL) {
			memcpy(name, h, k);
			name[k] = '\0';
			for (i = 0; never[i] && strcmp(name, never[i]) != 0; i++)
				;
			if (strcmp(name, "content-type") == 0) {
				snprintf(type, tn, "%.*s", (int)(e - c - 2), c + 2);
				if (strncmp(type, "text/plain", 10) && strncmp(type,
					"application/x-www-form-urlencoded", 33)) {
					special = 1;
					add_name(names, nn, name);
				}
			} else if (!never[i] && strncmp(name, "sec-", 4) && strncmp(name, "proxy-", 6)
				&& o + (size_t)(e - h) + 3 < n) {
				memcpy(out + o, h, (size_t)(e - h) + 2);
				o += (size_t)(e - h) + 2;
				out[o] = '\0';
				if (strcmp(name, "accept") && strcmp(name, "accept-language")) {
					special = 1;
					add_name(names, nn, name);
				}
			}
		}
		h = e + 2;
	}
	return special;
}

/* The oldest request, sent and answered. A page's own site is asked as it is; of
 * another only what a form could ask, without cookies, and what it says is the
 * script's to read only if that site says so (the Fetch standard's CORS, less its
 * asking for leave first: what would need that isn't sent). */
static int request(void)
{
	static struct url u, f;
	static char extra[4096], type[200], final[URL_MAX], origin[300], names[256];
	struct req r = g_r[0];
	struct fetch_opts o;
	struct got g;
	int own, special, simple, ok = 0;

	memmove(g_r, g_r + 1, (size_t)--g_nr * sizeof *g_r);
	memset(&g_r[g_nr], 0, sizeof *g_r);
	memset(&g, 0, sizeof g);
	memset(&o, 0, sizeof o);
	g.max = ANSWER_MAX;
	g.want_head = 1;
	if (url_parse(r.url, &u) == URL_OK && (strcmp(u.scheme, "http") == 0
		|| strcmp(u.scheme, "https") == 0) && !(strcmp(u.scheme, "http") == 0
		&& strcmp(g_page.scheme, "https") == 0)) {
		own = same_origin(&u, &g_page);
		special = their_headers(r.headers, extra, sizeof extra - 400, type, sizeof type,
			names, sizeof names);
		simple = !special && (strcmp(r.method, "GET") == 0 || strcmp(r.method, "POST") == 0
			|| strcmp(r.method, "HEAD") == 0);
		make_origin(origin, sizeof origin);
		if (!own && !simple) {
			ok = preflight(r.url, &u, r.method, names, origin, &g);
			if (g.stopped) {
				drop(&g);
				if (g_nr < REQ_MAX) {
					memmove(g_r + 1, g_r, (size_t)g_nr++ * sizeof *g_r);
					g_r[0] = r;
				} else
					forget(&r);
				return PJS_STOPPED;
			}
			drop(&g);
			memset(&g, 0, sizeof g);
			g.max = ANSWER_MAX;
			g.want_head = 1;
		}
		if (own || simple || ok) {
			ok = 0;
			if (!own || (strcmp(r.method, "GET") && strcmp(r.method, "HEAD")))
				snprintf(extra + strlen(extra), 400, "Origin: %s\r\n", origin);
			o.body = r.body;
			o.body_len = r.len;
			o.body_type = r.body ? type[0] ? type : "text/plain;charset=UTF-8" : NULL;
			o.referer = g_url;
			o.extra = extra;
			o.no_cookies = !own;
			o.secret = 1;
			g.poll = g_poll;
			g.ctx = g_poll_ctx;
			ok = get(r.url, r.method, &o, &g, final) == 0;
			if (ok && (url_parse(final, &f) != URL_OK || !same_origin(&f, &g_page))
				&& strcmp(g.allow, "*") && strcmp(g.allow, origin)) {
				if (g_host.log)
					g_host.log(g_host.ctx, "a request to another site, which "
						"doesn't let this page read the answer");
				ok = 0;
			}
			if (g.stopped) {
				/* a key: again when it is done with */
				drop(&g);
				if (g_nr < REQ_MAX) {
					memmove(g_r + 1, g_r, (size_t)g_nr++ * sizeof *g_r);
					g_r[0] = r;
				} else
					forget(&r);
				return PJS_STOPPED;
			}
		}
	}
	js_page_answer(g_p, r.id, ok ? g.status : 0, ok ? final : "", ok && g.head ? g.head : "",
		ok ? g.b : NULL, ok ? g.n : 0);
	drop(&g);
	forget(&r);
	g_timed = 0;
	return PJS_RAN;
}

/* --- WebSockets ---------------------------------------------------------------------- */

static void say(const char *fmt, const char *a, const char *b)
{
	static char line[700];

	if (g_host.log == NULL)
		return;
	snprintf(line, sizeof line, fmt, a, b);
	g_host.log(g_host.ctx, line);
}

static struct sock *sock_find(int id)
{
	int i;

	for (i = 0; i < g_nws; i++)
		if (g_ws[i].id == id)
			return &g_ws[i];
	return NULL;
}

static void sock_remove(int i)
{
	struct sock *s = &g_ws[i];

	xfree(s->url);
	xfree(s->protocols);
	ws_free(s->w);
	memmove(g_ws + i, g_ws + i + 1, (size_t)(g_nws - i - 1) * sizeof *g_ws);
	g_nws--;
	memset(&g_ws[g_nws], 0, sizeof *g_ws);
}

/* the page is going: a word to each, and let go */
static void ws_drop_all(void)
{
	while (g_nws > 0) {
		if (g_ws[0].w)
			ws_close(g_ws[0].w, 1001, "going away");
		sock_remove(0);
	}
	g_ws_pending = 0;
}

static int h_ws_open(void *ctx, int id, const char *url, const char *protocols)
{
	struct url u;
	struct sock *s;

	if (g_nws == WS_MAX || url_parse(url, &u) != URL_OK || !u.host[0]
		|| (strcmp(u.scheme, "ws") != 0 && strcmp(u.scheme, "wss") != 0))
		return -1;
	if (strcmp(u.scheme, "ws") == 0 && strcmp(g_page.scheme, "https") == 0) {
		say("%.400s: a ws: socket from an https: page%s", url, "");
		return -1;
	}
	if (block_enabled && block_host(u.host)) {
		say("%.400s: blocked%s", url, "");
		return -1;
	}
	s = &g_ws[g_nws];
	memset(s, 0, sizeof *s);
	s->id = id;
	s->url = xstrdup(url);
	s->protocols = xstrdup(protocols);
	if (s->url == NULL || s->protocols == NULL) {
		xfree(s->url);
		xfree(s->protocols);
		return -1;
	}
	g_nws++;
	g_ws_pending++;
	return 0;
}

static int h_ws_send(void *ctx, int id, int binary, const void *data, size_t n)
{
	struct sock *s = sock_find(id);

	if (s == NULL || s->w == NULL)
		return -1;
	return ws_send(s->w, binary, data, n);
}

static void h_ws_close(void *ctx, int id, int code, const char *reason)
{
	struct sock *s = sock_find(id);

	if (s == NULL)
		return;
	if (s->w == NULL)
		s->cancelled = 1;
	else
		ws_close(s->w, code, reason);
}

/* open what is to be opened, take what came: 1 when anything happened */
static int ws_step(void)
{
	static char err[200], cookies[4096], origin[300], reason[128];
	int i, k, did = 0;

	g_ws_polled = os_msec();
	for (i = 0; i < g_nws; i++) {
		struct sock *s = &g_ws[i];
		int id = s->id;

		if (s->w == NULL) {
			struct url u, cu;

			g_ws_pending--;
			if (s->cancelled || url_parse(s->url, &u) != URL_OK) {
				sock_remove(i--);
				js_page_ws_closed(g_p, id, 1006, "closed before it opened");
				did = 1;
				continue;
			}
			/* cookies as for a request to the http(s) host: the page's
			 * own site's, unless the setting lets third parties have them */
			cu = u;
			strcpy(cu.scheme, strcmp(u.scheme, "wss") == 0 ? "https" : "http");
			cookies[0] = '\0';
			if (cookie_third_party || url_same_site(u.host, g_page.host))
				cookie_header(&cu, (long)time(NULL), cookies, sizeof cookies);
			make_origin(origin, sizeof origin);
			err[0] = '\0';
			s->w = ws_open(&u, origin, cookies, s->protocols, g_url, err, sizeof err);
			if (s->w == NULL) {
				say("%.400s: WebSocket: %s", s->url, err);
				sock_remove(i--);
				js_page_ws_closed(g_p, id, 1006, err);
				did = 1;
				continue;
			}
			say("%.400s: WebSocket open%s", s->url, "");
			js_page_ws_opened(g_p, id, ws_protocol(s->w));
			did = 1;
			continue;
		}
		for (k = 0; k < WS_BURST; k++) {
			const unsigned char *d;
			size_t n;
			int binary, r;

			r = ws_recv(s->w, &binary, &d, &n);
			if (r == 0)
				break;
			did = 1;
			if (r < 0) {
				int code = ws_code(s->w);

				snprintf(reason, sizeof reason, "%s", ws_reason(s->w));
				snprintf(err, sizeof err, "closed (%d%s%.100s)", code,
					reason[0] ? ": " : "", reason);
				say("%.400s: WebSocket %s", s->url, err);
				sock_remove(i--);
				js_page_ws_closed(g_p, id, code, reason);
				break;
			}
			js_page_ws_message(g_p, id, binary, d, n);
		}
	}
	return did;
}

/* --- the rest of the browser's side ------------------------------------------------- */

static void h_cookies(void *ctx, char *b, size_t n)
{
	cookie_script_get(&g_page, (long)time(NULL), b, n);
}

static void h_cookie(void *ctx, const char *set)
{
	if (strpbrk(set, "\r\n") == NULL)
		cookie_script_set(&g_page, set, (long)time(NULL));
}

static void h_random(void *ctx, unsigned char *b, size_t n)
{
	static br_hmac_drbg_context rng;
	static int on;
	unsigned char seed[32];

	if (!on) {
		memset(seed, 0, sizeof seed);
		entropy_extract(seed);	/* (not seeded: never more than Math.random is) */
		br_hmac_drbg_init(&rng, &br_sha256_vtable, seed, sizeof seed);
		memset(seed, 0, sizeof seed);
		on = 1;
	}
	br_hmac_drbg_generate(&rng, b, n);
}

/* scripts as the engine keeps them: files of the page cache */
static int code_part(void *ctx, const unsigned char *d, size_t n)
{
	struct got *g = ctx;

	if (g->n + n > g->max || grow(&g->b, &g->cap, g->n + n) < 0)
		return -1;
	memcpy(g->b + g->n, d, n);
	g->n += n;
	return 0;
}

static unsigned char *h_code_get(void *ctx, const char *key, size_t *n)
{
	static struct cache_meta m;
	struct got g;

	if (!cache_lookup(key, &m))
		return NULL;
	memset(&g, 0, sizeof g);
	g.max = 16UL * 1024 * 1024;
	if (m.size <= 0 || (size_t)m.size > g.max || grow(&g.b, &g.cap, (size_t)m.size) < 0
		|| cache_read(key, &m, code_part, &g) < 0 || g.n != (size_t)m.size) {
		drop(&g);
		return NULL;
	}
	*n = g.n;
	return (unsigned char *)g.b;
}

static void h_code_put(void *ctx, const char *key, const char *url, const unsigned char *b,
	size_t n)
{
	static struct cache_meta m;

	/* (one that may not be kept isn't kept so either) */
	if (strlen(key) >= sizeof m.url || !cache_lookup(url, &m))
		return;
	memset(&m, 0, sizeof m);
	snprintf(m.url, sizeof m.url, "%s", key);
	strcpy(m.type, "application/x-manx-code");
	m.stored = (long)time(NULL);
	m.size = (long)n;
	cache_put(&m, b, n);
}

/* while a script runs: is there a key that stops it? */
static int h_stop(void *ctx)
{
	unsigned long now = os_msec();

	if (now - g_polled < 200)
		return 0;
	g_polled = now;
	return g_host.stop ? g_host.stop(g_host.ctx) : 0;
}

/* --- a page's --------------------------------------------------------------------------- */

#ifdef MANX_SVG
/* a font for a <canvas>'s text: beside the program, or the system's */
static const unsigned char *h_font(void *ctx, int style)
{
	static const char *const own[6] = { "SANS", "SANSB", "SANSI", "SANSBI", "MONO", "MONOB" };
#ifdef _WIN32
	static const char *const sys[6] = { "C:\\Windows\\Fonts\\arial.ttf", "C:\\Windows\\Fonts\\arialbd.ttf",
		"C:\\Windows\\Fonts\\ariali.ttf", "C:\\Windows\\Fonts\\arialbi.ttf",
		"C:\\Windows\\Fonts\\cour.ttf", "C:\\Windows\\Fonts\\courbd.ttf" };
#else
#define LIBERATION(f)	"/usr/share/fonts/liberation/Liberation" f ".ttf"
	static const char *const sys[6] = { LIBERATION("Sans-Regular"), LIBERATION("Sans-Bold"),
		LIBERATION("Sans-Italic"), LIBERATION("Sans-BoldItalic"), LIBERATION("Mono-Regular"),
		LIBERATION("Mono-Bold") };
#endif
	static unsigned char *data[6];
	static unsigned char asked[6];
	int k = style & 4 ? 4 + (style & 1) : style & 3;
	char leaf[24], path[560];
	size_t n = 0;

	(void)ctx;
	if (!asked[k]) {
		asked[k] = 1;
		sprintf(leaf, "fonts/%s.ttf", own[k]);
		if (os_datapath(path, sizeof path, leaf))
			data[k] = os_read_file(path, &n);
		if (data[k] == NULL)
			data[k] = os_read_file(sys[k], &n);
		if (data[k] && n < 1000) {
			xfree(data[k]);
			data[k] = NULL;
		}
	}
	return data[k] ? data[k] : k ? h_font(ctx, 0) : NULL;
}

static unsigned char *h_pixels(void *ctx, nodeid id, int *w, int *h)
{
	(void)ctx;
	return pimg_pixels(id, w, h);
}
#endif

void pagejs_begin(struct doc *d, const struct url *base, const char *page_url,
	const struct js_host *host)
{
	struct js_host h = *host;

	pagejs_end();
	if (!d->scripts)
		return;
	g_d = d;
	g_base = *base;
	g_host = *host;
	snprintf(g_url, sizeof g_url, "%s", page_url);
	if (url_parse(page_url, &g_page) != URL_OK)
		memset(&g_page, 0, sizeof g_page);
	g_local = strncmp(page_url, "file:", 5) == 0;
	h.request = h_request;
	h.ws_open = h_ws_open;
	h.ws_send = h_ws_send;
	h.ws_close = h_ws_close;
	ws_set_random(h_random, NULL);
	h.cookies = h_cookies;
	h.cookie = h_cookie;
	h.random = h_random;
#ifdef MANX_SVG
	h.font = h_font;
	h.pixels = h_pixels;
#endif
	h.code_get = h_code_get;
	h.code_put = h_code_put;
	h.stop = h_stop;
	h.run_ms = (unsigned long)pagejs_run_ms;
	g_host.run_ms = (unsigned long)pagejs_run_ms;
	g_state = ST_SCRIPTS;
	/* (nothing of the engine for a page without a script) */
	{
		unsigned long i;

		for (i = 2; i < d->nnodes; i++)
			if (d->nodes[i].type == NODE_ELEM && d->nodes[i].tag == TAG_SCRIPT)
				g_total++;
	}
	if (g_total == 0 || (g_p = js_page_open(d, page_url, &h)) == NULL)
		g_state = ST_OFF;
}

void pagejs_end(void)
{
	const char *dump = getenv("MANX_JSDUMP");

	if (dump && *dump && g_p)
		js_page_html(g_p, dump);	/* (a developer's look at what the scripts made) */
	ws_drop_all();
	js_page_close(g_p);
	g_p = NULL;
	while (g_nr > 0)
		forget(&g_r[--g_nr]);
	xfree(g_src);
	g_src = NULL;
	g_next = 0;
	g_bytes = 0;
	g_total = g_done = g_timed = 0;
	g_state = ST_OFF;
	g_d = NULL;
}

int pagejs_step(int pictures, int (*poll)(void *ctx, int shown), void *ctx)
{
	const char *src;

	if (g_p == NULL || g_state == ST_OFF)
		return PJS_IDLE;
	g_poll = poll;
	g_poll_ctx = ctx;
	if (g_next == 0 && (g_next = js_page_next(g_p, &src)) != 0) {
		xfree(g_src);
		g_src = src ? xstrdup(src) : NULL;
	}
	if (g_next) {
		struct got g;
		int r = 0;

		memset(&g, 0, sizeof g);
		if (g_src) {
			g.max = (size_t)pagejs_max_kb * 1024;
			g.poll = poll;
			g.ctx = ctx;
			if (g_bytes < 10 * g.max)
				r = script(g_src, &g, 0);
			else
				r = -1;
			if (r > 0) {
				drop(&g);
				return PJS_STOPPED;
			}
			if (r < 0 && g_host.log) {
				static char line[600];

				snprintf(line, sizeof line, "%.500s: %s", g_src, g.bad
					? "too large a script" : "no such script");
				g_host.log(g_host.ctx, line);
			}
		}
		g_bytes += g.n;
		js_page_run(g_p, g_next, g_src && r == 0 ? g.b : NULL, g.n);
		drop(&g);
		g_next = 0;
		g_done++;
		g_timed = 0;
		return PJS_RAN;
	}
	if ((src = js_page_wants(g_p)) != NULL) {
		/* a file a module needs */
		static char url[URL_MAX];
		struct got g;
		int r;

		snprintf(url, sizeof url, "%s", src);
		memset(&g, 0, sizeof g);
		g.max = (size_t)pagejs_max_kb * 1024;
		g.poll = poll;
		g.ctx = ctx;
		r = g_bytes < 10 * g.max ? script(url, &g, 1) : -1;
		if (r > 0) {
			drop(&g);
			return PJS_STOPPED;
		}
		if (r < 0 && g_host.log) {
			static char line[600];

			snprintf(line, sizeof line, "%.500s: %s", url, g.bad
				? "too large a module" : "no such module");
			g_host.log(g_host.ctx, line);
		}
		g_bytes += g.n;
		js_page_module(g_p, url, r == 0 ? g.b : NULL, g.n);
		drop(&g);
		g_done++;
		g_timed = 0;
		return PJS_RAN;
	}
	if (js_page_modules(g_p)) {
		g_timed = 0;
		return PJS_RAN;
	}
	if (g_state == ST_SCRIPTS) {
		js_page_ready(g_p);
		g_state = ST_PICTURES;
		g_timed = 0;
		return PJS_RAN;
	}
	if (g_state == ST_PICTURES && pictures) {
		js_page_loaded(g_p);
		g_state = ST_LIVE;
		g_timed = 0;
		return PJS_RAN;
	}
	if (!g_timed || (g_timed > 0 && (long)(os_msec() - g_due) >= 0)) {
		int was = g_timed;
		long ms = js_page_timers(g_p);

		g_timed = ms < 0 ? -1 : 1;
		g_due = os_msec() + (unsigned long)(ms < 0 ? 0 : ms);
		/* (a timer due already when they are first planned, after a run
		 * or the load, ran in there too: what it changed is to be shown) */
		if (was > 0 || js_page_dirty(g_p))
			return PJS_RAN;
	}
	if (g_nws > 0 && (g_ws_pending || (long)(os_msec() - g_ws_polled) >= WS_POLL_MS)
		&& ws_step()) {
		g_timed = 0;
		return PJS_RAN;
	}
	if (g_nr > 0)
		return request();
	return PJS_IDLE;
}

long pagejs_wait(void)
{
	long ms;

	if (g_p == NULL || g_state == ST_OFF)
		return -1;
	if (g_next || g_nr || g_state == ST_SCRIPTS || g_timed == 0 || js_page_busy(g_p))
		return 0;
	ms = g_timed < 0 ? -1 : (long)(g_due - os_msec());
	if (ms < 0 && g_timed > 0)
		ms = 0;
	if (g_nws > 0) {
		/* an open socket is looked at now and then; one to open, now */
		long w = g_ws_pending ? 0 : WS_POLL_MS - (long)(os_msec() - g_ws_polled);

		if (w < 0)
			w = 0;
		if (ms < 0 || w < ms)
			ms = w;
	}
	return ms;
}

int pagejs_event(nodeid id, const char *type, const char *arg)
{
	if (g_p == NULL || g_state == ST_OFF)
		return 0;
	g_timed = 0;
	return js_page_event(g_p, id, type, arg);
}

int pagejs_listens(nodeid id)
{
	return g_p && g_state != ST_OFF && js_page_listens(g_p, id);
}

const unsigned char *pagejs_canvas(nodeid id, int *w, int *h, unsigned long *version)
{
	return g_p ? js_page_canvas(g_p, id, w, h, version) : NULL;
}

int pagejs_changed(void)
{
	return g_p ? js_page_changed(g_p) : 0;
}

void pagejs_synced(void)
{
	if (g_p)
		js_page_synced(g_p);
}

int pagejs_fetching(void)
{
	return g_p && g_state != ST_OFF && g_next == 0 && js_page_wants(g_p) != NULL;
}

int pagejs_running(void)
{
	return g_p != NULL && g_state != ST_OFF;
}

void pagejs_count(int *total, int *done)
{
	*done = g_done;
	*total = g_done + (g_p ? js_page_waiting(g_p) : 0);
	if (*total < g_total)
		*total = g_total;
}

void pagejs_cancel(void)
{
	ws_drop_all();
	g_state = ST_OFF;
}
