/*
 * tls13.h - TLS 1.3 (RFC 8446), the client's side: BearSSL has TLS 1.2 at
 * most, but all it takes to make 1.3 (the curves, hashes, ciphers). tls.c
 * has the connections; this has the handshake and the records.
 *
 * As with 1.2, what the server signed is recorded and checked by
 * xdefer_verify() when the handshake is over: nothing may be taken from the
 * server before that returns 0.
 *
 * Left out: resuming a session, early data, client certificates (none is
 * sent when one is asked for).
 */
#ifndef MANX_TLS13_H
#define MANX_TLS13_H

#include <stddef.h>
#include "bearssl.h"
#include "xdefer.h"

/* (no 64-bit integers, no SHA-384: no TLS 1.3) */
#if !BR_NO_U64
#define MANX_TLS13 1
#endif

/* one direction's keys */
struct t13_keys {
	unsigned char secret[48], key[32], iv[12];
	unsigned long seq_hi, seq_lo;	/* the record's number, 32 bits each */
	br_aes_gen_ctr_keys aes;
	br_gcm_context gcm;
};

struct tls13 {
	/* set by the caller before tls13_handshake: */
	const br_ssl_engine_context *eng;	/* its ciphers */
	const br_ec_impl *ec;		/* the curves */
	struct xdefer *xd;		/* installed: what is recorded, where */
	int (*rd)(void *ctx, unsigned char *buf, size_t len);	/* >0, or -1 */
	int (*wr)(void *ctx, const unsigned char *buf, size_t len);
	void *io;
	unsigned char *buf;		/* BR_SSL_BUFSIZE_BIDI bytes: records in,
					 * then records out */

	unsigned suite;
	int err;			/* BR_ERR_*, TLS_ERR_*: it is over */
	/* its own */
	const br_hash_class *hash;
	size_t hlen, klen;
	int chacha, enc_in, enc_out, eof, done;
	struct t13_keys in, out;
	size_t rec_off, rec_len;	/* what is left of the record's content */
	int rec_type;
	unsigned char *hs;		/* the handshake message being read */
	size_t hs_len, hs_cap;
	br_sha256_context h256;		/* the transcript, by either hash */
	br_sha384_context h384;
};

/* The handshake with host: 0, or an error; TLS_ERR_OLD when the server has
 * only older versions. seed: 32 random bytes. */
int tls13_handshake(struct tls13 *t, const char *host, const unsigned char seed[32]);

int tls13_read(struct tls13 *t, void *buf, size_t len);		/* >0, 0 eof, -1 */
int tls13_write(struct tls13 *t, const void *buf, size_t len);	/* 0 / -1 */
void tls13_close(struct tls13 *t);	/* says so to the server; lets go */

/* RSASSA-PSS (the salt as long as the hash) by mgf1 with the same hash: is em
 * (n bytes: the signature, to the key's power) that of the hash hv, for a
 * key nbits long? */
int tls13_pss_ok(const unsigned char *em, size_t n, unsigned nbits,
	const br_hash_class *hash, const unsigned char *hv);

#endif /* MANX_TLS13_H */
