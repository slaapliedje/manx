/*
 * test_hide - the hide list: the file's syntax (##, sites, ~site, #@#
 * exceptions, bare selectors, comments, what is dropped), the sheet for
 * a host, and a page laid out with it: the cookie bar and the ad box
 * gone whatever the page's own sheet says.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "os.h"
#include "doc.h"
#include "load.h"
#include "layout.h"
#include "css.h"
#include "hide.h"

static int fails, runs;

static void is(int got, int want, const char *what)
{
	runs++;
	if (got != want) {
		fails++;
		printf("FAIL %s: want %d, got %d\n", what, want, got);
	}
}

/* whether the sheet for host names sel as a whole selector */
static int names(const char *host, const char *sel)
{
	size_t n, k = strlen(sel);
	char *css = hide_sheet(host, &n), *p;
	int found = 0;

	if (css == NULL)
		return 0;
	for (p = css; (p = strstr(p, sel)) != NULL; p++) {
		int before = p == css || p[-1] == ',' || p[-1] == '\n';
		int after = p[k] == ',' || p[k] == '{';

		if (before && after) {
			found = 1;
			break;
		}
	}
	xfree(css);
	return found;
}

/* the page's lines, joined with "|", laid out with the hide sheet last */
static void shows(const char *name, const char *host, const char *html, const char *want)
{
	static struct html_load l;
	char got[2048], *p, *css;
	struct doc d;
	struct page pg;
	size_t n, k;
	FILE *f;

	doc_init(&d, 0);
	html_load_begin(&l, &d, "utf-8", 0);
	html_load_feed(&l, (const unsigned char *)html, strlen(html));
	html_load_end(&l);
	if ((css = hide_sheet(host, &n)) != NULL) {
		if (d.sheet == NULL)
			d.sheet = css_new();
		css_begin(d.sheet, NULL, (nodeid)0xffff);
		css_feed(d.sheet, css, n);
		css_end(d.sheet);
		xfree(css);
	}
	layout_run(&pg, &d, 40, TCS_ASCII, 0, 0, NULL);
	f = tmpfile();
	layout_print(&pg, f);
	rewind(f);
	k = fread(got, 1, sizeof got - 1, f);
	got[k] = '\0';
	fclose(f);
	layout_free(&pg);
	doc_free(&d);
	for (p = got; *p; p++)
		if (*p == '\n')
			*p = '|';
	runs++;
	if (strcmp(got, want) != 0) {
		fails++;
		printf("FAIL %s\n  want %s\n  got  %s\n", name, want, got);
	}
}

int main(void)
{
	char path[64];
	size_t n;
	char *css;
	FILE *f;

	sprintf(path, "/tmp/ubhide.%d", (int)getpid());
	f = fopen(path, "w");
	fputs("! a comment\n[Adblock Plus 2.0]\n\n"
		"##.gen\n"
		"example.com##.spec\n"
		"Example.COM,~sub.example.com##.notsub\n"
		"other.org#@#.gen\n"
		"#@#.ad\n"
		".plain\n"
		"  div.indented > span  \n"
		"##div[class^=\"x\"]\n"
		"##.hov:hover\n"
		"##a:not(.x)\n"
		"||ads.example.com^\n"
		"@@||example.com^$document\n"
		"example.com$third-party\n"
		"a.com,b.com##.two\n"
		"##*.star\n"
		"[data-ad]\n", f);
	fclose(f);
	hide_load(path);
	remove(path);

	is(hide_count() > 80, 1, "the built-in rules are in");
	is(names("www.example.com", ".gen"), 1, "a rule for every site");
	is(names("www.example.com", ".plain"), 1, "a bare selector");
	is(names("www.example.com", "div.indented > span"), 1, "a bare selector, trimmed");
	is(names("www.example.com", "#cookie-banner"), 1, "a built-in rule");
	is(names("www.example.com", ".spec"), 1, "a site's rule, under the site");
	is(names("example.com", ".spec"), 1, "a site's rule, on the site");
	is(names("notexample.com", ".spec"), 0, "not on a longer name");
	is(names("example.org", ".spec"), 0, "not on another site");
	is(names("www.example.com", ".notsub"), 1, "a rule with a ~site, elsewhere");
	is(names("sub.example.com", ".notsub"), 0, "not on the ~site");
	is(names("deep.sub.example.com", ".notsub"), 0, "nor under it");
	is(names("other.org", ".gen"), 0, "an exception on a site");
	is(names("www.other.org", ".gen"), 0, "... and under it");
	is(names("other.org", ".plain"), 1, "only that selector");
	is(names("www.example.com", ".ad"), 0, "an exception everywhere stops a built-in");
	is(names(NULL, ".gen"), 1, "no host: the rules for every site");
	is(names(NULL, ".spec"), 0, "no host: not a site's");
	is(names("", ".plain"), 1, "an empty host is no host");
	is(names("a.com", ".two"), 1, "two sites: the first");
	is(names("x.b.com", ".two"), 1, "two sites: the second");
	is(names("c.com", ".two"), 0, "two sites: another");
	is(names("x.test", "*.star"), 1, "a * selector");
	is(names("x.test", "[data-ad]"), 1, "an attribute selector");
	is(names("x.test", "div[class^=\"x\"]"), 0, "^= is dropped");
	is(names("x.test", ".hov:hover"), 0, "a :state is dropped");
	is(names("x.test", "a:not(.x)"), 0, ":not is dropped");
	is(names("x.test", "ads.example.com"), 0, "a network rule is not a selector");
	is(names("x.test", "example.com$third-party"), 0, "nor an option rule");

	css = hide_sheet("x.test", &n);
	is(css != NULL && n == strlen(css), 1, "the sheet's length");
	is(css != NULL && strstr(css, "{display:none!important}") != NULL, 1, "the declaration");
	is(css != NULL && strstr(css, ",{") == NULL && strstr(css, ",,") == NULL, 1, "no empty selector");
	xfree(css);
	hide_enabled = 0;
	is(hide_sheet("x.test", &n) == NULL, 1, "hide = off: no sheet");
	hide_enabled = 1;

	shows("a consent bar and an ad box go", "x.test",
		"<html><head><style>#cookie-banner{display:block}"
		".adsbygoogle{display:block;min-height:250px}</style></head><body>"
		"<p>Hi</p><div id=cookie-banner>We use cookies <button>OK</button></div>"
		"<ins class=adsbygoogle>Buy</ins><div class=ad>Also buy</div>"
		"<p>End</p></body></html>",
		"Hi||Also buy||End|");	/* (the blank lines: the <p> margins) */
	shows("a site's rule", "news.example.com",
		"<html><body><p>Hi</p><div class=spec>Promo</div><p>End</p></body></html>",
		"Hi||End|");
	shows("not on another site", "news.example.org",
		"<html><body><p>Hi</p><div class=spec>Promo</div><p>End</p></body></html>",
		"Hi||Promo||End|");
	printf("hide: %d/%d passed\n", runs - fails, runs);
	return fails != 0;
}
