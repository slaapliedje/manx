/*
 * hide.c - the hide list (hide.h): rules kept as offsets into one text
 * pool, the sheet for a page built from those whose sites match.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include "os.h"
#include "hide.h"

/* consent bars that pages render themselves (the ones scripts inject
 * never appear here), and the usual advertising containers */
static const char *const builtin[] = {
	"#cookie-banner", ".cookie-banner", "#cookie-notice", ".cookie-notice",
	"#cookieNotice", "#cookie-consent", ".cookie-consent", "#cookieconsent",
	"#cookie-law-info-bar", "#cookie-bar", ".cookie-bar", "#cookiebanner",
	".cookiebanner", "#cookie_banner", "#cookies-banner", ".cookies-banner",
	"#cookie-popup", ".cookie-popup", "#cookie-message", ".cookie-message",
	"#cookie-law", ".cookie-law", "#cookieChoiceInfo", "#cookie-notification",
	".cookie-notification", "#cookie-compliance", ".cookie-compliance",
	"#eu-cookie-law", ".eu-cookie-law", "#catapult-cookie-bar",
	"#consent-banner", ".consent-banner", "#consentBanner", "#privacy-banner",
	".privacy-banner", "#gdpr-banner", ".gdpr-banner",
	"#gdpr-consent-tool-wrapper", "#onetrust-consent-sdk",
	"#onetrust-banner-sdk", "#CybotCookiebotDialog",
	"#CybotCookiebotDialogBodyUnderlay", ".cc-window", ".cc-banner",
	"#qc-cmp2-container", "#didomi-host", "#truste-consent-track",
	"#consent_blackbar", ".fc-consent-root", "#usercentrics-root",
	"#BorlabsCookieBox", "#cmpbox", "#cmpbox2", "#iubenda-cs-banner",
	"#moove_gdpr_cookie_info_bar", "#cookiescript_injected",
	".osano-cm-window", "#hs-eu-cookie-confirmation", "#ccc", "#ccc-overlay",
	".adsbygoogle", ".ad-slot", ".ad-container", ".ad-wrapper", ".ad-banner",
	".advertisement", ".advert", ".ads", ".ad", "#ad", "#ads", ".banner-ad",
	".google-ad", ".sidebar-ad", ".textad", ".ad-unit", ".ad-placeholder",
	".adunit", "#adbanner", ".ad-leaderboard", ".leaderboard-ad",
	".sponsored-ad",
};

#define HIDE_MAX	2000		/* rules kept (the engine holds 3072 for
					   a page and these together) */
#define SEL_MAX		200		/* a selector's length */
#define GROUP_BYTES	800		/* a rule's selector list (css.c drops
					   one past 1024) */
#define GROUP_SELS	16

struct hrule {
	unsigned dom;			/* pool offset of the sites, or NONE */
	unsigned sel;			/* ... of the selector */
	unsigned char except;		/* #@#: an exception */
};
#define NONE	((unsigned)-1)

int hide_enabled = 1;

static char *s_pool;
static size_t s_plen, s_pcap;
static struct hrule *s_r;
static int s_n, s_cap;

static unsigned pool_add(const char *s, size_t n)
{
	unsigned at;

	if (s_plen + n + 1 > s_pcap) {
		size_t cap = s_pcap ? s_pcap * 2 : 4096;
		char *p;

		while (cap < s_plen + n + 1)
			cap *= 2;
		if ((p = realloc(s_pool, cap)) == NULL)
			return NONE;
		s_pool = p;
		s_pcap = cap;
	}
	at = (unsigned)s_plen;
	memcpy(s_pool + s_plen, s, n);
	s_pool[s_plen + n] = '\0';
	s_plen += n + 1;
	return at;
}

/* a selector the engine can use, and that is one: no :states (those
 * never match), no ^= *= $= |=, nothing procedural, no braces */
static int usable(const char *s, size_t n)
{
	size_t i;

	if (n == 0 || n > SEL_MAX)
		return 0;
	if (!(s[0] == '#' || s[0] == '.' || s[0] == '[' || s[0] == '*'
		|| isalpha((unsigned char)s[0])))
		return 0;
	for (i = 0; i < n; i++) {
		char c = s[i];

		if (c == ':' || c == '{' || c == '}' || c == ';' || c == '\\'
			|| c == '/' || c == '$' || c == '|' || c == '^')
			return 0;
		if ((c == '*' || c == '~') && i + 1 < n && s[i + 1] == '=')
			return 0;
	}
	return 1;
}

static void add_rule(const char *dom, size_t dn, const char *sel, size_t sn,
	int except)
{
	struct hrule r;

	while (sn > 0 && isspace((unsigned char)sel[sn - 1]))
		sn--;
	while (sn > 0 && isspace((unsigned char)*sel)) {
		sel++;
		sn--;
	}
	if (!usable(sel, sn) || s_n >= HIDE_MAX)
		return;
	if (s_n >= s_cap) {
		int cap = s_cap ? s_cap * 2 : 128;
		struct hrule *p = realloc(s_r, (size_t)cap * sizeof *p);

		if (p == NULL)
			return;
		s_r = p;
		s_cap = cap;
	}
	r.dom = NONE;
	if (dn) {
		size_t i;

		if ((r.dom = pool_add(dom, dn)) == NONE)
			return;
		for (i = 0; i < dn; i++)	/* (hosts come lower case) */
			s_pool[r.dom + i] = (char)tolower((unsigned char)s_pool[r.dom + i]);
	}
	if ((r.sel = pool_add(sel, sn)) == NONE)
		return;
	r.except = (unsigned char)except;
	s_r[s_n++] = r;
}

/* a line of the file (or a built-in): see hide.h */
static void add_line(const char *line)
{
	const char *s = line, *e, *at;
	size_t n;

	while (*s == ' ' || *s == '\t')
		s++;
	n = strcspn(s, "\r\n");
	while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t'))
		n--;
	if (n == 0 || *s == '!')
		return;
	if (*s == '[' && n > 8 && strncmp(s + 1, "Adblock", 7) == 0)
		return;		/* ([Adblock Plus 2.0], a list's first line) */
	e = s + n;
	if ((at = strstr(s, "#@#")) != NULL && at < e) {
		add_rule(s, (size_t)(at - s), at + 3, (size_t)(e - at - 3), 1);
		return;
	}
	if ((at = strstr(s, "##")) != NULL && at < e) {
		add_rule(s, (size_t)(at - s), at + 2, (size_t)(e - at - 2), 0);
		return;
	}
	/* a network rule (||host^, @@, $options) is not for this file */
	if (*s == '|' || *s == '@' || memchr(s, '$', n) != NULL
		|| memchr(s, '^', n) != NULL)
		return;
	add_rule(NULL, 0, s, n, 0);
}

void hide_load(const char *path)
{
	char line[1024];
	FILE *f;
	size_t i;

	for (i = 0; i < sizeof builtin / sizeof builtin[0]; i++)
		add_line(builtin[i]);
	if (path != NULL && (f = fopen(path, "r")) != NULL) {
		while (fgets(line, sizeof line, f))
			add_line(line);
		fclose(f);
	}
}

/* host is d or under it */
static int under(const char *host, const char *d, size_t dn)
{
	size_t hn = strlen(host);

	if (dn == 0 || hn < dn || strncmp(host + hn - dn, d, dn) != 0)
		return 0;
	return hn == dn || host[hn - dn - 1] == '.';
}

/* whether a rule for the sites in list (a.com,~b.a.com) is for host */
static int applies(const char *list, const char *host)
{
	const char *p = list;
	int positive = 0, hit = 0;

	for (;;) {
		size_t n = strcspn(p, ",");
		int neg = n > 0 && *p == '~';

		if (neg) {
			if (host && under(host, p + 1, n - 1))
				return 0;
		} else if (n > 0) {
			positive = 1;
			if (host && under(host, p, n))
				hit = 1;
		}
		if (p[n] == '\0')
			break;
		p += n + 1;
	}
	return !positive || hit;
}

static int for_host(const struct hrule *r, const char *host)
{
	return r->dom == NONE || applies(s_pool + r->dom, host);
}

/* an exception for host names this selector */
static int excepted(const char *sel, const char *host)
{
	int i;

	for (i = 0; i < s_n; i++)
		if (s_r[i].except && for_host(&s_r[i], host)
			&& strcmp(s_pool + s_r[i].sel, sel) == 0)
			return 1;
	return 0;
}

#define DECL	"{display:none!important}\n"

char *hide_sheet(const char *host, size_t *len)
{
	size_t need = 0, o = 0, gb = 0;
	int i, gs = 0, any = 0;
	char *out;

	*len = 0;
	if (!hide_enabled || s_n == 0)
		return NULL;
	if (host && *host == '\0')
		host = NULL;
	for (i = 0; i < s_n; i++)
		if (!s_r[i].except)
			need += strlen(s_pool + s_r[i].sel) + 1 + sizeof DECL;
	if (need == 0 || (out = xmalloc(need + 1)) == NULL)
		return NULL;
	for (i = 0; i < s_n; i++) {
		const char *sel = s_pool + s_r[i].sel;
		size_t n = strlen(sel);

		if (s_r[i].except || !for_host(&s_r[i], host) || excepted(sel, host))
			continue;
		if (gs > 0 && (gs == GROUP_SELS || gb + n + 1 > GROUP_BYTES)) {
			memcpy(out + o, DECL, sizeof DECL - 1);
			o += sizeof DECL - 1;
			gs = 0;
			gb = 0;
		}
		if (gs > 0)
			out[o++] = ',';
		memcpy(out + o, sel, n);
		o += n;
		gb += n + 1;
		gs++;
		any = 1;
	}
	if (!any) {
		xfree(out);
		return NULL;
	}
	memcpy(out + o, DECL, sizeof DECL - 1);
	o += sizeof DECL - 1;
	out[o] = '\0';
	*len = o;
	return out;
}

int hide_count(void)
{
	return s_n;
}
