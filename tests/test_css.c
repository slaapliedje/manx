/*
 * test_css - style sheets hiding elements: pages with <style> laid out at
 * 40 columns (so @media sees a window 320 pixels wide), and what shows.
 * Each page is also loaded a byte at a time: the same must show.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "os.h"
#include "doc.h"
#include "load.h"
#include "layout.h"
#include "css.h"
#include "tags.h"

static int fails, runs;

static char *render(const char *html, size_t piece)
{
	static struct html_load l;
	static char out[4096];
	struct doc d;
	struct page pg;
	size_t off = 0, n = strlen(html), k;
	FILE *f;

	doc_init(&d, 0);
	html_load_begin(&l, &d, "utf-8", 0);
	while (off < n) {
		k = piece && piece < n - off ? piece : n - off;
		html_load_feed(&l, (const unsigned char *)html + off, k);
		off += k;
	}
	html_load_end(&l);
	layout_run(&pg, &d, 40, TCS_ASCII, 0, 0, NULL);
	f = tmpfile();
	layout_print(&pg, f);
	rewind(f);
	k = fread(out, 1, sizeof out - 1, f);
	out[k] = '\0';
	fclose(f);
	layout_free(&pg);
	doc_free(&d);
	return out;
}

/* --- :hover and :checked ------------------------------------------------- */

static nodeid node_of_id(const struct doc *d, const char *id)
{
	nodeid n;

	for (n = 1; n < d->nnodes; n++)
		if (DOC_NODE(d, n)->type == NODE_ELEM) {
			const char *v = doc_attr(d, n, ATTR_ID);

			if (v && strcmp(v, id) == 0)
				return n;
		}
	return 0;
}

static int checked_all(void *ctx, nodeid node)
{
	(void)node;
	return *(int *)ctx;
}

/* the page with the pointer over element #hover (NULL: none) and every
 * field checked (1) or none (0); again: what css_hover said */
static void state_check(const char *name, const char *html, const char *hover, int checked,
	int again_want, const char *want)
{
	static struct html_load l;
	char out[4096], *p;
	struct doc d;
	struct page pg;
	size_t k;
	FILE *f;
	int again = 0;

	doc_init(&d, 0);
	html_load_begin(&l, &d, "utf-8", 0);
	html_load_feed(&l, (const unsigned char *)html, strlen(html));
	html_load_end(&l);
	if (d.sheet) {
		css_checked_by(d.sheet, checked_all, &checked);
		if (hover)
			again = css_hover(d.sheet, &d, node_of_id(&d, hover));
	}
	layout_run(&pg, &d, 40, TCS_ASCII, 0, 0, NULL);
	f = tmpfile();
	layout_print(&pg, f);
	rewind(f);
	k = fread(out, 1, sizeof out - 1, f);
	out[k] = '\0';
	fclose(f);
	layout_free(&pg);
	doc_free(&d);
	for (p = out; *p; p++)
		if (*p == '\n')
			*p = '|';
	runs++;
	if (strcmp(out, want) != 0 || again != again_want) {
		fails++;
		printf("FAIL %s\n  want %s (again %d)\n  got  %s (again %d)\n", name, want, again_want,
			out, again);
	}
}

/* the page's links: how many, and the element of the last one */
static void links_check(const char *name, const char *html, unsigned long nlinks, int tag)
{
	static struct html_load l;
	struct doc d;
	struct page pg;
	int ok;

	doc_init(&d, 0);
	html_load_begin(&l, &d, "utf-8", 0);
	html_load_feed(&l, (const unsigned char *)html, strlen(html));
	html_load_end(&l);
	layout_run(&pg, &d, 40, TCS_ASCII, 0, 0, NULL);
	ok = pg.nlinks == nlinks && (nlinks == 0
		|| DOC_NODE(&d, pg.links[nlinks - 1].node)->tag == tag);
	runs++;
	if (!ok) {
		fails++;
		printf("FAIL %s: %lu links, the last of tag %d\n", name, pg.nlinks,
			pg.nlinks ? DOC_NODE(&d, pg.links[pg.nlinks - 1].node)->tag : -1);
	}
	layout_free(&pg);
	doc_free(&d);
}

/* the page's lines, joined with "|" */
static void check(const char *name, const char *css, const char *body, const char *want)
{
	char page[2048], got[4096], got1[4096];
	char *p;

	snprintf(page, sizeof page, "<html><head><style>%s</style></head><body>%s</body></html>",
		css, body);
	snprintf(got, sizeof got, "%s", render(page, 0));
	snprintf(got1, sizeof got1, "%s", render(page, 1));
	for (p = got; *p; p++)
		if (*p == '\n')
			*p = '|';
	for (p = got1; *p; p++)
		if (*p == '\n')
			*p = '|';
	runs++;
	if (strcmp(got, want) != 0) {
		fails++;
		printf("FAIL %s\n  want %s\n  got  %s\n", name, want, got);
	} else if (strcmp(got, got1) != 0) {
		fails++;
		printf("FAIL %s: a byte at a time\n  whole %s\n  bytes %s\n", name, got, got1);
	}
}

/*
 * The page laid out at 40 columns with each run's look before it, as
 * [b u #rrggbb] (bold, underline, colour; [] when plain), lines joined
 * with "|"; an indent as spaces.
 */
static void looks(const char *html, char *out, size_t cap)
{
	static struct html_load l;
	struct doc d;
	struct page pg;
	unsigned long ln, i;
	size_t o = 0;

	doc_init(&d, 0);
	html_load_begin(&l, &d, "utf-8", 0);
	html_load_feed(&l, (const unsigned char *)html, strlen(html));
	html_load_end(&l);
	layout_run(&pg, &d, 40, TCS_ASCII, 0, 0, NULL);
	out[0] = '\0';
	for (ln = 0; ln < pg.nlines && o + 64 < cap; ln++) {
		const struct lline *li = &pg.lines[ln];
		unsigned long s = li->span, prev = (unsigned long)-1;

		for (i = 0; i < li->indent && o + 1 < cap; i++)
			out[o++] = ' ';
		for (i = li->off; i < li->off + li->len && o + 32 < cap; i++) {
			s = layout_span_at(&pg, s, i);
			if (s != prev) {
				const struct lspan *sp = &pg.spans[s];

				o += (size_t)sprintf(out + o, "[%s%s", sp->attr & SA_BOLD ? "b" : "",
					sp->attr & SA_UNDER ? "u" : "");
				if (sp->color)
					o += (size_t)sprintf(out + o, "#%06lx", pg.palette[sp->color - 1]);
				out[o++] = ']';
				prev = s;
			}
			out[o++] = pg.text[i];
		}
		out[o++] = '|';
		out[o] = '\0';
	}
	layout_free(&pg);
	doc_free(&d);
}

/* a sheet that arrives after the page, as a linked one does */
static void look_late(const char *name, const char *css, const char *body, const char *want)
{
	static struct html_load l;
	char page[2048], got[4096];
	struct doc d;
	struct page pg;
	unsigned long ln, i;
	size_t o = 0;

	snprintf(page, sizeof page, "<html><head><link rel=stylesheet href=x.css></head>"
		"<body>%s</body></html>", body);
	doc_init(&d, 0);
	html_load_begin(&l, &d, "utf-8", 0);
	html_load_feed(&l, (const unsigned char *)page, strlen(page));
	html_load_end(&l);
	layout_run(&pg, &d, 40, TCS_ASCII, 0, 0, NULL);	/* (before the sheet) */
	layout_free(&pg);
	if (d.sheet == NULL)
		d.sheet = css_new();
	css_begin(d.sheet, NULL, 3);
	css_feed(d.sheet, css, strlen(css));
	css_end(d.sheet);
	layout_run(&pg, &d, 40, TCS_ASCII, 0, 0, NULL);
	got[0] = '\0';
	for (ln = 0; ln < pg.nlines && o + 64 < sizeof got; ln++) {
		const struct lline *li = &pg.lines[ln];
		unsigned long sp = li->span, prev = (unsigned long)-1;

		for (i = li->off; i < li->off + li->len && o + 32 < sizeof got; i++) {
			sp = layout_span_at(&pg, sp, i);
			if (sp != prev) {
				o += (size_t)sprintf(got + o, "[%s", pg.spans[sp].attr & SA_BOLD ? "b" : "");
				if (pg.spans[sp].color)
					o += (size_t)sprintf(got + o, "#%06lx", pg.palette[pg.spans[sp].color - 1]);
				got[o++] = ']';
				prev = sp;
			}
			got[o++] = pg.text[i];
		}
		got[o++] = '|';
		got[o] = '\0';
	}
	layout_free(&pg);
	doc_free(&d);
	runs++;
	if (strcmp(got, want) != 0) {
		fails++;
		printf("FAIL %s\n  want %s\n  got  %s\n", name, want, got);
	}
}

static void look(const char *name, const char *css, const char *body, const char *want)
{
	char page[2048], got[4096];

	snprintf(page, sizeof page, "<html><head><style>%s</style></head><body>%s</body></html>",
		css, body);
	looks(page, got, sizeof got);
	runs++;
	if (strcmp(got, want) != 0) {
		fails++;
		printf("FAIL %s\n  want %s\n  got  %s\n", name, want, got);
	}
}

/* what the sheet and style="" say of the box of the first <tag> */
static void box(const char *name, const char *css, const char *body, int tag,
	const char *want)
{
	static struct html_load l;
	char page[2048], got[512];
	struct doc d;
	struct css_box b;
	unsigned long id;
	int i;

	snprintf(page, sizeof page, "<html><head><style>%s</style></head><body>%s</body></html>",
		css, body);
	doc_init(&d, 0);
	html_load_begin(&l, &d, "utf-8", 0);
	html_load_feed(&l, (const unsigned char *)page, strlen(page));
	html_load_end(&l);
	memset(&b, 0, sizeof b);
	for (id = 2; id < d.nnodes; id++)
		if (d.nodes[id].type == NODE_ELEM && d.nodes[id].tag == tag)
			break;
	if (id < d.nnodes) {
		css_style(d.sheet, &d, (nodeid)id, doc_attr(&d, (nodeid)id, ATTR_ID),
			doc_attr(&d, (nodeid)id, ATTR_CLASS), 320, NULL);
		css_box(d.sheet, &d, (nodeid)id, doc_attr(&d, (nodeid)id, ATTR_ID),
			doc_attr(&d, (nodeid)id, ATTR_CLASS), 320, &b);
		if (doc_attr(&d, (nodeid)id, ATTR_STYLE))
			css_inline_box(doc_attr(&d, (nodeid)id, ATTR_STYLE), &b);
	}
	got[0] = '\0';
	if (b.set & CSS_B_BG)
		sprintf(got + strlen(got), "bg=%06lx ", b.bg);
	for (i = 0; i < 4; i++)
		if (b.set & CSS_B_M(i))
			sprintf(got + strlen(got), "m%d=%d.%d%c ", i, b.m[i].v / 10, b.m[i].v % 10,
				"-pe%a"[b.m[i].u]);
	for (i = 0; i < 4; i++)
		if (b.set & CSS_B_P(i))
			sprintf(got + strlen(got), "p%d=%d.%d%c ", i, b.p[i].v / 10, b.p[i].v % 10,
				"-pe%a"[b.p[i].u]);
	for (i = 0; i < 4; i++)
		if (b.set & CSS_B_BW(i))
			sprintf(got + strlen(got), "bw%d=%d.%d%c ", i, b.bw[i].v / 10, b.bw[i].v % 10,
				"-pe%a"[b.bw[i].u]);
	/* (all four sides alike: one) */
	if ((b.set2 & 0x0F) == 0x0F && b.bstyle[0] == b.bstyle[1]
		&& b.bstyle[0] == b.bstyle[2] && b.bstyle[0] == b.bstyle[3])
		sprintf(got + strlen(got), "bs=%d ", b.bstyle[0]);
	else
		for (i = 0; i < 4; i++)
			if (b.set2 & CSS_B2_BS(i))
				sprintf(got + strlen(got), "bs%d=%d ", i, b.bstyle[i]);
	if ((b.set2 & 0xF0) == 0xF0 && b.bcolor[0] == b.bcolor[1]
		&& b.bcolor[0] == b.bcolor[2] && b.bcolor[0] == b.bcolor[3])
		sprintf(got + strlen(got), "bc=%06lx ", b.bcolor[0]);
	else
		for (i = 0; i < 4; i++)
			if (b.set2 & CSS_B2_BC(i))
				sprintf(got + strlen(got), "bc%d=%06lx ", i, b.bcolor[i]);
	if (b.set2 & CSS_B2_BGI)
		sprintf(got + strlen(got), "bi=%.*s ", b.bgsrc ? (int)b.bgsrc_n : 1,
			b.bgsrc ? b.bgsrc : "-");
	if (b.set2 & CSS_B2_BGR)
		sprintf(got + strlen(got), "br=%d ", b.bgrep);
	if (b.set2 & CSS_B2_BGA)
		sprintf(got + strlen(got), "ba=%d ", b.bgfixed);
	if (b.set2 & CSS_B2_BGP)
		sprintf(got + strlen(got), "bp=%d.%d%c,%d.%d%c ", b.bgpos[0].v / 10,
			(b.bgpos[0].v < 0 ? -b.bgpos[0].v : b.bgpos[0].v) % 10,
			"-pe%a"[b.bgpos[0].u], b.bgpos[1].v / 10,
			(b.bgpos[1].v < 0 ? -b.bgpos[1].v : b.bgpos[1].v) % 10,
			"-pe%a"[b.bgpos[1].u]);
	if (b.set & CSS_B_W)
		sprintf(got + strlen(got), "w=%d.%d%c ", b.w.v / 10, b.w.v % 10, "-pe%a"[b.w.u]);
	if (b.set & CSS_B_H)
		sprintf(got + strlen(got), "h=%d.%d%c ", b.h.v / 10, b.h.v % 10, "-pe%a"[b.h.u]);
	if (b.set & CSS_B_MINW)
		sprintf(got + strlen(got), "minw=%d.%d%c ", b.minw.v / 10, b.minw.v % 10,
			"-pe%a"[b.minw.u]);
	if (b.set & CSS_B_MAXW)
		sprintf(got + strlen(got), "maxw=%d.%d%c ", b.maxw.v / 10, b.maxw.v % 10,
			"-pe%a"[b.maxw.u]);
	if (b.set & CSS_B_MINH)
		sprintf(got + strlen(got), "minh=%d.%d%c ", b.minh.v / 10, b.minh.v % 10,
			"-pe%a"[b.minh.u]);
	if (b.set & CSS_B_MAXH)
		sprintf(got + strlen(got), "maxh=%d.%d%c ", b.maxh.v / 10, b.maxh.v % 10,
			"-pe%a"[b.maxh.u]);
	if (b.set & CSS_B_FLOAT)
		sprintf(got + strlen(got), "fl=%d ", b.fl);
	if (b.set & CSS_B_CLEAR)
		sprintf(got + strlen(got), "cl=%d ", b.clr);
	if (b.set & CSS_B_DISP)
		sprintf(got + strlen(got), "di=%d ", b.disp);
	if (b.set & CSS_B_POS)
		sprintf(got + strlen(got), "po=%d ", b.pos);
	for (i = 0; i < 4; i++)
		if (b.set & CSS_B_OFF(i))
			sprintf(got + strlen(got), "of%d=%d.%d%c ", i, b.off[i].v / 10,
				(b.off[i].v < 0 ? -b.off[i].v : b.off[i].v) % 10, "-pe%a"[b.off[i].u]);
	if (b.set & CSS_B_Z)
		sprintf(got + strlen(got), "z=%d ", b.z);
	if (b.set2 & CSS_B2_OVF)
		sprintf(got + strlen(got), "clip=%d ", b.clip);
	/* flex and grid */
	if (b.set3 & CSS_B3_FDIR)
		sprintf(got + strlen(got), "fd=%d ", b.fdir);
	if (b.set3 & CSS_B3_FWRAP)
		sprintf(got + strlen(got), "fw=%d ", b.fwrap);
	if (b.set3 & CSS_B3_JC)
		sprintf(got + strlen(got), "jc=%d ", b.jc);
	if (b.set3 & CSS_B3_AI)
		sprintf(got + strlen(got), "ai=%d ", b.ai);
	if (b.set3 & CSS_B3_AS)
		sprintf(got + strlen(got), "as=%d ", b.as);
	if (b.set3 & CSS_B3_JI)
		sprintf(got + strlen(got), "ji=%d ", b.ji);
	if (b.set3 & CSS_B3_JS)
		sprintf(got + strlen(got), "js=%d ", b.js);
	if (b.set3 & CSS_B3_GROW)
		sprintf(got + strlen(got), "grow=%d ", b.grow);
	if (b.set3 & CSS_B3_SHRINK)
		sprintf(got + strlen(got), "shrink=%d ", b.shrink);
	if (b.set3 & CSS_B3_BASIS)
		sprintf(got + strlen(got), "basis=%d.%d%c ", b.basis.v / 10, b.basis.v % 10,
			"-pe%a"[b.basis.u]);
	if (b.set3 & CSS_B3_ORDER)
		sprintf(got + strlen(got), "order=%d ", b.order);
	if (b.set3 & CSS_B3_RGAP)
		sprintf(got + strlen(got), "rgap=%d.%d%c ", b.gap[0].v / 10, b.gap[0].v % 10,
			"-pe%a"[b.gap[0].u]);
	if (b.set3 & CSS_B3_CGAP)
		sprintf(got + strlen(got), "cgap=%d.%d%c ", b.gap[1].v / 10, b.gap[1].v % 10,
			"-pe%a"[b.gap[1].u]);
	for (i = 0; i < 3; i++)
		if (b.set3 & (CSS_B3_TCOLS << i))
			sprintf(got + strlen(got), "t%d='%.*s' ", i, b.tpl[i] ? (int)b.tpl_n[i] : 0,
				b.tpl[i] ? b.tpl[i] : "");
	if (b.set3 & CSS_B3_GCOL)
		sprintf(got + strlen(got), "gc=%d/%d ", b.gl[0], b.gl[1]);
	if (b.set3 & CSS_B3_GROW_)
		sprintf(got + strlen(got), "gr=%d/%d ", b.gl[2], b.gl[3]);
	if (b.set3 & CSS_B3_GAREA)
		sprintf(got + strlen(got), "ga=%s ", b.garea ? "name" : "-");
	if (b.set3 & CSS_B3_GFLOW)
		sprintf(got + strlen(got), "gf=%d ", b.gflow);
	if (b.set3 & CSS_B3_AROWS)
		sprintf(got + strlen(got), "ar=%d.%d%c ", b.arows.v / 10, b.arows.v % 10,
			"-pe%a"[b.arows.u]);
	if (b.set3 & CSS_B3_ACOLS)
		sprintf(got + strlen(got), "ac=%d.%d%c ", b.acols.v / 10, b.acols.v % 10,
			"-pe%a"[b.acols.u]);
	runs++;
	if (strcmp(got, want) != 0) {
		fails++;
		printf("FAIL %s\n  want %s\n  got  %s\n", name, want, got);
	}
	doc_free(&d);
}

/* the font size the sheet (and style="") give the first <tag> */
static void fsize(const char *name, const char *css, const char *body, int tag,
	const char *want)
{
	static struct html_load l;
	char page[2048], got[64];
	struct doc d;
	struct css_text t;
	unsigned long id;

	snprintf(page, sizeof page, "<html><head><style>%s</style></head><body>%s</body></html>",
		css, body);
	doc_init(&d, 0);
	html_load_begin(&l, &d, "utf-8", 0);
	html_load_feed(&l, (const unsigned char *)page, strlen(page));
	html_load_end(&l);
	memset(&t, 0, sizeof t);
	for (id = 2; id < d.nnodes; id++)
		if (d.nodes[id].type == NODE_ELEM && d.nodes[id].tag == tag)
			break;
	if (id < d.nnodes) {
		css_style(d.sheet, &d, (nodeid)id, doc_attr(&d, (nodeid)id, ATTR_ID),
			doc_attr(&d, (nodeid)id, ATTR_CLASS), 320, &t);
		if (doc_attr(&d, (nodeid)id, ATTR_STYLE))
			css_inline_text(d.sheet, doc_attr(&d, (nodeid)id, ATTR_STYLE), &t);
	}
	sprintf(got, "%d.%d%c", t.fsize.v / 10, t.fsize.v % 10, "-pe%a"[t.fsize.u]);
	runs++;
	if (strcmp(got, want) != 0) {
		fails++;
		printf("FAIL %s\n  want %s\n  got  %s\n", name, want, got);
	}
	doc_free(&d);
}

int main(void)
{
	/* the look of text */
	look("color by class", ".r{color:red}", "<p class=r>a</p><p>b</p>", "[#ff0000]a||[]b|");
	look("inherited", "div{color:#00f}", "<div><p>a <b>b</b></p></div>",
		"[#0000ff]a [b#0000ff]b|");
	look("short hex, rgb()", "p{color:#f80} i{color:rgb(0, 128, 255)}",
		"<p>a<i>b</i></p>", "[#ff8800]a[u#0080ff]b|");
	look("rgba over white", "p{color:rgba(0,0,0,.5)}", "<p>a</p>", "[#7f7f7f]a|");
	look("space syntax", "p{color:rgb(255 0 0 / 50%)}", "<p>a</p>", "[#ff7f7f]a|");
	look("hsl", "p{color:hsl(120, 100%, 25%)}", "<p>a</p>", "[#007f00]a|");
	look("var", ":root{--c:#123456} p{color:var(--c)}", "<p>a</p>", "[#123456]a|");
	look("var set later", "p{color:var(--c)} html{--c:#654321}", "<p>a</p>", "[#654321]a|");
	look("var fallback", "p{color:var(--none, green)}", "<p>a</p>", "[#008000]a|");
	look("var of a var", ":root{--a:#abcdef;--b:var(--a)} p{color:var(--b)}",
		"<p>a</p>", "[#abcdef]a|");
	look("light-dark", "p{color:light-dark(#111, #eee)}", "<p>a</p>", "[#111111]a|");
	look("transparent ignored", "p{color:transparent}", "<p>a</p>", "[]a|");
	look("initial resets", "div{color:red} p{color:initial}", "<div><p>a</p>b</div>",
		"[]a||[#ff0000]b|");
	look("inline color", "", "<p style='color: #0f0'>a</p>", "[#00ff00]a|");
	look("important", "p.x{color:red} p{color:blue !important}", "<p class=x>a</p>",
		"[#0000ff]a|");
	look("specificity", "p{color:blue} .x{color:red}", "<p class=x>a</p>", "[#ff0000]a|");
	look(":link", "a:link{color:green}", "<p><a href=x>l</a> <a name=n>m</a></p>",
		"[#008000]l[] m|");
	look(":root", ":root{color:#333}", "<p>a</p>", "[#333333]a|");
	look("body color", "body{color:#444}", "<p>a</p>", "[#444444]a|");
	look("media not met", "@media (max-width:100px){p{color:red}}", "<p>a</p>", "[]a|");
	look("weight normal", "h2{font-weight:normal}", "<h2>a</h2>", "[]a|");
	look("weight 700", "span{font-weight:700}", "<p><span>a</span>b</p>", "[b]a[]b|");
	look("font shorthand", "p{font:italic bold 12px/1.5 sans-serif}", "<p>a</p>", "[bu]a|");
	look("shorthand resets", "b{font:12px serif}", "<p><b>a</b></p>", "[]a|");
	look("no underline", "a{text-decoration:none}", "<p><a href=x>l</a></p>", "[]l|");
	look("underline", ".u{text-decoration:underline}", "<p class=u>a</p>", "[u]a|");
	look("centre", "p{text-align:center}", "<p>abcd</p>",
		"                  []abcd|");
	look("right", "", "<p align=right>abcd</p>",
		"                                    []abcd|");
	look("center tag", "", "<center>ab</center>", "                   []ab|");
	look("sheet over align=", "p{text-align:left}", "<p align=center>ab</p>", "[]ab|");
	look("centred block, left after", "div{text-align:center}",
		"<div>ab</div><p>cd</p>", "                   []ab||[]cd|");
	look("inline align ignored", "span{text-align:center}", "<p><span>ab</span></p>",
		"[]ab|");
	look("pseudo-classes still dropped", "a:hover{color:red} p::before{color:red}",
		"<p><a href=x>l</a></p>", "[]l|");

	look_late("a sheet after the page", "td{color:#828282} a:link{color:#000000}",
		"<table><tr><td><a href=x>Title</a></td></tr><tr><td>63 points</td></tr></table>",
		"[#000000]Title|[#828282]63 points|");
	look("a table in <center> starts left", "",
		"<center><table><tr><td>row</td></tr></table></center>", "[]row|");
	look("a table's align= isn't its text's", "",
		"<table align=center><tr><td>row</td></tr></table>", "[]row|");
	look("table cells' colours (Hacker News)",
		"body{color:#828282} td{font-family:Verdana; color:#828282}"
		" a:link{color:#000000; text-decoration:none}",
		"<table><tr><td class=title><a href=x>Title</a></td></tr>"
		"<tr><td class=subtext>63 points</td></tr></table>",
		"[#000000]Title|[#828282]63 points|");

	/* what hides */
	check("class", ".x{display:none}", "<p>a</p><p class=x>b</p><p>c</p>", "a||c|");
	check("id", "#k { display : none }", "<p id=k>a</p><p id=j>b</p>", "b|");
	check("tag", "aside{display:none}", "<aside>a</aside><p>b</p>", "b|");
	check("several classes", ".x.y{display:none}",
		"<p class='x'>a</p><p class='y x'>b</p><p class='y'>c</p>", "a||c|");
	check("tag and class", "p.x{display:none}", "<div class=x>a</div><p class=x>b</p>", "a|");
	check("descendant", ".nav a{display:none}",
		"<div class=nav><p><a href=u>in</a> nav</p></div><p><a href=u>out</a></p>",
		"nav||out|");
	check("child", ".nav>p{display:none}",
		"<div class=nav><p>child</p><div><p>grandchild</p></div></div>", "grandchild|");
	check("selector list", "h1, .x , #y{display:none}",
		"<h1>a</h1><p class=x>b</p><p id=y>c</p><p>d</p>", "d|");
	check("later wins", ".x{display:none} .x{display:block}", "<p class=x>a</p>", "a|");
	check("later hides", ".x{display:block} .x{display:none}", "<p class=x>a</p>", "");
	check("specificity", "#a{display:block} .x{display:none}",
		"<p id=a class=x>a</p>", "a|");
	check("important", ".x{display:none !important} #a{display:block}",
		"<p id=a class=x>a</p>", "");
	check("inline beats it", ".x{display:none}", "<p class=x style='display:block'>a</p>",
		"a|");
	check("visibility", ".v{visibility:hidden}", "<p class=v>a</p><p>b</p>", "b|");
	check("display and visibility apart", ".x{display:none} .x.y{visibility:visible}",
		"<p class='x y'>a</p><p>b</p>", "b|");
	check("visually hidden: shown", ".sr-only{position:absolute;width:1px;height:1px;"
		"overflow:hidden;clip:rect(0,0,0,0)}", "<span class=sr-only>Posted</span> today",
		"Posted today|");
	check("many @media blocks", "@media (min-width:1px){.a{color:red}}"
		"@media (min-width:2px){.a{color:red}}@media (min-width:3px){.a{color:red}}"
		"@media (min-width:1px){.b{display:none}}@media (min-width:2px){.c{display:none}}",
		"<p class=b>a</p><p class=c>b</p><p>c</p>", "c|");
	check("pseudo-classes: not followed", ".x:hover{display:none} .y::before{display:none}",
		"<p class=x>a</p><p class=y>b</p>", "a||b|");
	check("::before, ::after", "p::before{content:'> '} p:after{content:\" <\"}"
		" .n::before{content:none} .q::after{content:open-quote attr(title) '\\2014'}",
		"<p>a</p><p class=n>b</p><p class=q title=t>c</p>",
		"> a <||b <||> c\"t--|");
	check("::before: not without content, hidden, icons", "i::before{color:red}"
		" b::before{content:'x';display:none} u::before{content:'\\f101'}"
		" s::before{content:'\\f101 y'}", "<p><i>a</i> <b>b</b> <u>c</u> <s>d</s>",
		"a b c yd|");
	check("::before: a cascade of its own", "p::before{content:'1'} .a::before{content:'2'}"
		" p::before{content:'3'} #b::after{content:'4'} p::after{content:'5'}",
		"<p class=a id=b>x", "2x4|");
	/* (a terminal reads no rules about boxes: display: block isn't known) */
	css_boxes = 0;
	check("::before: block, on a terminal", "div::before{content:'t';display:block}",
		"<div>x</div>", "tx|");
	css_boxes = 1;
	check("pseudo-elements: only last", "p::before span{display:none} p::after.a{display:none}"
		" p::selection{display:none} p::before::after{display:none}",
		"<p class=a><span>s</span>", "s|");
	check("siblings", ".a+.x{display:none} .a~.y{display:none} .a+.z{display:none}",
		"<p class=a>a</p><p class=x>b</p><p class=y>c</p><p class=z>d</p>", "a||d|");
	check("unknown tags: not followed", "my-thing{display:none}",
		"<my-thing>a</my-thing> <other-thing>b</other-thing>", "a b|");
	check("attribute", "[title]{display:none} p[lang=fr]{display:none}",
		"<p title=t>a</p><p lang=fr>b</p><p lang=de>c</p>", "c|");
	check("attribute word", "[rel~=nofollow]{display:none}",
		"<p><a rel='external nofollow' href=u>a</a> b</p>", "b|");
	check("unknown attribute: not followed", "[x-y]{display:none} [x-cloak]{display:none}",
		"<p x-y=1>a</p>", "a|");
#ifdef MANX_BIG
#ifdef MANX_BIG
	check("where and is", ".b :where(.x):where([data-k=v]){display:none} .c:is(.p, .q){display:none}",
		"<div class=b><i class=x data-k=v>1</i><i class=x>2</i></div><p class='c p'>3<p class='c q'>4<p class=c>5",
		"2||5|");
	check("is, with names", ".n:is(b,p){display:none} :is(nav,div) > :where(i){display:none} .z:is(*){display:none}",
		"<b class=n>1</b><u class=n>2</u><div><i>3</i><s><i>4</i></s></div><b class=z>5</b>", "2|4|");
	check("where weighs nothing", ".a{display:block} p:where(.a){display:none} b{display:none} :where(b.k.l.m){display:inline}",
		"<p class=a>1</p><b class='k l m'>2</b><p>3", "1||3|");
	check("is, in is, with parts before", ":is(.o :where(.i, .j), .m){display:none} .r :is(.s .t){display:none}",
		"<div class=o><i class=i>1</i><i class=k>2</i></div><i class=i>3</i><b class=m>4</b><div class=r><div class=s><i class=t>5</i></div></div>",
		"2|3|5|");	/* (a part before a list with parts: not followed) */
	check("not, of is: left alone", "p:not(:is(.a,.b)){display:none} :is(){display:none} :where(.x{display:none}", "<p>1<p class=a>2", "1||2|");
#endif
	check("not a class", ".m:not(.open){display:none} .n:not(.a,.b){display:none}",
		"<p class=m>a</p><p class='m open'>b</p><p class=n>c</p><p class='n b'>d</p>", "b||d|");
	check("not an attribute", "p:not([data-on=yes]){display:none} b:not([title]){display:none}",
		"<p data-on=yes>a</p><p data-on=no>b</p><p>c</p><p data-on=yes><b>x</b><b title=t>y</b></p>",
		"a||y|");
#endif
	check("widths as ranges", "@media (width >= 90000px){.a{display:none}}"
		"@media (width>=10px){.b{display:none}} @media (5px <= width < 60000px){.c{display:none}}"
		"@media (width < 20px){.d{display:none}}",
		"<p class=a>a</p><p class=b>b</p><p class=c>c</p><p class=d>d</p>", "a||d|");
	check("escapes", ".md\\:hide{display:none} .\\31 0{display:none}",
		"<p class='md:hide'>a</p><p class='10'>b</p><p>c</p>", "c|");
	check("comments", "/* .y{display:none} */ .z{display:/* x */none}",
		"<p class=y>a</p><p class=z>b</p>", "a|");
	check("strings", ".s{content:\"}{\";display:none} .t{display:none}",
		"<p class=s>a</p><p class=t>b</p><p>c</p>", "c|");
	check("media width", "@media (max-width: 400px){.m{display:none}}"
		"@media (min-width: 740px){.d{display:none}}",
		"<p class=m>a</p><p class=d>b</p>", "b|");
	check("media rem and screen", "@media only screen and (max-width: 37.5rem){.m{display:none}}",
		"<p class=m>a</p><p>b</p>", "b|");
	check("media print", "@media print{.p{display:none}}", "<p class=p>a</p>", "a|");

	/* @container, met by the page's width; @scope; @layer */
	{
		const char *B = "<p>a</p><p class=x>b</p><p>c</p>";
		const char *S = "<p>a</p><div class=card><p>b</p></div><p>c</p>";

		check("container met", "@container (min-width: 1px){.x{display:none}}", B, "a||c|");
		check("container not met", "@container (min-width: 9000px){.x{display:none}}", B, "a||b||c|");
		check("container named, inline-size", "@container card (inline-size > 10px){.x{display:none}}", B, "a||c|");
		check("container min-inline-size", "@container (min-inline-size: 10px){.x{display:none}}", B, "a||c|");
		check("container or", "@container (width > 9000px) or (width < 9000px){.x{display:none}}", B, "a||c|");
		check("container style query: never", "@container style(--x: 1){.x{display:none}}", B, "a||b||c|");
		check("container in media", "@media (min-width:1px){@container (min-width:1px){.x{display:none}}}", B, "a||c|");
		check("container not met, then a rule", "@container (min-width: 9000px){.x{display:none}} .y{display:none}",
			"<p class=x>a</p><p class=y>b</p>", "a|");
		check("scope", "@scope (.card){p{display:none}}", S, "a||c|");
		check("scope :scope", "@scope (.card){:scope{display:none}}", S, "a||c|");
		check("scope list", "@scope (.box, .card){p{display:none}}", S, "a||c|");
		check("scope limit (not kept)", "@scope (.card) to (.inner){p{display:none}}", S, "a||c|");
		check("scope nested", "@scope (body){@scope (.card){p{display:none}}}", S, "a||c|");
		check("scope ends at its }", "@scope (.card){p{color:red}} p.x{display:none}", "<p class=x>a</p><p>b</p>", "b|");
		check("layer: unlayered wins", "@layer a{.x{display:none}} .x{display:block}", B, "a||b||c|");
		check("layer: unlayered wins over specificity", "@layer a{p.x{display:none}} .x{display:block}", B, "a||b||c|");
		check("layer: later layer wins", "@layer a{.x{display:none}} @layer b{.x{display:block}}", B, "a||b||c|");
		check("layer: earlier layer loses", "@layer b{.x{display:block}} @layer a{.x{display:none}}", B, "a||c|");
		check("layer statement orders", "@layer a, b; @layer b{.x{display:block}} @layer a{.x{display:none}}", B, "a||b||c|");
		check("layer: important reversed", "@layer a{.x{display:none !important}} .x{display:block !important}", B, "a||c|");
		check("layer: important beats unlayered normal", "@layer a{.x{display:none !important}} .x{display:block}", B, "a||c|");
		check("layer nested", "@layer a{@layer b{.x{display:none}}}", B, "a||c|");
		check("layer nameless", "@layer {.x{display:none}}", B, "a||c|");
		check("layer in media", "@media (min-width:1px){@layer a{.x{display:none}}} .x{display:block}", B, "a||b||c|");

		/* the place among siblings */
		{
			const char *P = "<div><p>a</p><p class=x>b</p><p>c</p><p>d</p></div>";

			check("first-child", "p:first-child{display:none}", P, "b||c||d|");
			check("last-child", "p:last-child{display:none}", P, "a||b||c|");
			check("nth-child(2)", "p:nth-child(2){display:none}", P, "a||c||d|");
			check("nth-child(odd)", "p:nth-child(odd){display:none}", P, "b||d|");
			check("nth-child(2n)", "p:nth-child(2n){display:none}", P, "a||c|");
			check("nth-child(n+3)", "p:nth-child(n+3){display:none}", P, "a||b|");
			check("nth-child(-n+2)", "p:nth-child(-n+2){display:none}", P, "c||d|");
			check("nth-child spaced", "p:nth-child( 2n + 1 ){display:none}", P, "b||d|");
			check("nth-last-child(1)", "p:nth-last-child(1){display:none}", P, "a||b||c|");
			check("nth-last-child(2)", "p:nth-last-child(2){display:none}", P, "a||b||d|");
			check("nth-child of S: not followed", "p:nth-child(1 of .x){display:none}", P, "a||b||c||d|");
			check("class and first-child", ".x:first-child{display:none}", P, "a||b||c||d|");
			check("child combinator and last-child", "div > p:last-child{display:none}", P, "a||b||c|");
			check("only-child", "p:only-child{display:none}",
				"<div><p>a</p></div><div><p>b</p><p>c</p></div>", "b||c|");
			check("first-of-type", "p:first-of-type{display:none}",
				"<div><div>x</div><p>a</p><p>b</p></div>", "x||b|");
			check("last-of-type", "p:last-of-type{display:none}",
				"<div><p>a</p><p>b</p><div>x</div></div>", "a||x|");
			check("nth-of-type(2)", "p:nth-of-type(2){display:none}",
				"<div><div>x</div><p>a</p><p>b</p></div>", "x||a|");
			check("first-child past text", "p:first-child{display:none}",
				"<div> <p>a</p><p>b</p></div>", "b|");
		}

		/* @font-face and font-family */
		{
			static struct html_load l;
			struct doc d;
			struct css_face f;
			struct css_text t;
			nodeid n;
			int fi = 0, fg = 0, fs = 0, fn = 0, ok;
			const char *H = "<html><head><style>"
				"@font-face{font-family:\"Icons\";src:url(a.woff2) format(\"woff2\"),"
				"url(a.woff) format(\"woff\"),url(\"a.ttf\") format(\"truetype\");font-weight:700}"
				"@font-face{font-family:Plain;src:local(Plain),url(p.woff)}"
				"@font-face{font-family:NoGood;src:url(x.woff2) format(\"woff2\")}"
				".i{font-family:\"Icons\", sans-serif}.g{font-family:sans-serif}"
				".s{font:italic bold 12px/1.4 Plain, serif}"
				"</style></head><body><p class=i id=i>a</p><p class=g id=g>b</p>"
				"<p class=s id=s>c</p><p id=n>d</p></body></html>";

			doc_init(&d, 0);
			html_load_begin(&l, &d, "utf-8", 0);
			html_load_feed(&l, (const unsigned char *)H, strlen(H));
			html_load_end(&l);
			ok = d.sheet && css_face(d.sheet, 0, &f) && strcmp(f.family, "Icons") == 0
				&& strcmp(f.url, "a.ttf") == 0 && f.bold == 1 && f.italic == 0 && f.index == 1;
			runs++;
			if (!ok) {
				fails++;
				printf("FAIL @font-face: the best source\n");
			}
			ok = d.sheet && css_face(d.sheet, 1, &f) && strcmp(f.family, "Plain") == 0
				&& strcmp(f.url, "p.woff") == 0 && f.bold == 0 && f.base == NULL;
			runs++;
			if (!ok) {
				fails++;
				printf("FAIL @font-face: a woff\n");
			}
			runs++;
			if (d.sheet == NULL || css_face(d.sheet, 2, &f)) {
				fails++;
				printf("FAIL @font-face: no usable source, dropped\n");
			}
			/* (as the layout asks: each element in turn) */
			for (n = 1; d.sheet && n < d.nnodes; n++) {
				const char *id;

				if (DOC_NODE(&d, n)->type != NODE_ELEM)
					continue;
				id = doc_attr(&d, n, ATTR_ID);
				css_style(d.sheet, &d, n, id, doc_attr(&d, n, ATTR_CLASS), 320, &t);
				if (id && strcmp(id, "i") == 0)
					fi = t.family;
				else if (id && strcmp(id, "g") == 0)
					fg = t.family;
				else if (id && strcmp(id, "s") == 0)
					fs = t.family;
				else if (id && strcmp(id, "n") == 0)
					fn = t.family;
			}
			runs++;
			if (fi != 1 || fg != CSS_FAM_GENERIC || fs != 2 || fn != 0) {
				fails++;
				printf("FAIL font-family: %d %d %d %d (want 1 255 2 0)\n", fi, fg, fs, fn);
			}
			runs++;
			if (!d.sheet || !css_family(d.sheet, 2) || strcmp(css_family(d.sheet, 2), "Plain") != 0) {
				fails++;
				printf("FAIL css_family\n");
			}
			doc_free(&d);
		}
		/* frames and media: their sources as links */
		check("iframe by title", "", "<p>see <iframe src='https://example.com/embed/v1?x=1' title='Player'></iframe> here</p>", "see [frame: Player] here|");
		check("iframe by host and path", "", "<p><iframe src='https://example.com/embed/v1?x=1'></iframe></p>", "[frame: example.com/embed/v1]|");
		check("iframe about:blank", "", "<p>a<iframe src='about:blank'></iframe>b</p>", "ab|");
		check("video src", "", "<p><video src='/m/clip.mp4' controls>no</video></p>", "[video: clip.mp4] no|");
		check("audio sources", "", "<p><audio><source src='a.ogg' type='audio/ogg'><source src='https://h.example/x/a.mp3'></audio></p>", "[audio: a.ogg, a.mp3]|");
		check("embed", "", "<p><embed src='/f.swf' type='application/x-shockwave-flash'></p>", "[embed: f.swf]|");
		check("video without a source", "", "<p><video></video>x</p>", "x|");
		links_check("iframe link node", "<p><iframe src='/e'></iframe></p>", 1, TAG_IFRAME);
		links_check("video link nodes", "<p><video src='/v.mp4'><source src='/v.webm'></video></p>", 2, TAG_SOURCE);
		links_check("media in a link", "<p><a href='/p'>play <audio src='/a.mp3'></audio> now</a></p>", 2, TAG_AUDIO);
		/* :hover (the pointer's element and its ancestors), :checked */
		{
			const char *M = "<html><head><style>.sub{display:none} li:hover > .sub{display:block}"
				"</style></head><body><div><ul><li id=h>A<ul class=sub><li>A1</li></ul></li>"
				"<li id=b>B</li></ul><p id=p>x</p></div></body></html>";
			const char *C = "<html><head><style>input:checked ~ .x{display:none}</style></head>"
				"<body><div><input type=checkbox id=c><p class=x>a</p><p>b</p></div></body></html>";

			state_check("hover: nothing", M, NULL, 0, 0, "  * A|  * B||x|");
			state_check("hover: the menu opens", M, "h", 0, 1, "  * A|      + A1|  * B||x|");
			state_check("hover: another item", M, "b", 0, 1, "  * A|  * B||x|");
			state_check("hover: elsewhere, no new layout", M, "p", 0, 0, "  * A|  * B||x|");
			state_check("checked", C, NULL, 1, 0, "[ ]||b|");
			state_check("not checked", C, NULL, 0, 0, "[ ]||a||b|");
		}
	}
	check("media not print", "@media not print{.p{display:none}}", "<p class=p>a</p><p>b</p>", "b|");
	check("media unknown", "@media (prefers-color-scheme: dark){.p{display:none}}",
		"<p class=p>a</p>", "a|");
	check("media nested", "@media screen{@media (min-width:1000px){.p{display:none}}"
		".q{display:none}}", "<p class=p>a</p><p class=q>b</p>", "a|");
	check("supports and layer", "@supports (display:grid){.p{display:none}}"
		"@layer base{.q{display:none}}", "<p class=p>a</p><p class=q>b</p><p>c</p>", "c|");
	check("blocks skipped", "@keyframes k{from{display:none}to{opacity:1}}"
		"@font-face{font-family:x;src:url(a;b)}.k{display:none}",
		"<p class=k>a</p><p>b</p>", "b|");
	check("import skipped", "@import url(x.css);@charset 'x';.k{display:none}",
		"<p class=k>a</p><p>b</p>", "b|");
	check("nested rule not followed", ".a{color:red; .b{display:none}}",
		"<p class=a>a</p><div class=a><p class=b>b</p></div>", "a||b|");
	check("a ';' after a rule spoils the next", ".a{color:red};.b{display:none} .c{display:none}",
		"<p class=b>a</p><p class=c>b</p>", "a|");
	check("acid2 selectors", "[class=second two]{display:none}"
		" [class~=one][class~=first] [class=second\\ two][class=\"second two\"]{display:none}",
		"<div class='first one'><p class='second two'>a</p></div><p class='second two'>b</p>",
		"b|");
	check("display: only what there is", ".a{display:none} .a{display:nonsense}"
		" .b{display:none} .b{display:inline-flex}", "<p class=a>a</p><p class=b>b</p>", "b|");
	check("html comment marks", "<!-- .a{display:none} --> <!-- .b{display:none} -->",
		"<p class=a>a</p><p class=b>b</p><p>c</p>", "c|");
	check("never the body","body{display:none} html{visibility:hidden}", "<p>a</p>", "a|");
	check("unclosed rule", ".k{display:none", "<p class=k>a</p><p>b</p>", "b|");
	check("style media print", "", "<style media=print>.p{display:none}</style><p class=p>a</p>",
		"a|");
	check("style in the body", "", "<p>a</p><style>.p{display:none}</style><p class=p>b</p>",
		"a|");
	check("no style: as before", "", "<p class=x>a</p><p hidden>b</p>", "a|");
	/* list-style: markers or none, inherited */
	check("list-style none", "ul{list-style:none}", "<ul><li>a<li>b</ul>", "    a|    b|");
	check("list-style-type none on ol", ".n{list-style-type:none}",
		"<ol class=n><li>a<li>b</ol><ol><li>c</ol>", "    a|    b|| 1. c|");
	check("list-style inherited", ".a{list-style:none}",
		"<ul class=a><li>x<ul><li>y</ul></ul>", "    x|        y|");
	check("list-style back", ".a{list-style:none} ul ul{list-style:square}",
		"<ul class=a><li>x<ul><li>y</ul></ul>", "    x|      + y|");
	check("list-style on an item", "li.k{list-style:none}",
		"<ul><li class=k>a<li>b</ul>", "    a|  * b|");
	check("list-style inline", "", "<ul style='list-style: none inside'><li>a</ul>"
		"<ul style='list-style:square'><li>b</ul>", "    a||  * b|");
	/* boxes */
	/* flex and grid */
	box("display flex", "div{display:flex}", "<div>x</div>", TAG_DIV, "di=8 ");
	box("display inline-grid, -webkit-box", "div{display:-webkit-box} p{display:inline-grid}",
		"<div><p>x</p></div>", TAG_P, "di=11 ");
	box("display contents", "div{display:contents}", "<div>x</div>", TAG_DIV, "di=12 ");
	box("flex-flow", "div{flex-flow: column wrap}", "<div>x</div>", TAG_DIV, "fd=3 fw=2 ");
	box("flex-direction alone keeps the wrap", "div{flex-wrap:wrap} div{flex-direction:row-reverse}",
		"<div>x</div>", TAG_DIV, "fd=2 fw=2 ");
	box("justify-content, align-items, align-self",
		"div{justify-content:space-between;align-items:center} div{align-self:flex-end}",
		"<div>x</div>", TAG_DIV, "jc=4 ai=4 as=3 ");
	box("safe center, normal, baseline", "div{justify-content:safe center;align-items:first baseline}",
		"<div>x</div>", TAG_DIV, "jc=3 ai=5 ");
	box("place-items, justify-self auto", "div{place-items:center start;justify-self:auto}",
		"<div>x</div>", TAG_DIV, "ai=4 ji=2 js=0 ");
	box("flex: 1", "div{flex:1}", "<div>x</div>", TAG_DIV, "grow=100 shrink=100 basis=0.0p ");
	box("flex: none", "div{flex:none}", "<div>x</div>", TAG_DIV, "grow=0 shrink=0 basis=0.0a ");
	box("flex: 0 0 200px", "div{flex:0 0 200px}", "<div>x</div>", TAG_DIV,
		"grow=0 shrink=0 basis=200.0p ");
	box("flex: 2.5 50%", "div{flex:2.5 50%}", "<div>x</div>", TAG_DIV,
		"grow=250 shrink=100 basis=50.0% ");
	box("flex: auto", "div{flex:auto}", "<div>x</div>", TAG_DIV, "grow=100 shrink=100 basis=0.0a ");
	box("flex-grow, flex-basis content", "div{flex-grow:0.5;flex-basis:content}", "<div>x</div>",
		TAG_DIV, "grow=50 basis=0.0a ");
	box("flex: 1 1 auto in style=", "", "<div style='flex:1 1 auto;order:-2'>x</div>", TAG_DIV,
		"grow=100 shrink=100 basis=0.0a order=-2 ");
	box("gap: one length", "div{gap:1em}", "<div>x</div>", TAG_DIV, "rgap=1.0e cgap=1.0e ");
	box("gap: two, grid-gap, row-gap after", "div{grid-gap:10px 2%} div{row-gap:0}",
		"<div>x</div>", TAG_DIV, "rgap=0.0p cgap=2.0% ");
	box("gap: normal", "div{column-gap:normal}", "<div>x</div>", TAG_DIV, "cgap=0.0p ");
	box("grid-template-columns kept as text", "div{grid-template-columns: repeat(3, 1fr) }",
		"<div>x</div>", TAG_DIV, "t0='repeat(3, 1fr)' ");
	box("grid-template-columns none", "div{grid-template-columns: 1fr 1fr} div{grid-template-columns:none}",
		"<div>x</div>", TAG_DIV, "t0='' ");
	box("grid-template-rows, -areas, in style=", "",
		"<div style='grid-template-rows:auto 1fr;grid-template-areas:\"a b\" \"c d\"'>x</div>",
		TAG_DIV, "t1='auto 1fr' t2='\"a b\" \"c d\"' ");
	box("grid-template: rows / columns", "div{grid-template: 100px auto / 1fr 2fr}",
		"<div>x</div>", TAG_DIV, "t0='1fr 2fr' t1='100px auto' t2='' ");
	box("grid-template with areas", "div{grid-template: \"h h\" 50px \"s m\" / 1fr 3fr}",
		"<div>x</div>", TAG_DIV, "t0='1fr 3fr' t1='\"h h\" 50px \"s m\"' t2='\"h h\" 50px \"s m\"' ");
	box("grid: auto-flow / columns", "div{grid: auto-flow dense / 1fr 1fr}",
		"<div>x</div>", TAG_DIV, "t0='1fr 1fr' t1='' t2='' gf=2 ");
	box("grid: rows / auto-flow", "div{grid: 100px / auto-flow}",
		"<div>x</div>", TAG_DIV, "t0='' t1='100px' t2='' gf=1 ");
	box("grid-column: 1 / -1", "div{grid-column: 1 / -1}", "<div>x</div>", TAG_DIV, "gc=1/-1 ");
	box("grid-column: span 2", "div{grid-column: span 2}", "<div>x</div>", TAG_DIV, "gc=1002/0 ");
	box("grid-row: 2 / span 3", "div{grid-row: 2 / span 3}", "<div>x</div>", TAG_DIV, "gr=2/1003 ");
	box("grid-column-start and -end", "div{grid-column-start:2;grid-column-end:4}",
		"<div>x</div>", TAG_DIV, "gc=2/4 ");
	box("grid-column-start then -end in style=", "",
		"<div style='grid-column-start:2;grid-column-end:4'>x</div>", TAG_DIV, "gc=2/4 ");
	box("grid-column: a named line is auto", "div{grid-column: main-start / main-end}",
		"<div>x</div>", TAG_DIV, "gc=0/0 ");
	box("grid-area: a name", "div{grid-area: header}", "<div>x</div>", TAG_DIV,
		"gc=0/0 gr=0/0 ga=name ");
	box("grid-area: four lines", "div{grid-area: 1 / 2 / 3 / span 2}", "<div>x</div>", TAG_DIV,
		"gc=2/1002 gr=1/3 ga=- ");
	box("grid-auto-flow column dense", "div{grid-auto-flow: column dense}", "<div>x</div>",
		TAG_DIV, "gf=3 ");
	box("grid-auto-rows minmax", "div{grid-auto-rows: minmax(100px, auto);grid-auto-columns:auto}",
		"<div>x</div>", TAG_DIV, "ar=100.0p ac=0.0a ");
	box("flex !important beats a later rule", "div{flex-grow:2 !important} div{flex-grow:1}",
		"<div>x</div>", TAG_DIV, "grow=200 ");
	box("order: not a number", "div{order:first}", "<div>x</div>", TAG_DIV, "");

	box("acid1 dt", "dt{background-color:rgb(204,0,0);margin:0;padding:1em;"
		"width:10.638%;height:28em;border:.5em solid black;float:left}",
		"<dl><dt>x</dl>", TAG_DT, "bg=cc0000 m0=0.0p m1=0.0p m2=0.0p m3=0.0p "
		"p0=1.0e p1=1.0e p2=1.0e p3=1.0e bw0=0.5e bw1=0.5e bw2=0.5e bw3=0.5e "
		"bs=1 bc=000000 w=10.6% h=28.0e fl=2 ");
	box("cascade by side", "li{margin:0;border:.5em solid black} #bar{margin:0 1em;border:0}",
		"<ul><li id=bar>x</ul>", TAG_LI, "m0=0.0p m1=1.0e m2=0.0p m3=1.0e "
		"bw0=0.0p bw1=0.0p bw2=0.0p bw3=0.0p bs=0 bc=fffffffe ");
	box("border-width four", "blockquote{border-width:1em 1.5em 2em .5em;border-style:solid}",
		"<blockquote>x</blockquote>", TAG_BLOCKQUOTE,
		"bw0=1.0e bw1=1.5e bw2=2.0e bw3=0.5e bs=1 ");
	box("inline beats sheet", "p{width:10em;clear:left}", "<p style='width:50%;clear:both;"
		"background:url(x.png) #fc0 no-repeat'>x", TAG_P, "bg=ffcc00 bi=x.png br=3 ba=0 "
		"bp=0.0%,0.0% w=50.0% cl=4 ");
	box("background shorthand", "div{background:url( \"a b.png\" ) repeat-x fixed right bottom}",
		"<div>x</div>", TAG_DIV, "bg=ffffffff bi=a b.png br=1 ba=1 bp=100.0%,100.0% ");
	box("background longhands", "p{background:red url(a.png)} p.a{background-image:none;"
		"background-position:10px top;background-repeat:no-repeat repeat}",
		"<p class=a>x", TAG_P, "bg=ff0000 bi=- br=2 ba=0 bp=10.0p,0.0% ");
	box("background-position keywords", "p{background-position:top right}"
		" p.a{background-attachment:fixed} p.b{background-position:bottom}",
		"<p class='a b'>x", TAG_P, "ba=1 bp=50.0%,100.0% ");
	box("background-image: the first url()", "p{background-image:linear-gradient(red,blue),"
		"url('c.gif')} p{background-repeat:repeat-y, no-repeat}", "<p>x", TAG_P,
		"bi=c.gif br=2 ");
	box("background shorthand: color later", "p{background:url(a.png)} p{background-color:red}",
		"<p>x", TAG_P, "bg=ff0000 bi=a.png br=0 ba=0 bp=0.0%,0.0% ");
	box("background: two pictures dropped", "p{background:url(a.png)} p{background:url(b) url(c)}",
		"<p>x", TAG_P, "bg=ffffffff bi=a.png br=0 ba=0 bp=0.0%,0.0% ");
	box("important", "p{float:left!important} p.a{float:right}", "<p class=a>x", TAG_P, "fl=2 ");
	/* Acid2's: float: inherit (the layout's to look up), overflow, the
	 * table displays */
	box("float inherit", "em{float:inherit;margin:inherit}", "<p><em>x</em>", TAG_EM, "fl=4 ");
	box("overflow", "p{overflow:hidden} p.a{overflow:auto}", "<p>x<div style='overflow:clip'>",
		TAG_P, "clip=1 ");
	box("overflow visible", "p{overflow:hidden} p.a{overflow:auto}", "<p class=a>x", TAG_P,
		"clip=0 ");
	box("display: table", "ul{display:table} li{display:table-cell}", "<ul><li>x</ul>",
		TAG_UL, "di=5 ");
	box("display: table-cell", "ul{display:table} li{display:table-cell}", "<ul><li>x</ul>",
		TAG_LI, "di=7 ");
	box("display and auto", "p{display:block;margin:0 auto;width:auto}", "<p>x", TAG_P,
		"m0=0.0p m1=0.0a m2=0.0p m3=0.0a w=0.0a di=1 ");
	box("nothing", "p{color:red}", "<p>x", TAG_P, "");
	box("min and max", "div{min-width:10em;max-width:50%;min-height:3px;max-height:none}"
		" div.a{max-width:none!important}", "<div class=a>x", TAG_DIV,
		"minw=10.0e maxw=0.0a minh=3.0p maxh=0.0a ");
	box("min and max inline", "", "<p style='max-width:600px;min-width:auto'>x",
		TAG_P, "minw=0.0a maxw=600.0p ");
	box("min-width not a length", "p{min-width:10em;min-width:fit-content}", "<p>x",
		TAG_P, "minw=10.0e ");
	/* what browsers drop: Acid2's parser tests, as it has them */
	box("acid2 parser", ".parser { margin: 0 5em 1em; padding: 0 1em; width: 2em; "
		"height: 1em; error: \\}; background: yellow; }"
		"* html .parser {  background: gray; }"
		"\\.parser { padding: 2em; }"
		".parser { m\\argin: 2em; };"
		".parser { height: 3em; }"
		".parser { width: 200; }"
		".parser { border: 5em solid red ! error; }"
		".parser { background: red pink; }",
		"<div class=parser>x</div>", TAG_DIV, "bg=ffff00 m0=0.0p m1=5.0e m2=1.0e "
		"m3=5.0e p0=0.0p p1=1.0e p2=0.0p p3=1.0e bi=- br=0 ba=0 bp=0.0%,0.0% "
		"w=2.0e h=1.0e ");
	box("names", "p{*zoom:1;m\\61rgin:1px;-x-:2px;9a:1px}", "<p>x", TAG_P,
		"m0=1.0p m1=1.0p m2=1.0p m3=1.0p ");
	box("! important spaced, !ie", "p{width:1px ! IMPORTANT} p{width:2px} "
		"p{height:1px} p{height:2px !ie}", "<p>x", TAG_P, "w=1.0p h=1.0p ");
	box("lengths: whole, units", "p{width:3px} p{width:2em x} p{height:2mm}"
		" p{margin:1px 2px 3px 4px 5px} p{padding:-1px}", "<p>x", TAG_P,
		"w=3.0p h=7.5p ");
	box("border: each part once", "p{border:1px solid red} p{border:2px dotted blue green}"
		" p{border:3px 4px}", "<p>x", TAG_P,
		"bw0=1.0p bw1=1.0p bw2=1.0p bw3=1.0p bs=1 bc=ff0000 ");
	box("border: var() is any part", "p{border:1px solid red} p{border:2px var(--s) blue}",
		"<p>x", TAG_P, "bw0=2.0p bw1=2.0p bw2=2.0p bw3=2.0p bs=1 bc=0000ff ");
	box("border: var()'s fallback", "p{border:solid var(--w, 2px) var(--c,#00f)}",
		"<p>x", TAG_P, "bw0=2.0p bw1=2.0p bw2=2.0p bw3=2.0p bs=1 bc=0000ff ");
	box("border transparent", "p{border:1em solid transparent}", "<p>x", TAG_P,
		"bw0=1.0e bw1=1.0e bw2=1.0e bw3=1.0e bs=1 bc=ffffffff ");
	box("border-style, -color: one to four", "p{border-style:none solid}"
		" p{border-color:red #00f lime}", "<p>x", TAG_P,
		"bs0=0 bs1=1 bs2=0 bs3=1 bc0=ff0000 bc1=0000ff bc2=00ff00 bc3=0000ff ");
	box("border sides cascade", "p{border:2px solid red} p.a{border-left-color:blue;"
		"border-top-style:none;border-right:1px dotted}",
		"<p class=a>x", TAG_P, "bw0=2.0p bw1=1.0p bw2=2.0p bw3=2.0p "
		"bs0=0 bs1=1 bs2=1 bs3=1 bc0=ff0000 bc1=fffffffe bc2=ff0000 bc3=0000ff ");
	box("acid2 border-style after border", "p{border:black 2em;border-style:none solid}",
		"<p>x", TAG_P, "bw0=2.0e bw1=2.0e bw2=2.0e bw3=2.0e bs0=0 bs1=1 bs2=0 bs3=1 bc=000000 ");
	box("border-color: one not known", "p{border-color:red} p{border-color:var(--x) blue}"
		" p{border-color:currentColor}", "<p>x", TAG_P, "bc=fffffffe ");
	box("sibling +", "p+p{width:1px} h1+p{height:2px} div+p{float:left}",
		"<h1>a</h1><!-- c -->x <p>b", TAG_P, "h=2.0p ");
	box("sibling ~", "h1~p{width:1px} h2~p{height:2px} p~p{float:left} h1 ~ * > b{clear:left}",
		"<h1>a</h1><div>x</div><p>b", TAG_P, "w=1.0p ");
	box("acid2 p + table + p", ".picture p+p{width:1px} .picture p + table + p{height:2px}",
		"<div class=picture><p><table><tr><td></table><p class=bad>x</div>", TAG_P,
		"");
	box("sibling: dropped as a whole", "p{width:1px} + p{width:2px} p+{width:3px} p > + p{width:4px}",
		"<p>a<p>b", TAG_P, "w=1.0p ");
	box("background: no colour is transparent", "p{background:red} p{background:url(x.png)}",
		"<p>x", TAG_P, "bg=ffffffff bi=x.png br=0 ba=0 bp=0.0%,0.0% ");
	box("background: its parts", "p{background:#fc0 url(x) no-repeat fixed 1px 0 / cover}",
		"<p>x", TAG_P, "bg=ffcc00 bi=x br=3 ba=1 bp=1.0p,0.0p ");
	box("background: not one", "p{background:red} p{background:url(x) blah}"
		" p{background-color:red blue}", "<p>x", TAG_P, "bg=ff0000 bi=- br=0 ba=0 "
		"bp=0.0%,0.0% ");
	box("background: last layer's colour", "p{background:url(a) red, url(b) #00f}",
		"<p>x", TAG_P, "bg=0000ff bi=b br=0 ba=0 bp=0.0%,0.0% ");
	box("inline: what's dropped", "", "<p style='width:5px;width:6px !ie;"
		"height:1px;*height:2px;float:leftish'>x", TAG_P, "w=5.0p h=1.0p ");
	box("position", "p{position:absolute;top:1px;left:auto;bottom:-2em;z-index:-3}",
		"<p>x", TAG_P, "po=3 of0=1.0p of2=-2.0e of3=0.0a z=-3 ");
	box("position: what isn't", "p{position:fixed;right:5%} p{position:floating;"
		"z-index:1.5;top:3}", "<p style='position:sticky'>x", TAG_P, "po=5 of1=5.0% ");
	box("float: the keyword", "p{float:left} p{float:lefty}", "<p>x", TAG_P, "fl=2 ");
	{
		/* line-height: in the box's declarations (the layout inherits it) */
		static struct html_load l;
		static const char page[] = "<html><head><style>html{font:10px/1 Verdana}"
			"p{line-height:1.9} div{line-height:13px} span{font:bold 1em x}"
			"</style></head><body><p>a</p><div>b</div><span>c</span></body></html>";
		static const int tags[3] = { TAG_P, TAG_DIV, TAG_SPAN };
		static const char *const want[3] = { "19e", "130p", "0a" };
		struct doc d;
		int k;

		doc_init(&d, 0);
		html_load_begin(&l, &d, "utf-8", 0);
		html_load_feed(&l, (const unsigned char *)page, strlen(page));
		html_load_end(&l);
		for (k = 0; k < 3; k++) {
			struct css_box b;
			unsigned long id;
			char got[32];

			memset(&b, 0, sizeof b);
			for (id = 2; id < d.nnodes; id++)
				if (d.nodes[id].type == NODE_ELEM && d.nodes[id].tag == tags[k])
					break;
			css_style(d.sheet, &d, (nodeid)id, NULL, NULL, 320, NULL);
			css_box(d.sheet, &d, (nodeid)id, NULL, NULL, 320, &b);
			sprintf(got, "%d%c", b.lh.v, "-pe%a"[b.lh.u]);
			runs++;
			if (!(b.set & CSS_B_LH) || strcmp(got, want[k]) != 0) {
				fails++;
				printf("FAIL line-height %d: want %s got %s\n", k, want[k], got);
			}
		}
		doc_free(&d);
	}
	/* font sizes */
	fsize("px", "p{font-size:14px}", "<p>x", TAG_P, "14.0p");
	fsize("pt", "p{font-size:10pt}", "<p>x", TAG_P, "13.3p");
	fsize("em", "p{font-size:1.5em}", "<p>x", TAG_P, "1.5e");
	fsize("percent", "p{font-size:120%}", "<p>x", TAG_P, "1.2e");
	fsize("keyword", "p{font-size:x-large}", "<p>x", TAG_P, "24.0p");
	fsize("rem", "p{font-size:2rem}", "<p>x", TAG_P, "32.0p");
	fsize("shorthand", "html{font:10px/1 Verdana, sans-serif}", "<p>x", TAG_HTML, "10.0p");
	fsize("shorthand bold", "p{font:bold 1.2em Georgia}", "<p>x", TAG_P, "1.2e");
	fsize("shorthand no size", "p{font:inherit}", "<p>x", TAG_P, "0.0-");
	fsize("inline beats", "p{font-size:10px}", "<p style='font-size:20px'>x", TAG_P, "20.0p");
	fsize("cascade", "p{font-size:10px} .a{font-size:30px}", "<p class=a>x", TAG_P, "30.0p");
	fsize("not a size", "p{font-size:big}", "<p>x", TAG_P, "0.0-");
	printf("css: %d/%d passed\n", runs - fails, runs);
	return fails ? 1 : 0;
}
