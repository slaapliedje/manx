/*
 * certinfo.c - see certinfo.h.
 */
#include <stdio.h>
#include <string.h>
#include "bearssl.h"
#include "certinfo.h"
#include "xdefer.h"
#include "sigpre.h"

/* a DER tag, its header's length and its value's; -1 when b doesn't hold
 * one */
/* a DER element's tag, header length and value length at b (len bytes):
 * -1 for a header that isn't one (the value may run past len) */
static int der_hdr(const unsigned char *b, size_t len, unsigned *tag,
	size_t *hl, size_t *vl)
{
	if (len < 2)
		return -1;
	*tag = b[0];
	if (b[1] < 0x80) {
		*hl = 2;
		*vl = b[1];
	} else {
		size_t k = b[1] & 0x7F, i;

		if (k == 0 || k > 3 || len < 2 + k)
			return -1;
		*vl = 0;
		for (i = 0; i < k; i++)
			*vl = (*vl << 8) | b[2 + i];
		*hl = 2 + k;
	}
	return 0;
}

/* ... and whole within len */
static int der_tl(const unsigned char *b, size_t len, unsigned *tag,
	size_t *hl, size_t *vl)
{
	if (der_hdr(b, len, tag, hl, vl) < 0)
		return -1;
	return *hl + *vl > len ? -1 : 0;
}

static const struct {
	unsigned char oid[3];
	const char *name;
} attrs[] = {
	{ { 0x55, 0x04, 0x03 }, "CN" }, { { 0x55, 0x04, 0x0A }, "O" },
	{ { 0x55, 0x04, 0x0B }, "OU" }, { { 0x55, 0x04, 0x06 }, "C" },
	{ { 0x55, 0x04, 0x07 }, "L" }, { { 0x55, 0x04, 0x08 }, "ST" }
};

static void put(char *out, size_t n, size_t *o, const char *s, size_t len)
{
	while (len-- && *o + 1 < n)
		out[(*o)++] = *s++;
	out[*o] = '\0';
}

static void put_utf8(char *out, size_t n, size_t *o, unsigned c)
{
	char b[4];
	size_t k = 0;

	if (c < 0x80)
		b[k++] = (char)c;
	else if (c < 0x800) {
		b[k++] = (char)(0xC0 | (c >> 6));
		b[k++] = (char)(0x80 | (c & 0x3F));
	} else {
		b[k++] = (char)(0xE0 | (c >> 12));
		b[k++] = (char)(0x80 | ((c >> 6) & 0x3F));
		b[k++] = (char)(0x80 | (c & 0x3F));
	}
	put(out, n, o, b, k);
}

void certinfo_dn(const unsigned char *dn, size_t len, char *out, size_t n)
{
	const unsigned char *p, *end;
	unsigned tag;
	size_t hl, vl, o = 0;

	if (n == 0)
		return;
	out[0] = '\0';
	if (der_hdr(dn, len, &tag, &hl, &vl) < 0 || tag != 0x30)
		return;
	p = dn + hl;
	/* (a name cut short: the relative names that are whole) */
	end = vl <= len - hl ? p + vl : dn + len;
	while (p < end) {
		const unsigned char *q, *qend;

		/* a relative name: a SET of attribute and value */
		if (der_tl(p, (size_t)(end - p), &tag, &hl, &vl) < 0 || tag != 0x31)
			return;
		q = p + hl;
		qend = q + vl;
		p = qend;
		while (q < qend) {
			const unsigned char *a, *aend;
			const char *name = NULL;
			size_t i;

			if (der_tl(q, (size_t)(qend - q), &tag, &hl, &vl) < 0 || tag != 0x30)
				return;
			a = q + hl;
			aend = a + vl;
			q = aend;
			if (der_tl(a, (size_t)(aend - a), &tag, &hl, &vl) < 0 || tag != 0x06)
				continue;
			if (vl == 3)
				for (i = 0; i < sizeof attrs / sizeof attrs[0]; i++)
					if (memcmp(a + hl, attrs[i].oid, 3) == 0)
						name = attrs[i].name;
			a += hl + vl;
			if (name == NULL || der_tl(a, (size_t)(aend - a), &tag, &hl, &vl) < 0)
				continue;
			if (o)
				put(out, n, &o, ", ", 2);
			put(out, n, &o, name, strlen(name));
			put(out, n, &o, "=", 1);
			a += hl;
			if (tag == 0x1E) {	/* BMPString: UTF-16BE */
				for (i = 0; i + 1 < vl; i += 2)
					put_utf8(out, n, &o, ((unsigned)a[i] << 8) | a[i + 1]);
			} else if (tag == 0x0C || tag == 0x13 || tag == 0x16
				|| tag == 0x14 || tag == 0x1A)
				put(out, n, &o, (const char *)a, vl);
			else
				put(out, n, &o, "?", 1);
		}
	}
}

void certinfo_date(unsigned long days, char *out)
{
	/* days since 0000-03-01 (the civil calendar by Howard Hinnant) */
	long z = (long)days - 60;
	long era = (z >= 0 ? z : z - 146096) / 146097;
	unsigned long doe = (unsigned long)(z - era * 146097);
	unsigned long yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
	long y = (long)yoe + era * 400;
	unsigned long doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
	unsigned long mp = (5 * doy + 2) / 153;
	unsigned long d = doy - (153 * mp + 2) / 5 + 1;
	unsigned long m = mp < 10 ? mp + 3 : mp - 9;

	if (m <= 2)
		y++;
	sprintf(out, "%04ld-%02lu-%02lu", y, m, d);
}

struct dnbuf {
	unsigned char data[512];
	size_t len;
	int over;
};

static void dn_append(void *ctx, const void *buf, size_t len)
{
	struct dnbuf *d = ctx;

	if (d->len + len > sizeof d->data) {
		d->over = 1;
		return;
	}
	memcpy(d->data + d->len, buf, len);
	d->len += len;
}

int certinfo_cert(struct cert_summary *s, const unsigned char *der, size_t len)
{
	br_x509_decoder_context dc;
	struct dnbuf dn;
	const br_x509_pkey *pk;
	const unsigned char *iss, *sub;
	size_t il, sl;

	memset(s, 0, sizeof *s);
	dn.len = 0;
	dn.over = 0;
	br_x509_decoder_init(&dc, dn_append, &dn);
	br_x509_decoder_push(&dc, der, len);
	if ((pk = br_x509_decoder_get_pkey(&dc)) == NULL)
		return -1;
	if (!dn.over)
		certinfo_dn(dn.data, dn.len, s->subject, sizeof s->subject);
	if (cert_names(der, len, &iss, &il, &sub, &sl))
		certinfo_dn(iss, il, s->issuer, sizeof s->issuer);
	certinfo_date(dc.notbefore_days, s->from);
	certinfo_date(dc.notafter_days, s->until);
	if (pk->key_type == BR_KEYTYPE_RSA) {
		const unsigned char *n = pk->key.rsa.n;
		size_t nlen = pk->key.rsa.nlen, bits;
		unsigned top;

		while (nlen > 0 && *n == 0) {
			n++;
			nlen--;
		}
		bits = nlen * 8;
		for (top = nlen ? *n : 0x80; top < 0x80 && bits; top <<= 1)
			bits--;
		snprintf(s->key, sizeof s->key, "RSA %lu", (unsigned long)bits);
	} else if (pk->key_type == BR_KEYTYPE_EC)
		snprintf(s->key, sizeof s->key, "EC %s",
			pk->key.ec.curve == BR_EC_secp256r1 ? "P-256"
			: pk->key.ec.curve == BR_EC_secp384r1 ? "P-384"
			: pk->key.ec.curve == BR_EC_secp521r1 ? "P-521" : "other");
	return 0;
}

void certinfo_chain(struct chain_info *ci, const struct xdefer *xd,
	int anchor_at, const void *anchors, size_t nanchors)
{
	const br_x509_trust_anchor *tas = anchors;
	int i;

	ci->sent = xd->ncert;
	ci->ncert = 0;
	ci->anchor_at = anchor_at;
	for (i = 0; i < xd->ncert && i < CERTINFO_MAX; i++) {
		if (certinfo_cert(&ci->cert[i], xd->chain + xd->cert_off[i],
			xd->cert_len[i]) < 0)
			break;
		ci->ncert = i + 1;
	}
	if (anchor_at >= 0 && anchor_at < xd->ncert && ci->root[0] == '\0') {
		const unsigned char *iss, *sub;
		size_t il, sl, k;

		if (cert_names(xd->chain + xd->cert_off[anchor_at],
			xd->cert_len[anchor_at], &iss, &il, &sub, &sl))
			for (k = 0; k < nanchors; k++)
				if (tas[k].dn.len == il
					&& memcmp(tas[k].dn.data, iss, il) == 0) {
					certinfo_dn(iss, il, ci->root, sizeof ci->root);
					break;
				}
	}
}
