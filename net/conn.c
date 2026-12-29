/*
 * conn.c - see conn.h.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "os.h"
#include "sock.h"
#include "dns.h"
#include "tcp.h"
#include "conn.h"

#define POOL_MAX	3		/* idle connections kept */
#define IDLE_MAX_MS	60000		/* servers drop idle ones long before */
#define READ_TIMEOUT_MS	30000
/* servers drop a quiet connection after ~10-15 s: after a validation this
 * long, reconnect (resuming the session just stored) before using it */
#define STALE_AFTER_MS	8000

static struct conn *s_pool[POOL_MAX];

static void conn_free(struct conn *c)
{
	if (c->is_tls && c->tls) {
		tls_close(c->tls);
		xfree(c->tls);
	}
	if (c->fd >= 0)
		tcp_close(c->fd);
	xfree(c);
}

/* an idle connection the server hasn't closed (nothing to read on it) */
static int still_alive(struct conn *c)
{
	struct pollfd pfd;

	if (os_msec() - c->idle_since > IDLE_MAX_MS)
		return 0;
	pfd.fd = c->fd;
	pfd.events = POLLIN;
	pfd.revents = 0;
	return sock_poll(&pfd, 1, 0) == 0;
}

static struct conn *from_pool(const char *host, unsigned port, int is_tls)
{
	int i;

	for (i = 0; i < POOL_MAX; i++) {
		struct conn *c = s_pool[i];

		if (c == NULL)
			continue;
		if (!still_alive(c)) {
			s_pool[i] = NULL;
			conn_free(c);
			continue;
		}
		if (c->port == port && c->is_tls == is_tls
			&& strcmp(c->host, host) == 0) {
			s_pool[i] = NULL;
			c->in_pool = 0;
			c->reused = 1;
			return c;
		}
	}
	return NULL;
}

/* --- the proxy ---------------------------------------------------------- */

static char s_proxy_host[256];
static unsigned s_proxy_port;
static char s_proxy_name[272];
static char s_no_proxy[1024];

/* n characters the same, case aside */
static int eqi(const char *a, const char *b, size_t n)
{
	while (n--) {
		unsigned char x = (unsigned char)*a++, y = (unsigned char)*b++;

		if (x >= 'A' && x <= 'Z')
			x += 'a' - 'A';
		if (y >= 'A' && y <= 'Z')
			y += 'a' - 'A';
		if (x != y)
			return 0;
	}
	return 1;
}

int conn_set_proxy(const char *spec, const char *no_proxy)
{
	const char *p, *colon, *d, *e;
	size_t n;
	unsigned long port = 0;

	s_proxy_host[0] = '\0';
	s_proxy_name[0] = '\0';
	s_proxy_port = 0;
	snprintf(s_no_proxy, sizeof s_no_proxy, "%s", no_proxy ? no_proxy : "");
	if (spec == NULL || *spec == '\0')
		return 0;
	p = spec;
	if (strncmp(p, "http://", 7) == 0)
		p += 7;
	else if (strstr(p, "://") != NULL)
		return -1;		/* (a proxy over TLS, SOCKS: not these) */
	n = strcspn(p, "/");
	if (memchr(p, '@', n) != NULL)
		return -1;		/* (no proxy passwords) */
	colon = memchr(p, ':', n);
	if (colon == NULL || colon == p
		|| (size_t)(colon - p) >= sizeof s_proxy_host)
		return -1;
	d = colon + 1;
	e = p + n;
	if (d == e)
		return -1;
	for (; d < e; d++) {
		if (*d < '0' || *d > '9')
			return -1;
		port = port * 10 + (unsigned long)(*d - '0');
		if (port > 65535)
			return -1;
	}
	if (port == 0)
		return -1;
	memcpy(s_proxy_host, p, (size_t)(colon - p));
	s_proxy_host[colon - p] = '\0';
	s_proxy_port = (unsigned)port;
	snprintf(s_proxy_name, sizeof s_proxy_name, "%s:%u", s_proxy_host,
		s_proxy_port);
	return 0;
}

/* is host (a name or an address) among no_proxy's? */
static int no_proxy_has(const char *host)
{
	const char *s = s_no_proxy;
	size_t hl = strlen(host);

	for (;;) {
		const char *pat;
		size_t n, pl;

		while (*s == ',' || *s == ' ' || *s == '\t')
			s++;
		if (*s == '\0')
			return 0;
		n = strcspn(s, ", \t");
		pat = s;
		pl = n;
		if (pl == 1 && *pat == '*')
			return 1;
		if (pl > 0 && *pat == '.') {
			pat++;
			pl--;
		}
		if (pl > 0 && pl <= hl && eqi(host + hl - pl, pat, pl)
			&& (pl == hl || host[hl - pl - 1] == '.'))
			return 1;
		s += n;
	}
}

const char *conn_proxy_for(const char *host)
{
	if (s_proxy_host[0] == '\0' || no_proxy_has(host))
		return NULL;
	return s_proxy_name;
}

/* through the proxy: a tunnel to c's host and port (CONNECT) */
static int tunnel_open(struct conn *c, char *err, size_t errlen)
{
	char req[600], resp[2048], *end, *sp;
	size_t n = 0;
	int len, code;

	len = snprintf(req, sizeof req,
		"CONNECT %s:%u HTTP/1.1\r\nHost: %s:%u\r\n\r\n",
		c->host, c->port, c->host, c->port);
	if (tcp_write_all(c->fd, req, (size_t)len) < 0) {
		snprintf(err, errlen, "proxy %s: sending CONNECT failed",
			s_proxy_name);
		return -1;
	}
	for (;;) {
		int r;

		if (n >= sizeof resp - 1) {
			snprintf(err, errlen, "proxy %s: too long an answer to CONNECT",
				s_proxy_name);
			return -1;
		}
		r = tcp_read(c->fd, resp + n, sizeof resp - 1 - n, READ_TIMEOUT_MS);
		if (r <= 0) {
			snprintf(err, errlen, "proxy %s: no answer to CONNECT",
				s_proxy_name);
			return -1;
		}
		n += (size_t)r;
		resp[n] = '\0';
		if ((end = strstr(resp, "\r\n\r\n")) != NULL) {
			end += 4;
			break;
		}
		if ((end = strstr(resp, "\n\n")) != NULL) {
			end += 2;
			break;
		}
	}
	sp = strchr(resp, ' ');
	if (strncmp(resp, "HTTP/", 5) != 0 || sp == NULL
		|| sp > resp + strcspn(resp, "\r\n")) {
		snprintf(err, errlen, "proxy %s: not an HTTP answer to CONNECT",
			s_proxy_name);
		return -1;
	}
	code = atoi(sp + 1);
	if (code != 200) {
		snprintf(err, errlen, "proxy %s: %.*s (for %s:%u)", s_proxy_name,
			(int)strcspn(resp, "\r\n"), resp, c->host, c->port);
		return -1;
	}
	/* whatever follows the headers is the other end's already */
	if (end < resp + n)
		conn_unread(c, end, (size_t)(resp + n - end));
	return 0;
}

/* the TCP connection: to the host, or to the proxy (and through it, when
 * a tunnel is wanted) */
static int hop_open(struct conn *c, const unsigned char ip[4], char *err,
	size_t errlen)
{
	unsigned long t0 = os_msec();
	unsigned port = c->via_proxy ? s_proxy_port : c->port;

	c->pend_len = 0;
	c->fd = tcp_connect(ip, port);
	c->t_connect = os_msec() - t0;
	if (c->fd < 0) {
		snprintf(err, errlen, "can't connect to %s:%u",
			c->via_proxy ? s_proxy_host : c->host, port);
		return -1;
	}
	if (c->via_proxy && !c->forward && tunnel_open(c, err, errlen) < 0) {
		tcp_close(c->fd);
		c->fd = -1;
		return -1;
	}
	return 0;
}

struct conn *conn_open(const char *host, unsigned port, int is_tls,
	int early, char *err, size_t errlen)
{
	return conn_open_ex(host, port, is_tls, early, 0, err, errlen);
}

struct conn *conn_open_ex(const char *host, unsigned port, int is_tls,
	int early, int flags, char *err, size_t errlen)
{
	struct conn *c;
	unsigned char ip[4];
	unsigned long t0;
	int rc, profile;
	unsigned tried = 0;
	const char *hop;

	if ((c = from_pool(host, port, is_tls)) != NULL)
		return c;
	if (strlen(host) >= sizeof c->host) {
		snprintf(err, errlen, "host name too long");
		return NULL;
	}
	c = xmalloc(sizeof *c);
	if (c == NULL) {
		snprintf(err, errlen, "out of memory");
		return NULL;
	}
	memset(c, 0, sizeof *c);
	c->fd = -1;
	strcpy(c->host, host);
	c->port = port;
	c->is_tls = is_tls;
	c->via_proxy = conn_proxy_for(host) != NULL;
	c->forward = c->via_proxy && !is_tls && (flags & CONN_FORWARD) != 0;
	hop = c->via_proxy ? s_proxy_host : host;

	t0 = os_msec();
	rc = dns_resolve(hop, ip);
	c->t_dns = os_msec() - t0;
	if (rc != DNS_OK) {
		snprintf(err, errlen, "%s: %s", hop, dns_strerror(rc));
		conn_free(c);
		return NULL;
	}
	if (hop_open(c, ip, err, errlen) < 0) {
		conn_free(c);
		return NULL;
	}
	if (!is_tls)
		return c;

	c->tls = xmalloc(sizeof *c->tls);
	if (c->tls == NULL) {
		snprintf(err, errlen, "out of memory for TLS");
		conn_free(c);
		return NULL;
	}
	/* climb the ladder of offers from where this host last worked */
	profile = tls_host_profile(host);
	for (;;) {
		int next;

		rc = tls_connect(c->tls, c->fd, host, port, profile, early);
		if (rc == 0 || (next = tls_next_profile(profile, rc, &tried)) < 0)
			break;
		profile = next;
		tcp_close(c->fd);
		if (hop_open(c, ip, err, errlen) < 0) {
			conn_free(c);
			return NULL;
		}
	}
	if (rc == 0)
		tls_host_set_profile(host, profile);
	if (rc != 0) {
		snprintf(err, errlen, "%s: %s", host, tls_strerror(rc));
		conn_free(c);
		return NULL;
	}
	if (!early && c->tls->info.t_verify > STALE_AFTER_MS) {
		/* the server has most likely given up on us meanwhile; now the
		 * session is stored, the leaf known and the intermediates
		 * learned, so a second handshake is cheap */
		struct tls_info first = c->tls->info;

		tls_close(c->tls);
		tcp_close(c->fd);
		if (hop_open(c, ip, err, errlen) < 0) {
			conn_free(c);
			return NULL;
		}
		rc = tls_connect(c->tls, c->fd, host, port, first.profile, 0);
		if (rc != 0) {
			snprintf(err, errlen, "%s: %s (reconnecting)", host,
				tls_strerror(rc));
			conn_free(c);
			return NULL;
		}
		/* report the whole cost */
		c->tls->info.t_verify += first.t_verify;
		c->tls->info.t_handshake += first.t_handshake;
		c->tls->info.learned = first.learned;
		c->reconnected = 1;
	}
	return c;
}

const char *conn_error(struct conn *c)
{
	if (c->is_tls && c->tls->verify_err)
		return tls_strerror(c->tls->verify_err);
	return NULL;
}

int conn_read(struct conn *c, void *buf, size_t len)
{
	if (c->pend_len > 0) {
		size_t n = len < c->pend_len ? len : c->pend_len;

		memcpy(buf, c->pend, n);
		memmove(c->pend, c->pend + n, c->pend_len - n);
		c->pend_len -= n;
		return (int)n;
	}
	if (c->is_tls)
		return tls_read(c->tls, buf, len);
	return tcp_read(c->fd, buf, len, READ_TIMEOUT_MS);
}

int conn_readable(struct conn *c)
{
	struct pollfd pfd;

	if (c->pend_len > 0 || (c->is_tls && tls_pending(c->tls)))
		return 1;
	pfd.fd = c->fd;
	pfd.events = POLLIN;
	pfd.revents = 0;
	return sock_poll(&pfd, 1, 0) != 0;
}

void conn_unread(struct conn *c, const void *buf, size_t len)
{
	if (len > sizeof c->pend - c->pend_len)
		len = sizeof c->pend - c->pend_len;
	memmove(c->pend + len, c->pend, c->pend_len);
	memcpy(c->pend, buf, len);
	c->pend_len += len;
}

int conn_write(struct conn *c, const void *buf, size_t len)
{
	if (c->is_tls)
		return tls_write(c->tls, buf, len);
	return tcp_write_all(c->fd, buf, len);
}

void conn_release(struct conn *c, int reusable)
{
	int i, oldest = 0;

	if (c == NULL)
		return;
	if (!reusable || c->pend_len > 0) {
		conn_free(c);
		return;
	}
	c->idle_since = os_msec();
	c->in_pool = 1;
	for (i = 0; i < POOL_MAX; i++) {
		if (s_pool[i] == NULL) {
			s_pool[i] = c;
			return;
		}
		if (s_pool[i]->idle_since < s_pool[oldest]->idle_since)
			oldest = i;
	}
	conn_free(s_pool[oldest]);
	s_pool[oldest] = c;
}

void conn_close_all(void)
{
	int i;

	for (i = 0; i < POOL_MAX; i++)
		if (s_pool[i]) {
			conn_free(s_pool[i]);
			s_pool[i] = NULL;
		}
}
