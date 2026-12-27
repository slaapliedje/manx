/*
 * roots.c - the roots Windows trusts, as a PEM bundle for tls_init.
 *
 * Windows keeps them in a store (ROOT, kept current by Windows Update),
 * not in a file. Each start, the store's certificates are written as
 * roots.pem beside the browser's own files; the file is only replaced
 * when they differ from what it has, so its modification time says when
 * the roots last changed (tls_build_roots rebuilds its store from that).
 */
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <wincrypt.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "os.h"

static const char b64[] =
	"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static void pem_write(FILE *f, const unsigned char *der, size_t n)
{
	size_t i;
	int col = 0;

	fputs("-----BEGIN CERTIFICATE-----\n", f);
	for (i = 0; i < n; i += 3) {
		unsigned long v = (unsigned long)der[i] << 16;
		char out[4];

		if (i + 1 < n)
			v |= (unsigned long)der[i + 1] << 8;
		if (i + 2 < n)
			v |= der[i + 2];
		out[0] = b64[v >> 18 & 63];
		out[1] = b64[v >> 12 & 63];
		out[2] = i + 1 < n ? b64[v >> 6 & 63] : '=';
		out[3] = i + 2 < n ? b64[v & 63] : '=';
		fwrite(out, 1, 4, f);
		if ((col += 4) == 64) {
			fputc('\n', f);
			col = 0;
		}
	}
	if (col)
		fputc('\n', f);
	fputs("-----END CERTIFICATE-----\n", f);
}

/* the two files are the same bytes */
static int same_file(const char *a, const char *b)
{
	size_t na, nb;
	unsigned char *da = os_read_file(a, &na), *db = NULL;
	int same = 0;

	if (da != NULL && (db = os_read_file(b, &nb)) != NULL)
		same = na == nb && memcmp(da, db, na) == 0;
	xfree(da);
	xfree(db);
	return same;
}

const char *os_root_bundle(void)
{
	static char path[600];
	char tmp[620];
	HCERTSTORE st;
	PCCERT_CONTEXT c = NULL;
	FILE *f;
	int n = 0;

	if (os_datapath(path, sizeof path, "roots.pem") == NULL)
		return NULL;
	if ((st = CertOpenSystemStoreA(0, "ROOT")) == NULL)
		return NULL;
	snprintf(tmp, sizeof tmp, "%s.tmp", path);
	if ((f = fopen(tmp, "wb")) == NULL) {
		CertCloseStore(st, 0);
		return NULL;
	}
	while ((c = CertEnumCertificatesInStore(st, c)) != NULL)
		if (c->dwCertEncodingType & X509_ASN_ENCODING) {
			pem_write(f, c->pbCertEncoded, c->cbCertEncoded);
			n++;
		}
	CertCloseStore(st, 0);
	if (fclose(f) != 0 || n == 0) {
		remove(tmp);
		return NULL;
	}
	if (same_file(tmp, path)) {
		remove(tmp);
		return path;
	}
	remove(path);		/* (rename won't replace a file here) */
	if (rename(tmp, path) != 0) {
		remove(tmp);
		return NULL;
	}
	return path;
}

int os_chain_root(const unsigned char *const *der, const size_t *len, int n,
	unsigned char **root, size_t *root_len)
{
	static char usage_web[] = szOID_PKIX_KP_SERVER_AUTH;
	LPSTR usage[1] = { usage_web };
	CERT_CHAIN_PARA para;
	PCCERT_CHAIN_CONTEXT ch = NULL;
	PCCERT_CONTEXT leaf = NULL;
	HCERTSTORE st;
	int i, ok = 0;

	if (n < 1 || (st = CertOpenStore(CERT_STORE_PROV_MEMORY, 0, 0, 0, NULL)) == NULL)
		return 0;
	for (i = 0; i < n; i++)
		CertAddEncodedCertificateToStore(st, X509_ASN_ENCODING, der[i], (DWORD)len[i],
			CERT_STORE_ADD_ALWAYS, i == 0 ? &leaf : NULL);
	memset(&para, 0, sizeof para);
	para.cbSize = sizeof para;
	para.RequestedUsage.dwType = USAGE_MATCH_TYPE_OR;
	para.RequestedUsage.Usage.cUsageIdentifier = 1;
	para.RequestedUsage.Usage.rgpszUsageIdentifier = usage;
	if (leaf && CertGetCertificateChain(NULL, leaf, NULL, st, &para, 0, NULL, &ch)
		&& ch->TrustStatus.dwErrorStatus == CERT_TRUST_NO_ERROR && ch->cChain == 1
		&& ch->rgpChain[0]->cElement > 0) {
		PCCERT_CONTEXT r = ch->rgpChain[0]->rgpElement[ch->rgpChain[0]->cElement - 1]->pCertContext;

		if ((*root = xmalloc(r->cbCertEncoded)) != NULL) {
			memcpy(*root, r->pbCertEncoded, r->cbCertEncoded);
			*root_len = r->cbCertEncoded;
			ok = 1;
		}
	}
	if (ch)
		CertFreeCertificateChain(ch);
	if (leaf)
		CertFreeCertificateContext(leaf);
	CertCloseStore(st, 0);
	return ok;
}
