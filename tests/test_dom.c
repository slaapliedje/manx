/*
 * test_dom.c - pages' scripts without a browser (js/page.c, js/dom.js): each
 * tests/dom/NAME.html is read, its scripts run, its timers and requests seen to;
 * what it logs is to be what NAME.txt has. test_dom [-v] FILE...
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "os.h"
#include "load.h"
#include "forms.h"
#include "css.h"
#include "page.h"

static struct doc d;
static struct forms fs;
static struct js_page *pg;
static char *got;
static size_t got_n;
static int verbose;

static void add(const char *s)
{
	size_t n = strlen(s);

	got = xrealloc(got, got_n + n + 2);
	memcpy(got + got_n, s, n);
	got_n += n;
	got[got_n++] = '\n';
	got[got_n] = '\0';
	if (verbose)
		printf("%s\n", s);
}

static void h_log(void *c, const char *s) { add(s); }
static void h_go(void *c, const char *u, int r)
{
	char b[600];

	snprintf(b, sizeof b, "[go %s%s]", u, r ? " replace" : "");
	add(b);
}
static void h_submit(void *c, nodeid f) { add("[submit]"); }
static void h_title(void *c, const char *t) { add("[title]"); }
static int h_ask(void *c, int k, const char *t, char *b, size_t n)
{
	char l[300];

	snprintf(l, sizeof l, "[%c %s]", k, t);
	add(l);
	if (k == 'p')
		snprintf(b, n, "answer");
	return 1;
}
static char jar[500];
static void h_cookies(void *c, char *b, size_t n) { snprintf(b, n, "%s", jar); }
static void h_cookie(void *c, const char *s)
{
	size_t k = strcspn(s, ";");

	snprintf(jar + strlen(jar), sizeof jar - strlen(jar), "%s%.*s", jar[0] ? "; " : "", (int)k, s);
}
static const char *h_field(void *c, nodeid id, int what)
{
	static char b[20];
	struct field *f = forms_field(&fs, id);

	if (f == NULL)
		return NULL;
	if (what == 'v' && (f->type == FT_CHECKBOX || f->type == FT_RADIO))
		return NULL;
	if (what == 'v')
		return f->type == FT_SELECT ? forms_text(&fs, f) : f->value ? f->value : "";
	if (f->type == FT_SELECT) {
		snprintf(b, sizeof b, "%u", (unsigned)f->selected);
		return f->selected ? b : "";
	}
	return f->type == FT_CHECKBOX || f->type == FT_RADIO ? f->checked ? "1" : "" : NULL;
}
static void h_set(void *c, nodeid id, int what, const char *v)
{
	struct field *f = forms_field(&fs, id);

	if (f == NULL)
		return;
	if (what == 'v')
		forms_set_text(f, v);
	else if (f->type == FT_SELECT)
		forms_choose(f, (nodeid)atoi(v));
	else if ((f->checked != 0) != (*v != '\0'))
		forms_click(&fs, f);
}
static int asked;
static struct { int id; char url[200], m[10], body[200]; } q[20];
static int h_request(void *c, int id, const char *m, const char *u, const char *h, const char *b, size_t n)
{
	if (asked == 20)
		return -1;
	q[asked].id = id;
	snprintf(q[asked].url, 200, "%s", u);
	snprintf(q[asked].m, 10, "%s", m);
	snprintf(q[asked++].body, 200, "%s", b ? b : "");
	return 0;
}
static void h_random(void *c, unsigned char *b, size_t n) { while (n--) *b++ = (unsigned char)rand(); }

/* one script kept: the last put; a wrong byte in it now and then */
static struct { char key[2200]; unsigned char *b; size_t n; int puts, gets; } kept[40];
static int nkept, spoil;
static unsigned char *code_get(void *c, const char *key, size_t *n)
{
	int i;

	for (i = 0; i < nkept; i++)
		if (strcmp(kept[i].key, key) == 0) {
			unsigned char *b = xmalloc(kept[i].n);

			memcpy(b, kept[i].b, *n = kept[i].n);
			if (spoil)
				b[*n / 2] ^= 4;
			kept[i].gets++;
			return b;
		}
	return NULL;
}
static void code_put(void *c, const char *key, const char *url, const unsigned char *b, size_t n)
{
	int i;

	for (i = 0; i < nkept && strcmp(kept[i].key, key) != 0; i++)
		;
	if (i == 40)
		return;
	nkept += i == nkept;
	snprintf(kept[i].key, sizeof kept[i].key, "%s", key);
	kept[i].b = xrealloc(kept[i].b, n);
	memcpy(kept[i].b, b, kept[i].n = n);
	kept[i].puts++;
}

static void sync(void)
{
	int what = js_page_changed(pg);

	if (what & JS_NODES) {
		forms_sync(&fs);
		js_page_synced(pg);
	}
}

/* what modules need, from the page's folder (http://test.example/dir/) */
static int modules(const char *name)
{
	const char *u;
	int any = 0;

	for (;;) {
		while ((u = js_page_wants(pg)) != NULL) {
			char f[400], url[400];
			size_t n = 0;
			char *t;

			snprintf(url, sizeof url, "%s", u);
			snprintf(f, sizeof f, "%.*s/%s", (int)(strrchr(name, '/') - name), name,
				strrchr(url, '/') + 1);
			t = (char *)os_read_file(f, &n);
			js_page_module(pg, url, t, n);
			xfree(t);
		}
		if (!js_page_modules(pg))
			return any;
		any = 1;
		sync();
	}
}

static int one(const char *name)
{
	static const struct js_host h = { NULL, h_log, h_go, h_submit, h_title, h_ask, h_cookies, h_cookie,
		h_field, h_set, NULL, NULL, NULL, NULL, h_request, h_random, NULL, NULL, NULL,
		code_get, code_put, NULL, 3000 };
	static struct html_load l;
	char exp[300], url[400];
	size_t n, en = 0;
	char *s = (char *)os_read_file(name, &n), *e;
	const char *src;
	nodeid k;
	long ms;
	int i, turns, bad;

	if (s == NULL)
		return 1;
	got_n = 0;
	got = xrealloc(got, 64);
	got[0] = '\0';
	jar[0] = '\0';
	asked = 0;
	doc_init(&d, 8UL << 20);
	d.scripts = 1;
	d.img_w = 800;
	html_load_begin(&l, &d, "utf-8", 0);
	html_load_feed(&l, (unsigned char *)s, n);
	html_load_end(&l);
	xfree(s);
	forms_init(&fs, &d);
	snprintf(url, sizeof url, "http://test.example/dir/page.html?q=1#top");
	if ((pg = js_page_open(&d, url, &h)) == NULL)
		return 1;
	do {
		while ((k = js_page_next(pg, &src)) != 0) {
			char f[400];
			char *t = NULL;

			n = 0;
			if (src) {
				snprintf(f, sizeof f, "%.*s/%s", (int)(strrchr(name, '/') - name), name, src);
				t = (char *)os_read_file(f, &n);
			}
			js_page_run(pg, k, t, n);
			xfree(t);
			sync();
		}
	} while (modules(name));
	js_page_ready(pg);
	sync();
	js_page_loaded(pg);
	sync();
	for (turns = 0; turns < 400; turns++) {
		for (i = 0; i < asked; i++) {
			char b[600];
			int no = strstr(q[i].url, "missing") != NULL;

			snprintf(b, sizeof b, "{\"method\":\"%s\",\"url\":\"%s\",\"body\":\"%s\"}", q[i].m, q[i].url, q[i].body);
			js_page_answer(pg, q[i].id, strstr(q[i].url, "broken") ? 0 : no ? 404 : 200, q[i].url,
				"Content-Type: application/json\r\nX-Test: yes\r\n", b, strlen(b));
			q[i].id = 0;
		}
		for (i = 0; i < asked && q[i].id == 0; i++)
			;
		memmove(q, q + i, sizeof *q * (size_t)(asked - i));
		asked -= i;
		modules(name);
		ms = js_page_timers(pg);
		sync();
		if (ms < 0 && !asked)
			break;
		if (ms > 0) {
			unsigned long t = os_msec() + (unsigned long)(ms < 20 ? ms : 20);

			while ((long)(t - os_msec()) > 0)
				;
		}
	}
	js_page_close(pg);
	forms_free(&fs);
	doc_free(&d);
	snprintf(exp, sizeof exp, "%.*s.txt", (int)(strlen(name) - 5), name);
	e = (char *)os_read_file(exp, &en);
	bad = e == NULL || en != got_n || memcmp(e, got, en) != 0;
	if (bad && !verbose) {
		size_t a = 0, line = 1;

		while (e && a < en && a < got_n && e[a] == got[a])
			line += e[a++] == '\n';
		printf("FAIL %s, line %lu: ", name, (unsigned long)line);
		while (a > 0 && got[a - 1] != '\n')
			a--;
		printf("%.*s\n", (int)strcspn(got + a, "\n"), got + a);
	}
	xfree(e);
	return bad;
}

int main(int argc, char **argv)
{
	int i, bad = 0, n = 0;

	for (i = 1; i < argc; i++)
		if (strcmp(argv[i], "-v") == 0)
			verbose = 1;
		else {
			n++;
			bad += one(argv[i]);
			/* and with what was kept of its scripts; then that, damaged */
			if (nkept && !verbose) {
				bad += one(argv[i]);
				spoil = 1;
				bad += one(argv[i]);
				spoil = 0;
			}
		}
	while (nkept > 0) {
		nkept--;
		if (!verbose)
			if (kept[nkept].puts != 2 || kept[nkept].gets != 2) {
				/* (put anew once, after the damage; asked for on each visit) */
				printf("FAIL %s: kept %d times, used %d\n", strrchr(kept[nkept].key, '/') + 1,
					kept[nkept].puts, kept[nkept].gets);
				bad++;
			}
		xfree(kept[nkept].b);
	}
	xfree(got);
	printf("dom: %d/%d passed%s\n", n - bad, n, mem_in_use() > 4096 ? ", and memory not freed" : "");
	return bad != 0;
}
