/*
 * test_ws - WebSocket pieces: the accept key, frames made (RFC 6455's
 * examples, the three length forms, masking) and frames read (whole,
 * partial, bad), and a frame made read back.
 */
#include <stdio.h>
#include <string.h>
#include "ws.h"

static int fails, runs;

static void is(int got, int want, const char *what)
{
	runs++;
	if (got != want) {
		fails++;
		printf("FAIL %s: want %d, got %d\n", what, want, got);
	}
}

static void same(const void *a, const void *b, size_t n, const char *what)
{
	runs++;
	if (memcmp(a, b, n) != 0) {
		size_t i;

		fails++;
		printf("FAIL %s:", what);
		for (i = 0; i < n; i++)
			printf(" %02x", ((const unsigned char *)a)[i]);
		printf("\n");
	}
}

int main(void)
{
	static unsigned char out[70000], big[66000];
	static const unsigned char hello[] = "Hello";
	static const unsigned char mask[4] = { 0x37, 0xfa, 0x21, 0x3d };
	static const unsigned char plain[] = { 0x81, 0x05, 0x48, 0x65, 0x6c, 0x6c, 0x6f };
	static const unsigned char masked[] = { 0x81, 0x85, 0x37, 0xfa, 0x21, 0x3d, 0x7f, 0x9f, 0x4d, 0x51, 0x58 };
	static const unsigned char ping[] = { 0x89, 0x05, 0x48, 0x65, 0x6c, 0x6c, 0x6f };
	static const unsigned char bad_rsv[] = { 0xc1, 0x01, 0x41 };
	static const unsigned char bad_ctl[] = { 0x08, 0x00 };	/* a close in pieces */
	static const unsigned char bad_op[] = { 0x83, 0x00 };
	static const unsigned char huge[] = { 0x82, 0x7f, 0, 0, 0, 1, 0, 0, 0, 0 };
	char key[32];
	size_t n, hdr, len, i;
	int fin, op, m;
	long r;

	ws_accept_key("dGhlIHNhbXBsZSBub25jZQ==", key);
	is(strcmp(key, "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=") == 0, 1, "accept key (RFC 6455 4.2.2)");

	n = ws_frame(out, 1, 1, NULL, hello, 5);
	is((int)n, 7, "unmasked Hello length");
	same(out, plain, 7, "unmasked Hello (RFC 5.7)");
	n = ws_frame(out, 1, 1, mask, hello, 5);
	is((int)n, 11, "masked Hello length");
	same(out, masked, 11, "masked Hello (RFC 5.7)");
	n = ws_frame(out, 1, 9, NULL, hello, 5);
	same(out, ping, 7, "ping");
	n = ws_frame(out, 0, 2, NULL, big, 256);
	is((int)n, 260, "256 bytes: 4-byte head");
	is(out[0], 0x02, "no fin, binary");
	is(out[1], 126, "length form 126");
	is(out[2] << 8 | out[3], 256, "16-bit length");
	n = ws_frame(out, 1, 2, NULL, big, 65536);
	is((int)n, 65546, "64 KB: 10-byte head");
	is(out[1], 127, "length form 127");
	is(out[6] << 8 | out[7], 1, "64-bit length high half");
	is(out[8] << 8 | out[9], 0, "64-bit length low half");

	r = ws_parse(plain, 7, &fin, &op, &m, &hdr, &len);
	is((int)r, 7, "parse Hello: whole");
	is(fin && op == 1 && !m && hdr == 2 && len == 5, 1, "parse Hello: fields");
	r = ws_parse(plain, 6, &fin, &op, &m, &hdr, &len);
	is((int)r, 0, "parse Hello short one byte: more");
	r = ws_parse(plain, 1, &fin, &op, &m, &hdr, &len);
	is((int)r, 0, "parse one byte: more");
	r = ws_parse(masked, 11, &fin, &op, &m, &hdr, &len);
	is((int)r, 11, "parse masked: whole");
	is(m && hdr == 6 && len == 5, 1, "parse masked: fields");
	r = ws_parse(bad_rsv, 3, &fin, &op, &m, &hdr, &len);
	is((int)r, -1, "reserved bit set: bad");
	r = ws_parse(bad_ctl, 2, &fin, &op, &m, &hdr, &len);
	is((int)r, -1, "unfinished control frame: bad");
	r = ws_parse(bad_op, 2, &fin, &op, &m, &hdr, &len);
	is((int)r, -1, "opcode 3: bad");
	r = ws_parse(huge, 10, &fin, &op, &m, &hdr, &len);
	is((int)r, -1, "4 GB frame: bad");

	for (i = 0; i < sizeof big; i++)
		big[i] = (unsigned char)(i * 7);
	n = ws_frame(out, 1, 2, mask, big, 66000);
	r = ws_parse(out, n, &fin, &op, &m, &hdr, &len);
	is((int)r, (int)n, "66000 bytes masked: read back whole");
	is(hdr == 14 && len == 66000 && m && op == 2, 1, "66000 bytes masked: fields");
	for (i = 0; i < len; i++)
		out[hdr + i] ^= mask[i & 3];
	same(out + hdr, big, 66000, "66000 bytes: unmasked back");
	r = ws_parse(out, n - 1, &fin, &op, &m, &hdr, &len);
	is((int)r, 0, "66000 bytes short one: more");
	n = ws_frame(out, 1, 1, mask, big, 300);
	r = ws_parse(out, n, &fin, &op, &m, &hdr, &len);
	is((int)r, 308, "300 bytes masked: 8-byte head");

	printf("test_ws: %d/%d checks passed\n", runs - fails, runs);
	return fails != 0;
}
