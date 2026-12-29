/*
 * test_layout - HTML snippets laid out at a given width, compared with the
 * text expected.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "os.h"
#include "doc.h"
#include "load.h"
#include "layout.h"
#include "tags.h"
#include "css.h"

static int fails, runs;

static char *render(const char *html, int width, enum term_cs cs,
	struct page *pg, struct doc *d)
{
	static struct html_load l;
	static char out[8192];
	FILE *f;
	size_t n;

	doc_init(d, 0);
	html_load_begin(&l, d, "utf-8", 0);
	html_load_feed(&l, (const unsigned char *)html, strlen(html));
	html_load_end(&l);
	layout_run(pg, d, width, cs, 0, 0, NULL);
	f = tmpfile();
	layout_print(pg, f);
	rewind(f);
	n = fread(out, 1, sizeof out - 1, f);
	out[n] = '\0';
	fclose(f);
	return out;
}

static void check(const char *name, const char *html, int width,
	enum term_cs cs, const char *want)
{
	struct page pg;
	struct doc d;
	const char *got = render(html, width, cs, &pg, &d);

	runs++;
	if (strcmp(got, want) != 0) {
		fails++;
		printf("FAIL %s\n--- want\n%s--- got\n%s---\n", name, want, got);
	}
	layout_free(&pg);
	doc_free(&d);
}

/* line n of the page (0: the first) is want */
static void check_line(const char *name, const char *html, int width, int n,
	const char *want)
{
	struct page pg;
	struct doc d;
	const char *got = render(html, width, TCS_ASCII, &pg, &d), *e;

	runs++;
	while (n-- > 0 && got && (got = strchr(got, '\n')) != NULL)
		got++;
	e = got ? strchr(got, '\n') : NULL;
	if (got == NULL || e == NULL || (size_t)(e - got) != strlen(want)
		|| strncmp(got, want, strlen(want)) != 0) {
		fails++;
		printf("FAIL %s\n--- want\n%s\n--- got\n%.*s\n---\n", name, want,
			got && e ? (int)(e - got) : 0, got ? got : "");
	}
	layout_free(&pg);
	doc_free(&d);
}

/* a table framing a page: a column of 21 links beside some 1300 bytes of
 * text */
static char *frame_page(int nested)
{
	static char b[4096];
	char *p = b;
	int i;

	p += sprintf(p, "<table><tr><td>");
	if (nested)
		p += sprintf(p, "<table><tr><td>a<td>b</table>");
	for (i = 0; i < 21; i++)
		p += sprintf(p, "link %d<br>", i);
	p += sprintf(p, "<td>");
	for (i = 0; i < 180; i++)
		p += sprintf(p, "word%d ", i);
	sprintf(p, "</table>");
	return b;
}

/* the links' first lines and the anchors */
static void check_links(void)
{
	struct page pg;
	struct doc d;

	render("<p>one <a href=a>two</a><p id=x>three <a href=b>four "
		"five six seven</a>", 12, TCS_ASCII, &pg, &d);
	runs++;
	if (pg.nlinks != 2 || pg.links[0].line != 0 || pg.links[1].line != 2
		|| layout_anchor(&pg, "x") != 2 || layout_anchor(&pg, "y") != -1) {
		fails++;
		printf("FAIL links: %lu links, lines %lu %lu, anchor %ld\n",
			pg.nlinks, pg.nlinks > 0 ? pg.links[0].line : 99,
			pg.nlinks > 1 ? pg.links[1].line : 99,
			layout_anchor(&pg, "x"));
	}
	layout_free(&pg);
	doc_free(&d);
}

/* tables as grids: links and anchors in cells, where they show */
static void check_grid_links(void)
{
	struct page pg;
	struct doc d;

	render("<table><tr><td><a href=a>one</a><td><a href=b>two</a></tr>"
		"<tr><td>x<td id=k><a href=c>three</a></table>", 30, TCS_ASCII, &pg, &d);
	runs++;
	if (pg.nlinks != 3 || pg.links[0].line != 0 || pg.links[1].line != 0
		|| pg.links[2].line != 1 || pg.links[0].col != 0 || pg.links[1].col != 5
		|| pg.links[2].col != 5 || layout_anchor(&pg, "k") != 1) {
		fails++;
		printf("FAIL grid links: %lu links, lines %lu %lu %lu, cols %u %u %u, anchor %ld\n",
			pg.nlinks, pg.nlinks > 0 ? pg.links[0].line : 99,
			pg.nlinks > 1 ? pg.links[1].line : 99, pg.nlinks > 2 ? pg.links[2].line : 99,
			pg.nlinks > 0 ? pg.links[0].col : 99, pg.nlinks > 1 ? pg.links[1].col : 99,
			pg.nlinks > 2 ? pg.links[2].col : 99, layout_anchor(&pg, "k"));
	}
	layout_free(&pg);
	doc_free(&d);
}

/* a made-up proportional font: 10 pixels a byte, lines 12 high */
static int fake_w(void *ctx, int attr, int face, const char *s, int n)
{
	(void)ctx;
	(void)attr;
	(void)face;
	(void)s;
	return n * 10;
}

static int fake_h(void *ctx, int attr, int face, int *ascent)
{
	(void)ctx;
	(void)attr;
	(void)face;
	*ascent = 9;
	return 12;
}

/* rows in rows, deeper than any page of 2010: still side by side; a table as wide as
 * its style says; a row's things in the middle of its height */
static void check_deep(void)
{
#ifdef MANX_BIG
	static struct html_load l;
	static const struct lmetrics m = { fake_w, fake_h, NULL, 10, NULL, NULL };
	static char h[4000];
	struct page pg;
	struct doc d;
	int i, bad;

	strcpy(h, "<style>.f{display:flex}</style>");
	for (i = 0; i < 12; i++)
		strcat(h, "<div class=f><p style=margin:0>x</p>");
	for (i = 0; i < 12; i++)
		strcat(h, "</div>");
	doc_init(&d, 0);
	html_load_begin(&l, &d, "utf-8", 0);
	html_load_feed(&l, (const unsigned char *)h, strlen(h));
	html_load_end(&l);
	layout_run_m(&pg, &d, 600, TCS_UTF8, 0, 0, NULL, &m);
	bad = pg.nlines != 1;
	runs++;
	if (bad) {
		fails++;
		printf("FAIL deep rows: %lu lines, not 1\n", pg.nlines);
	}
	layout_free(&pg);
	doc_free(&d);
	/* a label "100%" wide is as wide as its text beside others */
	strcpy(h, "<style>.f{display:flex}</style><div class=f><i>a</i><span><div style=width:100%>label</div></span><i>b</i></div>");
	doc_init(&d, 0);
	html_load_begin(&l, &d, "utf-8", 0);
	html_load_feed(&l, (const unsigned char *)h, strlen(h));
	html_load_end(&l);
	layout_run_m(&pg, &d, 600, TCS_UTF8, 0, 0, NULL, &m);
	runs++;
	if (pg.nlines != 1) {
		fails++;
		printf("FAIL a label's 100%%: %lu lines, not 1\n", pg.nlines);
	}
	layout_free(&pg);
	doc_free(&d);
	/* a grid in a row is as wide as what is in it: 5 letters, not the page */
	strcpy(h, "<style>.f{display:flex}.g{display:grid;background:#ccc;border:.0625rem solid red}</style><div class=f><div class=g>label</div><i>b</i></div>");
	doc_init(&d, 0);
	html_load_begin(&l, &d, "utf-8", 0);
	html_load_feed(&l, (const unsigned char *)h, strlen(h));
	html_load_end(&l);
	layout_run_m(&pg, &d, 600, TCS_UTF8, 0, 0, NULL, &m);
	runs++;
	for (i = 0, bad = 0; i < (int)pg.nboxes; i++)
		if (pg.boxes[i].w > bad)
			bad = pg.boxes[i].w;
	if (bad != 52) {
		fails++;
		printf("FAIL a grid in a row: %d wide, not 52\n", bad);
	}
	layout_free(&pg);
	doc_free(&d);
#endif
}

/* with proportional fonts the columns line up to the pixel: spacers */
static void check_grid_pixels(void)
{
	static struct html_load l;
	static const struct lmetrics m = { fake_w, fake_h, NULL, 10, NULL, NULL };
	const char *html = "<table><tr><td>a<td>b</tr><tr><td>abc<td>d</table>";
	struct page pg;
	struct doc d;
	unsigned long ln;
	int bad = 0;

	doc_init(&d, 0);
	html_load_begin(&l, &d, "utf-8", 0);
	html_load_feed(&l, (const unsigned char *)html, strlen(html));
	html_load_end(&l);
	layout_run_m(&pg, &d, 300, TCS_UTF8, 0, 0, NULL, &m);
	/* each line: a cell's text, a gap to 40 px, the next cell's: 50 px */
	for (ln = 0; ln < pg.nlines; ln++) {
		const struct lline *li = &pg.lines[ln];
		unsigned long off = li->off, end = off + li->len, sp = li->span;
		int w = li->indent;

		while (off < end) {
			unsigned long next = end;

			sp = layout_span_at(&pg, sp, off);
			if (sp + 1 < pg.nspans && pg.spans[sp + 1].off < end)
				next = pg.spans[sp + 1].off;
			w += pg.spans[sp].face & LF_IMAGE ?
				layout_images_w(&pg, pg.text + off, (int)(next - off))
				: (int)(next - off) * 10;
			off = next;
		}
		if (w != 50)
			bad++;
	}
	runs++;
	if (pg.nlines != 2 || bad) {
		fails++;
		printf("FAIL grid pixels: %lu lines, %d not 50 px wide\n", pg.nlines, bad);
	}
	layout_free(&pg);
	doc_free(&d);
}

/* every <img> 20 x 100 */
static int fake_img(void *ctx, nodeid node, int *w, int *h)
{
	(void)ctx;
	(void)node;
	*w = 20;
	*h = 100;
	return 1;
}

static void lay_px(const char *html, struct page *pg, struct doc *d)
{
	static struct html_load l;
	static const struct lmetrics m = { fake_w, fake_h, NULL, 10, fake_img, NULL };

	doc_init(d, 0);
	html_load_begin(&l, d, "utf-8", 0);
	html_load_feed(&l, (const unsigned char *)html, strlen(html));
	html_load_end(&l);
	layout_run_m(pg, d, 400, TCS_UTF8, 0, 0, NULL, &m);
}

static const struct lbox *box_bg(const struct page *pg, unsigned long bg);

/* pictures (20 x 100) at the size style sheets say */
static void check_img_sizes(void)
{
	static const struct {
		const char *html;
		int w, h;		/* 0: no picture */
		int cover;
	} t[] = {
		{ "<img src=x>", 20, 100, 0 },
		{ "<img src=x width=40>", 40, 200, 0 },
		{ "<img src=x width=40 height=40 style='height:auto'>", 40, 200, 0 },
		{ "<img src=x width=40 height=40 style='width:auto;height:auto'>", 20, 100, 0 },
		{ "<img src=x style='width:50px'>", 50, 250, 0 },
		{ "<img src=x style='height:50px'>", 10, 50, 0 },
		{ "<img src=x width=5 height=5 style='width:30px;height:60px'>", 30, 60, 0 },
		{ "<img src=x style='width:50%'>", 200, 1000, 0 },
		{ "<img src=x style='max-width:100%;height:auto' width=900 height=4500>", 400, 2000, 0 },
		{ "<img src=x style='max-height:50px'>", 10, 50, 0 },
		{ "<img src=x style='max-width:10px;max-height:25px'>", 5, 25, 0 },
		{ "<img src=x style='min-width:40px'>", 40, 200, 0 },
		{ "<img src=x style='width:60px;max-width:30px;height:30px'>", 30, 30, 0 },
		{ "<img src=x style='width:60px;height:30px;object-fit:cover'>", 60, 30, 1 },
		{ "<img src=x style='width:60px;height:50px;object-fit:contain'>", 10, 50, 0 },
		{ "<img src=x style='width:60px;height:200px;object-fit:scale-down'>", 20, 100, 0 },
		{ "<img src=x style='width:0;height:10px'>", 0, 0, 0 },
		/* a % of what is as wide as its content: its own size */
		{ "<div style='float:left'><img src=x style='width:100%'></div>", 20, 100, 0 },
		{ "<table cellspacing=0 cellpadding=0><tr><td><img src=x style='max-width:100%'></table>",
			20, 100, 0 },
		{ "<div style='display:flex'><div style='width:80px'><img src=x style='width:100%'></div></div>",
			80, 400, 0 },
	};
	unsigned i;

	for (i = 0; i < sizeof t / sizeof *t; i++) {
		struct page pg;
		struct doc d;
		const struct limage *im;

		lay_px(t[i].html, &pg, &d);
		im = pg.nimages ? &pg.images[0] : NULL;
		runs++;
		if (t[i].w ? !im || im->w != t[i].w || im->h != t[i].h || im->cover != t[i].cover
			: im != NULL) {
			fails++;
			printf("FAIL picture size %s: %d x %d\n", t[i].html, im ? im->w : 0,
				im ? im->h : 0);
		}
		layout_free(&pg);
		doc_free(&d);
	}
}

/* sizes said by custom properties and calc(), margin-inline and the like,
 * flex boxes as wide as what is in them: where a red box is */
static void check_said(void)
{
	static const struct {
		const char *html;
		int x, w;		/* w 0: no box */
	} t[] = {
#define RED "background:#f00;height:10px"
		{ "<style>:root{--a:30px}.b{width:var(--a);" RED "}</style><div class=b></div>", 0, 30 },
		{ "<style>.b{width:var(--none,40px);" RED "}</style><div class=b></div>", 0, 40 },
		{ "<style>:root{--a:.5em;--b:var(--a)}.b{margin-left:12px;width:calc(4px*5 + 10px);"
			RED "}</style><div class=b></div>", 12, 30 },
		{ "<div style='width:calc((100px - 20px)/2);" RED "'></div>", 0, 40 },
		{ "<style>:root{--p:calc(1rem/16)}.b{width:calc(var(--p)*30);" RED "}</style><div class=b></div>", 0, 30 },
		{ "<ul style='display:flex;padding:0;list-style:none'><li style='width:9px;" RED "'></ul>", 0, 9 },
		{ "<div style='display:flex'><ul style='display:flex;padding:0;list-style:none'>"
			"<li style='width:9px;" RED "'></ul></div>", 0, 9 },
		{ "<div style='height:80px'><div style='height:50%'><div style='width:9px;height:50%;background:#f00'>"
			"</div></div></div>", 0, 9 },
		{ "<style>:root{--c:#0f0}.d{--c:#f00}.b{width:12px;height:9px;background-color:var(--c)}</style>"
			"<div class=d><p><div class=b></div></div>", 0, 12 },
		{ "<style>:root{--c:#f00}.d{--c:transparent}.b{width:12px;height:9px;background-color:var(--c)}</style>"
			"<div class=d><div class=b></div></div><div class=b style='width:7px'></div>", 0, 7 },
		{ "<html style='--w:23px'><style>.b{width:var(--w);" RED "}</style><div class=b></div>", 0, 23 },
		{ "<div style='width:calc(100% * .5);" RED "'></div>", 0, 200 },
		{ "<div style='margin-inline:20px 30px;" RED "'></div>", 20, 350 },
		{ "<div style='margin-inline-start:7px;width:9px;" RED "'></div>", 7, 9 },
		{ "<style>:root{--c:#f00}.b{width:8px;height:9px;background-color:var(--c)}</style>"
			"<div class=b></div>", 0, 8 },
		{ "<style>.b:not(:focus):not(:hover){width:8px;" RED "}</style><div class=b></div>", 0, 8 },
		{ "<style>*{box-sizing:border-box}</style><div style='width:50%;padding:0 10px;"
			"border:5px solid #00f;" RED "'></div>", 0, 200 },
		{ "<div style='display:flex'><div style='box-sizing:border-box;width:100px;"
			"padding:0 20px'>a</div><div style='width:5px;" RED "'></div></div>", 100, 5 },
#ifdef MANX_BIG
		{ "<style>[data-x=one]{width:6px;" RED "}[data-x=two]{width:7px}</style>"
			"<div data-x=one></div><div data-x=two></div>", 0, 6 },
		{ "<style>[aria-busy]{width:6px;" RED "}[data-x='a b']{margin-left:3px}</style>"
			"<div aria-busy data-x='a b'></div>", 3, 6 },
#endif
		/* a column in a row: no wider than its content, however centred */
		{ "<div style='display:flex'><div style='display:flex;flex-direction:column;"
			"align-items:center'><img src=x></div><div style='width:5px;" RED "'></div></div>",
			20, 5 },
		{ "<div style='display:flex'><div style='display:flex;justify-content:center'>"
			"<img src=x></div><div style='width:5px;" RED "'></div></div>", 20, 5 },
		/* text for screen readers: not shown */
		{ "<div style='display:flex'><span style='position:absolute;width:1px;height:1px;"
			"overflow:hidden'>hidden</span><div style='width:5px;" RED "'></div></div>", 0, 5 },
	};
	unsigned i;

	for (i = 0; i < sizeof t / sizeof *t; i++) {
		struct page pg;
		struct doc d;
		const struct lbox *b;

		lay_px(t[i].html, &pg, &d);
		b = box_bg(&pg, 0xff0000UL);
		runs++;
		if (b == NULL || b->x != t[i].x || b->w != t[i].w) {
			fails++;
			printf("FAIL said %s: at %d, %d wide\n", t[i].html, b ? b->x : -1,
				b ? b->w : 0);
		}
		layout_free(&pg);
		doc_free(&d);
	}
}

/* text-overflow: ellipsis (with nowrap and overflow hidden): one line,
 * cut with a mark where it doesn't fit; without the overflow hidden, or
 * with wrapping, nothing of the kind. (The fake font is 10 a byte: the
 * mark, three bytes, takes three letters' room) */
static void check_ellipsis(void)
{
	static const struct { const char *html, *want; } t[] = {
		{ "<div style='width:60px;white-space:nowrap;overflow:hidden;"
			"text-overflow:ellipsis'>aaaaaaa bbbbbbb</div>", "aaa\xe2\x80\xa6" },
		{ "<div style='width:60px;white-space:nowrap;overflow:hidden;"
			"text-overflow:ellipsis'>aaaa bbbbbbb</div>", "aaa\xe2\x80\xa6" },
		{ "<div style='width:60px;white-space:nowrap;overflow:hidden;"
			"text-overflow:ellipsis'>abc</div>", "abc" },
		{ "<div style='width:60px;white-space:nowrap;overflow:hidden;"
			"text-overflow:ellipsis'><b>aaaaaaa</b> bbbbbbb</div>", "aaa\xe2\x80\xa6" },
		{ "<div style='width:60px;white-space:nowrap;text-overflow:ellipsis'>"
			"aaaaaaa bbbbbbb</div>", NULL },
		{ "<div style='width:60px;overflow:hidden;text-overflow:ellipsis'>"
			"aaaaaaa bbbbbbb</div>", NULL },
	};
	size_t i;

	for (i = 0; i < sizeof t / sizeof t[0]; i++) {
		struct page pg;
		struct doc d;
		int ok;

		lay_px(t[i].html, &pg, &d);
		if (t[i].want == NULL)
			ok = pg.nlines >= 2;	/* (wrapped as ever) */
		else
			ok = pg.nlines == 1 && pg.lines[0].len == strlen(t[i].want)
				&& memcmp(pg.text + pg.lines[0].off, t[i].want, pg.lines[0].len) == 0;
		runs++;
		if (!ok) {
			fails++;
			printf("FAIL ellipsis %lu: %lu lines, \"%.*s\"\n", (unsigned long)i,
				pg.nlines, pg.nlines ? (int)pg.lines[0].len : 0,
				pg.nlines ? pg.text + pg.lines[0].off : "");
		}
		layout_free(&pg);
		doc_free(&d);
	}
}

/* white-space: nowrap: words together on a line, unless they never fit */
static void check_nowrap(void)
{
	struct page pg;
	struct doc d;
	unsigned long n[3];
	int i;
	static const char *const h[3] = {
		"<div style='width:300px'>aaaaaaaaaaaaaaaaaaaaaaaaaaaaa <span style='white-space:nowrap'>"
			"bbbbbb cccccc dddddd</span></div>",
		"<div style='width:60px;white-space:nowrap'>aaaaaaa bbbbbbb ccccccc ddddddd eeeeeee"
			" fffffff ggggggg</div>",
		"<div style='width:60px;white-space:nowrap'><p style='white-space:normal'>aaaaaaa"
			" bbbbbbb ccccccc ddddddd eeeeeee</div>" };

	for (i = 0; i < 3; i++) {
		lay_px(h[i], &pg, &d);
		n[i] = pg.nlines;
		if (i == 0 && (pg.nlines != 2 || pg.lines[1].len < 20))
			n[i] = 99;		/* (all three on the second line) */
		layout_free(&pg);
		doc_free(&d);
	}
	runs++;
	if (n[0] != 2 || n[1] < 2 || n[2] < 2) {
		fails++;
		printf("FAIL nowrap: %lu, %lu, %lu lines\n", n[0], n[1], n[2]);
	}
}

/* a flex item has the colour around it (its page has a palette of its own) */
static void check_item_color(void)
{
	struct page pg;
	struct doc d;
	unsigned long i;
	int ok = 0;

	lay_px("<p style='color:#112233'>a</p><p style='color:#223344'>b</p><div style='color:"
		"#445566;display:flex'><div style='display:flex'><div>item</div></div></div>",
		&pg, &d);
	for (i = 0; i < pg.nspans; i++)
		if (memcmp(pg.text + pg.spans[i].off, "item", 4) == 0)
			ok = pg.spans[i].color && pg.palette[pg.spans[i].color - 1] == 0x445566UL;
	runs++;
	if (!ok || pg.npalette != 3) {
		fails++;
		printf("FAIL flex item's colour (%d colours)\n", pg.npalette);
	}
	layout_free(&pg);
	doc_free(&d);
}

/* an icon and its label side by side stay so in centred text, on lines of
 * different heights (GitHub's tabs) */
static void check_icon_label(void)
{
	struct page pg;
	struct doc d;
	unsigned long i;
	int ink = -1, ok;

	lay_px("<div style='text-align:center;line-height:40px'><div style='display:flex'>"
		"<span><img src=x width=20 height=20></span><span>label</span></div></div>", &pg, &d);
	for (i = 0; i < pg.nlines; i++)
		if (pg.nimages && pg.images[0].line == i)
			ink = pg.lines[i].indent;
	ok = ink == 0;
	runs++;
	if (!ok) {
		fails++;
		printf("FAIL icon by its label: at %d\n", ink);
	}
	layout_free(&pg);
	doc_free(&d);
}

/* with fonts, a grid's cells stack their own lines: a tall picture beside
 * text no longer spaces the text out; backgrounds and borders are boxes */
static void check_grid_bands(void)
{
	struct page pg;
	struct doc d;
	unsigned long i;
	int ok;

	lay_px("<table cellspacing=0 cellpadding=0><tr><td valign=top><img src=x>"
		"<td valign=top>a<br>b<br>c<br>d<br>e</table>", &pg, &d);
	ok = pg.nlines == 5 && pg.heights[0].over >= 88;
	for (i = 0; ok && i < 4; i++)
		ok = pg.heights[i].height == 12;
	runs++;
	if (!ok) {
		fails++;
		printf("FAIL grid bands: %lu lines, first %d high reaching %d below\n",
			pg.nlines, pg.nlines ? pg.heights[0].height : -1,
			pg.nlines ? pg.heights[0].over : -1);
	}
	layout_free(&pg);
	doc_free(&d);

	/* not said: the shorter cell in the row's middle */
	lay_px("<table cellspacing=0 cellpadding=0><tr><td><img src=x><td>a</table>",
		&pg, &d);
	runs++;
	if (pg.nlines != 2 || pg.heights[0].height
		!= (pg.heights[0].height + pg.heights[1].height - 12) / 2) {
		fails++;
		printf("FAIL grid valign middle: %lu lines\n", pg.nlines);
	}
	layout_free(&pg);
	doc_free(&d);

	lay_px("<table border=1 bgcolor=\"#ffff99\"><tr><td bgcolor=navy>x</table>",
		&pg, &d);
	ok = pg.nboxes == 2 && pg.boxes[0].bg == 0xffff99UL && pg.boxes[0].border == 1
		&& pg.boxes[1].bg == 0x000080UL && pg.boxes[1].border == 1
		&& pg.boxes[1].x > pg.boxes[0].x
		&& pg.boxes[1].x + pg.boxes[1].w < pg.boxes[0].x + pg.boxes[0].w
		&& pg.boxes[1].dy > 0 && pg.boxes[1].h < pg.boxes[0].h;
	for (i = 0; ok && i < pg.nspans; i++)
		if (pg.spans[i].off < pg.text_len && pg.text[pg.spans[i].off] == 'x')
			ok = (pg.spans[i].attr & SA_ONDARK) != 0;
	runs++;
	if (!ok) {
		fails++;
		printf("FAIL grid boxes: %lu boxes\n", pg.nboxes);
	}
	layout_free(&pg);
	doc_free(&d);
}

/* the box of colour bg in pg, or NULL */
static const struct lbox *box_bg(const struct page *pg, unsigned long bg)
{
	unsigned long i;

	for (i = 0; i < pg->nboxes; i++)
		if (pg->boxes[i].bg == bg)
			return &pg->boxes[i];
	return NULL;
}

/* Acid1's floats, to the pixel */
static void check_acid1_floats(void)
{
	struct page pg;
	struct doc d;
	const struct lbox *b;
	unsigned long i;
	long top = 0;

	/* a percentage rounds: 41.17% of 340 is 140, not 139 */
	lay_px("<div style='width:340px'><p style='float:left;width:41.17%;"
		"margin:0;background:#f00'>a</p><p style='float:left;width:10px'>b</p>"
		"</div>", &pg, &d);
	b = box_bg(&pg, 0xff0000UL);
	runs++;
	if (b == NULL || b->w != 140) {
		fails++;
		printf("FAIL percentage rounds: %d wide\n", b ? b->w : -1);
	}
	layout_free(&pg);
	doc_free(&d);

	/* a float as tall as it says, though its floats' bottom margins
	 * reach lower */
	lay_px("<div style='float:left;width:300px;height:50px;background:#f00'>"
		"<p style='float:left;width:20px;height:20px;margin:0 0 40px'>a</p>"
		"<p style='float:left;width:20px;height:20px;margin:0'>b</p></div>"
		"<div style='float:left;width:10px'>c</div>", &pg, &d);
	b = box_bg(&pg, 0xff0000UL);
	runs++;
	if (b == NULL || b->h != 50) {
		fails++;
		printf("FAIL float's height: %ld high\n", b ? b->h : -1L);
	}
	layout_free(&pg);
	doc_free(&d);

	/* a box of floats alone: its bottom padding beside them, what
	 * clears them right below them */
	lay_px("<div style='padding:5px'><p style='float:left;width:50px;"
		"height:30px;margin:0'>a</p><p style='float:left;width:50px;"
		"height:30px;margin:0'>b</p></div><p style='clear:both;margin:0'>t", &pg, &d);
	for (i = 0; i + 1 < pg.nlines; i++)
		top += pg.heights[i].height;
	runs++;
	if (pg.nlines < 2 || top != 35) {
		fails++;
		printf("FAIL floats' box padding: text at %ld, not 35\n", top);
	}
	layout_free(&pg);
	doc_free(&d);
}

/* min-width, max-width, min-height, max-height: the box of colour bg in
 * html laid 400 wide is at x, w wide, h high (-1: any) */
static void check_minmax(const char *name, const char *html, unsigned long bg,
	int x, int w, long h)
{
	struct page pg;
	struct doc d;
	const struct lbox *b;

	lay_px(html, &pg, &d);
	b = box_bg(&pg, bg);
	runs++;
	if (b == NULL || (x >= 0 && b->x != x) || (w >= 0 && b->w != w)
		|| (h >= 0 && b->h != h)) {
		fails++;
		printf("FAIL %s: x=%d w=%d h=%ld, not %d %d %ld\n", name, b ? b->x : -1,
			b ? b->w : -1, b ? b->h : -1L, x, w, h);
	}
	layout_free(&pg);
	doc_free(&d);
}

/* the box with background bg: at x, w wide, h tall, its top at top
 * (-1: not checked) */
static void check_box(const char *name, const char *html, unsigned long bg,
	int x, int w, long h, long top)
{
	struct page pg;
	struct doc d;
	const struct lbox *b;
	const long *t;
	long got_top = -1;

	lay_px(html, &pg, &d);
	b = box_bg(&pg, bg);
	t = layout_tops(&pg);
	if (b && t)
		got_top = t[b->line] + b->dy;
	runs++;
	if (b == NULL || (x >= 0 && b->x != x) || (w >= 0 && b->w != w)
		|| (h >= 0 && b->h != h) || (top >= 0 && got_top != top)) {
		fails++;
		printf("FAIL %s: x=%d w=%d h=%ld top=%ld, not %d %d %ld %ld\n", name,
			b ? b->x : -1, b ? b->w : -1, b ? b->h : -1L, got_top, x, w, h, top);
	}
	layout_free(&pg);
	doc_free(&d);
}

/* line n of html laid out with (fake) metrics is want */
static void check_text(const char *name, const char *html, unsigned long n, const char *want)
{
	struct page pg;
	struct doc d;
	int ok;

	char got[64];
	size_t i, k = 0;

	lay_px(html, &pg, &d);
	/* (its text, the spacers' control bytes left out) */
	if (n < pg.nlines)
		for (i = 0; i < pg.lines[n].len && k < sizeof got - 1; i++)
			if ((unsigned char)pg.text[pg.lines[n].off + i] >= 0x20)
				got[k++] = pg.text[pg.lines[n].off + i];
	got[k] = '\0';
	ok = n < pg.nlines && strcmp(got, want) == 0;
	runs++;
	if (!ok) {
		fails++;
		printf("FAIL %s: line %lu is \"%s\", not \"%s\"\n", name, n, got, want);
	}
	layout_free(&pg);
	doc_free(&d);
}

/* flex containers and grids: where their items' boxes land (fake
 * metrics: 10 px a byte, lines 12 high, the page 400 wide) */
static void check_flexgrid(void)
{
	struct page pg;
	struct doc d;
	int ok;

#define R "<div style='width:100px;height:10px;background:#f00'></div>"
#define B "<div style='width:100px;height:10px;background:#00f'></div>"
#define G "<div style='width:100px;height:10px;background:#0f0'></div>"
	/* a row: side by side */
	/* an empty float shrinks to nothing: all the room is the text's */
	check_text("float: an empty one", "<div style='float:right'></div>"
		"<div style='margin:0 -8px'>ab cd ef gh</div>", 0, "ab cd ef gh");
	check_text("float: an empty one, a flex row beside it",
		"<div style='float:right;display:flex'></div>"
		"<div style='display:flex;margin:0 -8px'>ab cd ef gh</div>", 0, "ab cd ef gh");
	check_text("float: an empty left one", "<div style='float:left'></div>"
		"<div style='display:flex'>ab cd ef gh</div>", 0, "ab cd ef gh");
	check_box("float: an empty one's padding", "<div style='float:right;padding:5px;"
		"background:#f00'></div><div>ab</div>", 0xff0000, 390, 10, 10, 0);
	check_box("flex: the second beside the first", "<div style='display:flex'>" R B "</div>",
		0xffUL, 100, 100, 10, 0);
	check_box("flex: the container", "<div style='display:flex;background:#0f0'>" R B
		"</div>", 0xff00UL, 0, 400, 10, 0);
	/* flex: 1 shares the room; gap */
	check_box("flex: grow", "<div style='display:flex'><div style='flex:1;height:10px;"
		"background:#f00'></div><div style='flex:1;height:10px;background:#00f'></div>"
		"</div>", 0xffUL, 200, 200, 10, 0);
	check_box("flex: grow 2:1", "<div style='display:flex'><div style='flex:2;height:10px;"
		"background:#f00'></div><div style='flex:1;height:10px;background:#00f'></div>"
		"</div>", 0xff0000UL, 0, 266, 10, 0);
	check_box("flex: gap", "<div style='display:flex;gap:20px'><div style='flex:1;"
		"height:10px;background:#f00'></div><div style='flex:1;height:10px;"
		"background:#00f'></div></div>", 0xffUL, 210, 190, 10, 0);
	check_box("flex: basis", "<div style='display:flex'><div style='flex:0 0 150px;"
		"height:10px;background:#f00'></div>" B "</div>", 0xffUL, 150, 100, 10, 0);
	/* shrink: two of 300 in 400 */
	check_box("flex: shrink", "<div style='display:flex'><div style='width:300px;"
		"height:10px;background:#f00'>ab</div><div style='width:300px;height:10px;"
		"background:#00f'>cd</div></div>", 0xffUL, 200, 200, -1, 0);
	check_box("flex: shrink 0", "<div style='display:flex'><div style='width:300px;"
		"flex-shrink:0;height:10px;background:#f00'>ab</div><div style='width:300px;"
		"height:10px;background:#00f'>cd</div></div>", 0xffUL, 300, 100, -1, 0);
	/* justify-content */
	check_box("flex: flex-end", "<div style='display:flex;justify-content:flex-end'>" R B
		"</div>", 0xff0000UL, 200, 100, 10, 0);
	check_box("flex: center", "<div style='display:flex;justify-content:center'>" R B
		"</div>", 0xff0000UL, 100, 100, 10, 0);
	check_box("flex: space-between", "<div style='display:flex;justify-content:"
		"space-between'>" R B "</div>", 0xffUL, 300, 100, 10, 0);
	check_box("flex: space-around", "<div style='display:flex;justify-content:"
		"space-around'>" R B "</div>", 0xff0000UL, 50, 100, 10, 0);
	check_box("flex: space-evenly", "<div style='display:flex;justify-content:"
		"space-evenly'>" R B G "</div>", 0xffUL, 150, 100, 10, 0);
	check_box("flex: margin-left auto", "<div style='display:flex'>" R
		"<div style='margin-left:auto;width:100px;height:10px;background:#00f'></div>"
		"</div>", 0xffUL, 300, 100, 10, 0);
	check_box("flex: row-reverse", "<div style='display:flex;flex-direction:row-reverse'>"
		R B "</div>", 0xff0000UL, 300, 100, 10, 0);
	/* wrapping: the third on the next line */
	check_box("flex: wrap", "<div style='display:flex;flex-wrap:wrap'>"
		"<div style='width:150px;height:10px;background:#f00'></div>"
		"<div style='width:150px;height:10px;background:#f00'></div>"
		"<div style='width:150px;height:10px;background:#00f'></div></div>",
		0xffUL, 0, 150, 10, 10);
	check_box("flex: wrap, row gap", "<div style='display:flex;flex-wrap:wrap;gap:8px'>"
		"<div style='width:150px;height:10px;background:#f00'></div>"
		"<div style='width:150px;height:10px;background:#f00'></div>"
		"<div style='width:150px;height:10px;background:#00f'></div></div>",
		0xffUL, 0, 150, 10, 18);
	/* nowrap, but the words don't fit: wraps all the same */
	check_box("flex: too narrow wraps", "<div style='display:flex'>"
		"<div style='background:#f00'>aaaaaaaaaaaaaaaaaaaa</div>"
		"<div style='background:#f00'>aaaaaaaaaaaaaaaaaaaa</div>"
		"<div style='background:#00f'>aaaaaaaaaaaaaaaaaaaa</div></div>",
		0xffUL, 0, 200, 12, 12);
	/* across: stretched to the tallest; or at the top, middle, bottom */
	check_box("flex: stretch", "<div style='display:flex'><div style='width:100px;"
		"background:#f00'>a</div><div style='width:100px;height:30px;background:#00f'>"
		"</div></div>", 0xff0000UL, 0, 100, 30, 0);
	check_box("flex: flex-start", "<div style='display:flex;align-items:flex-start'>"
		"<div style='width:100px;background:#f00'>a</div><div style='width:100px;"
		"height:30px;background:#00f'></div></div>", 0xff0000UL, 0, 100, 12, 0);
	check_box("flex: align center", "<div style='display:flex;align-items:center'>" R
		"<div style='width:100px;height:30px;background:#00f'></div></div>",
		0xff0000UL, 0, 100, 10, 10);
	check_box("flex: align end", "<div style='display:flex;align-items:flex-end'>" R
		"<div style='width:100px;height:30px;background:#00f'></div></div>",
		0xff0000UL, 0, 100, 10, 20);
	check_box("flex: align-self", "<div style='display:flex'><div style='align-self:"
		"flex-end;width:100px;height:10px;background:#f00'></div><div style='width:100px;"
		"height:30px;background:#00f'></div></div>", 0xff0000UL, 0, 100, 10, 20);
	/* order */
	check_box("flex: order", "<div style='display:flex'>" R "<div style='order:-1;"
		"width:100px;height:10px;background:#00f'></div></div>", 0xffUL, 0, 100, 10, 0);
	/* a column: one below the other, the gap between; in the flow */
	check_box("flex column", "<div style='display:flex;flex-direction:column;gap:10px'>"
		"<div style='height:10px;background:#f00'></div><div style='height:10px;"
		"background:#00f'></div></div>", 0xffUL, 0, 400, 10, 20);
	check_box("flex column: centred", "<div style='display:flex;flex-direction:column;"
		"align-items:center'>" R B "</div>", 0xffUL, 150, 100, 10, 10);
	check_box("flex column: reverse", "<div style='display:flex;flex-direction:"
		"column-reverse'>" R B "</div>", 0xffUL, 0, 100, 10, 0);
	/* the items' margins, padding and borders are their own */
	check_box("flex: an item's margin", "<div style='display:flex'><div style='width:100px;"
		"height:10px;margin:5px;padding:5px;background:#f00'></div>" B "</div>",
		0xffUL, 120, 100, 10, 0);
	check_box("flex: an item's padding box", "<div style='display:flex'><div style="
		"'width:100px;height:10px;margin:5px;padding:5px;background:#f00'></div>" B
		"</div>", 0xff0000UL, 5, 110, 20, 5);
	/* display: contents: its children are the items */
	check_box("flex: display contents", "<div style='display:flex'><div style='display:"
		"contents'>" R B "</div></div>", 0xffUL, 100, 100, 10, 0);
	/* text in the items, and bare text as an item */
	check_text("flex: text", "<div style='display:flex;gap:20px'><div>ab</div><div>cd"
		"</div></div>", 0, "abcd");
	check_text("flex: bare text", "<div style='display:flex'>ab<div>cd</div></div>",
		0, "abcd");
	check_text("flex: a link's text", "<div style='display:flex'><a href=x>ab</a>"
		"<div>cd</div></div>", 0, "abcd");
	/* a link in an item */
	lay_px("<div style='display:flex'><div><a href='x' id=q>ab</a></div><div>cd</div></div>",
		&pg, &d);
	ok = pg.nlinks == 1 && pg.links[0].line == 0 && layout_anchor(&pg, "q") == 0;
	runs++;
	if (!ok) {
		fails++;
		printf("FAIL flex: a link and an anchor in an item (%lu links)\n", pg.nlinks);
	}
	layout_free(&pg);
	doc_free(&d);
	/* without metrics: blocks */
	check("flex in a terminal", "<div style='display:flex'><div>ab</div><div>cd</div></div>",
		40, TCS_ASCII, "ab\ncd\n");

	/* grids */
	check_box("grid: px and fr", "<div style='display:grid;grid-template-columns:100px 1fr'>"
		"<div style='height:10px;background:#f00'></div><div style='height:10px;"
		"background:#00f'></div></div>", 0xffUL, 100, 300, 10, 0);
	check_box("grid: repeat, gap", "<div style='display:grid;grid-template-columns:"
		"repeat(2, 1fr);gap:20px'><div style='height:10px;background:#f00'></div>"
		"<div style='height:10px;background:#00f'></div></div>", 0xffUL, 210, 190, 10, 0);
	check_box("grid: fr shares", "<div style='display:grid;grid-template-columns:1fr 3fr'>"
		"<div style='height:10px;background:#f00'></div><div style='height:10px;"
		"background:#00f'></div></div>", 0xffUL, 100, 300, 10, 0);
	check_box("grid: auto-fill", "<div style='display:grid;grid-template-columns:"
		"repeat(auto-fill, 100px)'>" R R R R B "</div>", 0xffUL, 0, 100, 10, 10);
	check_box("grid: auto-fill, minmax", "<div style='display:grid;grid-template-columns:"
		"repeat(auto-fill, minmax(150px, 1fr))'>" R "<div style='height:10px;"
		"background:#00f'></div></div>", 0xffUL, 200, 200, 10, 0);
	check_box("grid: auto-fit collapses", "<div style='display:grid;grid-template-columns:"
		"repeat(auto-fit, minmax(100px, 1fr))'>" R "<div style='height:10px;"
		"background:#00f'></div></div>", 0xffUL, 200, 200, 10, 0);
	check_box("grid: auto-fill leaves room", "<div style='display:grid;grid-template-"
		"columns:repeat(auto-fill, minmax(100px, 1fr))'>" R "<div style='height:10px;"
		"background:#00f'></div></div>", 0xffUL, 100, 100, 10, 0);
	check_box("grid: the second row", "<div style='display:grid;grid-template-columns:"
		"1fr 1fr'><div style='height:10px;background:#f00'></div><div style='height:30px;"
		"background:#f00'></div><div style='height:10px;background:#00f'></div></div>",
		0xffUL, 0, 200, 10, 30);
	check_box("grid: row gap", "<div style='display:grid;grid-template-columns:1fr 1fr;"
		"row-gap:7px'>" R R B "</div>", 0xffUL, 0, 100, 10, 17);
	/* spans, lines, areas */
	check_box("grid: column span", "<div style='display:grid;grid-template-columns:"
		"100px 100px 100px'><div style='grid-column:span 2;height:10px;background:#00f'>"
		"</div>" R "</div>", 0xffUL, 0, 200, 10, 0);
	check_box("grid: column lines", "<div style='display:grid;grid-template-columns:"
		"100px 100px 100px'><div style='grid-column:2 / 4;height:10px;background:#00f'>"
		"</div>" R "</div>", 0xffUL, 100, 200, 10, 0);
	check_box("grid: the rest after", "<div style='display:grid;grid-template-columns:"
		"100px 100px 100px'><div style='grid-column:2 / 4;height:10px;background:#f00'>"
		"</div>" B "</div>", 0xffUL, 0, 100, 10, 10);
	check_box("grid: dense fills the hole", "<div style='display:grid;grid-auto-flow:dense;"
		"grid-template-columns:100px 100px 100px'><div style='grid-column:2 / 4;"
		"height:10px;background:#f00'></div>" B "</div>", 0xffUL, 0, 100, 10, 0);
	check_box("grid: row span", "<div style='display:grid;grid-template-columns:"
		"100px 100px'><div style='grid-row:span 2;height:50px;background:#f00'></div>"
		R "<div style='height:10px;background:#00f'></div></div>", 0xffUL, 100, 100, 10, 10);
	check_box("grid: row span stretches the last row", "<div style='display:grid;"
		"grid-template-columns:100px 100px'><div style='grid-row:span 2;height:50px;"
		"background:#f00'></div>" G "<div style='background:#00f'>a</div></div>",
		0xffUL, 100, 100, 40, 10);
	check_box("grid: ... the container as tall", "<div style='display:grid;background:#0f0;"
		"grid-template-columns:100px 100px'><div style='grid-row:span 2;height:50px;"
		"background:#f00'></div>" B "<div style='height:10px;background:#00f'></div></div>",
		0xff00UL, 0, 400, 50, 0);
	check_box("grid: areas", "<div style='display:grid;grid-template-columns:100px 1fr;"
		"grid-template-areas:\"h h\" \"s m\"'><div style='grid-area:m;height:10px;"
		"background:#00f'></div><div style='grid-area:h;height:10px;background:#f00'>"
		"</div><div style='grid-area:s;height:10px;background:#0f0'></div></div>",
		0xffUL, 100, 300, 10, 10);
	check_box("grid: areas, the header", "<div style='display:grid;grid-template-columns:"
		"100px 1fr;grid-template-areas:\"h h\" \"s m\"'><div style='grid-area:m;height:10px;"
		"background:#00f'></div><div style='grid-area:h;height:10px;background:#f00'>"
		"</div><div style='grid-area:s;height:10px;background:#0f0'></div></div>",
		0xff0000UL, 0, 400, 10, 0);
	check_box("grid: grid-template shorthand", "<div style='display:grid;grid-template:"
		"\"a b\" 20px / 100px 1fr'><div style='background:#f00'></div><div style="
		"'background:#00f'></div></div>", 0xffUL, 100, 300, 20, 0);
	/* the rows' template and grid-auto-rows */
	check_box("grid: template rows", "<div style='display:grid;grid-template-columns:1fr;"
		"grid-template-rows:30px 30px'><div style='background:#f00'>a</div>"
		"<div style='background:#00f'>b</div></div>", 0xffUL, 0, 400, 30, 30);
	check_box("grid: auto rows", "<div style='display:grid;grid-template-columns:1fr;"
		"grid-auto-rows:25px'><div style='background:#f00'>a</div>"
		"<div style='background:#00f'>b</div></div>", 0xffUL, 0, 400, 25, 25);
	/* items in their cells */
	check_box("grid: justify-items center", "<div style='display:grid;grid-template-columns:"
		"200px 200px;justify-items:center'>" R B "</div>", 0xffUL, 250, 100, 10, 0);
	check_box("grid: justify-self end", "<div style='display:grid;grid-template-columns:"
		"200px 200px'>" R "<div style='justify-self:end;width:100px;height:10px;"
		"background:#00f'></div></div>", 0xffUL, 300, 100, 10, 0);
	check_box("grid: align-items end", "<div style='display:grid;grid-template-columns:"
		"200px 200px;align-items:end'><div style='height:30px;background:#f00'></div>"
		"<div style='height:10px;background:#00f'></div></div>", 0xffUL, 200, 200, 10, 20);
	check_box("grid: stretch", "<div style='display:grid;grid-template-columns:"
		"200px 200px'><div style='height:30px;background:#f00'></div>"
		"<div style='background:#00f'>a</div></div>", 0xffUL, 200, 200, 30, 0);
	/* auto-flow column */
	check_box("grid: auto-flow column", "<div style='display:grid;grid-auto-flow:column;"
		"grid-template-rows:20px 20px'><div style='background:#f00'>a</div>"
		"<div style='background:#f00'>b</div><div style='background:#00f'>c</div>"
		"<div style='background:#f00'>d</div></div>", 0xffUL, 200, 200, 20, 0);
	/* auto columns: their content, stretched to fill */
	check_box("grid: auto columns", "<div style='display:grid;grid-template-columns:"
		"auto auto'><div style='background:#f00'>a</div><div style='background:#00f'>abc"
		"</div></div>", 0xffUL, 190, 210, 12, 0);
	check_box("grid: max-content", "<div style='display:grid;grid-template-columns:"
		"max-content 1fr'><div style='background:#f00'>ab cd</div><div style="
		"'background:#00f'>x</div></div>", 0xffUL, 50, 350, 12, 0);
	check_box("grid: min-content", "<div style='display:grid;grid-template-columns:"
		"min-content 1fr'><div style='background:#f00'>ab cd</div><div style="
		"'background:#00f'>x</div></div>", 0xffUL, 20, 380, -1, 0);
	/* too narrow for its columns: blocks */
	check_box("grid: too narrow, as blocks", "<div style='display:grid;grid-template-"
		"columns:300px 300px'><div style='height:10px;background:#f00'></div>"
		"<div style='height:10px;background:#00f'></div></div>", 0xffUL, 0, 400, 10, 10);
	/* one column, no template: in cells still, one below the other */
	check_box("grid: one column", "<div style='display:grid;gap:10px'>" R B "</div>",
		0xffUL, 0, 100, 10, 20);
	/* a float that is a container: its items, and as wide as they are */
	check_box("float: a flex container", "<div style='float:left;display:flex;gap:10px;"
		"background:#0f0'>" R "<div style='width:50px;height:10px;background:#00f'>"
		"</div></div>x", 0xffUL, 110, 50, 10, 0);
	check_box("float: ... as wide as its items", "<div style='float:left;display:flex;"
		"gap:10px;background:#0f0'>" R "<div style='width:50px;height:10px;"
		"background:#00f'></div></div>x", 0xff00UL, 0, 160, 10, 0);
	/* nested: a flex row in a grid cell */
	check_box("grid: flex in a cell", "<div style='display:grid;grid-template-columns:"
		"200px 200px'><div style='display:flex'>" R "<div style='width:50px;height:10px;"
		"background:#00f'></div></div>" G "</div>", 0xffUL, 100, 50, 10, 0);
	/* text */
	check_text("grid: text", "<div style='display:grid;grid-template-columns:100px 1fr'>"
		"<div>ab</div><div>cd</div></div>", 0, "abcd");
	check("grid in a terminal", "<div style='display:grid'><div>ab</div><div>cd</div></div>",
		40, TCS_ASCII, "ab\ncd\n");
#undef R
#undef B
#undef G
}

/* the background picture of top page top whose url() is src: its
 * lbox.bgi, or 0 */
static unsigned bgi_of(const struct page *top, const char *src)
{
	unsigned long i;

	for (i = 0; i < top->nbgimgs; i++)
		if (strcmp(top->bgimgs[i].src, src) == 0)
			return (unsigned)i + 1;
	return 0;
}

/* how many of page pg's boxes have background picture k */
static int boxes_with(const struct page *pg, unsigned k)
{
	unsigned long i;
	int n = 0;

	for (i = 0; i < pg->nboxes; i++)
		n += k && pg->boxes[i].bgi == k;
	return n;
}

#ifdef MANX_SVG
/* an <svg> in the page: its text kept as its src, its size and colours */
static void check_svg_in_page(void)
{
	struct page pg;
	static struct doc d;
	static struct html_load l;
	static const struct lmetrics m = { fake_w, fake_h, NULL, 10, fake_img, NULL };
	static const char html[] = "<style>.i{width:24px;height:30px;color:#123456;"
		"fill:currentColor;stroke:#f00;stroke-width:1.5}.n{fill:none;font-size:32px}</style>"
		"<p><svg class=i viewBox='0 0 9 9'><g>50%<path d='M0 0' fill=red/>=</g><svg></svg></svg>a"
		"<svg class=n width=16 height=1em><path/></svg><svg width=5 height=5><b>out</b>";
	const char *v;
	size_t cut;
	int ok = 1;

	/* (fed in two pieces, cut everywhere) */
	for (cut = 0; cut < sizeof html && ok; cut++) {
		const struct limage *im;

		doc_init(&d, 0);
		d.img_w = 400;
		html_load_begin(&l, &d, "utf-8", 0);
		html_load_feed(&l, (const unsigned char *)html, cut);
		html_load_feed(&l, (const unsigned char *)html + cut, sizeof html - 1 - cut);
		html_load_end(&l);
		layout_run_m(&pg, &d, 400, TCS_UTF8, 0, 0, NULL, &m);
		im = pg.images;
		ok = pg.nimages == 2 && im[0].w == 24 && im[0].h == 30 && im[0].fg == 0x123456UL
			&& im[0].fill == 0x1123456UL && im[0].stroke == 0x1FF0000UL
			&& im[0].stroke_w == 15 && im[1].w == 16 && im[1].h == 32
			&& im[1].fill == CSS_BG_NONE && im[1].stroke == 0
			&& (v = doc_attr(&d, im[0].node, ATTR_SRC)) != NULL
			&& strcmp(v, "data:image/svg+xml,<svg class=\"i\" viewBox='0 0 9 9'><g>50%25"
				"<path d='M0 0' fill=\"red\"/>=</g><svg></svg></svg>") == 0;
		if (!ok)
			printf("FAIL svg in the page, cut at %lu: %lu images: %dx%d %lx %lx %lx %d,"
				" %dx%d %lx %lx [%s]\n", (unsigned long)cut, pg.nimages, im[0].w,
				im[0].h, im[0].fg, im[0].fill, im[0].stroke, im[0].stroke_w, im[1].w,
				im[1].h, im[1].fill, im[1].stroke, doc_attr(&d, im[0].node, ATTR_SRC));
		layout_free(&pg);
		doc_free(&d);
	}
	runs++;
	fails += !ok;
}

#define SVGS	1
#else
#define SVGS	0
#endif
/* background pictures: blocks', the page's, floats', layers', cells' */
static void check_bg_pics(void)
{
	struct page pg;
	struct doc d;
	const struct lbgimg *g;
	unsigned k;
	int ok;

	lay_px("<style>body{background:url(p.gif) fixed} .a{background:url(a.png) "
		"no-repeat 50% 10px;border:3px solid;padding:2px} .s{background:red url(i.svg)}"
		"</style><div class=a>x</div><div class=a>y</div><div class=s>z</div>", &pg, &d);
	k = bgi_of(&pg, "a.png");
	g = k ? &pg.bgimgs[k - 1] : NULL;
	ok = pg.page_bgi && pg.page_bgi == bgi_of(&pg, "p.gif")
		&& pg.bgimgs[pg.page_bgi - 1].fixed && pg.nbgimgs == 2 + SVGS
		&& g && g->rep == CSS_BR_NONE && g->pct[0] && g->pos[0] == 500
		&& !g->pct[1] && g->pos[1] == 10 && g->in[0] == 3 && g->in[3] == 3
		&& boxes_with(&pg, k) == 2 && box_bg(&pg, 0xff0000UL) != NULL
		&& (box_bg(&pg, 0xff0000UL)->bgi != 0) == SVGS;
	runs++;
	if (!ok) {
		fails++;
		printf("FAIL bg pics: blocks: %lu pictures, page's %u\n", pg.nbgimgs, pg.page_bgi);
	}
	layout_free(&pg);
	doc_free(&d);

	lay_px("<style>html{background:url(h.png)}</style><body style='background:url(b.png)'>"
		"<div style='float:left;width:50px;height:20px;background:url(f.png)'></div>t"
		"<div style='position:absolute;top:0;background:url(l.png)'>x</div>"
		"<table><tr><td><div style='background:url(c.png)'>c</div></table>", &pg, &d);
	ok = pg.page_bgi == bgi_of(&pg, "h.png") && pg.page_bgi
		&& boxes_with(&pg, bgi_of(&pg, "b.png")) == 1
		&& boxes_with(&pg, bgi_of(&pg, "f.png")) == 1
		&& boxes_with(&pg, bgi_of(&pg, "c.png")) == 1
		&& pg.nlayers == 1 && boxes_with(&pg.layers[0].pg, bgi_of(&pg, "l.png")) == 1
		&& pg.layers[0].pg.nbgimgs == 0;
	runs++;
	if (!ok) {
		fails++;
		printf("FAIL bg pics: floats, layers, cells: %lu pictures\n", pg.nbgimgs);
	}
	layout_free(&pg);
	doc_free(&d);
}

/* between the box with background bg1 and the one with bg2 below it: gap
 * pixels; and bg2's x and width (-1: any) */
static void check_gap(const char *name, const char *html, unsigned long bg1,
	unsigned long bg2, long gap, int x, int w)
{
	struct page pg;
	struct doc d;
	const struct lbox *a, *b;
	const long *t;
	long g = -99999;

	lay_px(html, &pg, &d);
	a = box_bg(&pg, bg1);
	b = box_bg(&pg, bg2);
	t = layout_tops(&pg);
	if (a && b && t)
		g = t[b->line] + b->dy - (t[a->line] + a->dy + a->h);
	runs++;
	if (g != gap || (b && x >= 0 && b->x != x) || (b && w >= 0 && b->w != w)) {
		fails++;
		printf("FAIL %s: gap %ld x=%d w=%d, not %ld %d %d\n", name, g,
			b ? b->x : -1, b ? b->w : -1, gap, x, w);
	}
	layout_free(&pg);
	doc_free(&d);
}

/* page p's layers as "id@line+dy,x" (fixed: "id@win+dy,x", from the
 * foot: "id@foot-dy,x"), their own in {} after, ";" between */
static void layers_str(const struct page *p, const struct doc *d, char *out, size_t n)
{
	unsigned long i;
	size_t o = strlen(out);

	for (i = 0; i < p->nlayers && o + 64 < n; i++) {
		const struct llayer *ly = &p->layers[i];
		const char *id = doc_attr(d, ly->node, ATTR_ID);

		if (ly->fixed == 1)
			o += (size_t)sprintf(out + o, "%s@win+%ld,%d", id ? id : "?", ly->dy, ly->x);
		else if (ly->fixed == 2)
			o += (size_t)sprintf(out + o, "%s@foot%ld,%d", id ? id : "?", ly->dy, ly->x);
		else
			o += (size_t)sprintf(out + o, "%s@%lu+%ld,%d", id ? id : "?", ly->line,
				ly->dy, ly->x);
		if (ly->pg.nlayers) {
			out[o++] = '{';
			out[o] = '\0';
			layers_str(&ly->pg, d, out, n);
			o = strlen(out);
			out[o++] = '}';
		}
		out[o++] = ';';
		out[o] = '\0';
	}
}

static void check_layers(const char *name, const char *html, const char *want)
{
	struct page pg;
	struct doc d;
	char got[512];

	lay_px(html, &pg, &d);
	got[0] = '\0';
	layers_str(&pg, &d, got, sizeof got);
	runs++;
	if (strcmp(got, want) != 0) {
		fails++;
		printf("FAIL %s\n  want %s\n  got  %s\n", name, want, got);
	}
	layout_free(&pg);
	doc_free(&d);
}

/* positioned elements: layers where CSS puts them (10 px a byte, lines 12
 * high, 400 wide) */
static void check_positioned(void)
{
	struct page pg;
	struct doc d;
	unsigned long i, k;
	int ok;

	/* by the padding box of the positioned box around: its border 4 */
	check_layers("absolute in relative",
		"<div style='position:relative;border:4px solid;height:100px'>"
		"<div id=a style='position:absolute;top:5px;left:6px'>a</div>"
		"<div id=b style='position:absolute;bottom:0;right:0;width:20px'>b</div>"
		"</div>", "a@0+9,10;b@0+92,376;");
	/* none around: the page's; where it would have been when not said */
	check_layers("static position", "<p>abc <span id=s style='position:absolute;left:50px'>"
		"s</span>", "s@0+0,50;");
	/* one that says nowhere stays where it is, taking its room */
	check_layers("not placed", "<p>abc <span id=s style='position:absolute'>s</span>", "");
	check_layers("fixed", "<div id=f style='position:fixed;top:3px;left:4px'>f</div>"
		"<div id=g style='position:fixed;bottom:2px;right:0;width:30px'>g</div>",
		"f@win+3,4;g@foot-14,370;");
	/* moved: drawn moved, its room kept where it was */
	check_layers("relative", "<div id=r style='position:relative;top:5px;left:7px'>r</div>"
		"<div>after</div>", "r@0+5,7;");
	lay_px("<div id=r style='position:relative;top:5px'>r</div><div>after</div>", &pg, &d);
	runs++;
	if (pg.nlines < 2 || pg.heights[0].height != 12 || pg.lines[1].len != 5) {
		fails++;
		printf("FAIL relative keeps its room: %lu lines\n", pg.nlines);
	}
	layout_free(&pg);
	doc_free(&d);
	check_layers("sticky: where it is", "<div style='position:sticky;top:80px'>"
		"<div id=n style='position:absolute;top:1px;left:2px'>n</div>s</div>",
		"n@0+1,2;");
	{
		/* a fixed box a third of the window tall or more stays in the
		 * text (a window 120 high: 5 lines are 60) */
		static struct html_load l;
		static const struct lmetrics m = { fake_w, fake_h, NULL, 10, NULL, NULL, 120 };
		static const char html[] = "<div id=t style='position:fixed;top:0'>1<br>2<br>3"
			"<br>4<br>5</div><div id=s style='position:fixed;top:0'>1</div>";
		char got[128];

		doc_init(&d, 0);
		html_load_begin(&l, &d, "utf-8", 0);
		html_load_feed(&l, (const unsigned char *)html, strlen(html));
		html_load_end(&l);
		layout_run_m(&pg, &d, 400, TCS_UTF8, 0, 0, NULL, &m);
		got[0] = '\0';
		layers_str(&pg, &d, got, sizeof got);
		runs++;
		if (strcmp(got, "s@win+0,0;") != 0 || pg.nlines < 5) {
			fails++;
			printf("FAIL tall fixed: %s, %lu lines\n", got, pg.nlines);
		}
		layout_free(&pg);
		doc_free(&d);
	}
	/* in a positioned inline one: by where it starts (Debian's dates) */
	check_layers("in an inline", "<p>Date: <span style='display:inline-block;"
		"position:relative;width:40px'><span id=m style='display:block;"
		"position:absolute;left:0;right:0'>Sep</span></span> news",
		"m@0+0,50;");
	/* in a moved one: its own layer's */
	check_layers("nested", "<div id=r style='position:relative;left:10px'>"
		"<div id=n style='position:absolute;top:1px;left:2px'>n</div>r</div>",
		"r@0+0,10{n@0+1,2;};");
	/* shrunk to fit: a right float in it is as wide as it is */
	lay_px("<div style='position:absolute;top:0;left:0;background:red'>"
		"<span style='float:right;width:96px;height:12px'></span></div>", &pg, &d);
	runs++;
	if (pg.nlayers != 1 || pg.layers[0].pg.nboxes == 0
		|| pg.layers[0].pg.boxes[0].w != 96 || pg.layers[0].pg.boxes[0].h != 12) {
		fails++;
		printf("FAIL shrink to fit a float: %lu layers, %d x %ld\n", pg.nlayers,
			pg.nlayers ? pg.layers[0].pg.boxes[0].w : 0,
			pg.nlayers ? pg.layers[0].pg.boxes[0].h : 0);
	}
	layout_free(&pg);
	doc_free(&d);
	/* text "visually hidden" stays in the text; one in a table's cell
	 * stays in the cell */
	check_layers("visually hidden", "<p>a<span style='position:absolute;width:1px;"
		"overflow:hidden'>b</span>c", "");
	check_layers("in a cell", "<table><tr><td><div style='position:absolute;top:0'>t"
		"</div></table>", "");
	/* a layer's links are the page's, in the order of where they are */
	lay_px("<p><a href=1>one</a><div style='position:absolute;top:0'><a href=2>two</a>"
		"</div><p><a href=3>three</a>", &pg, &d);
	ok = pg.nlinks == 3 && pg.nlayers == 1;
	for (i = 0; ok && i < pg.layers[0].pg.nspans; i++)
		if ((k = pg.layers[0].pg.spans[i].link) != 0)
			ok = strcmp(doc_attr(&d, pg.links[k - 1].node, ATTR_HREF), "2") == 0;
	runs++;
	if (!ok) {
		fails++;
		printf("FAIL layer links: %lu links, %lu layers\n", pg.nlinks, pg.nlayers);
	}
	layout_free(&pg);
	doc_free(&d);
}

/* page pg has a box filled bg, a border's side (1 + top...) cut where it
 * meets the sides c0 and c1 wide? */
static int has_side(const struct page *pg, unsigned long bg, int side, int c0, int c1)
{
	unsigned long i;

	for (i = 0; i < pg->nboxes; i++)
		if (pg->boxes[i].bg == bg && pg->boxes[i].side == side
			&& pg->boxes[i].cut[0] == c0 && pg->boxes[i].cut[1] == c1)
			return 1;
	return 0;
}

/* what Acid2 asks of boxes */
/* two boxes side by side: bg1's x and width, bg2 right after it and
 * width w2 (-1: any) */
static void check_pair(const char *name, const char *html, unsigned long bg1,
	unsigned long bg2, int x1, int w1, int w2)
{
	struct page pg;
	struct doc d;
	const struct lbox *a, *b;

	lay_px(html, &pg, &d);
	a = box_bg(&pg, bg1);
	b = box_bg(&pg, bg2);
	runs++;
	if (a == NULL || b == NULL || a->x != x1 || (w1 >= 0 && a->w != w1)
		|| b->x != a->x + a->w || (w2 >= 0 && b->w != w2)) {
		fails++;
		printf("FAIL %s: %d+%d, %d+%d\n", name, a ? a->x : -1, a ? a->w : -1,
			b ? b->x : -1, b ? b->w : -1);
	}
	layout_free(&pg);
	doc_free(&d);
}

/* HTML tables: width=, cells' widths, backgrounds from sheets */
static void check_table_widths(void)
{
	struct page pg;
	struct doc d;
	int ok;

	check_pair("table width=100%", "<table width=100% cellspacing=0 cellpadding=0>"
		"<tr><td bgcolor=#f00>ab<td bgcolor=#00f>abcdef</table>", 0xff0000UL, 0xffUL,
		0, -1, -1);
	check_minmax("table width=100%: all of it", "<table width=100% cellspacing=0 "
		"cellpadding=0 bgcolor=#0f0><tr><td>ab<td>abcdef</table>", 0xff00UL, 0, 400, -1);
	check_pair("a cell's width=", "<table width=300 cellspacing=0 cellpadding=0><tr>"
		"<td width=100 bgcolor=#f00>a<td bgcolor=#00f>b</table>", 0xff0000UL, 0xffUL,
		0, 100, 200);
	check_pair("a cell's 100% first", "<table width=100% cellspacing=0 cellpadding=0>"
		"<tr><td width=100 bgcolor=#f00>a<td width=100% bgcolor=#00f>b</table>",
		0xff0000UL, 0xffUL, 0, 10, 390);
	check_pair("a table width= inside: no narrower", "<table width=100% cellspacing=0 "
		"cellpadding=0><tr><td bgcolor=#f00><table width=200><tr><td>a b c</table>"
		"<td width=100% bgcolor=#00f>x</table>", 0xff0000UL, 0xffUL, 0, 200, 200);
	check_minmax("cellpadding and cellspacing", "<table cellspacing=4 cellpadding=3>"
		"<tr><td bgcolor=#f00>ab<td>c</table>", 0xff0000UL, 4, 26, 18);
	/* the sheet's backgrounds; background= */
	lay_px("<style>.h{background:#f00}</style><table><tr><td class=h>a<td "
		"background=t.gif>b</table>", &pg, &d);
	ok = box_bg(&pg, 0xff0000UL) != NULL && boxes_with(&pg, bgi_of(&pg, "t.gif")) == 1;
	runs++;
	if (!ok) {
		fails++;
		printf("FAIL cells' backgrounds from the sheet, background=\n");
	}
	layout_free(&pg);
	doc_free(&d);
}

static void check_acid2_boxes(void)
{
	struct page pg;
	struct doc d;
	int ok;

	/* height: what overflows (no text) runs over what follows; text
	 * pushes on */
	check_minmax("overflow: a picture", "<div style='height:20px;background:#f00'>"
		"<img src=x></div>", 0xff0000UL, -1, -1, 20);
	check_gap("overflow: what follows", "<div style='height:20px;background:#f00'>"
		"<img src=x></div><div style='background:#00f'>b</div>", 0xff0000UL, 0xffUL,
		0, -1, -1);
	check_minmax("overflow: text pushes on", "<div style='height:5px;background:#f00'>"
		"text</div>", 0xff0000UL, -1, -1, 12);
	check_minmax("overflow: max-height", "<div style='max-height:30px;background:#f00'>"
		"<img src=x></div>", 0xff0000UL, -1, -1, 30);
	/* clearance: at the float's foot, its margin spent there; or where its
	 * margin puts it, below that */
	check_gap("clearance", "<div style='float:left;width:50px;height:40px;background:#f00'>"
		"</div><div style='clear:both;margin-top:30px;background:#00f'>b</div>",
		0xff0000UL, 0xffUL, 0, -1, -1);
	check_gap("clearance less than the margin", "<div style='float:left;width:50px;"
		"height:40px;background:#f00'></div><div style='clear:both;margin-top:60px;"
		"background:#00f'>b</div>", 0xff0000UL, 0xffUL, 20, -1, -1);
	/* a float's negative top margin, nothing in it: above the line */
	check_gap("float, negative margin", "<div style='margin-bottom:40px;background:#f00'>"
		"a</div><div style='float:left;margin-top:-20px;width:10px;height:10px;"
		"background:#00f'></div>", 0xff0000UL, 0xffUL, 20, -1, -1);
	/* a CSS table: a row of cells, as tall as the tallest, the table
	 * around them */
	check_minmax("css table: a cell", "<div style='display:table;background:#0f0'>"
		"<div style='display:table-cell;width:30px;height:10px;background:#f00'></div>"
		"<div style='display:table-cell;width:20px;height:25px;background:#00f'></div>"
		"</div>", 0xff0000UL, 0, 30, 25);
	check_minmax("css table: the next", "<div style='display:table;background:#0f0'>"
		"<div style='display:table-cell;width:30px;height:10px;background:#f00'></div>"
		"<div style='display:table-cell;width:20px;height:25px;background:#00f'></div>"
		"</div>", 0xffUL, 30, 20, 25);
	check_minmax("css table: the table", "<div style='display:table;background:#0f0'>"
		"<div style='display:table-cell;width:30px;height:10px;background:#f00'></div>"
		"<div style='display:table-cell;width:20px;height:25px;background:#00f'></div>"
		"</div>", 0xff00UL, 0, 50, 25);
	check_minmax("css table: as wide as it says", "<div style='display:table;width:100%;"
		"background:#0f0'><div style='display:table-cell;background:#f00'>ab</div>"
		"<div style='display:table-cell;background:#00f'>abcdef</div></div>",
		0xff0000UL, 0, 100, -1);
	/* borders of two colours meet on the diagonal (the right one meets
	 * its own colour only: a rectangle) */
	lay_px("<div style='border:10px solid #f00;border-left:5px solid #00f;width:20px;"
		"height:20px'></div>", &pg, &d);
	ok = has_side(&pg, 0xff0000UL, 1, 5, 10) && has_side(&pg, 0xffUL, 4, 10, 10)
		&& has_side(&pg, 0xff0000UL, 3, 5, 10) && has_side(&pg, 0xff0000UL, 0, 0, 0);
	runs++;
	if (!ok) {
		fails++;
		printf("FAIL borders mitred\n");
	}
	layout_free(&pg);
	doc_free(&d);
	/* a picture's padding, border and background (Acid2's eyes) */
	lay_px("<img src=x style='padding:0 5px 0 3px;border-right:4px solid #f00;"
		"background:#00f'>", &pg, &d);
	ok = box_bg(&pg, 0xffUL) && box_bg(&pg, 0xffUL)->w == 32 && box_bg(&pg, 0xffUL)->h == 100
		&& box_bg(&pg, 0xffUL)->kind == LBOX_INLINE && box_bg(&pg, 0xff0000UL)
		&& box_bg(&pg, 0xff0000UL)->x == box_bg(&pg, 0xffUL)->x + 28;
	runs++;
	if (!ok) {
		fails++;
		printf("FAIL picture's box\n");
	}
	layout_free(&pg);
	doc_free(&d);
	/* drawn as CSS paints: a float over a block after it */
	lay_px("<div style='float:left;width:20px;height:20px;background:#f00'></div>"
		"<div style='height:20px;background:#00f'></div>", &pg, &d);
	ok = box_bg(&pg, 0xff0000UL) && box_bg(&pg, 0xff0000UL)->kind == LBOX_FLOAT
		&& box_bg(&pg, 0xffUL) && box_bg(&pg, 0xffUL)->kind == LBOX_BLOCK;
	runs++;
	if (!ok) {
		fails++;
		printf("FAIL float over block\n");
	}
	layout_free(&pg);
	doc_free(&d);
	/* <object>: a picture, else what's in it */
	lay_px("<object data=a.png>no</object><object data=b.html>yes</object>", &pg, &d);
	ok = pg.nimages == 1 && strstr(pg.text, "yes") && !strstr(pg.text, "no");
	runs++;
	if (!ok) {
		fails++;
		printf("FAIL object: %lu pictures, text %.*s\n", pg.nimages, (int)pg.text_len,
			pg.text);
	}
	layout_free(&pg);
	doc_free(&d);
}

int main(void)
{
	check_acid2_boxes();
	check_table_widths();
	check_img_sizes();
	check_said();
	check_icon_label();
	check_item_color();
	check_nowrap();
	check_ellipsis();
	check_grid_bands();
#ifdef MANX_SVG
	check_svg_in_page();
#endif
	check_bg_pics();
	check_acid1_floats();
	check_minmax("max-width, in the middle", "<div style='max-width:100px;"
		"margin:0 auto;background:#f00'>x</div>", 0xff0000UL, 150, 100, -1);
	check_minmax("max-width, padding outside it", "<div style='max-width:50%;"
		"padding:0 10px;background:#f00'>x</div>", 0xff0000UL, 0, 220, -1);
	check_minmax("max-width wider than the room", "<div style='max-width:900px;"
		"background:#f00'>x</div>", 0xff0000UL, 0, 400, -1);
	check_minmax("min-width beats max-width", "<div style='width:50px;"
		"max-width:40px;min-width:60px;background:#f00'>x</div>", 0xff0000UL, 0, 60, -1);
	check_minmax("float shrunk, min-width", "<div style='float:left;min-width:80px;"
		"background:#f00'>a</div><div style='float:left'>b</div>", 0xff0000UL,
		-1, 80, -1);
	check_minmax("float, max-width", "<div style='float:left;width:300px;"
		"max-width:120px;background:#f00'>a</div><div style='float:left'>b</div>",
		0xff0000UL, -1, 120, -1);
	check_minmax("min-height", "<div style='min-height:50px;background:#f00'>x</div>",
		0xff0000UL, -1, -1, 50);
	check_minmax("max-height caps height", "<div style='height:100px;"
		"max-height:40px;background:#f00'>x</div>", 0xff0000UL, -1, -1, 40);
	check_minmax("min-height beats max-height", "<div style='max-height:20px;"
		"min-height:30px;background:#f00'>x</div>", 0xff0000UL, -1, -1, 30);
	/* negative margins: less the one above (no less than none); either
	 * side, wider */
	check_gap("margins: 30 and -10", "<div style='margin:0 0 30px;background:#f00'>a</div>"
		"<div style='margin:-10px 0 0;background:#00f'>b</div>", 0xff0000UL, 0xffUL,
		20, -1, -1);
	check_gap("margins: -10, 30 inside", "<div style='margin:0;background:#f00'>a</div>"
		"<div style='margin:-10px 0 0'><div style='margin:30px 0 0;background:#00f'>b"
		"</div></div>", 0xff0000UL, 0xffUL, 20, -1, -1);
	check_gap("margins: -10 alone", "<div style='margin:0;background:#f00'>a</div>"
		"<div style='margin:-10px 0 0;background:#00f'>b</div>", 0xff0000UL, 0xffUL,
		0, -1, -1);
	check_gap("margins: a row's sides", "<div style='margin:0;padding:0 20px;"
		"background:#f00'><div style='margin:0 -20px;background:#00f'>b</div></div>"
		"<p>x", 0xff0000UL, 0xffUL, -12, 0, 400);
	/* ::before as a block: its box (Acid2's nose: borders, no height) */
	check_minmax("::before, a block", "<style>div::before{content:'';display:block;"
		"border:10px solid #f00;border-top:0;height:0;width:30px}</style><div>x</div>",
		0xff0000UL, 40, 10, 10);
	check_gap("::after, clearfix", "<style>.c::after{content:'';display:table;clear:both}"
		"</style><div class=c><div style='float:left;height:50px;width:10px;"
		"background:#f00'></div></div><div style='background:#00f'>b</div>",
		0xff0000UL, 0xffUL, 0, -1, -1);
	/* foreign elements close themselves: what follows is the page's */
	check("svg/ and math/", "<p>before</p><svg/><p>after</p><math/><p>end</p>",
		40, TCS_ASCII, "before\n\nafter\n\nend\n");
	/* style="" as CSS reads it: whole property names, the later
	 * declaration wins (unless the earlier is !important), any case */
	check("style= display", "<p style=\"--x-display:none\">a</p>"
		"<p style=\"display:none;display:block\">b</p>"
		"<p style=\"display:none !important;display:block\">c</p>"
		"<p style=\"DISPLAY : NONE\">d</p><p>e</p>",
		40, TCS_ASCII, "a\n\nb\n\ne\n");
	check("wrap", "<p>The quick brown fox jumps over the lazy dog.", 16,
		TCS_ASCII, "The quick brown\nfox jumps over\nthe lazy dog.\n");
	check("word across elements", "<p>aaaa bbbb c<b>cc</b>c dd", 12,
		TCS_ASCII, "aaaa bbbb\ncccc dd\n");
	check("long word", "<p>abcdefghijklmnopqrstuvwxyz", 10, TCS_ASCII,
		"abcdefghij\nklmnopqrst\nuvwxyz\n");
	check("margins collapse", "<p>a</p><p>b</p><div><p>c</p></div>", 20,
		TCS_ASCII, "a\n\nb\n\nc\n");
	check("headings", "<h1>Title</h1><p>text", 20, TCS_ASCII,
		"Title\n\ntext\n");
	check("br", "<p>a<br>b<br><br>c", 20, TCS_ASCII, "a\nb\n\nc\n");
	check("ul nested", "<ul><li>one<li>two<ul><li>x</ul></ul>", 20,
		TCS_ASCII, "  * one\n  * two\n      + x\n");
	check("ol start type", "<ol start=3><li>c<li>d</ol><ol type=i>"
		"<li>i<li>ii</ol>", 20, TCS_ASCII,
		" 3. c\n 4. d\n\n i. i\nii. ii\n");
	check("item wraps under its text", "<ul><li>one two three four</ul>",
		12, TCS_ASCII, "  * one two\n    three\n    four\n");
	check("pre", "<pre>\n a  b\n\n\tc</pre>", 20, TCS_ASCII,
		" a  b\n\n        c\n");
	check("blockquote", "<blockquote>quoted text here</blockquote>", 14,
		TCS_ASCII, "    quoted\n    text here\n");
	check("hr", "<p>a<hr>b", 10, TCS_ASCII, "a\n\n----------\nb\n");
	check("table row one line", "<table><tr><td>1.<td><center>"
		"<a href=v><div></div></a></center><td>Title</table>", 30,
		TCS_ASCII, "1.  [v]  Title\n");
	check("cell with paragraphs", "<table><tr><td><p>one</p><p>two</p>"
		"</table>", 30, TCS_ASCII, "one\n\ntwo\n");
	check("hidden", "<p>a<span hidden>b</span><span style='display:"
		" none'>c</span>d", 20, TCS_ASCII, "ad\n");
	check("react streamed", "<div hidden id=S:0><p>shown</p></div>", 20,
		TCS_ASCII, "shown\n");
	check("form fields", "<form><input name=q size=6> <input type=submit"
		" value=Go> <input type=checkbox checked> <select><option>A"
		"<option selected>B</select></form>", 40, TCS_ASCII,
		"[______] [Go] [x] [B v]\n");
	check("img alt and empty links", "<p><img alt=Logo> <a href="
		"'http://host/'></a> <a href='/x/page.html'></a>", 40,
		TCS_ASCII, "[Logo] [host][page.html]\n");
	/* (no space between the two: the parser saw two empty links and
	 * nothing between them worth a space) */
	check("translit ascii", "<p>&ldquo;caf&eacute;&rdquo; &mdash; "
		"&hellip;", 40, TCS_ASCII, "\"cafe\" -- ...\n");
	check("latin1", "<p>caf&eacute;", 40, TCS_LATIN1, "caf\351\n");
	/* (10 columns is the narrowest layout) */
	check("utf8 wide", "<p>\xe4\xb8\xad\xe6\x96\x87\xe4\xb8\xad"
		"\xe6\x96\x87 abc", 10, TCS_UTF8, "\xe4\xb8\xad\xe6\x96\x87"
		"\xe4\xb8\xad\xe6\x96\x87\nabc\n");
	check("nbsp keeps words", "<p>aaaa bbbb&nbsp;cc", 10, TCS_ASCII,
		"aaaa\nbbbb cc\n");
	/* a rule in a table cell laid out as rows breaks the row's line;
	 * what was before it stays (it was lost: the rule's line was opened
	 * over it) */
	check("hr in a cell", "<table><tr><td>before<hr>after<td>nextnextnextnex"
		"</table>", 20, TCS_ASCII,
		"before\n--------------------\nafter\nnextnextnextnex\n");
	/* in a grid's cell the rule is as wide as the cell (and no wider:
	 * it doesn't keep the cells from sitting side by side) */
	check("hr in a grid cell", "<table><tr><td>before<hr>after<td>next</table>",
		20, TCS_ASCII, "before  next\n------\nafter\n");
	/* a table framing a page: side by side where there is room for it,
	 * as rows where there isn't (FRAME_MIN_EM) */
	check_line("frame wide", frame_page(0), 100, 0, "link 0   word0 word1 word2 "
		"word3 word4 word5 word6 word7 word8 word9 word10 word11 word12 word13");
	check_line("frame narrow", frame_page(0), 80, 0, "link 0");
	check_line("frame with a table in it", frame_page(1), 100, 0, "a  b     word0 "
		"word1 word2 word3 word4 word5 word6 word7 word8 word9 word10 word11 word12 "
		"word13");
	/* a grid in a centred block is centred as a block, not a line at a
	 * time */
	check("centred grid", "<center><table><tr><td>a<td>bb</tr><tr><td>ccc<td>d"
		"</table></center>", 30, TCS_ASCII, "           a    bb\n           ccc  d\n");
	check_links();
	/* tables of data as grids; those framing a page as rows */
	check("grid", "<table><tr><th>Name<th>Size</tr><tr><td>apple<td>12</tr>"
		"<tr><td>fig<td>3</tr></table>", 30, TCS_ASCII,
		"Name   Size\napple  12\nfig    3\n");
	check("grid wraps in its column", "<table><tr><td>key<td>a value that "
		"wraps here</table>", 20, TCS_ASCII, "key  a value that\n     wraps here\n");
	check("grid spans", "<table><tr><td colspan=2>wide<td>z</tr><tr><td>a<td>b"
		"<td>c</table>", 30, TCS_ASCII, "wide  z\na  b  c\n");
	check("grid rowspan", "<table><tr><td rowspan=2>two rows<td>a</tr><tr><td>b"
		"</table>", 30, TCS_ASCII, "two rows  a\n          b\n");
	check("grid caption", "<table><caption>Cap</caption><tr><td>a<td>b</table>"
		"<p>after", 30, TCS_ASCII, "Cap\na  b\n\nafter\n");
	check("one column: rows", "<table><tr><td>one</tr><tr><td>two</table>", 30,
		TCS_ASCII, "one\ntwo\n");
	check("a table holding a table: rows, the inner one a grid",
		"<table><tr><td>a<td><table><tr><td>x<td>y</table></table>", 30,
		TCS_ASCII, "a\n\nx  y\n");
	check("a cell framing a page: rows", "<table><tr><td>side<td><p>p1<p>p2<p>p3"
		"<p>p4<p>p5<p>p6<p>p7<p>p8<p>p9<p>p10<p>p11</table>", 30, TCS_ASCII,
		"side  p1\n\np2\n\np3\n\np4\n\np5\n\np6\n\np7\n\np8\n\np9\n\np10\n\np11\n");
	check("too wide for a grid: rows", "<table><tr><td>abcdefghijklmnop"
		"<td>qrstuvwxyz0123456</table>", 20, TCS_ASCII,
		"abcdefghijklmnop\nqrstuvwxyz0123456\n");
	check_grid_links();
	check_deep();
	check_grid_pixels();
	/* nor the space after it */
	{
		struct page pg;
		struct doc d;
		unsigned long i;
		int bad = 0;

		render("<p>by <a href=u>someone</a> today <b>bold</b> end", 40,
			TCS_ASCII, &pg, &d);
		runs++;
		for (i = 0; i < pg.nspans; i++) {
			unsigned long o = pg.spans[i].off;

			if ((pg.spans[i].link || pg.spans[i].attr)
				&& o < pg.text_len && pg.text[o] == ' ')
				bad = 1;
			if (!pg.spans[i].link && !pg.spans[i].attr && o > 0
				&& pg.text[o] != ' ' && o < pg.text_len
				&& pg.text[o - 1] == ' ' && i > 0
				&& (pg.spans[i - 1].link || pg.spans[i - 1].attr))
				bad = 1;
		}
		if (bad) {
			fails++;
			printf("FAIL a space is part of a link or bold run\n");
		}
		layout_free(&pg);
		doc_free(&d);
	}
	/* where reading starts */
	{
		struct page pg;
		struct doc d;

		render("<ul><li>menu<li>menu</ul><main><p>Toggle<ul><li>x<li>y"
			"</ul><h1>Title</h1><p>short<p>A first paragraph that is "
			"long enough to be the start of the article itself, surely."
			"</main>", 80, TCS_ASCII, &pg, &d);
		runs++;
		if (pg.content_line < 0 || strncmp(pg.text
			+ pg.lines[pg.content_line].off, "Title", 5) != 0) {
			fails++;
			printf("FAIL content line %ld\n", pg.content_line);
		}
		layout_free(&pg);
		doc_free(&d);
	}
	/* the space before a link isn't part of it */
	{
		struct page pg;
		struct doc d;
		unsigned long i, sp = 0;

		render("<p>by <a href=u>someone</a> today", 40, TCS_ASCII, &pg, &d);
		runs++;
		for (i = 0; i < pg.nspans; i++)
			if (pg.spans[i].link)
				sp = pg.spans[i].off;
		if (sp != 3 || pg.text[sp] != 's') {
			fails++;
			printf("FAIL link span starts at %lu ('%c')\n", sp, pg.text[sp]);
		}
		layout_free(&pg);
		doc_free(&d);
	}
	check_positioned();
	check_flexgrid();

	/* shadow trees (doc.h): what a declared shadow root holds is shown in
	 * the host's place, the host's children in its slots; a style in it is
	 * for it alone, the page's for the page alone */
	check("shadow: slots", "<div><template shadowrootmode=open>[<slot name=t></slot>|<slot>none</slot>]"
		"</template>light<span slot=t>T</span></div>", 40, TCS_ASCII, "[T|light]\n");
	check("shadow: fallback", "<div><template shadowrootmode=open>[<slot>none</slot>]</template></div>",
		40, TCS_ASCII, "[none]\n");
	check("shadow: scoped styles", "<style>b{display:none}</style><div class=h>"
		"<template shadowrootmode=open><style>i{display:none} ::slotted(u){display:none}"
		" :host(.h) s{display:none} :host(.z) em{display:none}</style>"
		"<b>B</b><i>I</i><s>S</s><em>E</em><slot></slot></template>"
		"<i>i</i><u>u</u><b>b</b></div>", 40, TCS_ASCII, "BEi\n");
	/* a host that is a flex container or a grid: its items are its shadow
	 * tree's, a slot's what is put in it (Reddit's header crashed here) */
	check("shadow: flex host", "<div style='display:flex'><template shadowrootmode=open>"
		"<div>a</div><slot></slot><div>c</div></template><div>b</div></div>",
		40, TCS_ASCII, "a\nb\nc\n");	/* (items on lines of their own in a terminal) */
	check("shadow: grid host", "<div style='display:grid'><template shadowrootmode=open>"
		"<slot name=x></slot><div>y</div></template><div slot=x>x</div><div>no</div></div>",
		40, TCS_ASCII, "x\ny\n");
	check("shadow: flex in a slot", "<div><template shadowrootmode=open><div style='display:flex'>"
		"<slot></slot></div></template><div>p</div><div>q</div></div>", 40, TCS_ASCII, "p\nq\n");
	/* the logical sizes */
	check_box("inline-size, block-size", "<div style='inline-size:100px;block-size:10px;background:#f00'></div>",
		0xff0000UL, 0, 100, 10, 0);
	check_box("max-inline-size", "<div style='width:500px;max-inline-size:120px;block-size:10px;background:#f00'></div>",
		0xff0000UL, 0, 120, 10, 0);
	check_box("block-size from a sheet", "<style>.s{block-size:10px;inline-size:100px;background:#f00}</style><div class=s></div>",
		0xff0000UL, 0, 100, 10, 0);
	/* a picture that is a flex item keeps its own size rules: as high as
	 * said, as wide in proportion (a column centring a logo) */
	check_box("flex item picture by height", "<div style='display:flex;flex-direction:column;align-items:center'>"
		"<img src=x style='height:50px;background:#f00'><p>t</p></div>",
		0xff0000UL, -1, 10, 50, 0);	/* (the test's pictures are 20 x 100) */
	printf("layout: %d/%d passed\n", runs - fails, runs);
	return fails != 0;
}
