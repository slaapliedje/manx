/*
 * pageimg.c - the page's images (pageimg.h).
 *
 * Every <img> with a src gets an entry when the page arrives, in document
 * order (node order). An entry's file is fetched whole and kept, its size
 * read from the header (img_probe), and it is decoded through
 * image/pixels to the screen at the size the layout gives it, as many
 * times as that size changes. Kept files are dropped past PIMG_HOLD bytes
 * once their image is on the screen (fetched again only if the size
 * changes). Images up to PIMG_CACHE_MAX go in the disk cache, so that a
 * page seen again (Back) takes them from there: a fresh copy as it is, a
 * stale one checked with the server first (If-None-Match /
 * If-Modified-Since: a 304 renews it).
 *
 * Boxes' background pictures (CSS background-image) are entries too, one
 * a URL however many boxes have it (a sprite), registered after each
 * layout (pimg_bgs) and decoded at their own size.
 *
 * Order: the images shown first (decoded if fetched, else fetched); then
 * the background pictures of the boxes down to the bottom of what is
 * shown; then the images whose size isn't known yet, in document order
 * (until it is, the layout shows their alt text, and they may be
 * anywhere); then the rest, nearest the lines shown first; then the
 * other background pictures.
 *
 * The screen keeps a decoded image (a pixmap in the X server, as big as
 * the image at its depth); a long page's add up to more than a small
 * server has. Past the limit pimg_limit() sets, the images farthest from
 * the lines shown are dropped from the screen (never one within a
 * screenful of them, nor a positioned layer's), farthest first, and
 * decoded again when scrolled back to; a dropped file comes from the disk
 * cache again. MANX_IMGLOG=1 logs the drops.
 */
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "os.h"
#include "fetch.h"
#include "cache.h"
#include "tags.h"
#include "css.h"
#include "image.h"
#include "pixels.h"
#include "screen.h"
#include "pageimg.h"
#include "pagejs.h"

#define PIMG_MAX_FILE	(1536UL * 1024)	/* no image file bigger */
#define PIMG_HOLD	(2048UL * 1024)	/* files kept, all together */
/* what one decode may take beyond its file: a JPEG's state, a lossless
 * WebP's 4 bytes a pixel; a 68030 or transputer has little to give */
#if defined(__m68k__) || defined(MANX_HELIOS)
#define PIMG_DEC_EXTRA	(512UL * 1024)
#else
#define PIMG_DEC_EXTRA	(4096UL * 1024)
#endif
#define PIMG_ROWS_POLL	8		/* rows decoded between polls */
#define PIMG_CACHE_MAX	(256UL * 1024)	/* bigger ones: not kept on disk
					 * (the cache is pages' too) */
#define PIMG_MAX_BG	512		/* background pictures, a page */
#define PIMG_BG_PIXELS	(1024UL * 1024)	/* none bigger (held whole, at its
					 * own size, on the screen) */

enum { P_NEW, P_HAVE, P_FAILED, P_SKIP,
	P_BLOCKED };			/* its host is on the block list: nothing
					   shows, not even the alt text */

struct pent {
	nodeid node;
	const char *src;		/* the doc's, or own */
	char *own;			/* a URL chosen from a srcset (copied) */
	unsigned char state;
	unsigned char bad;		/* decoding at bw x bh failed: not again */
	unsigned char whole;		/* scr has every row */
	unsigned char held;		/* data counted in g_held */
	unsigned char tries;		/* fetches that got no answer at all */
	int iw, ih;			/* its own size (0: not known yet) */
	unsigned char *data;		/* the file (P_HAVE) */
	size_t len, cap;
	void *scr;			/* on the screen, sw x sh */
	int sw, sh, bw, bh;
	unsigned gen;			/* g_gen: laid out as an image */
	unsigned long hash;		/* its src's (pimg_sync: still the same?) */
	long line;			/* where this layout shows it (-1: a
					 * layer's, or not as an image) */
};

static struct pent *g_e;
static int g_n;
static struct pent *g_b;		/* background pictures (own: the URL) */
static int g_nb, g_bcap;
static const struct doc *g_d;
static struct url g_base;
static int g_local;		/* the page is a file: subresources may be */
static char g_referer[URL_MAX];
static size_t g_held;
static unsigned g_gen;
static unsigned long g_fetch_len;	/* of the fetch under way */
static unsigned long g_scr_limit;	/* bytes of pictures the screen may
					 * hold (0: as many as it will) */
static unsigned long g_scr_bytes;	/* what it holds now */
static int g_log = -1;			/* MANX_IMGLOG */

/* --- the entries ------------------------------------------------------------ */

static int logging(void)
{
	if (g_log < 0)
		g_log = getenv("MANX_IMGLOG") != NULL;
	return g_log;
}

static void drop_data(struct pent *e)
{
	if (e->held)
		g_held -= e->len < g_held ? e->len : g_held;
	xfree(e->data);
	e->data = NULL;
	e->len = e->cap = 0;
	e->held = 0;
}

static void drop_scr(struct pent *e)
{
	if (e->scr) {
		unsigned long b = scr_image_bytes(e->scr);

		g_scr_bytes -= b < g_scr_bytes ? b : g_scr_bytes;
		scr_image_free(e->scr);
	}
	e->scr = NULL;
	e->sw = e->sh = 0;
	e->whole = 0;
}

void pimg_limit(unsigned long bytes)
{
	g_scr_limit = bytes;
}

/* How far off the screen counts as near, in lines: a screenful of them
 * above the lines shown (top, rows of them) and one below, by their
 * heights where the layout has them (a screenful may be a line or two,
 * when they hold tall pictures), else rows; the next line at the least. */
static void near_lines(const struct page *p, long top, long rows, long *above,
	long *below)
{
	long ln, n;
	int h, y;

	*above = *below = rows;
	if (p->heights == NULL)
		return;
	h = scr_pane_h();
	for (ln = top - 1, n = 0, y = 0; ln >= 0; ln--, n++) {
		y += p->heights[ln].height;
		if (y > h)
			break;
	}
	*above = n > 0 ? n : 1;
	for (ln = top + rows, n = 0, y = 0; ln < (long)p->nlines; ln++, n++) {
		y += p->heights[ln].height;
		if (y > h)
			break;
	}
	*below = n > 0 ? n : 1;
}

/* Over the limit: the images farthest from the lines shown (top, rows of
 * them) off the screen until under it. Those not laid out as images at all
 * (alt text, after a new layout) go first; one near the lines shown (above
 * lines up, below down), or a layer's, never. */
static void trim(long top, long rows, long above, long below)
{
	while (g_scr_limit && g_scr_bytes > g_scr_limit) {
		struct pent *best = NULL;
		long bestd = -1;
		int i;

		for (i = 0; i < g_n; i++) {
			struct pent *e = &g_e[i];
			long d;

			/* (a small one frees next to nothing: not worth the
			 * decoding again) */
			if (e->scr == NULL || scr_image_bytes(e->scr) < 8192)
				continue;
			if (e->gen != g_gen)
				d = LONG_MAX;
			else if (e->line < 0)
				continue;
			else if (e->line < top) {
				d = top - e->line;
				if (d <= above)
					continue;
			} else if (e->line >= top + rows) {
				d = e->line - (top + rows) + 1;
				if (d <= below)
					continue;
			} else
				continue;
			if (d > bestd) {
				best = e;
				bestd = d;
			}
		}
		if (best == NULL)
			return;
		if (logging())
			fprintf(stderr, "pimg: drop %dx%d at line %ld (%lu KB on the screen, limit %lu)\n",
				best->sw, best->sh, best->line, g_scr_bytes >> 10, g_scr_limit >> 10);
		drop_scr(best);
	}
}

void pimg_end(void)
{
	int i;

	for (i = 0; i < g_n; i++) {
		drop_data(&g_e[i]);
		drop_scr(&g_e[i]);
		xfree(g_e[i].own);
	}
	xfree(g_e);
	g_e = NULL;
	g_n = 0;
	for (i = 0; i < g_nb; i++) {
		drop_data(&g_b[i]);
		drop_scr(&g_b[i]);
		xfree(g_b[i].own);
	}
	xfree(g_b);
	g_b = NULL;
	g_nb = g_bcap = 0;
	g_d = NULL;
	g_held = 0;
	g_scr_bytes = 0;
}

/* a width/height attribute of 1 or less: a tracking pixel */
static int tiny(const char *v)
{
	return v && (strcmp(v, "0") == 0 || strcmp(v, "1") == 0
		|| strcmp(v, "0px") == 0 || strcmp(v, "1px") == 0);
}

/* a lazy-loading page's stand-in picture (the real one in data-src) */
static int placeholder(const char *s)
{
	const char *b = strrchr(s, '/');

	if (strncmp(s, "data:", 5) == 0)
		return strlen(s) < 300;
	b = b ? b + 1 : s;
	return strncmp(b, "blank.", 6) == 0 || strncmp(b, "spacer.", 7) == 0
		|| strncmp(b, "pixel.", 6) == 0 || strncmp(b, "transparent.", 12) == 0
		|| strncmp(b, "placeholder", 11) == 0;
}

/* a <source type=""> this can show */
static int shown_type(const char *t)
{
	return strncmp(t, "image/jpeg", 10) == 0 || strncmp(t, "image/jpg", 9) == 0
		|| strncmp(t, "image/png", 9) == 0 || strncmp(t, "image/gif", 9) == 0
		|| strncmp(t, "image/pjpeg", 11) == 0 || strncmp(t, "image/webp", 10) == 0
#ifdef MANX_SVG
		|| strncmp(t, "image/svg+xml", 13) == 0
#endif
		;
}

/*
 * The picture <img> id is to show, when not just its src: in a <picture>,
 * the first <source> this can show whose media= holds; else its srcset
 * (or a lazy-loading page's data-srcset), a candidate the size it's shown
 * at (doc_srcset_pick; the document keeps only that one); else data-src
 * where src is a stand-in. A copy, or NULL for src as it is.
 */
static char *pick(const struct doc *d, nodeid id)
{
	nodeid par = d->nodes[id].parent, c;
	int vw = scr_pane_w(), target = vw;
	const char *v, *u = NULL;
	size_t n = 0;
	char *r;

	if ((v = doc_attr(d, id, ATTR_WIDTH)) != NULL && atoi(v) > 0
		&& !strchr(v, '%') && atoi(v) < target)
		target = atoi(v);
	if (par && d->nodes[par].tag == TAG_PICTURE)
		for (c = d->nodes[par].first; c && c != id && u == NULL; c = d->nodes[c].next) {
			const char *t, *m;

			if (d->nodes[c].type != NODE_ELEM || d->nodes[c].tag != TAG_SOURCE
				|| (v = doc_attr(d, c, ATTR_SRCSET)) == NULL)
				continue;
			if ((t = doc_attr(d, c, ATTR_TYPE)) != NULL && *t && !shown_type(t))
				continue;
			if ((m = doc_attr(d, c, ATTR_MEDIA)) != NULL && *m
				&& !css_media_matches(m, vw))
				continue;
			u = doc_srcset_pick(v, target, &n);
		}
	if (u == NULL && ((v = doc_attr(d, id, ATTR_SRCSET)) != NULL
		|| (v = doc_attr(d, id, ATTR_DATA_SRCSET)) != NULL))
		u = doc_srcset_pick(v, target, &n);
	if (u == NULL && (v = doc_attr(d, id, ATTR_DATA_SRC)) != NULL && *v) {
		const char *s = doc_attr(d, id, ATTR_SRC);

		if (s == NULL || *s == '\0' || placeholder(s)) {
			u = v;
			n = strlen(v);
		}
	}
	if (u == NULL || n == 0 || (r = xmalloc(n + 1)) == NULL)
		return NULL;
	memcpy(r, u, n);
	r[n] = '\0';
	return r;
}

#ifdef MANX_SVG
#define IN_PAGE(d, id)	((d)->nodes[id].tag == TAG_CANVAS || ((d)->nodes[id].tag == TAG_SVG \
				&& doc_attr(d, (nodeid)(id), ATTR_SRC) != NULL))
#else
#define IN_PAGE(d, id)	0
#endif
static int data_url(struct pent *e, const char *s);

/* a <canvas>'s pixels, as they are now: 0, or -1 (it has none) */
static int canvas_data(struct pent *e)
{
	unsigned long v = 0;
	int w, h;
	const unsigned char *px = pagejs_canvas(e->node, &w, &h, &v);
	size_t n;

	drop_data(e);
	if (px == NULL)
		return -1;
	n = (size_t)w * (size_t)h * 4;
	if ((e->data = xmalloc(IMG_RAW_HEAD + n)) == NULL)
		return -1;
	memcpy(e->data, "\1MXC", 4);
	e->data[4] = (unsigned char)w;
	e->data[5] = (unsigned char)(w >> 8);
	e->data[8] = (unsigned char)h;
	e->data[9] = (unsigned char)(h >> 8);
	e->data[6] = e->data[7] = e->data[10] = e->data[11] = 0;
	memcpy(e->data + IMG_RAW_HEAD, px, n);
	e->len = e->cap = IMG_RAW_HEAD + n;
	e->iw = w;
	e->ih = h;
	e->hash = v;
	g_held += e->len;
	e->held = 1;
	e->state = P_HAVE;
	return 0;
}

int pimg_drawn(void)
{
	unsigned long v;
	int i, w, h, n = 0;

	for (i = 0; i < g_n; i++) {
		struct pent *e = &g_e[i];

		if (g_d->nodes[e->node].tag != TAG_CANVAS || pagejs_canvas(e->node, &w, &h, &v) == NULL
			|| v == e->hash || canvas_data(e) < 0)
			continue;
		e->whole = 0;
		e->bad = 0;
		n++;
	}
	return n;
}
#ifdef MANX_SVG
static int append(struct pent *e, const unsigned char *b, size_t n);

/* What an <svg>'s <use>s name and it hasn't got, another <svg> of the page
 * may have (a sheet of icons at its start): put in, before its end. */
static void other_svgs(const struct doc *d, struct pent *e)
{
	const char *id;
	size_t at = 0, idn, from, len, i;
	int left = 50;

	while (left-- > 0 && svg_next_use((char *)e->data, e->len, &at, &id, &idn)) {
		unsigned long k;
		char name[100];

		if (idn >= sizeof name || svg_by_id((char *)e->data, e->len, id, idn, &from, &len))
			continue;
		memcpy(name, id, idn);
		for (k = 2; k < d->nnodes; k++) {
			const char *s;

			if (d->nodes[k].type != NODE_ELEM || !IN_PAGE(d, k) || k == e->node)
				continue;
			s = doc_attr(d, (nodeid)k, ATTR_SRC);
			if (!svg_by_id(s, strlen(s), name, idn, &from, &len))
				continue;
			for (i = e->len; i > 6 && memcmp(e->data + i - 6, "</svg", 5) != 0; i--)
				;
			if (i <= 6)
				return;
			e->len = i - 6;
			if (append(e, (const unsigned char *)"<defs>", 6) < 0)
				return;
			for (s += from, i = 0; i < len; i++) {	/* (% is %25 there) */
				if (append(e, (const unsigned char *)s + i, 1) < 0)
					return;
				if (s[i] == '%')
					i += 2;
			}
			if (append(e, (const unsigned char *)"</defs></svg>", 13) < 0)
				return;
			break;
		}
	}
}
#endif

/* the page's pictures into g_e[], none fetched yet */
static void gather(void)
{
	const struct doc *d = g_d;
	unsigned long id;
	int n = 0;

	for (id = 2; id < d->nnodes; id++)
		if (d->nodes[id].type == NODE_ELEM
			&& (!d->scripts || doc_connected(d, (nodeid)id))
			&& (d->nodes[id].tag == TAG_IMG || d->nodes[id].tag == TAG_IMAGE
			|| IN_PAGE(d, id) || doc_object_image(d, (nodeid)id)))
			n++;
	if (n == 0)
		return;
	if (n > LAYOUT_MAX_IMAGES)
		n = LAYOUT_MAX_IMAGES;
	if ((g_e = xmalloc((size_t)n * sizeof *g_e)) == NULL)
		return;
	memset(g_e, 0, (size_t)n * sizeof *g_e);
	for (id = 2; id < d->nnodes && g_n < n; id++) {
		struct pent *e;
		const char *src;

		if (d->nodes[id].type != NODE_ELEM)
			continue;
		if (d->scripts && (d->nodes[id].tag == TAG_IMG || d->nodes[id].tag == TAG_IMAGE
			|| d->nodes[id].tag == TAG_SVG || d->nodes[id].tag == TAG_OBJECT
			|| d->nodes[id].tag == TAG_CANVAS)
			&& !doc_connected(d, (nodeid)id))
			continue;	/* (a script took it out) */
#ifdef MANX_SVG
		if (IN_PAGE(d, id)) {
			/* an <svg> in the page: all here already */
			e = &g_e[g_n++];
			e->node = (nodeid)id;
			if (d->nodes[id].tag == TAG_CANVAS) {
				e->src = "";
				if (canvas_data(e) < 0)
					e->state = P_SKIP;
				continue;
			}
			e->src = doc_attr(d, (nodeid)id, ATTR_SRC);
			if ((tiny(doc_attr(d, (nodeid)id, ATTR_WIDTH))
				&& tiny(doc_attr(d, (nodeid)id, ATTR_HEIGHT)))
				|| data_url(e, e->src) < 0
				|| !img_probe(e->data, e->len, &e->iw, &e->ih)) {
				drop_data(e);
				e->iw = e->ih = 0;
				e->state = P_SKIP;
			} else {
				other_svgs(d, e);
				g_held += e->len;
				e->held = 1;
				e->state = P_HAVE;
			}
			continue;
		}
#endif
		if (d->nodes[id].tag == TAG_OBJECT) {
			/* (an <object> showing a picture: as an <img>) */
			if ((src = doc_object_image(d, (nodeid)id)) == NULL)
				continue;
			e = &g_e[g_n++];
			e->node = (nodeid)id;
			e->src = src;
			continue;
		}
		if (d->nodes[id].tag != TAG_IMG && d->nodes[id].tag != TAG_IMAGE)
			continue;
		e = &g_e[g_n++];
		e->node = (nodeid)id;
		src = doc_attr(d, (nodeid)id, ATTR_SRC);
		if ((e->own = pick(d, (nodeid)id)) != NULL)
			src = e->own;
		e->src = src;
		if (src == NULL || *src == '\0'
			|| (tiny(doc_attr(d, (nodeid)id, ATTR_WIDTH))
			&& tiny(doc_attr(d, (nodeid)id, ATTR_HEIGHT))))
			e->state = P_SKIP;
	}
	for (n = 0; n < g_n; n++) {
		const char *s = g_e[n].src;

		if (d->nodes[g_e[n].node].tag == TAG_CANVAS)
			continue;	/* (which of its pictures it is) */
		for (g_e[n].hash = 5381; s && *s; s++)
			g_e[n].hash = g_e[n].hash * 33 + (unsigned char)*s;
	}
}

void pimg_sync(void)
{
	struct pent *was = g_e;
	int nwas = g_n, i, k = 0;

	if (g_d == NULL)
		return;
	g_e = NULL;
	g_n = 0;
	gather();
	/* (both in the order of their nodes) */
	for (i = 0; i < nwas; i++) {
		struct pent *o = &was[i], *e;
		const char *src;
		char *own;

		while (k < g_n && g_e[k].node < o->node)
			k++;
		e = k < g_n && g_e[k].node == o->node ? &g_e[k] : NULL;
		if (e && e->src && o->hash == e->hash && o->state != P_SKIP && e->state != P_SKIP) {
			/* (its strings may have moved: the new one's) */
			src = e->src;
			own = e->own;
			if (e->data)
				drop_data(e);
			*e = *o;
			o->own = NULL;
			o->data = NULL;
			o->scr = NULL;
			e->src = src;
			e->own = own;
		} else {
			if (e && e->state == P_HAVE && g_d->nodes[e->node].tag == TAG_CANVAS && e->scr == NULL) {
				/* (what it showed, until it is made again) */
				e->scr = o->scr;
				e->sw = o->sw;
				e->sh = o->sh;
				o->scr = NULL;
			}
			drop_data(o);
			drop_scr(o);
		}
		xfree(o->own);
	}
	xfree(was);
}

void pimg_moved(void)
{
	int i;

	for (i = 0; i < g_n; i++) {
		struct pent *e = &g_e[i];

		if (e->own == NULL && e->src && g_d->nodes[e->node].tag != TAG_CANVAS)
			e->src = g_d->nodes[e->node].tag == TAG_OBJECT ? doc_object_image(g_d, e->node)
				: doc_attr(g_d, e->node, ATTR_SRC);
	}
}

void pimg_begin(const struct doc *d, const struct url *base, const char *page_url)
{
	pimg_end();
	if (scr_pixels() == NULL)
		return;
	g_d = d;
	g_base = *base;
	snprintf(g_referer, sizeof g_referer, "%s", page_url ? page_url : "");
	/* (a page from the network gets no local files: a fifo or a tty
	 * would hang the reading - <base href> can't change that) */
	g_local = strncmp(g_referer, "file:", 5) == 0;
	gather();
}

static struct pent *find(nodeid node)
{
	int lo = 0, hi = g_n - 1;

	while (lo <= hi) {
		int mid = (lo + hi) / 2;

		if (g_e[mid].node == node)
			return &g_e[mid];
		if (g_e[mid].node < node)
			lo = mid + 1;
		else
			hi = mid - 1;
	}
	return NULL;
}

int pimg_size(nodeid node, int *w, int *h)
{
	struct pent *e = find(node);

	if (e == NULL)
		return 0;
	if (e->state == P_BLOCKED) {
		*w = *h = 0;		/* known: there is nothing to show */
		return 1;
	}
	if (e->iw <= 0 || e->ih <= 0 || e->state == P_FAILED)
		return 0;
	*w = e->iw;
	*h = e->ih;
	return 1;
}

void *pimg_screen(const struct page *p, long k)
{
	struct pent *e;

	if (k < 0 || k >= (long)p->nimages || (e = find(p->images[k].node)) == NULL)
		return NULL;
	if (e->scr && e->sw == p->images[k].w && e->sh == p->images[k].h)
		return e->scr;
	return NULL;
}

void pimg_cancel(void)
{
	int i;

	for (i = 0; i < g_n; i++)
		if (g_e[i].state == P_NEW && g_e[i].data == NULL && g_e[i].iw == 0)
			g_e[i].state = P_SKIP;
	for (i = 0; i < g_nb; i++)
		if (g_b[i].state == P_NEW && g_b[i].data == NULL)
			g_b[i].state = P_SKIP;
}

/* the entry for a background picture's URL (made if new), or -1 */
static int bg_ent(const struct lbgimg *g)
{
	static struct url b, u;
	static char url[URL_MAX];
	const char *abs = url;
	struct pent *e;
	size_t n;
	int i;

	if (strncmp(g->src, "data:", 5) == 0)
		abs = g->src;
	else if ((g->base && url_parse(g->base, &b) < 0)
		|| url_resolve(g->base ? &b : &g_base, g->src, &u) < 0
		|| url_format(&u, url, sizeof url, 0) < 0)
		return -1;
	for (i = 0; i < g_nb; i++)
		if (strcmp(g_b[i].own, abs) == 0)
			return i;
	if (g_nb == PIMG_MAX_BG)
		return -1;
	if (g_nb == g_bcap) {
		int c = g_bcap ? g_bcap * 2 : 16;

		if ((e = xrealloc(g_b, (size_t)c * sizeof *e)) == NULL)
			return -1;
		g_b = e;
		g_bcap = c;
	}
	e = &g_b[g_nb];
	memset(e, 0, sizeof *e);
	n = strlen(abs);
	if ((e->own = xmalloc(n + 1)) == NULL)
		return -1;
	memcpy(e->own, abs, n + 1);
	e->src = e->own;
	return g_nb++;
}

void pimg_bgs(struct page *p)
{
	unsigned long i;

	if (g_d == NULL || scr_pixels() == NULL)
		return;
	for (i = 0; i < p->nbgimgs; i++)
		if (p->bgimgs[i].ent == -1) {
			int k = bg_ent(&p->bgimgs[i]);

			p->bgimgs[i].ent = k < 0 ? -2 : k;
		}
}

/* top page p's background picture k (lbox.bgi): its entry, or NULL */
static struct pent *bg_of(const struct page *p, unsigned k)
{
	int ent;

	if (k == 0 || k > p->nbgimgs || (ent = p->bgimgs[k - 1].ent) < 0 || ent >= g_nb)
		return NULL;
	return &g_b[ent];
}

void *pimg_bg_screen(const struct page *p, unsigned k, int *w, int *h)
{
	struct pent *e = bg_of(p, k);

	if (e == NULL || e->scr == NULL || e->state == P_FAILED
		|| e->state == P_BLOCKED)
		return NULL;
	*w = e->sw;
	*h = e->sh;
	return e->scr;
}

void pimg_count(int *total, int *done)
{
	int i;

	*total = *done = 0;
	for (i = 0; i < g_n; i++) {
		if (g_e[i].state == P_SKIP)
			continue;
		(*total)++;
		if (g_e[i].state != P_NEW || g_e[i].iw > 0)
			(*done)++;
	}
	for (i = 0; i < g_nb; i++) {
		if (g_b[i].state == P_SKIP)
			continue;
		(*total)++;
		if (g_b[i].state != P_NEW || g_b[i].iw > 0)
			(*done)++;
	}
}

unsigned long pimg_fetching(void)
{
	return g_fetch_len;
}

/* --- fetching ---------------------------------------------------------------- */

struct fetching {
	struct pent *e;
	int status, too_big, stopped, answered;
	char cc[200], expires[64], date[64], etag[128], lastmod[64], ctype[128];
	int (*poll)(void *ctx, int shown);
	void *ctx;
};

static void on_head(void *ctx, int status, const char *ctype, const char *charset,
	const char *url)
{
	struct fetching *f = ctx;

	(void)charset;
	(void)url;
	f->status = status;
	f->answered = 1;
	snprintf(f->ctype, sizeof f->ctype, "%s", ctype ? ctype : "");
}

/* the headers the disk cache wants */
static void on_header(void *ctx, const char *name, const char *value)
{
	struct fetching *f = ctx;
	char low[32];
	size_t i;

	for (i = 0; name[i] && i < sizeof low - 1; i++)
		low[i] = (char)(name[i] >= 'A' && name[i] <= 'Z' ? name[i] + 32 : name[i]);
	low[i] = '\0';
	if (strcmp(low, "cache-control") == 0)
		snprintf(f->cc, sizeof f->cc, "%s", value);
	else if (strcmp(low, "expires") == 0)
		snprintf(f->expires, sizeof f->expires, "%s", value);
	else if (strcmp(low, "date") == 0)
		snprintf(f->date, sizeof f->date, "%s", value);
	else if (strcmp(low, "etag") == 0)
		snprintf(f->etag, sizeof f->etag, "%s", value);
	else if (strcmp(low, "last-modified") == 0)
		snprintf(f->lastmod, sizeof f->lastmod, "%s", value);
}

static int append(struct pent *e, const unsigned char *b, size_t n)
{
	if (e->len + n > PIMG_MAX_FILE)
		return -1;
	if (e->len + n > e->cap) {
		size_t c = e->cap ? e->cap * 2 : 16384;
		unsigned char *q;

		while (c < e->len + n)
			c *= 2;
		if (c > PIMG_MAX_FILE)
			c = PIMG_MAX_FILE;
		if ((q = xrealloc(e->data, c)) == NULL)
			return -1;
		e->data = q;
		e->cap = c;
	}
	memcpy(e->data + e->len, b, n);
	e->len += n;
	return 0;
}

static int on_body(void *ctx, const unsigned char *b, size_t n)
{
	struct fetching *f = ctx;

	if (append(f->e, b, n) < 0) {
		f->too_big = 1;
		return -1;
	}
	g_fetch_len = f->e->len;
	if (f->poll(f->ctx, 0) < 0) {
		f->stopped = 1;
		return -1;
	}
	return 0;
}

static void on_reset(void *ctx)
{
	struct fetching *f = ctx;

	f->e->len = 0;
}

static int b64(int c)
{
	if (c >= 'A' && c <= 'Z')
		return c - 'A';
	if (c >= 'a' && c <= 'z')
		return c - 'a' + 26;
	if (c >= '0' && c <= '9')
		return c - '0' + 52;
	if (c == '+' || c == '-')
		return 62;
	if (c == '/' || c == '_')
		return 63;
	return -1;
}

static int hexv(int c)
{
	return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10
		: c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

/* a data: URL's bytes: base64, or an SVG's text, escaped */
static int data_url(struct pent *e, const char *s)
{
	const char *comma = strchr(s, ',');
	unsigned long acc = 0;
	int bits = 0;

	if (comma == NULL)
		return -1;
	if (comma - s < 7 || strncmp(comma - 7, ";base64", 7) != 0) {
		if (strncmp(s, "data:image/svg+xml", 18) != 0)
			return -1;
		for (s = comma + 1; *s; s++) {
			unsigned char c = (unsigned char)*s;

			if (c == '%' && hexv(s[1]) >= 0 && hexv(s[2]) >= 0) {
				c = (unsigned char)(hexv(s[1]) * 16 + hexv(s[2]));
				s += 2;
			}
			if (append(e, &c, 1) < 0)
				return -1;
		}
		return 0;
	}
	for (s = comma + 1; *s; s++) {
		int v = b64((unsigned char)*s);
		unsigned char c;

		if (*s == '%' && hexv(s[1]) >= 0 && hexv(s[2]) >= 0) {
			/* (escaped, as in a style sheet's url(): %2F) */
			v = b64(hexv(s[1]) * 16 + hexv(s[2]));
			s += 2;
		}
		if (v < 0)
			continue;	/* (white space, padding) */
		acc = acc << 6 | (unsigned long)v;
		bits += 6;
		if (bits >= 8) {
			bits -= 8;
			c = (unsigned char)(acc >> bits);
			if (append(e, &c, 1) < 0)
				return -1;
		}
	}
	return 0;
}

/* a cached copy's bytes, into the entry */
static int cached_body(void *ctx, const unsigned char *b, size_t n)
{
	return append(ctx, b, n);
}

/* e's file into the disk cache under key, fresh as f's headers say (old:
 * the cached copy's, for validators a 304 didn't repeat) */
static void keep(const char *key, const char *final_url, const struct pent *e,
	const struct fetching *f, const struct cache_meta *old)
{
	static struct cache_meta m;
	int no_store;
	long now = (long)time(NULL);

	if (e->len == 0 || e->len > PIMG_CACHE_MAX)
		return;
	memset(&m, 0, sizeof m);
	m.fresh_until = cache_freshness(f->cc[0] ? f->cc : NULL,
		f->expires[0] ? f->expires : NULL, f->date[0] ? f->date : NULL, now,
		&no_store);
	if (no_store) {
		cache_remove(key);
		return;
	}
	snprintf(m.url, sizeof m.url, "%s", key);
	snprintf(m.location, sizeof m.location, "%s", final_url);
	snprintf(m.type, sizeof m.type, "%s", f->ctype[0] || !old ? f->ctype : old->type);
	m.stored = now;
	snprintf(m.etag, sizeof m.etag, "%s", f->etag[0] || !old ? f->etag : old->etag);
	snprintf(m.last_modified, sizeof m.last_modified, "%s",
		f->lastmod[0] || !old ? f->lastmod : old->last_modified);
	m.size = (long)e->len;
	cache_put(&m, e->data, e->len);
}

static int fetch_one(struct pent *e, int (*poll)(void *ctx, int shown), void *ctx)
{
	static struct cache_meta m;
	struct fetching f;
	struct fetch_cb cb;
	struct fetch_opts opts;
	struct fetch_result *res;
	struct url u;
	char url[URL_MAX], final[URL_MAX], cond[400];
	int rc, cached = 0, blocked = 0;

#ifdef MANX_SVG
	if (g_d->nodes[e->node].tag == TAG_CANVAS && e->node) {
		if (canvas_data(e) < 0)
			e->state = P_FAILED;
		return PIMG_WORKED;
	}
#endif
	drop_data(e);
	if (strncmp(e->src, "data:", 5) == 0) {
		rc = data_url(e, e->src);
	} else {
		if (url_resolve(&g_base, e->src, &u) < 0
			|| url_format(&u, url, sizeof url, 0) < 0
			|| (strncmp(url, "http://", 7) && strncmp(url, "https://", 8)
			&& (strncmp(url, "file:", 5) || !g_local))) {
			e->state = P_FAILED;
			return PIMG_WORKED;
		}
		memset(&opts, 0, sizeof opts);
		opts.page_host = g_local ? NULL : g_base.host;
		/* the disk cache: a fresh copy is all it takes; a stale one
		 * may only need the server's word that it is still good */
		if (strncmp(url, "file:", 5) != 0 && cache_lookup(url, &m)) {
			cached = 1;
			if (m.fresh_until > (long)time(NULL)
				&& cache_read(url, &m, cached_body, e) == 0 && e->len > 0) {
				rc = 0;
				goto have;
			}
			drop_data(e);
			cond[0] = '\0';
			if (m.etag[0])
				snprintf(cond, sizeof cond, "If-None-Match: %s\r\n", m.etag);
			else if (m.last_modified[0])
				snprintf(cond, sizeof cond, "If-Modified-Since: %s\r\n",
					m.last_modified);
			if (cond[0])
				opts.extra = cond;
		}
		memset(&f, 0, sizeof f);
		f.e = e;
		f.status = 200;
		f.poll = poll;
		f.ctx = ctx;
		memset(&cb, 0, sizeof cb);
		cb.ctx = &f;
		cb.head = on_head;
		cb.header = on_header;
		cb.body = on_body;
		cb.reset = on_reset;
		opts.referer = g_referer[0] ? g_referer : NULL;
		/* (a fetch_result is big: not on the stack) */
		if ((res = xmalloc(sizeof *res)) == NULL)
			return PIMG_WORKED;
		g_fetch_len = 0;
		rc = fetch_ex(url, "GET", &opts, &cb, res);
		g_fetch_len = 0;
		snprintf(final, sizeof final, "%s", res->url[0] ? res->url : url);
		blocked = res->blocked;
		xfree(res);
		if (f.stopped) {
			drop_data(e);		/* (from the start next time) */
			return PIMG_STOPPED;
		}
		if (blocked) {
			/* an ad or tracker host: nothing to show, and the alt
			 * text goes too, so lay out again */
			drop_data(e);
			e->iw = e->ih = 0;
			e->state = P_BLOCKED;
			return PIMG_SIZED;
		}
		if (rc < 0 && !f.answered && ++e->tries < 3) {
			/* no answer at all (the network gone a moment, as a
			 * TT's WiFi can): again later, not given up */
			drop_data(e);
			return PIMG_WORKED;
		}
		if (rc == 0 && f.status == 304 && cached) {
			/* not changed: the cached copy, good for longer */
			drop_data(e);
			if (cache_read(url, &m, cached_body, e) == 0 && e->len > 0)
				keep(url, m.location[0] ? m.location : final, e, &f, &m);
			else
				rc = -1;
		} else if (f.too_big || f.status != 200)
			rc = -1;
		else if (rc == 0 && strncmp(url, "file:", 5) != 0)
			keep(url, final, e, &f, NULL);
	}
have:
	if (rc < 0 || !img_probe(e->data, e->len, &e->iw, &e->ih)) {
		drop_data(e);
		e->iw = e->ih = 0;
		e->state = P_FAILED;
		return PIMG_WORKED;
	}
	g_held += e->len;
	e->held = 1;
	e->state = P_HAVE;
	return PIMG_WORKED;
}

/* --- decoding ------------------------------------------------------------------ */

struct decoding {
	struct pent *e;
	int rows;
	int stopped;
	int (*poll)(void *ctx, int shown);
	void *ctx;
};

static int dec_size(void *ctx, int w, int h, int masked)
{
	struct decoding *g = ctx;

	if ((g->e->scr = scr_image_new(w, h, masked)) == NULL)
		return -1;
	g->e->sw = w;
	g->e->sh = h;
	g_scr_bytes += scr_image_bytes(g->e->scr);
	return 0;
}

static int dec_row(void *ctx, int y, const unsigned char *px, const unsigned char *mask)
{
	struct decoding *g = ctx;

	scr_image_row(g->e->scr, y, px, mask);
	if (++g->rows % PIMG_ROWS_POLL == 0 && g->poll(g->ctx, 1) < 0) {
		g->stopped = 1;
		return -1;
	}
	return 0;
}

static void dec_alpha(void *ctx, int y, const unsigned char *rgba)
{
	struct decoding *g = ctx;

	scr_image_alpha(g->e->scr, y, rgba);
}

/* object-fit: cover: the middle of the picture, as wide to its height as
 * where it is shown: what the decoder sends, cut, to the scaler */
struct crop {
	struct img_sink to;
	int w, h;			/* where it is shown */
	int x, y, cut;			/* how much is off, left and above */
};

static int crop_size(void *ctx, struct img_info *info, int *shift)
{
	struct crop *c = ctx;
	struct img_info in = *info;
	long fw = info->full_w, fh = info->full_h, cw = fw, ch = fh;
	int r, k;

	if (!info->vector && fw > 0 && fh > 0) {
		if (fw * c->h > fh * c->w)
			cw = (fh * c->w + c->h / 2) / c->h;
		else
			ch = (fw * c->h + c->w / 2) / c->w;
		if (cw < 1)
			cw = 1;
		if (ch < 1)
			ch = 1;
	}
	c->cut = cw < fw || ch < fh;
	in.full_w = (int)cw;
	in.full_h = (int)ch;
	if ((r = c->to.size(c->to.ctx, &in, shift)) < 0)
		return r;
	info->w = in.w;
	info->h = in.h;
	/* (a JPEG may come at 1/2, 1/4 or 1/8: so many of its pixels) */
	k = (1 << *shift) - 1;
	c->x = (int)(((fw + k) >> *shift) - ((cw + k) >> *shift)) / 2;
	c->y = (int)(((fh + k) >> *shift) - ((ch + k) >> *shift)) / 2;
	return r;
}

static int crop_row(void *ctx, int y, const unsigned char *rgba)
{
	struct crop *c = ctx;

	return c->cut ? c->to.row(c->to.ctx, y - c->y, rgba + 4 * c->x)
		: c->to.row(c->to.ctx, y, rgba);
}

static int decode_one(struct pent *e, int w, int h, const struct limage *im,
	int (*poll)(void *ctx, int shown), void *ctx)
{
	struct decoding g;
	struct px_out o;
	struct img_sink s;
	struct crop c;
	struct img_dec *d;
	int r = IMG_OK;

	drop_scr(e);
	memset(&g, 0, sizeof g);
	g.e = e;
	g.poll = poll;
	g.ctx = ctx;
	memset(&o, 0, sizeof o);
	o.fmt = scr_pixels();
	o.want_w = w;
	o.want_h = h;
	o.size = dec_size;
	o.row = dec_row;
	o.alpha = dec_alpha;
	o.ctx = &g;
	px_sink(&o, &s);
	if (im && im->cover) {
		c.to = s;
		c.w = w;
		c.h = h;
		s.size = crop_size;
		s.row = crop_row;
		s.ctx = &c;
	}
#ifdef MANX_SVG
	if (im) {
		s.fg = im->fg;
		s.fill = im->fill;
		s.stroke = im->stroke;
		s.stroke_w = im->stroke_w;
	}
#endif
	/* (a JPEG or WebP keeps its whole file: room for that and its state) */
	d = img_new(img_sniff(e->data, e->len), &s, e->len + PIMG_DEC_EXTRA);
	if (d == NULL)
		r = IMG_BAD;
	else {
		r = img_feed(d, e->data, e->len);
		if (r == IMG_OK)
			r = img_finish(d);
		img_free(d);
	}
	if (!g.stopped && px_finish(&o) < 0)
		g.stopped = 1;
	px_free(&o);
	if (g.stopped) {
		/* the rows so far stay on the screen; decoded again later */
		e->whole = 0;
		return PIMG_STOPPED;
	}
	/* whole, or as much as there was of a bad one: not again */
	e->whole = 1;
	if (r != IMG_END) {
		e->bad = 1;
		e->bw = w;
		e->bh = h;
		if (e->scr == NULL) {
			/* nothing of it to show (a progressive JPEG): its
			 * alt text instead, so lay out again */
			drop_data(e);
			e->state = P_FAILED;
			return PIMG_SIZED;
		}
	}
	if (g_held > PIMG_HOLD) {
		/* (only fetched again if its size changes) */
		drop_data(e);
		e->state = P_NEW;
	}
	return e->scr ? PIMG_SHOWN : PIMG_WORKED;
}

/* --- the order -------------------------------------------------------------------- */

/* page image k needs: 1 decoding, 2 fetching, 0 nothing */
static int needs(const struct page *p, long k, struct pent **ep)
{
	struct pent *e = find(p->images[k].node);

	*ep = e;
	if (e == NULL || e->state == P_SKIP || e->state == P_FAILED
		|| e->state == P_BLOCKED)
		return 0;
	if (e->scr && e->sw == p->images[k].w && e->sh == p->images[k].h && e->whole)
		return 0;
	if (e->bad && e->bw == p->images[k].w && e->bh == p->images[k].h)
		return 0;
	if (e->state == P_HAVE)
		return 1;
	return 2;
}

static int work_on(const struct page *p, long k, int (*poll)(void *ctx, int shown),
	void *ctx)
{
	struct pent *e;

	switch (needs(p, k, &e)) {
	case 1:
		e->bad = 0;
		return decode_one(e, (int)p->images[k].w, (int)p->images[k].h,
			&p->images[k], poll, ctx);
	case 2:
		return fetch_one(e, poll, ctx);
	}
	return -1;
}

/* the pictures of page p's layers (positioned elements, theirs too): laid
 * out as pictures */
static void layers_mark(const struct page *p)
{
	unsigned long i, k;

	for (i = 0; i < p->nlayers; i++) {
		const struct page *lp = &p->layers[i].pg;

		for (k = 0; k < lp->nimages; k++) {
			struct pent *e = find(lp->images[k].node);

			if (e)
				e->gen = g_gen;
		}
		layers_mark(lp);
	}
}

/* ... and the first of them with work to do (all count as shown: there
 * are few): as work_on, or -1 */
static int layers_work(const struct page *p, int (*poll)(void *ctx, int shown),
	void *ctx)
{
	unsigned long i;
	long k;
	int r;

	for (i = 0; i < p->nlayers; i++) {
		const struct page *lp = &p->layers[i].pg;
		struct pent *e;

		for (k = 0; k < (long)lp->nimages; k++)
			if (needs(lp, k, &e) && (r = work_on(lp, k, poll, ctx)) >= 0)
				return r;
		if ((r = layers_work(lp, poll, ctx)) >= 0)
			return r;
	}
	return -1;
}

/* a background picture's work (fetching, decoding at its own size): as
 * work_on, or -1 for none */
static int bg_work(struct pent *e, int (*poll)(void *ctx, int shown), void *ctx)
{
	int r;

	if (e == NULL || e->state == P_SKIP || e->state == P_FAILED
		|| e->state == P_BLOCKED
		|| (e->scr && e->whole) || e->bad)
		return -1;
	if (e->state != P_HAVE)
		return fetch_one(e, poll, ctx);
	if ((unsigned long)e->iw * (unsigned long)e->ih > PIMG_BG_PIXELS) {
		drop_data(e);
		e->state = P_FAILED;
		return PIMG_WORKED;
	}
	r = decode_one(e, e->iw, e->ih, NULL, poll, ctx);
	return r == PIMG_SIZED ? PIMG_WORKED : r;
}

/* the background pictures of page p's layers' boxes (top: the top
 * page): as bg_work */
static int layers_bg(const struct page *top, const struct page *p,
	int (*poll)(void *ctx, int shown), void *ctx)
{
	unsigned long i, b;
	int r;

	for (i = 0; i < p->nlayers; i++) {
		const struct page *lp = &p->layers[i].pg;

		for (b = 0; b < lp->nboxes; b++)
			if (lp->boxes[b].bgi
				&& (r = bg_work(bg_of(top, lp->boxes[b].bgi), poll, ctx)) >= 0)
				return r;
		if ((r = layers_bg(top, lp, poll, ctx)) >= 0)
			return r;
	}
	return -1;
}

int pimg_step(const struct page *p, long top, long rows,
	int (*poll)(void *ctx, int shown), void *ctx)
{
	long k, best = -1, bestd = 0, above, below;
	unsigned long ln, b;
	int i, r;

	if (g_n == 0 && g_nb == 0)
		return PIMG_IDLE;
	/* which are laid out as images (the others show alt text), and where */
	g_gen++;
	for (i = 0; i < g_n; i++)
		g_e[i].line = -1;
	for (k = 0; k < (long)p->nimages; k++) {
		struct pent *e = find(p->images[k].node);

		if (e) {
			e->gen = g_gen;
			e->line = (long)p->images[k].line;
		}
	}
	layers_mark(p);
	near_lines(p, top, rows, &above, &below);
	trim(top, rows, above, below);
	/* those shown */
	for (k = 0; k < (long)p->nimages; k++) {
		ln = p->images[k].line;
		if ((long)ln >= top && (long)ln < top + rows
			&& (r = work_on(p, k, poll, ctx)) >= 0)
			return r;
	}
	if ((r = layers_work(p, poll, ctx)) >= 0)
		return r;
	/* background pictures: the page's, its boxes' down to the bottom of
	 * what's shown, its layers' */
	if (g_nb) {
		for (b = 0; b < p->nbgimgs; b++)
			if (p->bgimgs[b].ent >= 0 && p->bgimgs[b].ent < g_nb)
				g_b[p->bgimgs[b].ent].gen = g_gen;
		if ((r = bg_work(bg_of(p, p->page_bgi), poll, ctx)) >= 0)
			return r;
		for (b = 0; b < p->nboxes; b++)
			if (p->boxes[b].bgi && (long)p->boxes[b].line < top + rows
				&& (r = bg_work(bg_of(p, p->boxes[b].bgi), poll, ctx)) >= 0)
				return r;
		if ((r = layers_bg(p, p, poll, ctx)) >= 0)
			return r;
	}
	/* those of no known size yet, shown as alt text: once it is known,
	 * the page is laid out again */
	for (i = 0; i < g_n; i++)
		if (g_e[i].state == P_NEW && g_e[i].iw == 0 && g_e[i].gen != g_gen) {
			r = fetch_one(&g_e[i], poll, ctx);
			return r == PIMG_WORKED && g_e[i].state == P_HAVE ? PIMG_SIZED : r;
		}
	/* the rest, nearest first; but not one more than a screenful away
	 * that the screen has no room for (it would be dropped again as soon
	 * as it was decoded) */
	for (k = 0; k < (long)p->nimages; k++) {
		struct pent *e;
		long d;
		int far;

		if (needs(p, k, &e) == 0)
			continue;
		ln = p->images[k].line;
		d = (long)ln < top ? top - (long)ln : (long)ln - top;
		far = (long)ln < top ? d > above
			: (long)ln >= top + rows && (long)ln - (top + rows) + 1 > below;
		if (far && g_scr_limit && !(e->scr && e->sw == p->images[k].w
				&& e->sh == p->images[k].h)
			&& g_scr_bytes + scr_image_size((int)p->images[k].w,
				(int)p->images[k].h, 0) > g_scr_limit)
			continue;
		if (best < 0 || d < bestd) {
			best = k;
			bestd = d;
		}
	}
	if (best >= 0 && (r = work_on(p, best, poll, ctx)) >= 0)
		return r;
	/* the other background pictures this layout has */
	for (i = 0; i < g_nb; i++)
		if (g_b[i].gen == g_gen && (r = bg_work(&g_b[i], poll, ctx)) >= 0)
			return r;
	return PIMG_IDLE;
}

#ifdef MANX_SVG
/* --- a picture's pixels, for a <canvas> ------------------------------------------- */

struct whole {
	unsigned char *px;
	int w, h;
};

static int whole_size(void *ctx, struct img_info *in, int *shift)
{
	struct whole *q = ctx;

	(void)shift;
	if (in->w < 1 || in->h < 1 || (long)in->w > 4096L * 1024 / in->h
		|| (q->px = xmalloc((size_t)in->w * (size_t)in->h * 4)) == NULL)
		return -1;
	memset(q->px, 0, (size_t)in->w * (size_t)in->h * 4);
	q->w = in->w;
	q->h = in->h;
	return 0;
}

static int whole_row(void *ctx, int y, const unsigned char *rgba)
{
	struct whole *q = ctx;

	if (y >= 0 && y < q->h)
		memcpy(q->px + (size_t)y * (size_t)q->w * 4, rgba, (size_t)q->w * 4);
	return 0;
}

unsigned char *pimg_pixels(nodeid node, int *w, int *h)
{
	struct pent *e = g_d ? find(node) : NULL;
	struct whole q = { NULL, 0, 0 };
	struct img_sink s;
	struct img_dec *d;

	if (e == NULL || e->data == NULL || e->state != P_HAVE)
		return NULL;
	memset(&s, 0, sizeof s);
	s.size = whole_size;
	s.row = whole_row;
	s.ctx = &q;
	if ((d = img_new(img_sniff(e->data, e->len), &s, e->len + PIMG_DEC_EXTRA)) == NULL)
		return NULL;
	if (img_feed(d, e->data, e->len) == IMG_OK)
		img_finish(d);
	img_free(d);
	*w = q.w;
	*h = q.h;
	return q.px;
}
#endif
