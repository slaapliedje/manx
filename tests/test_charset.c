/*
 * test_charset - the single-byte character sets: labels, names, known
 * bytes, undefined bytes, every table read back through charset_byte,
 * pages loaded in them (HTTP header, meta tag, the default setting), and
 * the transliterations the Latin-1 screens get.
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "os.h"
#include "utf8.h"
#include "tags.h"
#include "doc.h"
#include "load.h"

static int fails, runs;

static void is(int got, int want, const char *what)
{
	runs++;
	if (got != want) {
		fails++;
		printf("FAIL %s: want %d, got %d\n", what, want, got);
	}
}

static void str_is(const char *got, const char *want, const char *what)
{
	runs++;
	if (strcmp(got, want) != 0) {
		fails++;
		printf("FAIL %s: want \"%s\", got \"%s\"\n", what, want, got);
	}
}

/* one byte through the decoder: the code point */
static unsigned long decoded(enum charset cs, int byte)
{
	struct decoder d;
	unsigned char in = (unsigned char)byte;
	char out[8];
	const char *p = out;
	size_t n;

	decoder_init(&d, cs);
	n = decoder_run(&d, &in, 1, out);
	n += decoder_end(&d, out + n);
	out[n] = '\0';
	return utf8_get(&p);
}

/* a page's text, loaded as the loader would with http charset cs (NULL:
 * none); the dump's text lines joined */
static char *loaded(const char *bytes, size_t n, const char *cs)
{
	static struct html_load l;
	struct doc d;
	char *dump = NULL, *text, *o;
	size_t len = 0;
	FILE *f;
	const char *p;

	doc_init(&d, 0);
	html_load_begin(&l, &d, cs, 0);
	html_load_feed(&l, (const unsigned char *)bytes, n);
	html_load_end(&l);
	f = open_memstream(&dump, &len);
	doc_dump(&d, f);
	fclose(f);
	doc_free(&d);
	/* the text nodes are the lines that are a quoted string */
	text = malloc(len + 1);
	o = text;
	for (p = dump; *p;) {
		const char *e, *nl = strchr(p, '\n');

		if (nl == NULL)
			nl = p + strlen(p);
		while (*p == ' ')
			p++;
		if (*p == '"' && (e = strchr(p + 1, '"')) != NULL && e < nl) {
			memcpy(o, p + 1, (size_t)(e - p - 1));
			o += e - p - 1;
		}
		p = *nl ? nl + 1 : nl;
	}
	*o = '\0';
	free(dump);
	return text;
}

static void tr(unsigned long cp, const char *want, const char *what)
{
	char out[8];
	int n = translit(cp, 0, out);

	out[n] = '\0';
	str_is(out, want, what);
}

int main(void)
{
	static const struct { const char *label; enum charset cs; } labels[] = {
		{ "utf-8", CS_UTF8 }, { "UTF8", CS_UTF8 }, { " ISO-8859-1", CS_WIN1252 },
		{ "latin1", CS_WIN1252 }, { "us-ascii", CS_WIN1252 }, { "KOI8-R", CS_KOI8R },
		{ "koi8-u", CS_KOI8U }, { "koi8-ru", CS_KOI8U }, { "latin2", CS_ISO8859_2 },
		{ "iso-8859-2", CS_ISO8859_2 }, { "iso_8859-2:1987", CS_ISO8859_2 },
		{ "iso-8859-9", CS_WIN1254 }, { "latin5", CS_WIN1254 }, { "iso-8859-11", CS_WIN874 },
		{ "tis-620", CS_WIN874 }, { "iso-8859-8", CS_ISO8859_8 }, { "visual", CS_ISO8859_8 },
		{ "iso-8859-8-i", CS_ISO8859_8I }, { "logical", CS_ISO8859_8I },
		{ "windows-1251", CS_WIN1251 }, { "cp1251", CS_WIN1251 }, { "Windows-1256", CS_WIN1256 },
		{ "x-mac-roman", CS_MACINTOSH }, { "macintosh", CS_MACINTOSH }, { "mac", CS_MACINTOSH },
		{ "x-mac-cyrillic", CS_XMACCYRILLIC }, { "ibm866", CS_IBM866 }, { "866", CS_IBM866 },
		{ "greek", CS_ISO8859_7 }, { "arabic", CS_ISO8859_6 }, { "cyrillic", CS_ISO8859_5 },
		{ "iso-8859-15", CS_ISO8859_15 }, { "l9", CS_ISO8859_15 }, { "iso-8859-16", CS_ISO8859_16 },
		{ "windows-1258", CS_WIN1258 }, { "iso-8859-1;", CS_WIN1252 }, { "\"koi8-r\"", CS_UNKNOWN },
		{ "big5", CS_UNKNOWN }, { "shift_jis", CS_UNKNOWN }, { "utf-16", CS_UNKNOWN },
		{ "", CS_UNKNOWN }, { "latin", CS_UNKNOWN }, { "koi8-rx", CS_UNKNOWN },
	};
	static const struct { enum charset cs; int byte; unsigned long cp; } bytes[] = {
		{ CS_KOI8R, 0xC1, 0x0430 }, { CS_KOI8R, 0xF0, 0x041F }, { CS_KOI8U, 0xA4, 0x0454 },
		{ CS_KOI8U, 0xAE, 0x045E }, { CS_KOI8U, 0xBE, 0x040E }, { CS_WIN1251, 0xC0, 0x0410 },
		{ CS_WIN1251, 0xA8, 0x0401 }, { CS_ISO8859_5, 0xB0, 0x0410 }, { CS_IBM866, 0x80, 0x0410 },
		{ CS_XMACCYRILLIC, 0x80, 0x0410 }, { CS_ISO8859_7, 0xC1, 0x0391 }, { CS_ISO8859_7, 0xA4, 0x20AC },
		{ CS_WIN1253, 0xC1, 0x0391 }, { CS_ISO8859_2, 0xA3, 0x0141 }, { CS_WIN1250, 0xA3, 0x0141 },
		{ CS_ISO8859_16, 0xA3, 0x0141 }, { CS_ISO8859_15, 0xA4, 0x20AC }, { CS_ISO8859_15, 0xBE, 0x0178 },
		{ CS_MACINTOSH, 0xA5, 0x2022 }, { CS_MACINTOSH, 0xDB, 0x20AC }, { CS_WIN874, 0xA1, 0x0E01 },
		{ CS_WIN874, 0x80, 0x20AC }, { CS_WIN1258, 0xD2, 0x0309 }, { CS_WIN1258, 0xCC, 0x0300 }, { CS_WIN1256, 0xC1, 0x0621 },
		{ CS_ISO8859_6, 0xC1, 0x0621 }, { CS_WIN1255, 0xE0, 0x05D0 }, { CS_ISO8859_8, 0xE0, 0x05D0 },
		{ CS_ISO8859_8I, 0xE0, 0x05D0 }, { CS_WIN1254, 0xD0, 0x011E }, { CS_WIN1257, 0xC0, 0x0104 },
		{ CS_ISO8859_13, 0xC0, 0x0104 }, { CS_ISO8859_4, 0xA1, 0x0104 }, { CS_ISO8859_10, 0xA1, 0x0104 },
		{ CS_ISO8859_14, 0xA1, 0x1E02 }, { CS_ISO8859_3, 0xA1, 0x0126 }, { CS_WIN1252, 0x80, 0x20AC },
		{ CS_WIN1252, 0xE9, 0x00E9 }, { CS_WIN1252, 0x81, 0x0081 }, { CS_ISO8859_2, 0x85, 0x0085 },
		{ CS_ISO8859_3, 0xA5, UCS_REPLACEMENT }, { CS_WIN1253, 0xAA, UCS_REPLACEMENT },
		{ CS_WIN1255, 0xD9, UCS_REPLACEMENT }, { CS_WIN874, 0xDB, UCS_REPLACEMENT },
		{ CS_ISO8859_8, 0xA1, UCS_REPLACEMENT }, { CS_KOI8R, 0x00, UCS_REPLACEMENT },
		{ CS_UNKNOWN, 0xE9, 0x00E9 },	/* (read as windows-1252) */
	};
	size_t i;
	int cs;
	char what[80];

	for (i = 0; i < sizeof labels / sizeof labels[0]; i++) {
		sprintf(what, "label \"%s\"", labels[i].label);
		is(charset_from_label(labels[i].label), labels[i].cs, what);
	}
	for (cs = 0; cs < CS_COUNT; cs++) {
		if (cs == CS_UNKNOWN)
			continue;
		sprintf(what, "name of %d round-trips", cs);
		is(charset_from_label(charset_name((enum charset)cs)), cs, what);
	}
	str_is(charset_name(CS_KOI8R), "koi8-r", "koi8-r's name");
	str_is(charset_name(CS_UTF8), "utf-8", "utf-8's name");
	str_is(charset_name(CS_UNKNOWN), "", "the unknown's name");
	is(CS_COUNT, 30, "thirty charsets");

	for (i = 0; i < sizeof bytes / sizeof bytes[0]; i++) {
		sprintf(what, "charset %d byte %02X", bytes[i].cs, bytes[i].byte);
		is((int)decoded(bytes[i].cs, bytes[i].byte), (int)bytes[i].cp, what);
	}

	/* every table: each defined byte comes back from its code point */
	for (cs = 0; cs < CS_COUNT; cs++) {
		const unsigned short *t = cs_infos[cs].table;
		int b, bad = 0, defined = 0;

		if (t == NULL)
			continue;
		for (b = 0x80; b < 0x100; b++) {
			unsigned long cp = decoded((enum charset)cs, b);
			int back;

			if (t[b - 0x80] == 0) {
				if (cp != UCS_REPLACEMENT)
					bad++;
				continue;
			}
			defined++;
			if (cp != t[b - 0x80])
				bad++;
			back = charset_byte((enum charset)cs, cp);
			if (back < 0x80 || t[back - 0x80] != cp)
				bad++;
		}
		for (b = 0; b < 0x80; b++)
			if (charset_byte((enum charset)cs, (unsigned long)b) != b)
				bad++;
		sprintf(what, "%s: round trip (%d defined)", cs_infos[cs].name, defined);
		is(bad, 0, what);
		is(defined >= 83, 1, what);	/* (iso-8859-6 has the fewest) */
	}
	is(charset_byte(CS_KOI8R, 0x20AC), -1, "no euro in koi8-r");
	is(charset_byte(CS_UTF8, 0xE9), -1, "utf-8: only ASCII bytes");
	is(charset_byte(CS_UTF8, 'a'), 'a', "utf-8: ASCII");
	is(charset_byte(CS_WIN1251, 0x043F), 0xEF, "windows-1251 pe");
	is(charset_byte(CS_WIN1252, 0x20AC), 0x80, "windows-1252 euro");
	is(charset_byte(CS_UNKNOWN, 0xE9), -1, "the unknown has no bytes");

	/* pages */
	{
		static const char koi[] = "<p>\xF0\xD2\xC9\xD7\xC5\xD4";	/* Привет */
		static const char w1251[] = "<meta charset=windows-1251><p>\xCF\xF0\xE8\xE2\xE5\xF2";
		static const char plain[] = "<p>\xF0\xD2\xC9\xD7\xC5\xD4 \xA4";
		static const char utf[] = "<p>\xD0\x9F\xD1\x80\xD0\xB8\xD0\xB2\xD0\xB5\xD1\x82";
		const char *privet = "\xD0\x9F\xD1\x80\xD0\xB8\xD0\xB2\xD0\xB5\xD1\x82";
		char *t;
		int from;
		size_t bom;

		t = loaded(koi, sizeof koi - 1, "koi8-r");
		str_is(t, privet, "a koi8-r page by the header");
		free(t);
		t = loaded(w1251, sizeof w1251 - 1, NULL);
		str_is(t, privet, "a windows-1251 page by its meta tag");
		free(t);
		t = loaded(w1251, sizeof w1251 - 1, "koi8-r");
		is(strcmp(t, privet) != 0, 1, "the header wins over the meta tag");
		free(t);
		t = loaded(plain, sizeof plain - 1, NULL);
		is(strncmp(t, "\xC3\xB0\xC3\x92", 4) == 0, 1, "nothing said: windows-1252");
		free(t);
		html_default_cs = CS_KOI8R;
		t = loaded(plain, sizeof plain - 1, NULL);
		is(strncmp(t, privet, strlen(privet)) == 0, 1, "nothing said, default koi8-r");
		free(t);
		t = loaded(utf, sizeof utf - 1, NULL);
		str_is(t, privet, "UTF-8 is still seen when the default is koi8-r");
		free(t);
		html_default_cs = CS_WIN1252;
		is(html_sniff((const unsigned char *)"<meta charset=koi8-r>", 21, &from, &bom),
			CS_KOI8R, "sniffed meta koi8-r");
		is(from, CS_FROM_META, "sniffed: from the meta tag");
		is(html_sniff((const unsigned char *)"<meta http-equiv=content-type content=\"text/html; charset=iso-8859-7\">",
			71, &from, &bom), CS_ISO8859_7, "sniffed http-equiv greek");
	}

	/* what the Latin-1 screens show */
	tr(0x0416, "Zh", "Zhe");
	tr(0x0449, "shch", "shcha");
	tr(0x0451, "yo", "yo");
	tr(0x0404, "Ye", "Ukrainian Ye");
	tr(0x0490, "G", "Ghe with upturn");
	tr(0x03A9, "O", "Omega");
	tr(0x03C2, "s", "final sigma");
	tr(0x03B8, "th", "theta");
	tr(0x03AC, "a", "alpha with tonos");
	tr(0x1EC7, "e", "Vietnamese e with circumflex and dot");
	tr(0x1EF9, "y", "Vietnamese y with tilde");
	tr(0x0219, "s", "Romanian s with comma");
	tr(0x01A1, "o", "Vietnamese o with horn");
	tr(0x0141, "L", "L with stroke");
	tr(0x05D0, "?", "Hebrew alef: no transliteration");
	tr(0x00E9, "e", "e acute to ASCII");

	printf("test_charset: %d/%d checks passed\n", runs - fails, runs);
	return fails != 0;
}
