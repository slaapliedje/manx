/*
 * fetch.c - see fetch.h.
 *
 * gopher: the selector is the URL path after the item type (RFC 4266):
 * gopher://host/1/dir gives type '1' and selector "/dir". Menus (type 1
 * and 7) are delivered as "text/x-gopher-menu" for the renderer; type 0
 * as text/plain; the rest as application/octet-stream, with the type
 * character appended so a viewer can tell images from binaries.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#ifndef MANX_HELIOS
#include <sys/types.h>
#include <sys/stat.h>
#include <dirent.h>
#endif
#include "os.h"
#include "conn.h"
#include "http.h"
#include <time.h>
#include "fetch.h"
#include "inflate.h"
#include "sites.h"
#include "block.h"
#include "update.h"
#include "cookie.h"

int fetch_early_requests = 1;
int fetch_strip_tracking = 1;
int fetch_keep_alive = 1;

static void status(const struct fetch_cb *cb, const char *fmt, const char *arg)
{
	char msg[URL_MAX + 64];

	if (cb->status == NULL)
		return;
	snprintf(msg, sizeof msg, fmt, arg);
	cb->status(cb->ctx, msg);
}

static int fail(struct fetch_result *res, const char *msg)
{
	snprintf(res->error, sizeof res->error, "%s", msg);
	return -1;
}

/* -1 with res->blocked when u's host is on the block list */
static int blocked(const struct url *u, struct fetch_result *res)
{
	if (!block_host(u->host))
		return 0;
	res->blocked = 1;
	snprintf(res->error, sizeof res->error, "%.150s is on the block list",
		u->host);
	return -1;
}

const char *fetch_agent;

/* the User-Agent for host: the site's own, the setting, Manx's */
static const char *agent_for(const char *host)
{
	static char dflt[80];
	const char *a = sites_agent(host);

	if (a != NULL)
		return a;
	if (fetch_agent != NULL && fetch_agent[0])
		return fetch_agent;
	if (!dflt[0])
		snprintf(dflt, sizeof dflt, "Manx/%s (%s)", update_version(),
			update_platform());
	return dflt;
}

const char *fetch_user_agent(const char *host)
{
	return agent_for(host);
}

/* a page's picture or sheet on another site: its cookies stay out of
 * it, both ways (unless the setting lets third parties have them) */
static int third_party(const struct url *u, const struct fetch_opts *o)
{
	return o != NULL && o->page_host != NULL && !cookie_third_party
		&& !url_same_site(u->host, o->page_host);
}

/* --- http and https ---------------------------------------------------- */

/* one response's parser callbacks: straight through to cb (through a
 * gzip/deflate decoder when the body is encoded), noting whether the
 * receiver asked to stop */
struct hctx {
	const struct fetch_cb *cb;
	const struct url *u;
	const struct fetch_opts *o;	/* (whose page_host) */
	struct http_resp *r;
	struct inflate *z;
	int decided;			/* whether to decode, looked at */
	int corrupt;
	int stopped;
	unsigned long t0;
};

static int h_decoded(void *ctx, const unsigned char *d, size_t n)
{
	struct hctx *h = ctx;

	if (h->cb->body && h->cb->body(h->cb->ctx, d, n) < 0) {
		h->stopped = 1;
		return -1;
	}
	return 0;
}

/* ASCII case-insensitive equality */
static int same_word(const char *a, const char *b)
{
	for (; *a && *b; a++, b++)
		if (tolower((unsigned char)*a) != tolower((unsigned char)*b))
			return 0;
	return *a == *b;
}

static void h_header(void *ctx, const char *name, const char *value)
{
	struct hctx *h = ctx;

	/* cookies from every response, redirects too (logins set them on
	 * the redirect that follows the form) */
	if (cookie_enabled && same_word(name, "set-cookie")
		&& !third_party(h->u, h->o))
		cookie_set(h->u, value, (long)time(NULL));
	if (h->cb->header)
		h->cb->header(h->cb->ctx, name, value);
}

static int h_body(void *ctx, const unsigned char *d, size_t n)
{
	struct hctx *h = ctx;
	int rc;

	if (!h->decided) {
		/* the head is complete by the first body byte */
		const char *ce = h->r->content_encoding;
		int fmt = strcmp(ce, "gzip") == 0 || strcmp(ce, "x-gzip") == 0 ?
			INF_GZIP : strcmp(ce, "deflate") == 0 ? INF_DEFLATE : -1;

		h->decided = 1;
		if (fmt >= 0 && (h->z = inflate_new(fmt, h_decoded, h)) == NULL) {
			h->corrupt = 1;
			return -1;
		}
	}
	if (h->z == NULL)
		return h_decoded(h, d, n);
	rc = inflate_feed(h->z, d, n);
	if (rc == INF_BAD) {
		h->corrupt = 1;
		return -1;
	}
	return rc == INF_STOP ? -1 : 0;
}

/* the response ended: the encoded body must have ended too */
static int h_finish(struct hctx *h)
{
	int rc;

	if (h->z == NULL)
		return 0;
	rc = inflate_finish(h->z);
	inflate_free(h->z);
	h->z = NULL;
	if (rc == INF_END)
		return 0;
	if (rc == INF_BAD)
		h->corrupt = 1;
	return -1;
}

static int is_redirect(int s)
{
	return s == 301 || s == 302 || s == 303 || s == 307 || s == 308;
}

/*
 * One request/response on one connection. Returns 0 with the response
 * parsed, -1 on failure; *retry is set when a pooled connection turned
 * out dead before any byte of the response came (worth one retry).
 */
/* --- HTTP Basic authentication ----------------------------------------- */

#define AUTH_MAX	16

static struct auth {
	char host[URL_HOST_MAX + 1];	/* a host, or sites.h's pattern */
	char prefix[256];		/* the directory it covers ("/": all) */
	int port;			/* -1: any */
	char cred[400];			/* base64 of user:pass */
} auths[AUTH_MAX];
static int nauths;

static size_t base64(const unsigned char *in, size_t n, char *out)
{
	static const char d[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ"
		"abcdefghijklmnopqrstuvwxyz0123456789+/";
	size_t i, o = 0;

	for (i = 0; i + 2 < n; i += 3) {
		out[o++] = d[in[i] >> 2];
		out[o++] = d[((in[i] & 3) << 4) | (in[i + 1] >> 4)];
		out[o++] = d[((in[i + 1] & 15) << 2) | (in[i + 2] >> 6)];
		out[o++] = d[in[i + 2] & 63];
	}
	if (i < n) {
		out[o++] = d[in[i] >> 2];
		if (i + 1 < n) {
			out[o++] = d[((in[i] & 3) << 4) | (in[i + 1] >> 4)];
			out[o++] = d[(in[i + 1] & 15) << 2];
		} else {
			out[o++] = d[(in[i] & 3) << 4];
			out[o++] = '=';
		}
		out[o++] = '=';
	}
	out[o] = '\0';
	return o;
}

static void auth_add(const char *host, int port, const char *prefix,
	const char *user, const char *pass)
{
	unsigned char up[280];
	struct auth *a = NULL;
	int i, n;

	n = snprintf((char *)up, sizeof up, "%s:%s", user, pass);
	if (n < 0 || (size_t)n >= sizeof up)
		return;
	/* the same space again: the new name and password */
	for (i = 0; i < nauths; i++)
		if (strcmp(auths[i].host, host) == 0 && auths[i].port == port
			&& strcmp(auths[i].prefix, prefix) == 0)
			a = &auths[i];
	if (a == NULL) {
		if (nauths == AUTH_MAX) {
			memmove(auths, auths + 1, (AUTH_MAX - 1) * sizeof auths[0]);
			nauths--;
		}
		a = &auths[nauths++];
	}
	snprintf(a->host, sizeof a->host, "%s", host);
	snprintf(a->prefix, sizeof a->prefix, "%s", prefix);
	a->port = port;
	base64(up, (size_t)n, a->cred);
}

/* url's directory: its path up to and including the last slash */
static void url_dir(const struct url *u, char *dir, size_t n)
{
	const char *slash = strrchr(u->path, '/');

	if (slash == NULL)
		snprintf(dir, n, "/");
	else
		snprintf(dir, n, "%.*s", (int)(slash + 1 - u->path), u->path);
}

void fetch_auth_set(const char *url, const char *user, const char *pass)
{
	static struct url u;
	char dir[256];

	if (url_parse(url, &u) != URL_OK)
		return;
	url_dir(&u, dir, sizeof dir);
	auth_add(u.host, (int)url_port(&u), dir, user, pass);
}

void fetch_auth_set_host(const char *host_pattern, const char *user,
	const char *pass)
{
	auth_add(host_pattern, -1, "/", user, pass);
}

void fetch_auth_forget(const char *url)
{
	static struct url u;
	int i;

	if (url_parse(url, &u) != URL_OK)
		return;
	for (i = nauths - 1; i >= 0; i--)
		if (sites_match(auths[i].host, u.host)
			&& (auths[i].port < 0 || auths[i].port == (int)url_port(&u))
			&& strncmp(u.path, auths[i].prefix, strlen(auths[i].prefix)) == 0) {
			memmove(auths + i, auths + i + 1,
				(size_t)(nauths - i - 1) * sizeof auths[0]);
			nauths--;
		}
}

/* the credential for u, or NULL: the most specific entry (the longest
 * prefix) of a host's */
static const char *auth_for(const struct url *u)
{
	const struct auth *best = NULL;
	int i;

	for (i = 0; i < nauths; i++)
		if (sites_match(auths[i].host, u->host)
			&& (auths[i].port < 0 || auths[i].port == (int)url_port(u))
			&& strncmp(u->path, auths[i].prefix, strlen(auths[i].prefix)) == 0
			&& (best == NULL || strlen(auths[i].prefix) >= strlen(best->prefix)))
			best = &auths[i];
	return best ? best->cred : NULL;
}

/* the request's extra header lines: cookies, authentication, referer,
 * the body's type and length. 1 when they carry something private
 * (then the request must wait for the certificate check). */
static int extra_headers(const struct url *u, const struct fetch_opts *o,
	char *buf, size_t n)
{
	static char cookies[4096];
	static struct url ref;
	const char *cred;
	size_t len = 0;
	int private = 0;

	buf[0] = '\0';
	if (o && o->secret)
		private = 1;
	if (!(o && o->no_cookies) && !third_party(u, o)
		&& cookie_header(u, (long)time(NULL), cookies, sizeof cookies) > 0
		&& strlen(cookies) + 12 < n) {
		len += (size_t)sprintf(buf, "Cookie: %s\r\n", cookies);
		private = 1;
	}
	if (!(o && o->no_cookies) && (cred = auth_for(u)) != NULL && len + strlen(cred) + 30 < n) {
		len += (size_t)sprintf(buf + len, "Authorization: Basic %s\r\n", cred);
		private = 1;
	}
	if (o && o->referer && url_parse(o->referer, &ref) == URL_OK
		&& strcmp(ref.scheme, u->scheme) == 0
		&& strcmp(ref.host, u->host) == 0 && url_port(&ref) == url_port(u)) {
		char r[URL_MAX];

		/* the same origin only: other sites don't learn where from */
		if (url_format(&ref, r, sizeof r, 0) == URL_OK
			&& len + strlen(r) + 14 < n)
			len += (size_t)sprintf(buf + len, "Referer: %s\r\n", r);
	}
	if (o && o->extra && len + strlen(o->extra) + 1 < n)
		len += (size_t)sprintf(buf + len, "%s", o->extra);
	if (o && o->body) {
		if (len + 100 < n)
			len += (size_t)sprintf(buf + len, "Content-Type: %.60s\r\n"
				"Content-Length: %lu\r\n", o->body_type ? o->body_type
				: "application/x-www-form-urlencoded",
				(unsigned long)o->body_len);
		private = 1;
	}
	return private;
}

static int http_once(const struct url *u, const char *method,
	const struct fetch_opts *opts, const struct fetch_cb *cb,
	struct fetch_result *res, struct http_resp *r, int *retry)
{
	static char req[URL_MAX + 1024 + 4096 + URL_MAX];
	static char extra[4096 + URL_MAX + 200];
	int private;
	static unsigned char buf[4096];
	struct hctx h;
	struct http_sink sink;
	struct conn *c;
	char err[200];
	int is_tls = strcmp(u->scheme, "https") == 0, n, rc, got_any = 0;
	size_t used;
	unsigned port = url_port(u);
	const char *px;

	*retry = 0;
	if ((px = conn_proxy_for(u->host)) != NULL) {
		snprintf(err, sizeof err, "Connecting to %.100s through %.60s...",
			u->host, px);
		status(cb, "%s", err);
	} else
		status(cb, "Connecting to %s...", u->host);
	/* a request with nothing private (no cookies, no form data) may go
	 * before the certificate check finishes (conn.h); others wait */
	private = extra_headers(u, opts, extra, sizeof extra);
	c = conn_open_ex(u->host, port, is_tls, fetch_early_requests && !private,
		CONN_FORWARD, err, sizeof err);
	if (c == NULL)
		return fail(res, err);
	res->reused = c->reused;
	res->reconnected = c->reconnected;
	res->tls = is_tls;	/* (the last hop's: what the page came over) */
	if (!c->reused) {
		res->t_dns = c->t_dns;
		res->t_connect = c->t_connect;
	}

	n = http_request_ex(req, sizeof req, method, u, extra, agent_for(u->host),
		c->forward);
	if (n < 0) {
		conn_release(c, 0);
		return fail(res, "URL too long for a request");
	}
	if (conn_write(c, req, (size_t)n) < 0
		|| (opts && opts->body && opts->body_len
		&& conn_write(c, opts->body, opts->body_len) < 0)) {
		*retry = c->reused;
		conn_release(c, 0);
		return fail(res, "sending the request failed");
	}

	memset(&h, 0, sizeof h);
	h.cb = cb;
	h.u = u;
	h.r = r;
	h.o = opts;
	h.t0 = os_msec();
	sink.ctx = &h;
	sink.header = h_header;
	sink.body = h_body;
	http_resp_init(r, &sink, strcmp(method, "HEAD") == 0);
	status(cb, "Waiting for %s...", u->host);
	rc = HTTP_MORE;
	while (rc == HTTP_MORE) {
		n = conn_read(c, buf, sizeof buf);
		if (n <= 0) {
			rc = n == 0 ? http_resp_eof(r) : HTTP_ERR;
			if (!got_any)
				*retry = c->reused;
			break;
		}
		if (!got_any) {
			res->t_first = os_msec() - h.t0;
			got_any = 1;
		}
		rc = http_resp_feed(r, buf, (size_t)n, &used);
		if (rc == HTTP_DONE && used < (size_t)n)
			conn_unread(c, buf + used, (size_t)n - used);
	}
	res->t_body = os_msec() - h.t0;
	if (is_tls)
		res->chain = c->tls->info.chain;
	/* the TLS figures are final now: with an early request the
	 * validation ran at the first read */
	if (is_tls && !c->reused) {
		const struct tls_info *ti = &c->tls->info;
		char msg[200];

		char pre[64];

		pre[0] = '\0';	/* (Helios C cannot initialise an auto array) */
		if (ti->pre_jobs)
			snprintf(pre, sizeof pre, " (%d signature%s ahead, %d on the T425, %d used)",
				ti->pre_jobs, ti->pre_jobs == 1 ? "" : "s", ti->pre_t425,
				ti->pre_used);
		snprintf(msg, sizeof msg, "TLS %s%s%s%s: handshake %lu ms, "
			"validation %lu ms%s, suite 0x%04x",
			tls_profile_name(ti->profile), ti->resumed ? ", resumed" : "",
			ti->leaf_memo ? ", known leaf" : "",
			c->reconnected ? ", reconnected" : "", ti->t_handshake,
			ti->t_verify, pre, ti->suite);
		status(cb, "%s", msg);
		if (!ti->resumed) {
			snprintf(msg, sizeof msg, "TLS time: handshake %lu ms waiting "
				"for the network (%d reads), %lu ms key exchange, %lu ms "
				"signatures; validation %lu ms signatures", ti->t_hs_net,
				ti->hs_reads, ti->t_hs_ec, ti->t_hs_sig, ti->t_v_sig);
			status(cb, "%s", msg);
		}
		res->tls_resumed = ti->resumed;
		res->tls_leaf_memo = ti->leaf_memo;
		res->tls_learned = ti->learned;
		res->tls_profile = ti->profile;
		res->tls_suite = ti->suite;
		res->t_handshake = ti->t_handshake;
		res->t_verify = ti->t_verify;
	}
	if (rc == HTTP_DONE && h_finish(&h) < 0 && !h.stopped) {
		conn_release(c, 0);
		return fail(res, "the compressed body is corrupt or cut short");
	}
	if (h.z) {
		inflate_free(h.z);
		h.z = NULL;
	}
	if (h.corrupt && !h.stopped) {
		conn_release(c, 0);
		return fail(res, "the compressed body is corrupt");
	}
	if (rc != HTTP_DONE) {
		const char *why = conn_error(c);

		if (why) {
			snprintf(err, sizeof err, "%.60s: server not trusted: %s",
				u->host, why);
			conn_release(c, 0);
			*retry = 0;
			return fail(res, err);
		}
		/* a long validation on a new connection: the server has likely
		 * given up meanwhile (or dropped a response nobody read). Once
		 * more is cheap now: the session is stored, the leaf known. */
		if (is_tls && !c->reused && !h.stopped
			&& c->tls->info.t_verify > 8000
			&& (res->body_bytes == 0 || cb->reset))
			*retry = 1;
		conn_release(c, 0);
		if (h.stopped)
			return fail(res, "stopped");
		return fail(res, got_any ? "malformed or truncated response"
			: "no response from the server");
	}
	conn_release(c, r->keep_alive && fetch_keep_alive);
	return 0;
}

/*
 * Which response is the one to deliver? A redirect's headers and body
 * are dropped. A header can come before the Location that makes a 3xx a
 * redirect, so headers go by the status alone (a 3xx without one, which
 * is then the answer, loses its headers); the body comes after all of
 * them, so the shim decides at its first byte.
 */
struct final_shim {
	struct fetch_cb inner;
	const struct fetch_cb *outer;
	struct http_resp *r;
	struct fetch_result *res;
	struct url *u;
	int decided, final;
};

static void decide(struct final_shim *s)
{
	if (s->decided || s->r->status == 0)
		return;
	s->decided = 1;
	s->final = !is_redirect(s->r->status) || s->r->location[0] == '\0';
}

static void shim_header(void *ctx, const char *name, const char *value)
{
	struct final_shim *s = ctx;

	if (!is_redirect(s->r->status) && s->outer->header)
		s->outer->header(s->outer->ctx, name, value);
}

static int shim_body(void *ctx, const unsigned char *d, size_t n)
{
	struct final_shim *s = ctx;

	decide(s);
	if (!s->final)
		return 0;
	if (!s->res->body_bytes && s->outer->head) {
		char url[URL_MAX];

		url_format(s->u, url, sizeof url, 0);
		s->outer->head(s->outer->ctx, s->r->status, s->r->content_type,
			s->r->charset, url);
	}
	s->res->body_bytes += (long)n;
	return s->outer->body ? s->outer->body(s->outer->ctx, d, n) : 0;
}

static void shim_reset(void *ctx)
{
	struct final_shim *s = ctx;

	s->res->body_bytes = 0;
	s->decided = 0;
	s->outer->reset(s->outer->ctx);
}

/* (progress goes out with the caller's own ctx) */
static void shim_status(void *ctx, const char *msg)
{
	struct final_shim *s = ctx;

	s->outer->status(s->outer->ctx, msg);
}

static int http_fetch(struct url *u, const char *method,
	const struct fetch_opts *opts, const struct fetch_cb *cb,
	struct fetch_result *res)
{
	static struct http_resp r;
	static struct url next;
	struct final_shim shim;
	int hops, retry, rc;

	for (hops = 0; hops <= FETCH_MAX_REDIRECTS; hops++) {
		memset(&shim, 0, sizeof shim);
		shim.outer = cb;
		shim.r = &r;
		shim.res = res;
		shim.u = u;
		shim.inner.ctx = &shim;
		shim.inner.status = cb->status ? shim_status : NULL;
		shim.inner.header = shim_header;
		shim.inner.body = shim_body;
		shim.inner.reset = cb->reset ? shim_reset : NULL;
		rc = http_once(u, method, opts, &shim.inner, res, &r, &retry);
		if (rc < 0 && retry) {
			status(cb, "Reconnecting to %s...", u->host);
			res->error[0] = '\0';
			if (res->body_bytes && shim.inner.reset)
				shim.inner.reset(shim.inner.ctx);
			res->body_bytes = 0;
			rc = http_once(u, method, opts, &shim.inner, res, &r, &retry);
		}
		if (rc < 0)
			return -1;
		decide(&shim);
		if (!is_redirect(r.status) || r.location[0] == '\0')
			break;
		/* follow the redirect */
		if (url_resolve(u, r.location, &next) != URL_OK)
			return fail(res, "bad redirect location");
		if (fetch_strip_tracking && next.has_query
			&& url_strip_query(next.query) && next.query[0] == '\0')
			next.has_query = 0;
		if (blocked(&next, res))
			return -1;
		if (strcmp(next.scheme, "http") && strcmp(next.scheme, "https"))
			return fail(res, "redirect to an unsupported scheme");
		/* (a fragment the target doesn't give is the one asked for) */
		if (!next.has_fragment && u->has_fragment) {
			strcpy(next.fragment, u->fragment);
			next.has_fragment = 1;
		}
		*u = next;
		res->redirects++;
		/* after a POST: 301/302/303 go on with a GET (as browsers do),
		 * 307/308 repeat the POST */
		if (opts && opts->body && r.status != 307 && r.status != 308) {
			method = "GET";
			opts = NULL;
		}
		{
			char url[URL_MAX];

			url_format(u, url, sizeof url, 0);
			status(cb, "Redirected to %s", url);
		}
	}
	if (hops > FETCH_MAX_REDIRECTS)
		return fail(res, "too many redirects");
	res->status = r.status;
	res->wire_bytes = r.body_bytes;
	snprintf(res->content_type, sizeof res->content_type, "%s", r.content_type);
	snprintf(res->charset, sizeof res->charset, "%s", r.charset);
	/* a final response with an empty body still reports its head */
	if (res->body_bytes == 0 && cb->head) {
		char url[URL_MAX];

		url_format(u, url, sizeof url, 0);
		cb->head(cb->ctx, r.status, r.content_type, r.charset, url);
	}
	return 0;
}

/* --- gopher ------------------------------------------------------------ */

static int gopher_fetch(const struct url *u, const struct fetch_cb *cb,
	struct fetch_result *res)
{
	static char sel[URL_MAX + 4];
	static unsigned char buf[4096];
	const char *p = u->path;
	char type = '1', err[200];
	const char *ctype;
	struct conn *c;
	unsigned long t0;
	size_t n;
	int got;

	if (p[0] == '/' && p[1]) {
		type = p[1];
		p += 2;
	}
	/* the selector is sent percent-decoded */
	for (n = 0; *p && n < sizeof sel - 3; p++) {
		if (*p == '%' && isxdigit((unsigned char)p[1]) && isxdigit((unsigned char)p[2])) {
			char hx[3];

			hx[0] = p[1];
			hx[1] = p[2];
			hx[2] = '\0';
			sel[n++] = (char)strtol(hx, 0, 16);
			p += 2;
		} else
			sel[n++] = *p;
	}
	if (u->has_query && type == '7') {	/* search: selector TAB query */
		const char *q = u->query;

		sel[n++] = '\t';
		/* decoded too: "a%20b" is sent as "a b" */
		for (; *q && n < sizeof sel - 3; q++) {
			if (*q == '%' && isxdigit((unsigned char)q[1])
				&& isxdigit((unsigned char)q[2])) {
				char hx[3];

				hx[0] = q[1];
				hx[1] = q[2];
				hx[2] = '\0';
				sel[n++] = (char)strtol(hx, 0, 16);
				q += 2;
			} else
				sel[n++] = *q == '+' ? ' ' : *q;
		}
		if (*q)
			return fail(res, "gopher search too long");
	}
	sel[n++] = '\r';
	sel[n++] = '\n';

	status(cb, "Connecting to %s...", u->host);
	c = conn_open(u->host, url_port(u), 0, 0, err, sizeof err);
	if (c == NULL)
		return fail(res, err);
	res->t_dns = c->t_dns;
	res->t_connect = c->t_connect;
	if (conn_write(c, sel, n) < 0) {
		conn_release(c, 0);
		return fail(res, "sending the selector failed");
	}
	ctype = type == '1' || type == '7' ? "text/x-gopher-menu"
		: type == '0' ? "text/plain"
		: type == 'h' ? "text/html"
		: type == 'g' ? "image/gif"
		: type == 'I' ? "image/unknown" : "application/octet-stream";
	res->status = 200;
	snprintf(res->content_type, sizeof res->content_type, "%s", ctype);
	if (cb->head) {
		char url[URL_MAX];

		url_format(u, url, sizeof url, 0);
		cb->head(cb->ctx, 200, ctype, "", url);
	}
	t0 = os_msec();
	while ((got = conn_read(c, buf, sizeof buf)) > 0) {
		if (res->body_bytes == 0)
			res->t_first = os_msec() - t0;
		res->body_bytes += got;
		if (cb->body && cb->body(cb->ctx, buf, (size_t)got) < 0)
			break;
	}
	res->t_body = os_msec() - t0;
	conn_release(c, 0);
	return got < 0 ? fail(res, "gopher transfer failed") : 0;
}

/* --- file -------------------------------------------------------------- */

#ifndef MANX_HELIOS
#define DIR_MAX_ENTRIES	4000

static int name_cmp(const void *a, const void *b)
{
	return strcmp(*(char *const *)a, *(char *const *)b);
}

/* s into out for HTML text (esc 0) or a URL's path (esc 1) */
static size_t dir_put(char *out, size_t n, const char *s, int url)
{
	size_t o = 0;

	for (; *s && o + 7 < n; s++) {
		unsigned char c = (unsigned char)*s;

		if (url && (c <= 0x20 || c >= 0x7F || strchr("\"#%&'<>?", c)))
			o += (size_t)sprintf(out + o, "%%%02X", c);
		else if (!url && c == '<')
			o += (size_t)sprintf(out + o, "&lt;");
		else if (!url && c == '&')
			o += (size_t)sprintf(out + o, "&amp;");
		else if (!url && c == '>')
			o += (size_t)sprintf(out + o, "&gt;");
		else
			out[o++] = (char)c;
	}
	out[o] = '\0';
	return o;
}

/* a directory as a page: its entries, sorted, each a link (directories
 * with a slash), with the parent first. 0, or -1. */
static int dir_listing(const char *path, const struct fetch_cb *cb,
	struct fetch_result *res)
{
	static char line[3 * URL_MAX + 512], full[URL_MAX], ep[3 * URL_MAX], et[URL_MAX * 2];
	char base[URL_MAX];
	char **names = NULL;
	size_t nn = 0, cap = 0, i, bl;
	struct dirent *d;
	struct stat st;
	DIR *dir;

	if ((dir = opendir(path)) == NULL)
		return fail(res, "can't read the directory");
	while ((d = readdir(dir)) != NULL && nn < DIR_MAX_ENTRIES) {
		if (strcmp(d->d_name, ".") == 0 || strcmp(d->d_name, "..") == 0)
			continue;
		if (nn == cap) {
			char **m = realloc(names, (cap = cap ? cap * 2 : 64) * sizeof *names);

			if (m == NULL)
				break;
			names = m;
		}
		if ((names[nn] = malloc(strlen(d->d_name) + 1)) == NULL)
			break;
		strcpy(names[nn++], d->d_name);
	}
	closedir(dir);
	if (nn)
		qsort(names, nn, sizeof *names, name_cmp);

	/* links are whole paths: a directory named without its slash would
	 * have relative ones resolve against its parent */
	snprintf(base, sizeof base, "%s", path);
	bl = strlen(base);
	while (bl > 1 && base[bl - 1] == '/')
		base[--bl] = '\0';
	if (strcmp(base, "/") == 0)
		base[0] = '\0', bl = 0;

	res->status = 200;
	snprintf(res->content_type, sizeof res->content_type, "text/html");
	if (cb->head) {
		snprintf(line, sizeof line, "file://%s/", base);
		cb->head(cb->ctx, 200, "text/html", "", line);
	}
	dir_put(et, sizeof et, bl ? base : "/", 0);
	snprintf(line, sizeof line, "<title>%s</title><h1>%s</h1><pre>", et, et);
	if (bl) {
		char *slash;

		snprintf(full, sizeof full, "%s", base);
		slash = strrchr(full, '/');
		slash[1] = '\0';
		dir_put(ep, sizeof ep, full, 1);
		snprintf(line + strlen(line), sizeof line - strlen(line),
			"<a href=\"file://%s\">../</a>\n", ep);
	}
	if (cb->body)
		cb->body(cb->ctx, (const unsigned char *)line, strlen(line));
	res->body_bytes += (long)strlen(line);
	for (i = 0; i < nn; i++) {
		int isdir;
		long size = 0;

		snprintf(full, sizeof full, "%s/%s", base, names[i]);
		isdir = stat(full, &st) == 0 && S_ISDIR(st.st_mode);
		if (!isdir && stat(full, &st) == 0)
			size = (long)st.st_size;
		dir_put(ep, sizeof ep, full, 1);
		dir_put(et, sizeof et, names[i], 0);
		if (isdir)
			snprintf(line, sizeof line, "<a href=\"file://%s/\">%s/</a>\n", ep, et);
		else
			snprintf(line, sizeof line, "<a href=\"file://%s\">%s</a>  %ld\n",
				ep, et, size);
		if (cb->body && cb->body(cb->ctx, (const unsigned char *)line, strlen(line)) < 0)
			break;
		res->body_bytes += (long)strlen(line);
	}
	if (cb->body)
		cb->body(cb->ctx, (const unsigned char *)"</pre>", 6);
	for (i = 0; i < nn; i++)
		free(names[i]);
	free(names);
	return 0;
}
#endif

static int file_fetch(const struct url *u, const struct fetch_cb *cb,
	struct fetch_result *res)
{
	static unsigned char buf[4096];
	static char path[URL_MAX];
	const char *p = u->path, *dot;
	const char *ctype = "text/plain";
	FILE *f;
	size_t n = 0, got;

	for (; *p && n < sizeof path - 1; p++) {
		if (*p == '%' && isxdigit((unsigned char)p[1]) && isxdigit((unsigned char)p[2])) {
			char hx[3];

			hx[0] = p[1];
			hx[1] = p[2];
			hx[2] = '\0';
			path[n++] = (char)strtol(hx, 0, 16);
			p += 2;
		} else
			path[n++] = *p;
	}
	path[n] = '\0';
#if defined _WIN32 || defined MANX_TOS
	/* file:///C:/dir/file: the path is C:/dir/file */
	if (path[0] == '/' && isalpha((unsigned char)path[1]) && path[2] == ':')
		memmove(path, path + 1, n--);
#endif
#ifndef MANX_HELIOS
	{
		struct stat st;

		if (path[0] == '\0')
			strcpy(path, "/");
		if (stat(path, &st) == 0 && S_ISDIR(st.st_mode))
			return dir_listing(path, cb, res);
	}
#endif
	if ((f = fopen(path, "rb")) == NULL)
		return fail(res, "can't open the file");
	dot = strrchr(path, '.');
	/* (in capitals too: on TOS all names are) */
	if (dot && (same_word(dot, ".html") || same_word(dot, ".htm")))
		ctype = "text/html";
	else if (dot && strcmp(dot, ".gif") == 0)
		ctype = "image/gif";
	else if (dot && strcmp(dot, ".png") == 0)
		ctype = "image/png";
	else if (dot && (strcmp(dot, ".jpg") == 0 || strcmp(dot, ".jpeg") == 0))
		ctype = "image/jpeg";
	else if (dot && strcmp(dot, ".webp") == 0)
		ctype = "image/webp";
	else if (dot && strcmp(dot, ".svg") == 0)
		ctype = "image/svg+xml";
	res->status = 200;
	snprintf(res->content_type, sizeof res->content_type, "%s", ctype);
	if (cb->head) {
		char url[URL_MAX];

		url_format(u, url, sizeof url, 0);
		cb->head(cb->ctx, 200, ctype, "", url);
	}
	while ((got = fread(buf, 1, sizeof buf, f)) > 0) {
		res->body_bytes += (long)got;
		if (cb->body && cb->body(cb->ctx, buf, got) < 0)
			break;
	}
	fclose(f);
	return 0;
}

/* --------------------------------------------------------------------- */

int fetch(const char *url, const char *method, const struct fetch_cb *cb,
	struct fetch_result *res)
{
	return fetch_ex(url, method, NULL, cb, res);
}

int fetch_ex(const char *url, const char *method, const struct fetch_opts *opts,
	const struct fetch_cb *cb, struct fetch_result *res)
{
	static struct url u;
	static const struct fetch_cb none;
	int rc;

	if (cb == NULL)
		cb = &none;
	memset(res, 0, sizeof *res);
	if (url_parse(url, &u) != URL_OK || u.scheme[0] == '\0')
		return fail(res, "not a valid URL");
	if (strcmp(u.scheme, "http") == 0 || strcmp(u.scheme, "https") == 0) {
		if (u.host[0] == '\0')
			return fail(res, "URL without a host");
		if (blocked(&u, res))
			return -1;
		rc = http_fetch(&u, method, opts, cb, res);
	} else if (strcmp(u.scheme, "gopher") == 0) {
		if (u.host[0] == '\0')
			return fail(res, "URL without a host");
		if (blocked(&u, res))
			return -1;
		rc = gopher_fetch(&u, cb, res);
	} else if (strcmp(u.scheme, "file") == 0)
		rc = file_fetch(&u, cb, res);
	else
		return fail(res, "unsupported URL scheme");
	url_format(&u, res->url, sizeof res->url, 1);
	return rc;
}
