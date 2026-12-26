/*
 * xdefer.h - finish the TLS handshake first, validate afterwards.
 *
 * On a 68030 checking a certificate chain takes 15-100 s, and servers
 * abandon a handshake long before that. The deferred validator records the
 * server's chain and ServerKeyExchange signature during the handshake and
 * gives BearSSL the leaf key at once, so only the key exchange itself
 * (~2 s) happens while the server waits. xdefer_verify() then runs the
 * real checks. NOTHING may be sent on, or accepted from, the connection
 * until xdefer_verify() returns 0.
 */
#ifndef MANX_XDEFER_H
#define MANX_XDEFER_H

#include "bearssl.h"

#define XDEFER_CHAIN_MAX	16384
#define XDEFER_CERTS_MAX	8

struct xdefer {
	const br_x509_class *vtable;	/* first: BearSSL's object pointer */
	char server_name[256];
	unsigned char chain[XDEFER_CHAIN_MAX];
	size_t len;
	size_t cert_off[XDEFER_CERTS_MAX], cert_len[XDEFER_CERTS_MAX];
	int ncert;
	int err;			/* BR_ERR_* while recording */
	br_x509_decoder_context dec;	/* the leaf's key, no signature checks */
	br_x509_pkey leaf;
	unsigned char key[520];		/* the leaf key's bytes */
	/* the ServerKeyExchange signature, checked later */
	int ske_seen, ske_rsa;
	const br_hash_class *ske_pss;	/* RSA: PSS with this hash (TLS 1.3);
					 * NULL: PKCS#1 */
	const unsigned char *ske_oid;
	unsigned char ske_hv[64];
	size_t ske_hvlen;
	unsigned char ske_sig[512];
	size_t ske_siglen;
	/* curves for checking an ECDSA signature: all of them, whatever the
	 * handshake's key exchange was limited to */
	const br_ec_impl *iec;
	/* the last check's arithmetic done ahead (sigpre.h): jobs, those on
	 * the T425, those the checks used */
	int pre_jobs, pre_t425, pre_used;
};

/* Install on a client context set up by br_ssl_client_init_full(); call
 * before br_ssl_client_reset(). */
void xdefer_install(struct xdefer *xd, br_ssl_client_context *sc);

/*
 * After the handshake: validate the recorded chain with the configured
 * x509_minimal context and check the recorded signature. 0 when the
 * server is who it claims to be, otherwise a BR_ERR_* code.
 *
 * leaf_known_good: this exact leaf certificate was validated for this
 * host before (and hasn't expired): skip the chain, check only the
 * signature. anchor_at (may be NULL) receives the index of the chain
 * certificate at which validation reached a trust anchor: certificates
 * 1..*anchor_at are then verified intermediates (-1 when not known).
 */
int xdefer_verify(struct xdefer *xd, br_ssl_client_context *sc,
	br_x509_minimal_context *xc, int leaf_known_good, int *anchor_at);

/*
 * Put the recorded chain in the order the validator needs, each
 * certificate followed by its issuer (xdefer_verify does this first).
 * Some servers send theirs otherwise - www.gutenberg.org: leaf, root,
 * the intermediate's issuer, the intermediate - which TLS 1.2 forbids and
 * browsers forgive. From the leaf, each one's issuer is taken from among
 * the rest; what isn't on that path follows, as sent.
 */
void xdefer_order(struct xdefer *xd);

#endif /* MANX_XDEFER_H */
