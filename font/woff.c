/*
 * woff.c - WOFF 1.0 unpacked: the sfnt's directory built again, each
 * table inflated (net/inflate.c) or copied, head's checksum adjustment
 * worked out for the file as it is now.
 */
#include <string.h>
#include "os.h"
#include "inflate.h"
#include "woff.h"

#define WOFF_MAX	(16UL * 1024 * 1024)	/* an unpacked font, at most */
#define WOFF_TABLES	64

static unsigned long be32(const unsigned char *p)
{
	return (unsigned long)p[0] << 24 | (unsigned long)p[1] << 16
		| (unsigned long)p[2] << 8 | p[3];
}

static unsigned be16(const unsigned char *p)
{
	return (unsigned)p[0] << 8 | p[1];
}

static void put32(unsigned char *p, unsigned long v)
{
	p[0] = (unsigned char)(v >> 24);
	p[1] = (unsigned char)(v >> 16);
	p[2] = (unsigned char)(v >> 8);
	p[3] = (unsigned char)v;
}

static void put16(unsigned char *p, unsigned v)
{
	p[0] = (unsigned char)(v >> 8);
	p[1] = (unsigned char)v;
}

int woff_is(const unsigned char *d, size_t n)
{
	return n >= 44 && memcmp(d, "wOFF", 4) == 0;
}

struct sink {
	unsigned char *out;
	size_t len, cap;
};

static int take(void *ctx, const unsigned char *b, size_t n)
{
	struct sink *k = ctx;

	if (k->len + n > k->cap)
		return -1;
	memcpy(k->out + k->len, b, n);
	k->len += n;
	return 0;
}

/* the sum of the 32-bit words of p (n bytes, a multiple of 4) */
static unsigned long sum32(const unsigned char *p, size_t n)
{
	unsigned long s = 0;
	size_t i;

	for (i = 0; i + 4 <= n; i += 4)
		s = (s + be32(p + i)) & 0xFFFFFFFFUL;
	return s;
}

int woff_unpack(const unsigned char *d, size_t n, unsigned char **out, size_t *outn)
{
	unsigned long flavor, ntab, total, i, off;
	unsigned char *o;
	unsigned sr, es;

	if (!woff_is(d, n) || be32(d + 8) > n)
		return -1;
	flavor = be32(d + 4);
	ntab = be16(d + 12);
	if (ntab == 0 || ntab > WOFF_TABLES || 44 + 20 * ntab > n)
		return -1;
	/* (the tables' sizes as their directory says: a file's own total may lie) */
	total = 12 + 16 * ntab;
	for (i = 0; i < ntab; i++) {
		unsigned long ol = be32(d + 44 + 20 * i + 12);

		if (ol > WOFF_MAX || (total += (ol + 3) & ~3UL) > WOFF_MAX)
			return -1;
	}
	if ((o = xmalloc(total)) == NULL)
		return -1;
	memset(o, 0, total);
	put32(o, flavor);
	put16(o + 4, (unsigned)ntab);
	for (sr = 1, es = 0; sr * 2 <= ntab; sr *= 2, es++)
		;
	sr *= 16;
	put16(o + 6, sr);
	put16(o + 8, es);
	put16(o + 10, (unsigned)(ntab * 16 - sr));
	off = 12 + 16 * ntab;
	for (i = 0; i < ntab; i++) {
		const unsigned char *t = d + 44 + 20 * i;
		unsigned long toff = be32(t + 4), cl = be32(t + 8), ol = be32(t + 12);
		unsigned char *dir = o + 12 + 16 * i;

		if (toff > n || cl > n - toff || cl > ol || off + ol > total) {
			xfree(o);
			return -1;
		}
		memcpy(dir, t, 4);
		put32(dir + 4, be32(t + 16));
		put32(dir + 8, off);
		put32(dir + 12, ol);
		if (cl == ol)
			memcpy(o + off, d + toff, ol);
		else {
			struct sink k;
			struct inflate *z;
			int r;

			k.out = o + off;
			k.len = 0;
			k.cap = ol;
			if ((z = inflate_new(INF_DEFLATE, take, &k)) == NULL) {
				xfree(o);
				return -1;
			}
			r = inflate_feed(z, d + toff, cl);
			if (r == INF_OK)
				r = inflate_finish(z);
			inflate_free(z);
			if (r != INF_END || k.len != ol) {
				xfree(o);
				return -1;
			}
		}
		off += (ol + 3) & ~3UL;
	}
	/* head's checkSumAdjustment: for the whole file as it is now */
	for (i = 0; i < ntab; i++) {
		const unsigned char *dir = o + 12 + 16 * i;

		if (memcmp(dir, "head", 4) == 0) {
			unsigned long hoff = be32(dir + 8);

			if (be32(dir + 12) >= 12 && hoff + 12 <= total) {
				put32(o + hoff + 8, 0);
				put32(o + hoff + 8, (0xB1B0AFBAUL - sum32(o, total)) & 0xFFFFFFFFUL);
			}
			break;
		}
	}
	*out = o;
	*outn = total;
	return 0;
}
