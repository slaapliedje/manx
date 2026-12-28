/* test_woff.c - WOFF unpacking and the sfnt family name */
#include <stdio.h>
#include <string.h>
#include "os.h"
#include "woff.h"
#include "sfnt.h"
#include "fixture_woff.h"

static int runs, fails;

static void check(const char *name, int ok)
{
	runs++;
	if (!ok) {
		fails++;
		printf("FAIL %s\n", name);
	}
}

int main(void)
{
	unsigned char *out = NULL;
	size_t outn = 0;
	char fam[64];

	check("woff_is woff", woff_is(tiny_woff, sizeof tiny_woff));
	check("woff_is ttf", !woff_is(tiny_ttf, sizeof tiny_ttf));
	check("sfnt_is ttf", sfnt_is(tiny_ttf, sizeof tiny_ttf));
	check("sfnt_is woff", !sfnt_is(tiny_woff, sizeof tiny_woff));
	check("unpack", woff_unpack(tiny_woff, sizeof tiny_woff, &out, &outn) == 0);
	check("unpack is the ttf", out && outn == sizeof tiny_ttf
		&& memcmp(out, tiny_ttf, outn) == 0);
	check("family of the ttf", sfnt_family(tiny_ttf, sizeof tiny_ttf, fam, sizeof fam)
		&& strcmp(fam, "Tiny Test") == 0);
	check("family of the unpacked", out && sfnt_family(out, outn, fam, sizeof fam)
		&& strcmp(fam, "Tiny Test") == 0);
	xfree(out);
	out = NULL;
	check("cut woff", woff_unpack(tiny_woff, 100, &out, &outn) < 0 && out == NULL);
	check("no family in nothing", !sfnt_family(tiny_woff, sizeof tiny_woff, fam, sizeof fam));
	printf("woff: %d/%d passed\n", runs - fails, runs);
	return fails != 0;
}
