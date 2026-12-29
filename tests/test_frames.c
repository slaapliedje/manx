/*
 * test_frames.c - an <iframe>'s document in the page (html/frame.h): its
 * tree under the <iframe>, laid out there; its sheets for it alone and
 * the page's not in it; its links and pictures made absolute; its title
 * not the page's; frames in frames counted.
 */
#include <stdio.h>
#include <string.h>
#include "doc.h"
#include "tags.h"
#include "load.h"
#include "frame.h"
#include "layout.h"

static int runs, fails;

static nodeid find(const struct doc *d, int tag, int nth)
{
	unsigned long i;

	for (i = 2; i < d->nnodes; i++)
		if (d->nodes[i].type == NODE_ELEM && d->nodes[i].tag == tag && nth-- == 0)
			return (nodeid)i;
	return 0;
}

/* the page html, its first <iframe> given doc from url */
static nodeid load(struct doc *d, const char *html, const char *url, const char *doc)
{
	static struct html_load l;
	nodeid host;

	doc_init(d, 0);
	html_load_begin(&l, d, "utf-8", 0);
	html_load_feed(&l, (const unsigned char *)html, strlen(html));
	html_load_end(&l);
	host = find(d, TAG_IFRAME, 0);
	return frame_graft(d, host, url, NULL, 0, (const unsigned char *)doc, strlen(doc));
}

static char *render(const struct doc *d, int width)
{
	static char out[4096];
	struct page pg;
	FILE *f = tmpfile();
	size_t n;

	layout_run(&pg, d, width, TCS_UTF8, 0, 0, NULL);
	layout_print(&pg, f);
	rewind(f);
	n = fread(out, 1, sizeof out - 1, f);
	out[n] = '\0';
	fclose(f);
	layout_free(&pg);
	return out;
}

static void check_text(const char *name, const char *html, const char *url,
	const char *doc, const char *want)
{
	struct doc d;
	const char *got;

	runs++;
	load(&d, html, url, doc);
	got = render(&d, 60);
	if (strcmp(got, want) != 0) {
		fails++;
		printf("FAIL %s\n--- want\n%s--- got\n%s---\n", name, want, got);
	}
	doc_free(&d);
}

static void check_attr(const char *name, const char *html, const char *url,
	const char *doc, int tag, int nth, int attr, const char *want)
{
	struct doc d;
	nodeid k;
	const char *got;

	runs++;
	load(&d, html, url, doc);
	k = find(&d, tag, nth);
	got = k ? doc_attr(&d, k, attr) : NULL;
	if (got == NULL ? want != NULL : want == NULL || strcmp(got, want) != 0) {
		fails++;
		printf("FAIL %s: %s, not %s\n", name, got ? got : "(none)", want ? want : "(none)");
	}
	doc_free(&d);
}

static int fake_w(void *ctx, int attr, int face, const char *s, int n)
{
	(void)ctx; (void)attr; (void)face; (void)s;
	return n * 10;
}

static int fake_h(void *ctx, int attr, int face, int *ascent)
{
	(void)ctx; (void)attr; (void)face;
	*ascent = 9;
	return 12;
}

/* the box with background bg, laid out in pixels: x, w, h as wanted (-1: any) */
static void check_box(const char *name, const char *html, const char *url,
	const char *doc, unsigned long bg, int x, int w, long minh)
{
	static const struct lmetrics m = { fake_w, fake_h, NULL, 10, NULL, NULL };
	struct doc d;
	struct page pg;
	const struct lbox *b = NULL;
	unsigned long i;

	runs++;
	load(&d, html, url, doc);
	layout_run_m(&pg, &d, 400, TCS_UTF8, 0, 0, NULL, &m);
	for (i = 0; i < pg.nboxes; i++)
		if (pg.boxes[i].bg == bg)
			b = &pg.boxes[i];
	if (b == NULL || (x >= 0 && b->x != x) || (w >= 0 && b->w != w)
		|| (minh >= 0 && b->h < minh)) {
		fails++;
		printf("FAIL %s: x=%d w=%d h=%ld, not %d %d >=%ld\n", name,
			b ? b->x : -1, b ? b->w : -1, b ? b->h : -1L, x, w, minh);
	}
	layout_free(&pg);
	doc_free(&d);
}

int main(void)
{
	static const char page[] = "<title>Page</title><style>p{display:none}</style>"
		"<p>page p</p><b>page b</b><iframe src=f.html></iframe><i>after</i>";
	static const char fdoc[] = "<html><head><title>Frame</title>"
		"<style>b{display:none}</style><base href=\"/b/\"></head>"
		"<body><p>in <b>fb</b><a href=g.html>g</a><a href=\"#top\">t</a>"
		"<img src=\"../i.png\"><form action=\"\"></form></body></html>";
	struct doc d;
	nodeid r, inner;

	/* its text where the <iframe> is; the page's p hidden by the page's
	 * sheet, not the frame's; the frame's b hidden by its own, not the
	 * page's */
	check_text("in the page", page, "http://x/dir/f.html", fdoc,
		"page b\n\nin gt\n\nafter\n");	/* (its <p>'s margins; g and t touch) */
	/* its URLs absolute: against its <base href>, else its own */
	check_attr("href", page, "http://x/dir/f.html", fdoc, TAG_A, 0, ATTR_HREF,
		"http://x/b/g.html");
	check_attr("an anchor stays", page, "http://x/dir/f.html", fdoc, TAG_A, 1, ATTR_HREF,
		"#top");
	check_attr("src", page, "http://x/dir/f.html", fdoc, TAG_IMG, 0, ATTR_SRC,
		"http://x/i.png");
	check_attr("an empty action is the document", page, "http://x/dir/f.html", fdoc,
		TAG_FORM, 0, ATTR_ACTION, "http://x/dir/f.html");
	check_attr("without a base, its own", page, "http://x/dir/f.html",
		"<a href=g.html>g</a>", TAG_A, 0, ATTR_HREF, "http://x/dir/g.html");
	check_attr("the root names its source", page, "http://x/dir/f.html", fdoc,
		TAG_SHADOW, 0, ATTR_SRC, "http://x/dir/f.html");
	/* the title is the page's */
	runs++;
	load(&d, page, "http://x/dir/f.html", fdoc);
	if (strcmp(doc_title(&d), "Page") != 0) {
		fails++;
		printf("FAIL title: %s\n", doc_title(&d));
	}
	/* a frame in the frame: one deep; the root flagged */
	r = find(&d, TAG_SHADOW, 0);
	runs++;
	if (!r || !(d.nodes[r].flags & NF_FRAME) || !(d.nodes[r].flags & NF_SHADOW)
		|| d.nodes[r].parent != find(&d, TAG_IFRAME, 0)
		|| !(d.nodes[find(&d, TAG_IFRAME, 0)].flags & NF_HOST)
		|| doc_frame_depth(&d, find(&d, TAG_A, 0)) != 1
		|| doc_frame_depth(&d, find(&d, TAG_B, 0)) != 0) {
		fails++;
		printf("FAIL flags and depth\n");
	}
	/* a second document for the same host: refused */
	runs++;
	if (frame_graft(&d, find(&d, TAG_IFRAME, 0), "http://x/", NULL, 0,
		(const unsigned char *)"<p>no", 5) != 0) {
		fails++;
		printf("FAIL grafted twice\n");
	}
	doc_free(&d);
	/* plain text: preformatted */
	runs++;
	doc_init(&d, 0);
	{
		static struct html_load l;

		html_load_begin(&l, &d, "utf-8", 0);
		html_load_feed(&l, (const unsigned char *)"<iframe src=t.txt></iframe>", 27);
		html_load_end(&l);
	}
	frame_graft(&d, find(&d, TAG_IFRAME, 0), "http://x/t.txt", NULL, 1,
		(const unsigned char *)"a <b>\n  two", 11);
	if (strcmp(render(&d, 60), "a <b>\n  two\n") != 0) {
		fails++;
		printf("FAIL plain: %s", render(&d, 60));
	}
	doc_free(&d);
	/* a picture as the document */
	runs++;
	load(&d, "<iframe src=p.png></iframe>", NULL, "");
	doc_free(&d);
	doc_init(&d, 0);
	{
		static struct html_load l;

		html_load_begin(&l, &d, "utf-8", 0);
		html_load_feed(&l, (const unsigned char *)"<iframe src=p.png></iframe>", 27);
		html_load_end(&l);
	}
	inner = frame_graft_image(&d, find(&d, TAG_IFRAME, 0), "http://x/p.png");
	if (!inner || !find(&d, TAG_IMG, 0)
		|| strcmp(doc_attr(&d, find(&d, TAG_IMG, 0), ATTR_SRC), "http://x/p.png") != 0) {
		fails++;
		printf("FAIL picture\n");
	}
	doc_free(&d);
	/* in pixels: as wide as its width=, at least as high as its height= */
	check_box("box", "<iframe src=f.html width=200 height=50 style='background:#0f0'></iframe>",
		"http://x/f.html", "<p>in", 0x00ff00UL, -1, 202, 52);	/* (its border's pixel each side) */
	check_box("box from a sheet", "<style>iframe{width:150px;height:30px;background:#0f0}</style>"
		"<iframe src=f.html></iframe>", "http://x/f.html",
		"<p>one<p>two<p>three<p>four", 0x00ff00UL, -1, 152, 32);
	printf("frames: %d/%d passed\n", runs - fails, runs);
	return fails ? 1 : 0;
}
