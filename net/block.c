/*
 * block.c - the ad and tracker hosts the browser won't connect to (see
 * block.h).
 *
 * A host is looked up as itself and as each parent domain down to two
 * labels: "a.b.example.com" asks for a.b.example.com, b.example.com and
 * example.com. The list holds FNV-1a hashes of the lower-case names,
 * sorted; a lookup is a binary search for each. A 32-bit hash lets a
 * host not on the list collide with one that is, about once in a
 * million lookups against a list of a few thousand: a picture lost, not
 * a page (the page offers to go anyway).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include "os.h"
#include "block.h"

/* the commonest advertising and tracking servers; no script hosts, which
 * the browser never asks for anyway, and nothing that serves pages */
static const char *const builtin[] = {
	"doubleclick.net", "googlesyndication.com", "googleadservices.com",
	"google-analytics.com", "adservice.google.com", "adnxs.com",
	"adsrvr.org", "scorecardresearch.com", "quantserve.com", "criteo.com",
	"criteo.net", "outbrain.com", "taboola.com", "connect.facebook.net",
	"pixel.facebook.com", "hotjar.com", "mixpanel.com", "cdn.segment.com",
	"api.segment.io", "amazon-adsystem.com", "aaxads.com", "moatads.com",
	"rubiconproject.com", "pubmatic.com", "openx.net", "casalemedia.com",
	"advertising.com", "adsafeprotected.com", "doubleverify.com",
	"chartbeat.com", "chartbeat.net", "nr-data.net", "bat.bing.com",
	"analytics.yahoo.com", "ads.yahoo.com", "sharethis.com", "addthis.com",
	"crwdcntrl.net", "bluekai.com", "demdex.net", "omtrdc.net", "2o7.net",
	"everesttech.net", "rlcdn.com", "agkn.com", "mathtag.com",
	"bidswitch.net", "smartadserver.com", "yieldmo.com", "media.net",
	"zemanta.com", "revcontent.com", "mgid.com", "ads.linkedin.com",
	"analytics.twitter.com", "ads-twitter.com", "stats.wp.com",
	"pixel.wp.com", "c.clarity.ms", "adform.net", "serving-sys.com",
	"flashtalking.com", "innovid.com", "spotxchange.com", "spotx.tv",
	"teads.tv", "sharethrough.com", "indexww.com", "33across.com",
	"lijit.com", "gumgum.com", "undertone.com", "triplelift.com",
	"3lift.com", "rfihub.com", "turn.com", "adsymptotic.com",
	"exelator.com", "liadm.com", "tapad.com", "simpli.fi", "eyeota.net",
	"semasio.net", "krxd.net", "zedo.com", "adblade.com", "contextweb.com",
	"stickyadstv.com",
};

#define BLOCK_MAX	50000		/* entries: 200 KB; a list this long
					   wants tools/mkblock.py's trimming */
#define ALLOW_MAX	16

int block_enabled = 1;

static unsigned *s_h;		/* sorted hashes */
static int s_n, s_cap, s_sorted;
static char *s_allow[ALLOW_MAX];
static int s_nallow;
static unsigned s_hits;

/* FNV-1a of the name in lower case, 32 bits wherever unsigned is wider */
static unsigned hash(const char *s, size_t n)
{
	unsigned h = 2166136261u;

	for (; n > 0; n--, s++) {
		h ^= (unsigned char)tolower((unsigned char)*s);
		h = (h * 16777619u) & 0xffffffffu;
	}
	return h;
}

static int add(unsigned h)
{
	if (s_n >= BLOCK_MAX)
		return -1;
	if (s_n >= s_cap) {
		int cap = s_cap ? s_cap * 2 : 256;
		unsigned *p = realloc(s_h, (size_t)cap * sizeof *p);

		if (p == NULL)
			return -1;
		s_h = p;
		s_cap = cap;
	}
	s_h[s_n++] = h;
	s_sorted = 0;
	return 0;
}

static int cmp(const void *a, const void *b)
{
	unsigned x = *(const unsigned *)a, y = *(const unsigned *)b;

	return x < y ? -1 : x > y;
}

static void sort(void)
{
	int i, o;

	if (s_sorted)
		return;
	qsort(s_h, (size_t)s_n, sizeof *s_h, cmp);
	for (i = o = 0; i < s_n; i++)	/* (the same host twice) */
		if (o == 0 || s_h[i] != s_h[o - 1])
			s_h[o++] = s_h[i];
	s_n = o;
	s_sorted = 1;
}

static int listed(unsigned h)
{
	int lo = 0, hi = s_n - 1;

	while (lo <= hi) {
		int mid = (lo + hi) / 2;

		if (s_h[mid] == h)
			return 1;
		if (s_h[mid] < h)
			lo = mid + 1;
		else
			hi = mid - 1;
	}
	return 0;
}

/* a name worth listing: has a dot, isn't an address, isn't the local
 * host a hosts file starts with */
static int usable(const char *s, size_t n)
{
	size_t i;
	int digits = 1, dot = 0;

	if (n == 0 || n > 253)
		return 0;
	for (i = 0; i < n; i++) {
		if (s[i] == '.')
			dot = 1;
		else if (!isdigit((unsigned char)s[i]))
			digits = 0;
		if (s[i] == ':' || s[i] == '/')
			return 0;
	}
	if (!dot || digits)
		return 0;
	return !(n == 21 && strncmp(s, "localhost.localdomain", 21) == 0);
}

/* a line: "host", or "address host [aliases]"; # and ! comments */
static void add_line(char *line)
{
	char *s = line, *e;
	size_t n;

	while (*s == ' ' || *s == '\t')
		s++;
	if (*s == '#' || *s == '!' || *s == '\0' || *s == '\r' || *s == '\n')
		return;
	e = s + strcspn(s, " \t\r\n#");
	n = (size_t)(e - s);
	/* an address first: the name is the next word */
	if (n > 0 && (isdigit((unsigned char)*s) || memchr(s, ':', n) != NULL)
		&& !usable(s, n)) {
		s = e;
		while (*s == ' ' || *s == '\t')
			s++;
		e = s + strcspn(s, " \t\r\n#");
		n = (size_t)(e - s);
	}
	while (n > 0 && s[n - 1] == '.')
		n--;
	if (usable(s, n))
		add(hash(s, n));
}

void block_load(const char *path)
{
	char line[1024];
	FILE *f;
	size_t i;

	for (i = 0; i < sizeof builtin / sizeof builtin[0]; i++)
		add(hash(builtin[i], strlen(builtin[i])));
	if (path != NULL && (f = fopen(path, "r")) != NULL) {
		while (fgets(line, sizeof line, f))
			add_line(line);
		fclose(f);
	}
	sort();
}

int block_host(const char *host)
{
	const char *p;
	size_t n;
	int i;

	if (!block_enabled || s_n == 0 || host == NULL || *host == '\0')
		return 0;
	for (i = 0; i < s_nallow; i++)
		if (strcmp(s_allow[i], host) == 0)
			return 0;
	sort();
	n = strlen(host);
	while (n > 0 && host[n - 1] == '.')
		n--;
	/* the host, then each parent down to two labels */
	for (p = host;;) {
		const char *dot = memchr(p, '.', n - (size_t)(p - host));

		if (dot == NULL || memchr(dot + 1, '.', n - (size_t)(dot + 1 - host)) == NULL) {
			/* p is the last two labels (or one: not looked up) */
			if (dot != NULL && listed(hash(p, n - (size_t)(p - host)))) {
				s_hits++;
				return 1;
			}
			return 0;
		}
		if (listed(hash(p, n - (size_t)(p - host)))) {
			s_hits++;
			return 1;
		}
		p = dot + 1;
	}
}

void block_allow(const char *host)
{
	int i;

	if (host == NULL || *host == '\0')
		return;
	for (i = 0; i < s_nallow; i++)
		if (strcmp(s_allow[i], host) == 0)
			return;
	if (s_nallow == ALLOW_MAX) {	/* the oldest goes */
		free(s_allow[0]);
		memmove(s_allow, s_allow + 1, (ALLOW_MAX - 1) * sizeof *s_allow);
		s_nallow--;
	}
	if ((s_allow[s_nallow] = xstrdup(host)) != NULL)
		s_nallow++;
}

int block_count(void)
{
	sort();
	return s_n;
}

unsigned block_hits(void)
{
	return s_hits;
}

void block_reset_hits(void)
{
	s_hits = 0;
}
