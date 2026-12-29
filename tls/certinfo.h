/*
 * certinfo.h - a certificate chain in words, for the curious (Manx's
 * about:certificate, ufetch -v): each certificate's subject, issuer,
 * validity and key, and the root that vouched for the chain.
 */
#ifndef MANX_CERTINFO_H
#define MANX_CERTINFO_H

#include <stddef.h>

#define CERTINFO_MAX	4
#define CERTINFO_NAME	80

struct cert_summary {
	char subject[CERTINFO_NAME];	/* "CN=www.example.org, O=..." */
	char issuer[CERTINFO_NAME];
	char from[11], until[11];	/* YYYY-MM-DD */
	char key[16];			/* "RSA 2048", "EC P-256" */
};

struct chain_info {
	int sent;			/* certificates the server sent (0: a
					 * resumed session sends none) */
	int ncert;			/* of them summarised here (the first) */
	int anchor_at;			/* the one a root vouched for; -1: the
					 * chain wasn't checked (a known leaf) */
	char root[CERTINFO_NAME];	/* that root's name, "" if unknown */
	struct cert_summary cert[CERTINFO_MAX];
};

/* An X.500 name (DER) as "CN=x, O=y, C=z" into out (n bytes). */
void certinfo_dn(const unsigned char *dn, size_t len, char *out, size_t n);

/* BearSSL's day count (days since January 1st, 0 AD) as YYYY-MM-DD into
 * out (11 bytes). */
void certinfo_date(unsigned long days, char *out);

/* A certificate (DER) summarised: 0, or -1 when it can't be read. */
int certinfo_cert(struct cert_summary *s, const unsigned char *der,
	size_t len);

struct xdefer;

/* The recorded chain summarised, with the root (among the nanchors
 * br_x509_trust_anchors) that vouched for certificate anchor_at (-1:
 * none). root is left as it is when no anchor matches. */
void certinfo_chain(struct chain_info *ci, const struct xdefer *xd,
	int anchor_at, const void *anchors, size_t nanchors);

#endif /* MANX_CERTINFO_H */
