/*
 * test_pss.c - RSASSA-PSS signatures (tls13_pss_ok), as a TLS 1.3 server makes
 * them: test_pss KEYBITS HASH HASHHEX MODULUSHEX SIGHEX, exponent 65537: 0 when
 * the signature is good. (tests/test_pss.sh has OpenSSL make some.)
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "rsavrfy.h"
#include "tls13.h"

static size_t unhex(const char *s, unsigned char *b)
{
	size_t n = 0;
	unsigned v;

	for (; sscanf(s, "%2x", &v) == 1; s += 2)
		b[n++] = (unsigned char)v;
	return n;
}

int main(int argc, char **argv)
{
	static unsigned char hv[64], n[512], sig[512], e[3] = { 1, 0, 1 };
	br_rsa_public_key pk;
	const br_hash_class *h;
	size_t k;

	if (argc != 6)
		return 2;
	h = argv[2][3] == '2' ? &br_sha256_vtable : argv[2][3] == '3' ? &br_sha384_vtable
		: &br_sha512_vtable;
	unhex(argv[3], hv);
	pk.n = n;
	pk.nlen = unhex(argv[4], n);
	pk.e = e;
	pk.elen = 3;
	k = unhex(argv[5], sig);
	return !(k == pk.nlen && rsavrfy_public(sig, k, &pk)
		&& tls13_pss_ok(sig, k, (unsigned)atoi(argv[1]), h, hv));
}
