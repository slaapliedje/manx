/*
 * tls13.c - see tls13.h. Names are RFC 8446's.
 */
#include <string.h>
#include "os.h"
#include "tls.h"
#include "tls13.h"

#ifdef MANX_TLS13

#define REC_MAX		(16384 + 256)	/* a protected record's content */
#define HS_MAX		65536UL		/* a handshake message */
#define OUT_AT		BR_SSL_BUFSIZE_INPUT

enum { R_CCS = 20, R_ALERT = 21, R_HANDSHAKE = 22, R_DATA = 23 };
enum { H_CLIENT_HELLO = 1, H_SERVER_HELLO = 2, H_TICKET = 4, H_EXTENSIONS = 8,
	H_CERTIFICATE = 11, H_CERT_REQUEST = 13, H_CERT_VERIFY = 15, H_FINISHED = 20,
	H_KEY_UPDATE = 24, H_MESSAGE_HASH = 254 };
enum { X_SERVER_NAME = 0, X_GROUPS = 10, X_SIGALGS = 13, X_VERSIONS = 43, X_COOKIE = 44,
	X_KEY_SHARE = 51 };
enum { AL_CLOSE = 0, AL_UNEXPECTED = 10, AL_BAD_MAC = 20, AL_HANDSHAKE = 40,
	AL_ILLEGAL = 47, AL_DECODE = 50, AL_DECRYPT = 51, AL_VERSION = 70, AL_INTERNAL = 80 };

/* a HelloRetryRequest is a ServerHello with this for its random */
static const unsigned char hrr_random[32] = {
	0xCF, 0x21, 0xAD, 0x74, 0xE5, 0x9A, 0x61, 0x11, 0xBE, 0x1D, 0x8C, 0x02, 0x1E, 0x65,
	0xB8, 0x91, 0xC2, 0xA2, 0x11, 0x16, 0x7A, 0xBB, 0x8C, 0x5E, 0x07, 0x9E, 0x09, 0xE2,
	0xC8, 0xA8, 0x33, 0x9C
};

/* --- bytes ----------------------------------------------------------------- */

/* a message being read: past its end, bad */
struct rdr {
	const unsigned char *p, *e;
	int bad;
};

static unsigned long get(struct rdr *r, int n)
{
	unsigned long v = 0;

	if ((size_t)(r->e - r->p) < (size_t)n) {
		r->bad = 1;
		r->p = r->e;
		return 0;
	}
	while (n-- > 0)
		v = v << 8 | *r->p++;
	return v;
}

/* the next len bytes, as a reader of their own */
static struct rdr sub(struct rdr *r, unsigned long len)
{
	struct rdr s;

	if ((size_t)(r->e - r->p) < len) {
		r->bad = 1;
		len = 0;
	}
	s.p = r->p;
	s.e = r->p + len;
	s.bad = 0;
	r->p += len;
	return s;
}

static unsigned char *put(unsigned char *p, unsigned long v, int n)
{
	int i;

	for (i = n - 1; i >= 0; i--) {
		p[i] = (unsigned char)v;
		v >>= 8;
	}
	return p + n;
}

static unsigned char *put_bytes(unsigned char *p, const void *b, size_t n)
{
	memcpy(p, b, n);
	return p + n;
}

/* the same, taking as long wherever they differ */
static int same(const unsigned char *a, const unsigned char *b, size_t n)
{
	unsigned d = 0;

	while (n-- > 0)
		d |= *a++ ^ *b++;
	return d == 0;
}

/* --- keys (RFC 8446, 7.1) ---------------------------------------------------- */

static void hmac(const struct tls13 *t, const void *key, size_t klen, const void *a,
	size_t alen, const void *b, size_t blen, unsigned char *out)
{
	br_hmac_key_context kc;
	br_hmac_context hc;

	br_hmac_key_init(&kc, t->hash, key, klen);
	br_hmac_init(&hc, &kc, 0);
	br_hmac_update(&hc, a, alen);
	br_hmac_update(&hc, b, blen);
	br_hmac_out(&hc, out);
}

/* HKDF-Expand-Label, for as much as one hash */
static void expand(const struct tls13 *t, const unsigned char *secret, const char *label,
	const unsigned char *ctx, size_t ctxlen, unsigned char *out, size_t len)
{
	unsigned char info[4 + 6 + 32 + 48 + 1], *p, tmp[64];

	p = put(info, len, 2);
	p = put(p, 6 + strlen(label), 1);
	p = put_bytes(p, "tls13 ", 6);
	p = put_bytes(p, label, strlen(label));
	p = put(p, ctxlen, 1);
	if (ctxlen)
		p = put_bytes(p, ctx, ctxlen);
	*p++ = 1;
	hmac(t, secret, t->hlen, info, (size_t)(p - info), "", 0, tmp);
	memcpy(out, tmp, len);
	memset(tmp, 0, sizeof tmp);
}

/* the transcript so far */
static void transcript(const struct tls13 *t, unsigned char *out)
{
	if (t->hash == &br_sha384_vtable)
		br_sha384_out(&t->h384, out);
	else
		br_sha256_out(&t->h256, out);
}

static void heard(struct tls13 *t, const unsigned char *p, size_t n)
{
	br_sha256_update(&t->h256, p, n);
	br_sha384_update(&t->h384, p, n);
}

static void hash_of(const struct tls13 *t, const void *p, size_t n, unsigned char *out)
{
	br_hash_compat_context hc;

	t->hash->init(&hc.vtable);
	t->hash->update(&hc.vtable, p, n);
	t->hash->out(&hc.vtable, out);
}

/* k's keys, from its secret; records count from 0 again */
static void set_keys(const struct tls13 *t, struct t13_keys *k)
{
	expand(t, k->secret, "key", NULL, 0, k->key, t->klen);
	expand(t, k->secret, "iv", NULL, 0, k->iv, 12);
	k->seq_hi = k->seq_lo = 0;
	if (!t->chacha) {
		t->eng->iaes_ctr->init(&k->aes.vtable, k->key, t->klen);
		br_gcm_init(&k->gcm, &k->aes.vtable, t->eng->ighash);
	}
}

/* n bytes at p in place, their tag into tag (enc), or checked against it: 1 */
static int seal(struct tls13 *t, struct t13_keys *k, const unsigned char *aad,
	unsigned char *p, size_t n, unsigned char *tag, int enc)
{
	unsigned char iv[12], mac[16];
	int i;

	memcpy(iv, k->iv, 12);
	for (i = 0; i < 4; i++) {
		iv[11 - i] ^= (unsigned char)(k->seq_lo >> 8 * i);
		iv[7 - i] ^= (unsigned char)(k->seq_hi >> 8 * i);
	}
	k->seq_lo = (k->seq_lo + 1) & 0xFFFFFFFFUL;
	if (k->seq_lo == 0)
		k->seq_hi++;
	if (t->chacha) {
		t->eng->ipoly(k->key, iv, p, n, aad, 5, mac, t->eng->ichacha, enc);
	} else {
		br_gcm_reset(&k->gcm, iv, 12);
		br_gcm_aad_inject(&k->gcm, aad, 5);
		br_gcm_flip(&k->gcm);
		br_gcm_run(&k->gcm, enc, p, n);
		br_gcm_get_tag(&k->gcm, mac);
	}
	if (enc) {
		memcpy(tag, mac, 16);
		return 1;
	}
	return same(mac, tag, 16);
}

/* --- records ----------------------------------------------------------------- */

static int send_all(struct tls13 *t, const unsigned char *p, size_t n)
{
	while (n > 0) {
		int k = t->wr(t->io, p, n);

		if (k <= 0) {
			t->err = BR_ERR_IO;
			return -1;
		}
		p += k;
		n -= (size_t)k;
	}
	return 0;
}

/* n bytes (16384 at most) of type as one record */
static int send_rec(struct tls13 *t, int type, const unsigned char *b, size_t n)
{
	unsigned char *r = t->buf + OUT_AT;

	if (!t->enc_out) {
		put(put(put(r, (unsigned)type, 1), 0x0303, 2), n, 2);
		memcpy(r + 5, b, n);
		return send_all(t, r, n + 5);
	}
	memcpy(r + 5, b, n);
	r[5 + n] = (unsigned char)type;
	put(put(put(r, R_DATA, 1), 0x0303, 2), n + 17, 2);
	seal(t, &t->out, r, r + 5, n + 1, r + 5 + n + 1, 1);
	return send_all(t, r, n + 22);
}

/* it is over: the server is told why */
static int fail(struct tls13 *t, int err, int alert)
{
	unsigned char a[2];

	if (t->err == 0) {
		a[0] = 2;
		a[1] = (unsigned char)alert;
		send_rec(t, R_ALERT, a, 2);
		t->err = err;
	}
	return -1;
}

static int read_n(struct tls13 *t, unsigned char *p, size_t n)
{
	while (n > 0) {
		int k = t->rd(t->io, p, n);

		if (k <= 0) {
			t->err = BR_ERR_IO;
			return -1;
		}
		p += k;
		n -= (size_t)k;
	}
	return 0;
}

/* the next record: its type, its content at buf[rec_off] (alerts and
 * change_cipher_specs are seen to here). 0, or -1 */
static int next_rec(struct tls13 *t)
{
	unsigned char *r = t->buf;
	int empty = 0;

	for (;;) {
		size_t n;

		if (t->err || t->eof || read_n(t, r, 5) < 0)
			return -1;
		n = (size_t)r[3] << 8 | r[4];
		t->rec_type = r[0];
		t->rec_off = 5;
		if (r[1] != 3 || n > REC_MAX || (n > 16384 && !t->enc_in))
			return fail(t, r[1] != 3 ? BR_ERR_UNSUPPORTED_VERSION : BR_ERR_TOO_LARGE,
				AL_DECODE);
		if (read_n(t, r + 5, n) < 0)
			return -1;
		if (t->rec_type == R_CCS) {
			/* (for old boxes on the way; only while shaking hands) */
			if (n != 1 || r[5] != 1 || t->done)
				return fail(t, BR_ERR_UNEXPECTED, AL_UNEXPECTED);
			continue;
		}
		if (t->enc_in) {
			if (t->rec_type != R_DATA || n < 17)
				return fail(t, BR_ERR_UNEXPECTED, AL_UNEXPECTED);
			n -= 16;
			if (!seal(t, &t->in, r, r + 5, n, r + 5 + n, 0))
				return fail(t, BR_ERR_BAD_MAC, AL_BAD_MAC);
			/* its type is its last byte but zeros */
			while (n > 0 && r[5 + n - 1] == 0)
				n--;
			if (n == 0)
				return fail(t, BR_ERR_UNEXPECTED, AL_UNEXPECTED);
			t->rec_type = r[5 + --n];
			if (n > 16384)
				return fail(t, BR_ERR_TOO_LARGE, AL_DECODE);
		}
		t->rec_len = n;
		if (t->rec_type == R_ALERT) {
			if (n != 2)
				return fail(t, BR_ERR_BAD_ALERT, AL_DECODE);
			if (r[6] == AL_CLOSE) {
				t->eof = 1;
				if (!t->done)
					t->err = BR_ERR_IO;
			} else
				t->err = BR_ERR_RECV_FATAL_ALERT + r[6];
			return -1;
		}
		if (t->rec_type != R_HANDSHAKE && t->rec_type != R_DATA)
			return fail(t, BR_ERR_UNEXPECTED, AL_UNEXPECTED);
		if (n == 0) {
			/* (no data is allowed, but not for ever) */
			if (t->rec_type == R_HANDSHAKE || ++empty > 32)
				return fail(t, BR_ERR_UNEXPECTED, AL_UNEXPECTED);
			continue;
		}
		return 0;
	}
}

/* n more bytes of the handshake into hs[]: 0, or -1 */
static int hs_fill(struct tls13 *t, size_t n)
{
	if (t->hs_len + n > t->hs_cap) {
		size_t c = t->hs_cap ? t->hs_cap : 4096;
		unsigned char *q;

		while (c < t->hs_len + n)
			c *= 2;
		if ((q = xrealloc(t->hs, c)) == NULL)
			return fail(t, BR_ERR_TOO_LARGE, AL_INTERNAL);
		t->hs = q;
		t->hs_cap = c;
	}
	while (n > 0) {
		size_t k;

		if (t->rec_len == 0 && next_rec(t) < 0)
			return -1;
		if (t->rec_type != R_HANDSHAKE)
			return fail(t, BR_ERR_UNEXPECTED, AL_UNEXPECTED);
		k = t->rec_len < n ? t->rec_len : n;
		memcpy(t->hs + t->hs_len, t->buf + t->rec_off, k);
		t->hs_len += k;
		t->rec_off += k;
		t->rec_len -= k;
		n -= k;
	}
	return 0;
}

/* the next handshake message into hs[], its header too: its type, or -1.
 * (Not in the transcript yet.) */
static int next_hs(struct tls13 *t)
{
	size_t n;

	t->hs_len = 0;
	if (hs_fill(t, 4) < 0)
		return -1;
	n = (size_t)t->hs[1] << 16 | (size_t)t->hs[2] << 8 | t->hs[3];
	if (n > HS_MAX)
		return fail(t, BR_ERR_TOO_LARGE, AL_DECODE);
	if (n && hs_fill(t, n) < 0)
		return -1;
	return t->hs[0];
}

/* --- the handshake ------------------------------------------------------------- */

static int curve_of(unsigned group)
{
	return group == 29 ? BR_EC_curve25519 : group == 23 ? BR_EC_secp256r1
		: group == 24 ? BR_EC_secp384r1 : 0;
}

struct hello {
	unsigned char random[32], sid[32];
	unsigned group;
	unsigned char priv[66];
	size_t privlen;
	unsigned char cookie[512];
	size_t cookielen;
	int retried;
};

/* a key for h->group, its public half to p: its length, 0 if it can't be */
static size_t make_key(const struct tls13 *t, struct hello *h, br_hmac_drbg_context *rng,
	unsigned char *p)
{
	int curve = curve_of(h->group);
	const unsigned char *order = t->ec->order(curve, &h->privlen);
	unsigned mask = 0xFF;

	/* (as BearSSL makes its own: below the order, not 0) */
	while (mask >= order[0])
		mask >>= 1;
	br_hmac_drbg_generate(rng, h->priv, h->privlen);
	h->priv[0] &= (unsigned char)mask;
	h->priv[h->privlen - 1] |= 1;
	return t->ec->mulgen(p, h->priv, h->privlen, curve);
}

static int client_hello(struct tls13 *t, struct hello *h, const char *host,
	br_hmac_drbg_context *rng)
{
	static const unsigned char suites_chacha[] = { 0x13, 0x03, 0x13, 0x01, 0x13, 0x02 };
	static const unsigned char suites_aes[] = { 0x13, 0x01, 0x13, 0x02, 0x13, 0x03 };
	/* ecdsa, rsa_pss_rsae; rsa_pkcs1 (in certificates only) */
	static const unsigned char algs[] = { 0x04, 0x03, 0x05, 0x03, 0x08, 0x04, 0x08, 0x05,
		0x08, 0x06, 0x04, 0x01, 0x05, 0x01, 0x06, 0x01 };
	static unsigned char m[1600];
	unsigned char *p = m + 4, *exts, *x;
	size_t n = strlen(host);
	int aes;

	/* ChaCha20 where AES has no help from the processor */
	aes = br_aes_x86ni_ctr_get_vtable() != NULL;
	p = put(p, 0x0303, 2);
	p = put_bytes(p, h->random, 32);
	*p++ = 32;
	p = put_bytes(p, h->sid, 32);
	p = put(p, sizeof suites_aes, 2);
	p = put_bytes(p, aes ? suites_aes : suites_chacha, sizeof suites_aes);
	p = put(p, 0x0100, 2);		/* no compression */
	exts = p;
	p += 2;
	if (n > 0 && n < 256 && strspn(host, "0123456789.") != n) {
		p = put(put(p, X_SERVER_NAME, 2), n + 5, 2);
		p = put(put(put(p, n + 3, 2), 0, 1), n, 2);
		p = put_bytes(p, host, n);
	}
	p = put(put(p, X_VERSIONS, 2), 3, 2);
	p = put(put(p, 2, 1), 0x0304, 2);
	p = put(put(p, X_GROUPS, 2), 8, 2);
	p = put(put(put(put(p, 6, 2), 29, 2), 23, 2), 24, 2);
	p = put(put(p, X_SIGALGS, 2), sizeof algs + 2, 2);
	p = put_bytes(put(p, sizeof algs, 2), algs, sizeof algs);
	if (h->cookielen) {
		p = put(put(p, X_COOKIE, 2), h->cookielen + 2, 2);
		p = put_bytes(put(p, h->cookielen, 2), h->cookie, h->cookielen);
	}
	x = p;
	p += 10;
	if ((n = make_key(t, h, rng, p)) == 0)
		return fail(t, BR_ERR_INVALID_ALGORITHM, AL_INTERNAL);
	p += n;
	put(put(put(put(put(x, X_KEY_SHARE, 2), n + 6, 2), n + 4, 2), h->group, 2), n, 2);
	put(exts, (size_t)(p - exts) - 2, 2);
	put(put(m, H_CLIENT_HELLO, 1), (size_t)(p - m) - 4, 3);
	heard(t, m, (size_t)(p - m));
	return send_rec(t, R_HANDSHAKE, m, (size_t)(p - m));
}

/* the ServerHello in hs[]: 1 it is one, its key share the shared secret in
 * z (*zlen); 2 a HelloRetryRequest; -1 */
static int server_hello(struct tls13 *t, struct hello *h, unsigned char *z, size_t *zlen)
{
	struct rdr r, exts, sid, share;
	unsigned long suite, version = 0, group = 0;
	const unsigned char *random;
	int retry, seen_share = 0;
	unsigned seen = 0;

	r.p = t->hs + 4;
	r.e = t->hs + t->hs_len;
	r.bad = 0;
	if (get(&r, 2) != 0x0303)
		return fail(t, TLS_ERR_OLD, AL_VERSION);
	random = sub(&r, 32).p;
	sid = sub(&r, get(&r, 1));
	suite = get(&r, 2);
	if (get(&r, 1) != 0)
		r.bad = 1;
	if (r.bad)
		return fail(t, BR_ERR_BAD_HANDSHAKE, AL_DECODE);
	if (r.p == r.e)			/* no extensions: an old server */
		return fail(t, TLS_ERR_OLD, AL_VERSION);
	exts = sub(&r, get(&r, 2));
	if (r.bad || r.p != r.e)
		return fail(t, BR_ERR_BAD_HANDSHAKE, AL_DECODE);
	retry = memcmp(random, hrr_random, 32) == 0;
	share.p = share.e = NULL;
	while (exts.p < exts.e && !exts.bad) {
		unsigned long id = get(&exts, 2);
		struct rdr x = sub(&exts, get(&exts, 2));
		unsigned bit = id == X_VERSIONS ? 1 : id == X_KEY_SHARE ? 2
			: id == X_COOKIE ? 4 : 0;

		if (seen & bit)
			return fail(t, BR_ERR_BAD_HANDSHAKE, AL_ILLEGAL);
		seen |= bit;
		if (id == X_VERSIONS)
			version = get(&x, 2);
		else if (id == X_KEY_SHARE) {
			seen_share = 1;
			group = get(&x, 2);
			if (!retry)
				share = sub(&x, get(&x, 2));
		} else if (id == X_COOKIE && retry) {
			struct rdr c = sub(&x, get(&x, 2));

			h->cookielen = (size_t)(c.e - c.p);
			if (h->cookielen == 0 || h->cookielen > sizeof h->cookie)
				return fail(t, BR_ERR_BAD_HANDSHAKE, AL_ILLEGAL);
			memcpy(h->cookie, c.p, h->cookielen);
		} else
			continue;	/* (what isn't asked for shouldn't be here; an
					 * older version's may be) */
		if (x.bad || x.p != x.e)
			return fail(t, BR_ERR_BAD_HANDSHAKE, AL_DECODE);
	}
	if (exts.bad)
		return fail(t, BR_ERR_BAD_HANDSHAKE, AL_DECODE);
	if (!(seen & 1)) {
		/* TLS 1.2 or older. One that has 1.3 says so in its random when
		 * it takes less: then somebody on the way made it */
		if (memcmp(random + 24, "DOWNGRD", 7) == 0)
			return fail(t, BR_ERR_BAD_VERSION, AL_ILLEGAL);
		return fail(t, TLS_ERR_OLD, AL_VERSION);
	}
	if (version != 0x0304 || (size_t)(sid.e - sid.p) != 32 || memcmp(sid.p, h->sid, 32) != 0
		|| suite < 0x1301 || suite > 0x1303 || (t->suite && t->suite != suite))
		return fail(t, BR_ERR_BAD_HANDSHAKE, AL_ILLEGAL);
	t->suite = (unsigned)suite;
	t->chacha = suite == 0x1303;
	t->klen = suite == 0x1301 ? 16 : 32;
	t->hash = suite == 0x1302 ? &br_sha384_vtable : &br_sha256_vtable;
	t->hlen = suite == 0x1302 ? 48 : 32;

	if (retry) {
		/* with another curve, or a cookie: once */
		if (h->retried || (!seen_share && !h->cookielen)
			|| (seen_share && (!curve_of((unsigned)group) || group == h->group)))
			return fail(t, BR_ERR_BAD_HANDSHAKE, AL_ILLEGAL);
		if (seen_share)
			h->group = (unsigned)group;
		h->retried = 1;
		return 2;
	}
	{
		int curve = curve_of(h->group);
		size_t glen, xoff;
		unsigned char point[133];

		if (!seen_share || group != h->group)
			return fail(t, BR_ERR_BAD_HANDSHAKE, AL_ILLEGAL);
		t->ec->generator(curve, &glen);
		if ((size_t)(share.e - share.p) != glen)
			return fail(t, BR_ERR_BAD_HANDSHAKE, AL_ILLEGAL);
		memcpy(point, share.p, glen);
		if (!t->ec->mul(point, glen, h->priv, h->privlen, curve))
			return fail(t, BR_ERR_BAD_HANDSHAKE, AL_ILLEGAL);
		xoff = t->ec->xoff(curve, zlen);
		memcpy(z, point + xoff, *zlen);
		memset(point, 0, sizeof point);
		memset(h->priv, 0, sizeof h->priv);
		{
			/* all zeros: a point of small order (RFC 7748, 6.1) */
			static const unsigned char zero[48];

			if (same(z, zero, *zlen))
				return fail(t, BR_ERR_BAD_HANDSHAKE, AL_ILLEGAL);
		}
	}
	return 1;
}

/* the Certificate in hs[], recorded in xd */
static int certificate(struct tls13 *t)
{
	const br_x509_class **v = &t->xd->vtable;
	struct rdr r, list;
	unsigned err;

	r.p = t->hs + 4;
	r.e = t->hs + t->hs_len;
	r.bad = 0;
	if (get(&r, 1) != 0)		/* (its context: ours alone has one) */
		r.bad = 1;
	list = sub(&r, get(&r, 3));
	if (r.bad || r.p != r.e)
		return fail(t, BR_ERR_BAD_HANDSHAKE, AL_DECODE);
	while (list.p < list.e) {
		struct rdr c = sub(&list, get(&list, 3));

		sub(&list, get(&list, 2));	/* its extensions */
		if (list.bad || c.p == c.e)
			return fail(t, BR_ERR_BAD_HANDSHAKE, AL_DECODE);
		(*v)->start_cert(v, (uint32_t)(c.e - c.p));
		(*v)->append(v, c.p, (size_t)(c.e - c.p));
		(*v)->end_cert(v);
	}
	if ((err = (*v)->end_chain(v)) != 0)
		return fail(t, (int)err, 42);	/* bad_certificate */
	return 0;
}

/* the CertificateVerify in hs[], recorded in xd: what it signs is the
 * transcript up to it (th) */
static int cert_verify(struct tls13 *t, const unsigned char *th)
{
	static const char label[] = "TLS 1.3, server CertificateVerify";
	struct xdefer *xd = t->xd;
	const br_hash_class *hash;
	br_hash_compat_context hc;
	unsigned char pad[64];
	struct rdr r, sig;
	unsigned long alg;
	int rsa;

	r.p = t->hs + 4;
	r.e = t->hs + t->hs_len;
	r.bad = 0;
	alg = get(&r, 2);
	sig = sub(&r, get(&r, 2));
	if (r.bad || r.p != r.e || (size_t)(sig.e - sig.p) > sizeof xd->ske_sig)
		return fail(t, BR_ERR_BAD_HANDSHAKE, AL_DECODE);
	switch (alg) {
	case 0x0403: rsa = 0; hash = &br_sha256_vtable; break;
	case 0x0503: rsa = 0; hash = &br_sha384_vtable; break;
	case 0x0804: rsa = 1; hash = &br_sha256_vtable; break;
	case 0x0805: rsa = 1; hash = &br_sha384_vtable; break;
	case 0x0806: rsa = 1; hash = &br_sha512_vtable; break;
	default:
		return fail(t, BR_ERR_INVALID_ALGORITHM, AL_ILLEGAL);
	}
	/* (each ecdsa_ algorithm is for one curve) */
	if (xd->leaf.key_type != (rsa ? BR_KEYTYPE_RSA : BR_KEYTYPE_EC)
		|| (!rsa && xd->leaf.key.ec.curve
			!= (alg == 0x0403 ? BR_EC_secp256r1 : BR_EC_secp384r1)))
		return fail(t, BR_ERR_WRONG_KEY_USAGE, AL_ILLEGAL);
	memset(pad, 0x20, sizeof pad);
	hash->init(&hc.vtable);
	hash->update(&hc.vtable, pad, sizeof pad);
	hash->update(&hc.vtable, label, sizeof label);	/* (and its 0) */
	hash->update(&hc.vtable, th, t->hlen);
	hash->out(&hc.vtable, xd->ske_hv);
	xd->ske_hvlen = alg == 0x0403 || alg == 0x0804 ? 32 : alg == 0x0806 ? 64 : 48;
	xd->ske_rsa = rsa;
	xd->ske_pss = rsa ? hash : NULL;
	xd->ske_siglen = (size_t)(sig.e - sig.p);
	memcpy(xd->ske_sig, sig.p, xd->ske_siglen);
	xd->ske_seen = 1;
	return 0;
}

static void finished_mac(const struct tls13 *t, const unsigned char *secret,
	const unsigned char *th, unsigned char *out)
{
	unsigned char key[64];

	expand(t, secret, "finished", NULL, 0, key, t->hlen);
	hmac(t, key, t->hlen, th, t->hlen, "", 0, out);
}

/* the shared secret's: the handshake's keys, and the master secret */
static void handshake_keys(struct tls13 *t, const unsigned char *z, size_t zlen,
	unsigned char *master)
{
	static const unsigned char zero[48];
	unsigned char early[64], derived[64], empty[64], hs[64], th[64];

	hash_of(t, "", 0, empty);
	hmac(t, zero, t->hlen, zero, t->hlen, "", 0, early);
	expand(t, early, "derived", empty, t->hlen, derived, t->hlen);
	hmac(t, derived, t->hlen, z, zlen, "", 0, hs);
	transcript(t, th);
	expand(t, hs, "c hs traffic", th, t->hlen, t->out.secret, t->hlen);
	expand(t, hs, "s hs traffic", th, t->hlen, t->in.secret, t->hlen);
	expand(t, hs, "derived", empty, t->hlen, derived, t->hlen);
	hmac(t, derived, t->hlen, zero, t->hlen, "", 0, master);
	set_keys(t, &t->in);
	set_keys(t, &t->out);
	memset(hs, 0, sizeof hs);
	memset(derived, 0, sizeof derived);
}

/* the server's part after its hello, all of it encrypted, and ours */
static int rest(struct tls13 *t, const unsigned char *master)
{
	static const unsigned char ccs = 1;
	unsigned char th[64], mac[64], m[4 + 64], cap[48], sap[48];
	int type, asked = 0;
	unsigned char rctx[256];
	size_t rctxlen = 0;

	if ((type = next_hs(t)) < 0)
		return -1;
	if (type != H_EXTENSIONS)
		return fail(t, BR_ERR_UNEXPECTED, AL_UNEXPECTED);
	heard(t, t->hs, t->hs_len);
	if ((type = next_hs(t)) < 0)
		return -1;
	if (type == H_CERT_REQUEST) {
		struct rdr r, c;

		r.p = t->hs + 4;
		r.e = t->hs + t->hs_len;
		r.bad = 0;
		c = sub(&r, get(&r, 1));
		if (r.bad)
			return fail(t, BR_ERR_BAD_HANDSHAKE, AL_DECODE);
		rctxlen = (size_t)(c.e - c.p);
		memcpy(rctx, c.p, rctxlen);
		asked = 1;
		heard(t, t->hs, t->hs_len);
		if ((type = next_hs(t)) < 0)
			return -1;
	}
	if (type != H_CERTIFICATE)
		return fail(t, BR_ERR_UNEXPECTED, AL_UNEXPECTED);
	if (certificate(t) < 0)
		return -1;
	heard(t, t->hs, t->hs_len);
	transcript(t, th);
	if ((type = next_hs(t)) < 0)
		return -1;
	if (type != H_CERT_VERIFY)
		return fail(t, BR_ERR_UNEXPECTED, AL_UNEXPECTED);
	if (cert_verify(t, th) < 0)
		return -1;
	heard(t, t->hs, t->hs_len);

	transcript(t, th);
	if ((type = next_hs(t)) < 0)
		return -1;
	if (type != H_FINISHED)
		return fail(t, BR_ERR_UNEXPECTED, AL_UNEXPECTED);
	finished_mac(t, t->in.secret, th, mac);
	if (t->hs_len != 4 + t->hlen || !same(mac, t->hs + 4, t->hlen))
		return fail(t, BR_ERR_BAD_FINISHED, AL_DECRYPT);
	if (t->rec_len != 0)		/* (nothing else under these keys) */
		return fail(t, BR_ERR_UNEXPECTED, AL_UNEXPECTED);
	heard(t, t->hs, t->hs_len);
	transcript(t, th);
	expand(t, master, "c ap traffic", th, t->hlen, cap, t->hlen);
	expand(t, master, "s ap traffic", th, t->hlen, sap, t->hlen);

	/* ours: a change_cipher_spec for old boxes on the way, no
	 * certificate if one was asked for, and the Finished */
	t->enc_out = 0;
	if (send_rec(t, R_CCS, &ccs, 1) < 0)
		return -1;
	t->enc_out = 1;
	if (asked) {
		unsigned char c[4 + 1 + 256 + 3], *p;

		p = put(put(c, H_CERTIFICATE, 1), rctxlen + 4, 3);
		p = put_bytes(put(p, rctxlen, 1), rctx, rctxlen);
		p = put(p, 0, 3);
		heard(t, c, (size_t)(p - c));
		if (send_rec(t, R_HANDSHAKE, c, (size_t)(p - c)) < 0)
			return -1;
		transcript(t, th);
	}
	finished_mac(t, t->out.secret, th, mac);
	memcpy(put(put(m, H_FINISHED, 1), t->hlen, 3), mac, t->hlen);
	if (send_rec(t, R_HANDSHAKE, m, 4 + t->hlen) < 0)
		return -1;
	memcpy(t->in.secret, sap, sizeof sap);
	memcpy(t->out.secret, cap, sizeof cap);
	set_keys(t, &t->in);
	set_keys(t, &t->out);
	memset(sap, 0, sizeof sap);
	memset(cap, 0, sizeof cap);
	return 0;
}

int tls13_handshake(struct tls13 *t, const char *host, const unsigned char seed[32])
{
	const br_x509_class **v = &t->xd->vtable;
	br_hmac_drbg_context rng;
	struct hello h;
	unsigned char z[66], master[64];
	size_t zlen = 0;
	int r;

	t->suite = 0;
	t->err = t->eof = t->done = t->enc_in = t->enc_out = 0;
	t->hash = NULL;
	t->rec_len = t->hs_len = 0;
	br_sha256_init(&t->h256);
	br_sha384_init(&t->h384);
	br_hmac_drbg_init(&rng, &br_sha256_vtable, seed, 32);
	memset(&h, 0, sizeof h);
	br_hmac_drbg_generate(&rng, h.random, 32);
	br_hmac_drbg_generate(&rng, h.sid, 32);
	h.group = 29;
	(*v)->start_chain(v, host);

	for (;;) {
		if (client_hello(t, &h, host, &rng) < 0 || (r = next_hs(t)) < 0)
			break;
		if (r != H_SERVER_HELLO) {
			fail(t, BR_ERR_UNEXPECTED, AL_UNEXPECTED);
			break;
		}
		if ((r = server_hello(t, &h, z, &zlen)) < 0)
			break;
		if (r == 2) {
			/* the first hello stands in the transcript as its hash */
			unsigned char hv[64], mh[4];

			transcript(t, hv);
			br_sha256_init(&t->h256);
			br_sha384_init(&t->h384);
			put(put(mh, H_MESSAGE_HASH, 1), t->hlen, 3);
			heard(t, mh, 4);
			heard(t, hv, t->hlen);
			heard(t, t->hs, t->hs_len);
			continue;
		}
		if (t->rec_len != 0) {	/* (the keys change here) */
			fail(t, BR_ERR_UNEXPECTED, AL_UNEXPECTED);
			break;
		}
		heard(t, t->hs, t->hs_len);
		handshake_keys(t, z, zlen, master);
		t->enc_in = t->enc_out = 1;
		if (rest(t, master) == 0)
			t->done = 1;
		break;
	}
	memset(&h, 0, sizeof h);
	memset(&rng, 0, sizeof rng);
	memset(z, 0, sizeof z);
	memset(master, 0, sizeof master);
	if (!t->done) {
		if (t->err == 0)
			t->err = BR_ERR_BAD_HANDSHAKE;
		xfree(t->hs);
		t->hs = NULL;
		t->hs_cap = 0;
		return t->err;
	}
	return 0;
}

/* --- afterwards ------------------------------------------------------------------ */

/* the next keys of a direction (7.2) */
static void update_keys(const struct tls13 *t, struct t13_keys *k)
{
	unsigned char next[48];

	expand(t, k->secret, "traffic upd", NULL, 0, next, t->hlen);
	memcpy(k->secret, next, t->hlen);
	set_keys(t, k);
}

/* a handshake message among the data: a ticket (not kept), new keys */
static int later(struct tls13 *t)
{
	int type = next_hs(t);

	if (type < 0)
		return -1;
	if (type == H_TICKET)
		return 0;
	if (type == H_KEY_UPDATE && t->hs_len == 5 && t->hs[4] <= 1 && t->rec_len == 0) {
		update_keys(t, &t->in);
		if (t->hs[4] == 1) {	/* ours too, please */
			unsigned char m[5];

			put(put(put(m, H_KEY_UPDATE, 1), 1, 3), 0, 1);
			if (send_rec(t, R_HANDSHAKE, m, 5) < 0)
				return -1;
			update_keys(t, &t->out);
		}
		return 0;
	}
	return fail(t, BR_ERR_UNEXPECTED, AL_UNEXPECTED);
}

int tls13_read(struct tls13 *t, void *buf, size_t len)
{
	if (t->err || !t->done)
		return -1;
	if (len == 0)
		return 0;
	while (t->rec_len == 0 || t->rec_type != R_DATA) {
		if (t->rec_len == 0 && next_rec(t) < 0)
			return t->eof ? 0 : -1;
		if (t->rec_type == R_HANDSHAKE && later(t) < 0)
			return -1;
	}
	if (len > t->rec_len)
		len = t->rec_len;
	memcpy(buf, t->buf + t->rec_off, len);
	t->rec_off += len;
	t->rec_len -= len;
	return (int)len;
}

int tls13_write(struct tls13 *t, const void *buf, size_t len)
{
	const unsigned char *p = buf;

	if (t->err || !t->done)
		return -1;
	while (len > 0) {
		size_t k = len > 16384 ? 16384 : len;

		if (send_rec(t, R_DATA, p, k) < 0)
			return -1;
		p += k;
		len -= k;
	}
	return 0;
}

void tls13_close(struct tls13 *t)
{
	static const unsigned char bye[2] = { 1, AL_CLOSE };

	if (t->done && !t->err)
		send_rec(t, R_ALERT, bye, 2);
	xfree(t->hs);
	t->hs = NULL;
	t->hs_cap = 0;
	t->done = 0;
	memset(&t->in, 0, sizeof t->in);
	memset(&t->out, 0, sizeof t->out);
}

/* --- RSASSA-PSS (RFC 8017, 9.1.2) ------------------------------------------------- */

int tls13_pss_ok(const unsigned char *em, size_t n, unsigned nbits,
	const br_hash_class *hash, const unsigned char *hv)
{
	unsigned char db[512] = { 0 }, h[64], c[4];
	static const unsigned char zero[8];
	br_hash_compat_context hc;
	size_t hlen = hash->desc >> BR_HASHDESC_OUT_OFF & BR_HASHDESC_OUT_MASK;
	size_t emlen = (nbits - 1 + 7) / 8, dblen, i, k;
	unsigned top = (unsigned)(8 * emlen - (nbits - 1));
	const unsigned char *H;

	if (n < emlen || n > sizeof db || emlen < 2 * hlen + 2)
		return 0;
	for (; n > emlen; n--)
		if (*em++ != 0)
			return 0;
	dblen = emlen - hlen - 1;
	H = em + dblen;
	if (em[emlen - 1] != 0xBC || (em[0] & (0xFF00 >> top & 0xFF)))
		return 0;
	/* DB, its mask (MGF1 of H) off */
	for (i = 0, k = 0; i < dblen; k++) {
		size_t j;

		put(c, k, 4);
		hash->init(&hc.vtable);
		hash->update(&hc.vtable, H, hlen);
		hash->update(&hc.vtable, c, 4);
		hash->out(&hc.vtable, h);
		for (j = 0; j < hlen && i < dblen; j++, i++)
			db[i] = em[i] ^ h[j];
	}
	db[0] &= (unsigned char)(0xFF >> top);
	for (i = 0; i < dblen - hlen - 1; i++)
		if (db[i] != 0)
			return 0;
	if (db[i] != 1)
		return 0;
	hash->init(&hc.vtable);
	hash->update(&hc.vtable, zero, 8);
	hash->update(&hc.vtable, hv, hlen);
	hash->update(&hc.vtable, db + dblen - hlen, hlen);
	hash->out(&hc.vtable, h);
	return memcmp(h, H, hlen) == 0;
}

#endif /* MANX_TLS13 */
