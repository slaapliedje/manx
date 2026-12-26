/*
 * svg.c - SVG pictures, drawn by NanoSVG (third_party/nanosvg) at the very
 * size they are shown at (img_info.vector). Kept whole and drawn at the
 * end, in bands of rows. Its text, <use>, filters and masks aren't drawn.
 *
 * Only in builds with floating point worth the name (MANX_SVG).
 */
#include "image_int.h"

#ifdef MANX_SVG
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#define NANOSVG_IMPLEMENTATION
#define NANOSVGRAST_IMPLEMENTATION
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wall"
#pragma GCC diagnostic ignored "-Wextra"
#endif
#include "../third_party/nanosvg/nanosvg.h"
#include "../third_party/nanosvg/nanosvgrast.h"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

#define SVG_LOOK	8192		/* <svg is within this of the start */
#define SVG_BAND	(128UL * 1024)	/* pixels drawn at a time, bytes */
#define SVG_FAR		20000.0f	/* pixels: nothing is drawn so far out */

struct svg {
	unsigned char *buf;
	size_t len, cap;
};

/* where the <svg tag is (after an XML declaration, comments, a doctype),
 * or -1 */
static long svg_tag(const unsigned char *b, size_t n)
{
	size_t i = 0, end = n < SVG_LOOK ? n : SVG_LOOK;

	if (n >= 3 && b[0] == 0xEF && b[1] == 0xBB && b[2] == 0xBF)
		i = 3;
	for (;;) {
		while (i < end && (b[i] == ' ' || b[i] == '\t' || b[i] == '\r' || b[i] == '\n'))
			i++;
		if (i + 5 > end || b[i] != '<')
			return -1;
		if (memcmp(b + i, "<svg", 4) == 0)
			return (long)i;
		if (memcmp(b + i, "<!--", 4) == 0) {
			for (i += 4; i + 3 <= end && memcmp(b + i, "-->", 3) != 0; i++)
				;
			i += 3;
		} else if (b[i + 1] == '?' || b[i + 1] == '!') {
			int depth = 0;		/* (a doctype's own [ ... ]) */

			for (; i < end && !(b[i] == '>' && depth <= 0); i++)
				depth += b[i] == '[' ? 1 : b[i] == ']' ? -1 : 0;
			i++;
		} else
			return -1;
	}
}

int svg_sniff(const unsigned char *b, size_t n)
{
	return svg_tag(b, n) >= 0;
}

/* a length in pixels, or 0 (none, or a percentage) */
static double length(const char *s)
{
	char *e;
	double v = strtod(s, &e);

	if (!(v > 0 && v < 1e6))
		return 0;
	if (*e == '%')
		return 0;
	if (strncmp(e, "pt", 2) == 0)
		return v * 4 / 3;
	if (strncmp(e, "pc", 2) == 0 || strncmp(e, "em", 2) == 0)
		return v * 16;
	if (strncmp(e, "ex", 2) == 0)
		return v * 8;
	if (strncmp(e, "mm", 2) == 0)
		return v * 96 / 25.4;
	if (strncmp(e, "cm", 2) == 0)
		return v * 96 / 2.54;
	if (strncmp(e, "in", 2) == 0)
		return v * 96;
	return v;
}

/* the size the <svg tag gives: width and height, or by the viewBox's
 * shape; 300 x 150 for one that says nothing (CSS's own default) */
int svg_probe(const unsigned char *b, size_t n, int *w, int *h)
{
	long at = svg_tag(b, n);
	size_t i, k;
	double sw = 0, sh = 0, vw = 0, vh = 0;

	if (at < 0)
		return 0;
	for (i = (size_t)at + 4; i < n && b[i] != '>'; ) {
		size_t name, nn;
		char v[100];
		unsigned char q;

		while (i < n && (b[i] <= ' ' || b[i] == '/'))
			i++;
		for (name = i; i < n && b[i] > ' ' && b[i] != '=' && b[i] != '>'; i++)
			;
		nn = i - name;
		while (i < n && b[i] <= ' ')
			i++;
		if (i >= n || b[i] != '=') {
			if (nn == 0 && i < n && b[i] != '>')
				i++;
			continue;
		}
		for (i++; i < n && b[i] <= ' '; i++)
			;
		if (i >= n || (b[i] != '"' && b[i] != '\''))
			continue;
		for (q = b[i++], k = 0; i < n && b[i] != q; i++)
			if (k < sizeof v - 1)
				v[k++] = (char)b[i];
		v[k] = '\0';
		i++;
		if (nn == 5 && memcmp(b + name, "width", 5) == 0)
			sw = length(v);
		else if (nn == 6 && memcmp(b + name, "height", 6) == 0)
			sh = length(v);
		else if (nn == 7 && memcmp(b + name, "viewBox", 7) == 0) {
			char *p = v;
			double d[4];

			for (k = 0; k < 4; k++) {
				while (*p == ' ' || *p == ',' || *p == '\n' || *p == '\t' || *p == '\r')
					p++;
				d[k] = strtod(p, &p);
			}
			if (d[2] > 0 && d[2] < 1e6 && d[3] > 0 && d[3] < 1e6) {
				vw = d[2];
				vh = d[3];
			}
		}
	}
	if (i >= n)
		return 0;		/* (the tag isn't all there) */
	if (sw <= 0 && sh <= 0) {
		sw = vw > 0 ? vw : 300;
		sh = vw > 0 ? vh : 150;
	} else if (sw <= 0)
		sw = vw > 0 ? sh * vw / vh : 300;
	else if (sh <= 0)
		sh = vw > 0 ? sw * vh / vw : 150;
	if (sw > IMG_MAX_SIDE || sh > IMG_MAX_SIDE) {
		double f = IMG_MAX_SIDE / (sw > sh ? sw : sh);

		sw *= f;		/* (it is drawn at any size) */
		sh *= f;
	}
	*w = sw < 1 ? 1 : (int)(sw + 0.5);
	*h = sh < 1 ? 1 : (int)(sh + 0.5);
	return 1;
}

int svg_new(struct img_dec *d)
{
	struct svg *p = img_alloc(d, sizeof *p);

	if (p == NULL)
		return IMG_TOOBIG;
	memset(p, 0, sizeof *p);
	d->fmt = p;
	return IMG_OK;
}

void svg_free(struct img_dec *d)
{
	struct svg *p = d->fmt;

	if (p == NULL)
		return;
	img_release(d, p->buf, p->cap);
	img_release(d, p, sizeof *p);
	d->fmt = NULL;
}

int svg_feed(struct img_dec *d, const unsigned char *b, size_t n)
{
	struct svg *p = d->fmt;

	if (p->len + n + 1 > p->cap) {
		size_t c = p->cap ? p->cap * 2 : 4096;
		unsigned char *q;

		if (c < p->len + n + 1)
			c = p->len + n + 1;
		if ((q = img_alloc(d, c)) == NULL
			&& (q = img_alloc(d, c = p->len + n + 1)) == NULL)
			return IMG_TOOBIG;
		if (p->len)
			memcpy(q, p->buf, p->len);
		img_release(d, p->buf, p->cap);
		p->buf = q;
		p->cap = c;
	}
	memcpy(p->buf + p->len, b, n);
	p->len += n;
	return IMG_OK;
}

/* what would take NanoSVG for ever, or past what an int holds, is left out
 * (written so that a NaN is out too) */
static void tame(NSVGimage *im, float scale)
{
	NSVGshape *s;
	NSVGpath *p;
	int i;

	for (s = im->shapes; s; s = s->next) {
		float dash = 0;
		int ok = s->strokeWidth * scale >= 0 && s->strokeWidth * scale < SVG_FAR;

		for (p = s->paths; p && ok; p = p->next)
			for (i = 0; i < p->npts * 2 && ok; i++)
				ok = fabsf(p->pts[i] * scale) < SVG_FAR;
		if (!ok)
			s->flags &= (unsigned char)~NSVG_FLAGS_VISIBLE;
		for (i = 0; i < s->strokeDashCount; i++) {
			if (!(s->strokeDashArray[i] >= 0))
				break;
			dash += s->strokeDashArray[i];
		}
		if (i < s->strokeDashCount || !(dash * scale >= 1 && dash * scale < 1e6f)
			|| !(fabsf(s->strokeDashOffset) < 1e6f))
			s->strokeDashCount = 0;		/* a solid line */
	}
}

/* nsvgParse, but the picture w x h (NanoSVG doesn't work out one side from
 * the other), and its viewBox centred in that unless it says otherwise, as
 * SVG has it (NanoSVG's own default stretches it) */
static NSVGimage *parse(char *text, int w, int h)
{
	NSVGparser *p = nsvg__createParser();
	NSVGimage *im;

	if (p == NULL)
		return NULL;
	p->dpi = 96;
	p->alignType = NSVG_ALIGN_MEET;
	p->alignX = p->alignY = NSVG_ALIGN_MID;
	nsvg__parseXML(text, nsvg__startElement, nsvg__endElement, nsvg__content, p);
	p->image->width = (float)w;
	p->image->height = (float)h;
	nsvg__createGradients(p);
	nsvg__scaleToViewbox(p, "px");
	im = p->image;
	p->image = NULL;
	nsvg__deleteParser(p);
	return im;
}

int svg_finish(struct img_dec *d)
{
	struct svg *p = d->fmt;
	struct img_info in;
	NSVGimage *im;
	NSVGrasterizer *ra = NULL;
	unsigned char *px = NULL;
	size_t i, row, size = 0;
	float scale, sy, tx, ty;
	int shift = 0, r = IMG_BAD, w, h, y, band, k;

	memset(&in, 0, sizeof in);
	if (p->len == 0 || !svg_probe(p->buf, p->len, &in.full_w, &in.full_h))
		return IMG_BAD;
	in.w = in.full_w;
	in.h = in.full_h;
	in.alpha = 1;
	in.vector = 1;
	if (d->sink.size(d->sink.ctx, &in, &shift) < 0)
		return IMG_STOP;
	w = in.w;
	h = in.h;

	for (i = 0; i < p->len; i++)
		if (p->buf[i] == 0)
			p->buf[i] = ' ';
	p->buf[p->len] = '\0';
	/* in a picture of its own, the current colour is black */
	for (i = 0; i + 12 <= p->len; i++)
		if (p->buf[i] == 'c' && (memcmp(p->buf + i, "currentColor", 12) == 0
			|| memcmp(p->buf + i, "currentcolor", 12) == 0))
			memcpy(p->buf + i, "#000000     ", 12);

	if ((im = parse((char *)p->buf, in.full_w, in.full_h)) == NULL)
		return IMG_BAD;
	if (!(im->width > 0 && im->height > 0 && im->width < 1e6f && im->height < 1e6f))
		goto out;
	scale = (float)w / im->width;
	sy = (float)h / im->height;
	if (sy < scale)
		scale = sy;
	tx = ((float)w - im->width * scale) / 2;
	ty = ((float)h - im->height * scale) / 2;
	tame(im, scale);

	r = IMG_TOOBIG;
	row = (size_t)w * 4;
	band = (int)(SVG_BAND / row);
	if (band < 1)
		band = 1;
	if (band > h)
		band = h;
	size = row * (size_t)band;
	if ((px = img_alloc(d, size)) == NULL || (ra = nsvgCreateRasterizer()) == NULL)
		goto out;
	r = IMG_END;
	for (y = 0; y < h && r == IMG_END; y += band) {
		int n = h - y < band ? h - y : band;

		nsvgRasterize(ra, im, tx, ty - (float)y, scale, px, w, n, (int)row);
		for (k = 0; k < n; k++)
			if (d->sink.row(d->sink.ctx, y + k, px + row * (size_t)k) < 0) {
				r = IMG_STOP;
				break;
			}
	}
out:
	nsvgDeleteRasterizer(ra);
	nsvgDelete(im);
	img_release(d, px, size);
	return r;
}
#else
typedef int svg_none;		/* (no empty file) */
#endif
