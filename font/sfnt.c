/*
 * sfnt.c - TrueType and OpenType font files: the family name from the
 * name table.
 */
#include <string.h>
#include "sfnt.h"

static unsigned long be32(const unsigned char *p)
{
	return (unsigned long)p[0] << 24 | (unsigned long)p[1] << 16
		| (unsigned long)p[2] << 8 | p[3];
}

static unsigned be16(const unsigned char *p)
{
	return (unsigned)p[0] << 8 | p[1];
}

int sfnt_is(const unsigned char *d, size_t n)
{
	return n >= 12 && (be32(d) == 0x00010000UL || memcmp(d, "OTTO", 4) == 0
		|| memcmp(d, "true", 4) == 0);
}

/* the table tagged tag: where it is and how long; NULL: none */
static const unsigned char *table(const unsigned char *d, size_t n, const char *tag,
	size_t *len)
{
	unsigned ntab, i;

	if (!sfnt_is(d, n))
		return NULL;
	ntab = be16(d + 4);
	if (12 + 16 * (size_t)ntab > n)
		return NULL;
	for (i = 0; i < ntab; i++) {
		const unsigned char *t = d + 12 + 16 * i;
		unsigned long off = be32(t + 8), l = be32(t + 12);

		if (memcmp(t, tag, 4) == 0) {
			if (off > n || l > n - off)
				return NULL;
			*len = l;
			return d + off;
		}
	}
	return NULL;
}

/* UTF-16 (big-endian, n bytes) as UTF-8 into buf */
static void utf16_to_utf8(const unsigned char *s, size_t n, char *buf, size_t bufn)
{
	size_t i, o = 0;

	for (i = 0; i + 1 < n; i += 2) {
		unsigned long cp = be16(s + i);

		if (cp >= 0xD800 && cp < 0xDC00 && i + 3 < n) {
			cp = 0x10000 + ((cp - 0xD800) << 10) + (be16(s + i + 2) - 0xDC00);
			i += 2;
		}
		if (cp < 0x80) {
			if (o + 1 >= bufn)
				break;
			buf[o++] = (char)cp;
		} else if (cp < 0x800) {
			if (o + 2 >= bufn)
				break;
			buf[o++] = (char)(0xC0 | cp >> 6);
			buf[o++] = (char)(0x80 | (cp & 0x3F));
		} else if (cp < 0x10000) {
			if (o + 3 >= bufn)
				break;
			buf[o++] = (char)(0xE0 | cp >> 12);
			buf[o++] = (char)(0x80 | (cp >> 6 & 0x3F));
			buf[o++] = (char)(0x80 | (cp & 0x3F));
		} else {
			if (o + 4 >= bufn)
				break;
			buf[o++] = (char)(0xF0 | cp >> 18);
			buf[o++] = (char)(0x80 | (cp >> 12 & 0x3F));
			buf[o++] = (char)(0x80 | (cp >> 6 & 0x3F));
			buf[o++] = (char)(0x80 | (cp & 0x3F));
		}
	}
	buf[o] = '\0';
}

int sfnt_family(const unsigned char *d, size_t n, char *buf, size_t bufn)
{
	const unsigned char *nm, *best = NULL;
	size_t len, strs;
	unsigned count, i, best_score = 0, best_len = 0, best_wide = 0;

	if (bufn == 0)
		return 0;
	buf[0] = '\0';
	if ((nm = table(d, n, "name", &len)) == NULL || len < 6)
		return 0;
	count = be16(nm + 2);
	strs = be16(nm + 4);
	if (6 + 12 * (size_t)count > len)
		return 0;
	/* name 1, the family as Windows names it: Windows' Unicode in
	 * English first, then any Unicode, then the Macintosh's */
	for (i = 0; i < count; i++) {
		const unsigned char *r = nm + 6 + 12 * i;
		unsigned plat = be16(r), enc = be16(r + 2), lang = be16(r + 4), id = be16(r + 6);
		size_t l = be16(r + 8), off = be16(r + 10);
		unsigned score = 0;

		if (id != 1 || strs + off + l > len || l == 0)
			continue;
		if (plat == 3 && (enc == 1 || enc == 10))
			score = lang == 0x409 ? 4 : 3;
		else if (plat == 0)
			score = 2;
		else if (plat == 1 && enc == 0)
			score = 1;
		if (score > best_score) {
			best_score = score;
			best = nm + strs + off;
			best_len = l;
			best_wide = plat != 1;
		}
	}
	if (best == NULL)
		return 0;
	if (best_wide)
		utf16_to_utf8(best, best_len, buf, bufn);
	else {
		size_t o;

		for (o = 0; o < best_len && o + 1 < bufn; o++)
			buf[o] = best[o] < 0x80 ? (char)best[o] : '?';
		buf[o] = '\0';
	}
	return buf[0] != '\0';
}
