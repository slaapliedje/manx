/*
 * ws.h - WebSocket (RFC 6455), the client's side, for pages' scripts: the
 * upgrade on a connection of conn.h's (plain or TLS), frames masked out
 * and read in, pings answered, the close exchanged. No extensions are
 * asked for (so nothing is compressed), no subprotocol unless the script
 * names one. Reading never waits: ws_recv gives what has come, if a whole
 * message has, and the browser asks again between keys.
 */
#ifndef MANX_WS_H
#define MANX_WS_H

#include <stddef.h>
#include "url.h"

struct ws;

#ifdef MANX_BIG
#define WS_MSG_MAX	(1024UL * 1024)	/* a message, at most */
#else
#define WS_MSG_MAX	(128UL * 1024)
#endif

/* where the masks' random bytes come from (none set: a poor generator) */
void ws_set_random(void (*fn)(void *ctx, unsigned char *b, size_t n), void *ctx);

/*
 * Open u (ws: or wss:), saying the page is from origin, with cookies
 * (NULL: none) and subprotocols (comma-separated, NULL: none); referer
 * is sent as the Referer. NULL on failure, with why in err.
 */
struct ws *ws_open(const struct url *u, const char *origin, const char *cookies,
	const char *protocols, const char *referer, char *err, size_t errlen);

/* the subprotocol the server chose ("": none) */
const char *ws_protocol(const struct ws *w);

/* Is there anything to read, or has the other side gone? */
int ws_readable(struct ws *w);

/*
 * The next whole message: 1 with *binary, *data (kept until the next call,
 * NUL-terminated beyond its *n bytes), 0 none yet, -1 closed (ws_code and
 * ws_reason say how; nothing more comes).
 */
int ws_recv(struct ws *w, int *binary, const unsigned char **data, size_t *n);
int ws_code(const struct ws *w);		/* 1006 when it just broke */
const char *ws_reason(const struct ws *w);

/* Send a message: 0, or -1 (it is closed then). */
int ws_send(struct ws *w, int binary, const void *data, size_t n);

/* Say close (code 0: none given) and let the connection go. */
void ws_close(struct ws *w, int code, const char *reason);

/* Let it go without a word (the page is gone). */
void ws_free(struct ws *w);

/* --- the pieces, for tests ------------------------------------------------ */

/* Sec-WebSocket-Accept for key, into out (29 bytes) */
void ws_accept_key(const char *key, char *out);

/* A frame's header and masked payload into out (n + 14 bytes at most):
 * its length. mask: 4 bytes (NULL: unmasked, as a server's). */
size_t ws_frame(unsigned char *out, int fin, int op, const unsigned char *mask,
	const unsigned char *data, size_t n);

/* The frame at the start of b (n bytes): its whole length, 0 if not all of
 * it is there yet, -1 if it is no frame; *fin, *op, *masked, *hdr (where
 * the payload starts) and *len (its length) told. */
long ws_parse(const unsigned char *b, size_t n, int *fin, int *op, int *masked,
	size_t *hdr, size_t *len);

#endif /* MANX_WS_H */
