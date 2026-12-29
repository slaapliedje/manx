/*
 * ws.c - WebSocket (RFC 6455), the client's side. See ws.h.
 *
 * The connection is conn.h's, so a wss: socket has the same TLS and
 * validation as a page, and a ws: one the same TCP. Nothing here waits
 * for the server but the handshake: ws_recv reads only what has come
 * (conn_readable), so the browser can ask between keys.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "os.h"
#include "url.h"
#include "conn.h"
#include "http.h"
#include "fetch.h"
#include "ws.h"

#define IN_CHUNK	16384		/* read this much at a time */
#define CLOSE_WAIT_MS	2000		/* for the server's close after ours */

enum { OP_CONT = 0, OP_TEXT = 1, OP_BINARY = 2, OP_CLOSE = 8, OP_PING = 9, OP_PONG = 10 };

struct ws {
	struct conn *c;
	char protocol[64];
	unsigned char *in;		/* bytes read, frames not yet taken */
	size_t in_n, in_cap;
	unsigned char *msg;		/* a message being put together */
	size_t msg_n, msg_cap;
	int msg_op;			/* OP_TEXT/OP_BINARY, 0 none */
	unsigned char *out;		/* the message last given */
	size_t out_n;
	int closed, code;
	char reason[124];
	int close_sent;
	unsigned long close_at;
};

static void (*s_random)(void *ctx, unsigned char *b, size_t n);
static void *s_random_ctx;

void ws_set_random(void (*fn)(void *ctx, unsigned char *b, size_t n), void *ctx)
{
	s_random = fn;
	s_random_ctx = ctx;
}

static void random_bytes(unsigned char *b, size_t n)
{
	static unsigned long x;
	size_t i;

	if (s_random) {
		s_random(s_random_ctx, b, n);
		return;
	}
	if (x == 0)
		x = (unsigned long)time(NULL) ^ os_msec() ^ 0x9e3779b9UL;
	for (i = 0; i < n; i++) {
		x = x * 1103515245UL + 12345UL;
		b[i] = (unsigned char)(x >> 16);
	}
}

/* --- the pieces -------------------------------------------------------------------- */

static void base64(const unsigned char *in, size_t n, char *out)
{
	static const char t[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	size_t i;
	char *o = out;

	for (i = 0; i + 2 < n; i += 3) {
		*o++ = t[in[i] >> 2];
		*o++ = t[(in[i] & 3) << 4 | in[i + 1] >> 4];
		*o++ = t[(in[i + 1] & 15) << 2 | in[i + 2] >> 6];
		*o++ = t[in[i + 2] & 63];
	}
	if (i < n) {
		*o++ = t[in[i] >> 2];
		if (i + 1 < n) {
			*o++ = t[(in[i] & 3) << 4 | in[i + 1] >> 4];
			*o++ = t[(in[i + 1] & 15) << 2];
		} else {
			*o++ = t[(in[i] & 3) << 4];
			*o++ = '=';
		}
		*o++ = '=';
	}
	*o = '\0';
}

void ws_accept_key(const char *key, char *out)
{
	static const char guid[] = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
	br_sha1_context h;
	unsigned char d[20];

	br_sha1_init(&h);
	br_sha1_update(&h, key, strlen(key));
	br_sha1_update(&h, guid, sizeof guid - 1);
	br_sha1_out(&h, d);
	base64(d, sizeof d, out);
}

size_t ws_frame(unsigned char *out, int fin, int op, const unsigned char *mask,
	const unsigned char *data, size_t n)
{
	size_t o = 0, i;

	out[o++] = (unsigned char)((fin ? 0x80 : 0) | (op & 15));
	if (n < 126)
		out[o++] = (unsigned char)((mask ? 0x80 : 0) | n);
	else if (n < 65536) {
		out[o++] = (unsigned char)((mask ? 0x80 : 0) | 126);
		out[o++] = (unsigned char)(n >> 8);
		out[o++] = (unsigned char)n;
	} else {
		out[o++] = (unsigned char)((mask ? 0x80 : 0) | 127);
		for (i = 0; i < 4; i++)
			out[o++] = 0;
		out[o++] = (unsigned char)(n >> 24);
		out[o++] = (unsigned char)(n >> 16);
		out[o++] = (unsigned char)(n >> 8);
		out[o++] = (unsigned char)n;
	}
	if (mask) {
		memcpy(out + o, mask, 4);
		o += 4;
		for (i = 0; i < n; i++)
			out[o + i] = data[i] ^ mask[i & 3];
	} else if (n > 0)
		memcpy(out + o, data, n);
	return o + n;
}

long ws_parse(const unsigned char *b, size_t n, int *fin, int *op, int *masked,
	size_t *hdr, size_t *len)
{
	size_t h = 2, l;

	if (n < 2)
		return 0;
	if (b[0] & 0x70)		/* an extension's bits: none was agreed */
		return -1;
	*fin = (b[0] & 0x80) != 0;
	*op = b[0] & 15;
	*masked = (b[1] & 0x80) != 0;
	l = b[1] & 0x7f;
	if (*op >= 8 && (!*fin || l > 125))
		return -1;	/* a control frame: whole, and small */
	if ((*op > 2 && *op < 8) || *op > 10)
		return -1;
	if (l == 126) {
		if (n < 4)
			return 0;
		l = (size_t)b[2] << 8 | b[3];
		h = 4;
	} else if (l == 127) {
		if (n < 10)
			return 0;
		if (b[2] || b[3] || b[4] || b[5] || (b[6] & 0x80))
			return -1;	/* over 2 GB: not for us */
		l = (size_t)b[6] << 24 | (size_t)b[7] << 16 | (size_t)b[8] << 8 | b[9];
		h = 10;
	}
	if (*masked)
		h += 4;
	*hdr = h;
	*len = l;
	if (n < h)
		return 0;
	if (l > WS_MSG_MAX + 14)
		return (long)(h + l);	/* (told: the caller refuses it) */
	if (n < h + l)
		return 0;
	return (long)(h + l);
}

/* --- the handshake ----------------------------------------------------------------- */

static int ci_has(const char *list, const char *word)
{
	size_t n = strlen(word);

	for (; *list; list++) {
		size_t i;

		for (i = 0; i < n; i++) {
			int a = list[i], b = word[i];

			if (a >= 'A' && a <= 'Z')
				a += 32;
			if (b >= 'A' && b <= 'Z')
				b += 32;
			if (a != b)
				break;
		}
		if (i == n && (list[n] == '\0' || list[n] == ',' || list[n] == ' '
			|| list[n] == ';' || list[n] == '\r'))
			return 1;
	}
	return 0;
}

/* header name's value in head (a line each), trimmed, or NULL */
static const char *header(const char *head, const char *name, char *buf, size_t n)
{
	size_t k = strlen(name);
	const char *p = head;

	while ((p = strchr(p, '\n')) != NULL) {
		const char *e;
		size_t i;

		p++;
		for (i = 0; i < k; i++) {
			int a = p[i], b = name[i];

			if (a >= 'A' && a <= 'Z')
				a += 32;
			if (b >= 'A' && b <= 'Z')
				b += 32;
			if (a != b)
				break;
		}
		if (i < k || p[k] != ':')
			continue;
		p += k + 1;
		while (*p == ' ' || *p == '\t')
			p++;
		e = strpbrk(p, "\r\n");
		if (e == NULL)
			e = p + strlen(p);
		while (e > p && (e[-1] == ' ' || e[-1] == '\t'))
			e--;
		if ((size_t)(e - p) >= n)
			return NULL;
		memcpy(buf, p, (size_t)(e - p));
		buf[e - p] = '\0';
		return buf;
	}
	return NULL;
}

static int send_bytes(struct ws *w, const unsigned char *b, size_t n)
{
	if (w->closed || conn_write(w->c, b, n) < 0) {
		if (!w->closed) {
			w->closed = 1;
			w->code = 1006;
			snprintf(w->reason, sizeof w->reason, "the connection broke");
		}
		return -1;
	}
	return 0;
}

static int send_frame(struct ws *w, int op, const unsigned char *data, size_t n)
{
	unsigned char mask[4], head[14], *b;
	size_t k;
	int r;

	random_bytes(mask, sizeof mask);
	if ((b = malloc(n + sizeof head)) == NULL)
		return -1;
	k = ws_frame(b, 1, op, mask, data, n);
	r = send_bytes(w, b, k);
	free(b);
	return r;
}

struct ws *ws_open(const struct url *u, const char *origin, const char *cookies,
	const char *protocols, const char *referer, char *err, size_t errlen)
{
	struct ws *w;
	unsigned char nonce[16], *more;
	char key[32], accept[32], want[32], head[8192], val[300], hostport[300], *end;
	unsigned port;
	int is_tls, n;
	size_t hn = 0;

	is_tls = strcmp(u->scheme, "wss") == 0;
	if (!is_tls && strcmp(u->scheme, "ws") != 0) {
		snprintf(err, errlen, "not a WebSocket URL");
		return NULL;
	}
	port = u->port >= 0 ? (unsigned)u->port : is_tls ? 443U : 80U;
	if ((w = calloc(1, sizeof *w)) == NULL) {
		snprintf(err, errlen, "no memory");
		return NULL;
	}
	if ((w->c = conn_open(u->host, port, is_tls, 0, err, errlen)) == NULL) {
		free(w);
		return NULL;
	}
	random_bytes(nonce, sizeof nonce);
	base64(nonce, sizeof nonce, key);
	ws_accept_key(key, want);
	if (port == (is_tls ? 443U : 80U))
		snprintf(hostport, sizeof hostport, "%s", u->host);
	else
		snprintf(hostport, sizeof hostport, "%s:%u", u->host, port);
	n = snprintf(head, sizeof head,
		"GET %s%s%s HTTP/1.1\r\n"
		"Host: %s\r\n"
		"Upgrade: websocket\r\n"
		"Connection: Upgrade\r\n"
		"Sec-WebSocket-Key: %s\r\n"
		"Sec-WebSocket-Version: 13\r\n"
		"Origin: %s\r\n"
		"User-Agent: %s\r\n%s",
		u->path[0] ? u->path : "/", u->has_query ? "?" : "", u->has_query ? u->query : "",
		hostport, key, origin, fetch_user_agent(u->host), http_gpc ? "Sec-GPC: 1\r\n" : "");
	if (n < 0 || (size_t)n >= sizeof head - 1200) {
		snprintf(err, errlen, "too long a URL");
		goto fail;
	}
	if (protocols && *protocols)
		n += snprintf(head + n, sizeof head - (size_t)n, "Sec-WebSocket-Protocol: %.200s\r\n",
			protocols);
	if (cookies && *cookies)
		n += snprintf(head + n, sizeof head - (size_t)n, "Cookie: %.4000s\r\n", cookies);
	if (referer && *referer)
		n += snprintf(head + n, sizeof head - (size_t)n, "Referer: %.500s\r\n", referer);
	if ((size_t)n >= sizeof head - 3) {
		snprintf(err, errlen, "too long a request");
		goto fail;
	}
	strcpy(head + n, "\r\n");
	n += 2;
	if (conn_write(w->c, head, (size_t)n) < 0) {
		snprintf(err, errlen, "the request couldn't be sent");
		goto fail;
	}
	/* the answer's head, and whatever frames came behind it */
	for (;;) {
		int r;

		if (hn >= sizeof head - 1) {
			snprintf(err, errlen, "too long an answer");
			goto fail;
		}
		r = conn_read(w->c, head + hn, sizeof head - 1 - hn);
		if (r <= 0) {
			snprintf(err, errlen, r == 0 ? "the server hung up" : "no answer");
			goto fail;
		}
		hn += (size_t)r;
		head[hn] = '\0';
		if ((end = strstr(head, "\r\n\r\n")) != NULL)
			break;
		if (memchr(head, '\0', hn) != NULL) {
			snprintf(err, errlen, "not an HTTP answer");
			goto fail;
		}
	}
	end += 4;
	if (strncmp(head, "HTTP/1.1 101", 12) != 0 && strncmp(head, "HTTP/1.0 101", 12) != 0) {
		snprintf(err, errlen, "the server said %.3s instead of 101", strlen(head) > 12 ? head + 9 : "???");
		goto fail;
	}
	if (header(head, "Upgrade", val, sizeof val) == NULL || !ci_has(val, "websocket")) {
		snprintf(err, errlen, "the server didn't upgrade");
		goto fail;
	}
	if (header(head, "Connection", val, sizeof val) == NULL || !ci_has(val, "upgrade")) {
		snprintf(err, errlen, "the server didn't upgrade");
		goto fail;
	}
	if (header(head, "Sec-WebSocket-Accept", accept, sizeof accept) == NULL
		|| strcmp(accept, want) != 0) {
		snprintf(err, errlen, "the server's accept key is wrong");
		goto fail;
	}
	if (header(head, "Sec-WebSocket-Extensions", val, sizeof val) != NULL && val[0]) {
		snprintf(err, errlen, "the server insists on an extension");
		goto fail;
	}
	if (header(head, "Sec-WebSocket-Protocol", val, sizeof val) != NULL) {
		if (protocols == NULL || !ci_has(protocols, val)) {
			snprintf(err, errlen, "the server chose a subprotocol that wasn't offered");
			goto fail;
		}
		snprintf(w->protocol, sizeof w->protocol, "%.63s", val);
	}
	more = (unsigned char *)end;
	if (hn > (size_t)(end - head)) {
		w->in_n = hn - (size_t)(end - head);
		w->in_cap = w->in_n + IN_CHUNK;
		if ((w->in = malloc(w->in_cap)) == NULL)
			goto fail;
		memcpy(w->in, more, w->in_n);
	}
	return w;
fail:
	if (err[0] == '\0')
		snprintf(err, errlen, "no memory");
	conn_release(w->c, 0);
	free(w);
	return NULL;
}

const char *ws_protocol(const struct ws *w)
{
	return w->protocol;
}

/* --- reading ----------------------------------------------------------------------- */

static void shut(struct ws *w, int code, const char *reason)
{
	if (w->closed)
		return;
	w->closed = 1;
	w->code = code;
	snprintf(w->reason, sizeof w->reason, "%s", reason);
}

/* say close with code (0: none) and reason; once */
static void say_close(struct ws *w, int code, const char *reason)
{
	unsigned char b[125];
	size_t n = 0, r;

	if (w->close_sent || w->closed)
		return;
	w->close_sent = 1;
	w->close_at = os_msec();
	if (code) {
		b[n++] = (unsigned char)(code >> 8);
		b[n++] = (unsigned char)code;
		r = strlen(reason);
		if (r > 123)
			r = 123;
		memcpy(b + n, reason, r);
		n += r;
	}
	send_frame(w, OP_CLOSE, b, n);
}

/* a protocol error: say so and have done */
static void fail(struct ws *w, int code, const char *why)
{
	say_close(w, code, why);
	shut(w, code, why);
}

int ws_readable(struct ws *w)
{
	return w->closed || w->in_n > 0 || conn_readable(w->c);
}

/* one frame off the front of in: 1 a message is whole (in out, its kind in
 * msg_op), 0 go on, 2 not all of the frame is here yet, -1 it is over */
static int take(struct ws *w)
{
	int fin, op, masked;
	size_t hdr, len, total, i;
	long r;
	unsigned char *p;

	r = ws_parse(w->in, w->in_n, &fin, &op, &masked, &hdr, &len);
	if (r < 0) {
		fail(w, 1002, "a bad frame");
		return -1;
	}
	if (r == 0)
		return 2;
	if (len > WS_MSG_MAX || (op == OP_CONT && w->msg_n + len > WS_MSG_MAX)) {
		fail(w, 1009, "too large a message");
		return -1;
	}
	total = (size_t)r;
	p = w->in + hdr;
	if (masked)	/* (a server mustn't, but is read anyway) */
		for (i = 0; i < len; i++)
			p[i] ^= w->in[hdr - 4 + (i & 3)];
	switch (op) {
	case OP_CLOSE: {
		int code = 1005;
		char reason[124];
		size_t k = 0;

		if (len >= 2) {
			code = p[0] << 8 | p[1];
			k = len - 2 < sizeof reason - 1 ? len - 2 : sizeof reason - 1;
			memcpy(reason, p + 2, k);
		}
		reason[k] = '\0';
		if (!w->close_sent) {
			unsigned char echo[2];

			w->close_sent = 1;
			if (len >= 2) {
				echo[0] = p[0];
				echo[1] = p[1];
				send_frame(w, OP_CLOSE, echo, 2);
			} else
				send_frame(w, OP_CLOSE, NULL, 0);
		}
		shut(w, code, reason);
		return -1;
	}
	case OP_PING:
		send_frame(w, OP_PONG, p, len);
		break;
	case OP_PONG:
		break;
	case OP_TEXT:
	case OP_BINARY:
		if (w->msg_op != 0) {
			fail(w, 1002, "a message inside another");
			return -1;
		}
		w->msg_op = op;
		w->msg_n = 0;
		/* FALLTHROUGH */
	case OP_CONT:
		if (w->msg_op == 0) {
			fail(w, 1002, "a continuation of nothing");
			return -1;
		}
		if (w->msg_n + len + 1 > w->msg_cap) {
			size_t cap = w->msg_n + len + 1;
			unsigned char *m;

			if (cap < 2 * w->msg_cap)
				cap = 2 * w->msg_cap;
			if ((m = realloc(w->msg, cap)) == NULL) {
				fail(w, 1011, "no memory");
				return -1;
			}
			w->msg = m;
			w->msg_cap = cap;
		}
		memcpy(w->msg + w->msg_n, p, len);
		w->msg_n += len;
		break;
	}
	memmove(w->in, w->in + total, w->in_n - total);
	w->in_n -= total;
	if ((op == OP_CONT || op == OP_TEXT || op == OP_BINARY) && fin) {
		/* whole: give it */
		w->msg[w->msg_n] = '\0';
		free(w->out);
		w->out = w->msg;
		w->out_n = w->msg_n;
		w->msg = NULL;
		w->msg_cap = w->msg_n = 0;
		return 1;
	}
	return 0;
}

int ws_recv(struct ws *w, int *binary, const unsigned char **data, size_t *n)
{
	int r;

	for (;;) {
		if (w->closed)
			return -1;
		/* what is already in: a frame at a time */
		while (w->in_n > 0) {
			r = take(w);
			if (r < 0)
				return -1;
			if (r == 1) {
				*binary = w->msg_op == OP_BINARY;
				w->msg_op = 0;
				*data = w->out;
				*n = w->out_n;
				return 1;
			}
			if (r == 2)
				break;	/* (the rest is a part of a frame) */
		}
		if (w->close_sent && !w->closed && os_msec() - w->close_at > CLOSE_WAIT_MS) {
			shut(w, 1006, "the server never said close");
			return -1;
		}
		if (!conn_readable(w->c))
			return 0;
		if (w->in_n + IN_CHUNK + 1 > w->in_cap) {
			size_t cap = w->in_n + IN_CHUNK + 1;
			unsigned char *b;

			if (cap > WS_MSG_MAX + 14 + IN_CHUNK) {
				fail(w, 1009, "too large a frame");
				return -1;
			}
			if ((b = realloc(w->in, cap)) == NULL) {
				fail(w, 1011, "no memory");
				return -1;
			}
			w->in = b;
			w->in_cap = cap;
		}
		r = conn_read(w->c, w->in + w->in_n, IN_CHUNK);
		if (r <= 0) {
			if (w->close_sent)
				shut(w, w->code ? w->code : 1005, "");
			else
				shut(w, 1006, r == 0 ? "the server hung up" : "the connection broke");
			return -1;
		}
		w->in_n += (size_t)r;
	}
}

int ws_code(const struct ws *w)
{
	return w->code;
}

const char *ws_reason(const struct ws *w)
{
	return w->reason;
}

/* --- writing ----------------------------------------------------------------------- */

int ws_send(struct ws *w, int binary, const void *data, size_t n)
{
	if (w->closed || w->close_sent)
		return -1;
	return send_frame(w, binary ? OP_BINARY : OP_TEXT, data, n);
}

void ws_close(struct ws *w, int code, const char *reason)
{
	say_close(w, code, reason ? reason : "");
	if (code)
		w->code = code;	/* (ours, if the server never says) */
}

void ws_free(struct ws *w)
{
	if (w == NULL)
		return;
	conn_release(w->c, 0);
	free(w->in);
	free(w->msg);
	free(w->out);
	free(w);
}
