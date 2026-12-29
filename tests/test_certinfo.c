/*
 * test_certinfo - certificates in words: X.500 names from DER (each kind
 * of string, unknown attributes left out), BearSSL's day counts as
 * dates. (Whole certificates: tests/test_proxy.py's ufetch -v.)
 */
#include <stdio.h>
#include <string.h>
#include "certinfo.h"

static int fails, runs;

static void is_str(const char *got, const char *want, const char *what)
{
	runs++;
	if (strcmp(got, want) != 0) {
		fails++;
		printf("FAIL %s: want \"%s\", got \"%s\"\n", what, want, got);
	}
}

static void date_is(unsigned long days, const char *want)
{
	char out[11];

	certinfo_date(days, out);
	is_str(out, want, "date");
}

int main(void)
{
	/* CN=localhost (UTF8String), O=Manx (PrintableString) */
	static const unsigned char dn1[] = {
		0x30, 0x23, 0x31, 0x12, 0x30, 0x10, 0x06, 0x03, 0x55, 0x04, 0x03,
		0x0C, 0x09, 'l', 'o', 'c', 'a', 'l', 'h', 'o', 's', 't',
		0x31, 0x0D, 0x30, 0x0B, 0x06, 0x03, 0x55, 0x04, 0x0A,
		0x13, 0x04, 'M', 'a', 'n', 'x' };
	/* C=US, serialNumber=1 (left out), CN=Ab as a BMPString */
	static const unsigned char dn2[] = {
		0x30, 0x28,
		0x31, 0x0B, 0x30, 0x09, 0x06, 0x03, 0x55, 0x04, 0x06, 0x13, 0x02, 'U', 'S',
		0x31, 0x0A, 0x30, 0x08, 0x06, 0x03, 0x55, 0x04, 0x05, 0x13, 0x01, '1',
		0x31, 0x0D, 0x30, 0x0B, 0x06, 0x03, 0x55, 0x04, 0x03, 0x1E, 0x04,
		0x00, 'A', 0x00, 'b' };
	/* two attributes in one relative name, and a long-form length */
	static const unsigned char dn3[] = {
		0x30, 0x81, 0x1B, 0x31, 0x19,
		0x30, 0x0A, 0x06, 0x03, 0x55, 0x04, 0x07, 0x13, 0x03, 'A', 'm', 's',
		0x30, 0x0B, 0x06, 0x03, 0x55, 0x04, 0x08, 0x0C, 0x04, 'N', '-', 'H', 0xC3 };
	static const unsigned char bad[] = { 0x31, 0x02, 0x30, 0x00 };
	char out[CERTINFO_NAME], small[12];

	certinfo_dn(dn1, sizeof dn1, out, sizeof out);
	is_str(out, "CN=localhost, O=Manx", "two names");
	certinfo_dn(dn2, sizeof dn2, out, sizeof out);
	is_str(out, "C=US, CN=Ab", "an unknown attribute left out, BMPString");
	certinfo_dn(dn3, sizeof dn3, out, sizeof out);
	is_str(out, "L=Ams, ST=N-H\xC3", "a multi-valued relative name");
	certinfo_dn(bad, sizeof bad, out, sizeof out);
	is_str(out, "", "not a name");
	certinfo_dn(dn1, sizeof dn1 - 3, out, sizeof out);
	is_str(out, "CN=localhost", "cut short: what was whole");
	certinfo_dn(dn1, sizeof dn1, small, sizeof small);
	is_str(small, "CN=localhos", "a small buffer");

	date_is(719528, "1970-01-01");
	date_is(730484, "1999-12-31");
	date_is(730544, "2000-02-29");
	date_is(730545, "2000-03-01");
	date_is(740343, "2026-12-28");
	date_is(744383, "2038-01-19");
	date_is(767010, "2100-01-01");
	printf("test_certinfo: %d of %d checks failed\n", fails, runs);
	return fails != 0;
}
