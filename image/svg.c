/*
 * svg.c - SVG pictures, drawn by NanoSVG (third_party/nanosvg) at the very
 * size they are shown at (img_info.vector). Kept whole and drawn at the
 * end, in bands of rows. Its text, filters and masks aren't drawn, and
 * clipping isn't done.
 *
 * Only in builds with floating point worth the name (MANX_SVG).
 */
#include "image_int.h"

#ifdef MANX_SVG
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#define NANOSVG_ALL_COLOR_KEYWORDS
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

/* attribute name's value in the tag at b (n bytes from its <), cut to out:
 * 1, 0 when it has none, or -1 when the tag isn't all there */
static int tag_attr(const unsigned char *b, size_t n, const char *name, char *out, size_t max)
{
	size_t i = 1, nl = strlen(name), at, k;
	int found = 0;

	while (i < n && b[i] > ' ' && b[i] != '>' && b[i] != '/')
		i++;
	while (i < n && b[i] != '>') {
		unsigned char q;

		while (i < n && (b[i] <= ' ' || b[i] == '/'))
			i++;
		for (at = i; i < n && b[i] > ' ' && b[i] != '=' && b[i] != '>' && b[i] != '/'; i++)
			;
		k = i - at;
		while (i < n && b[i] <= ' ')
			i++;
		if (i >= n || b[i] != '=') {
			if (k == 0 && i < n && b[i] != '>')
				i++;
			continue;
		}
		for (i++; i < n && b[i] <= ' '; i++)
			;
		q = i < n && (b[i] == '"' || b[i] == '\'') ? b[i++] : 0;
		if (k == nl && memcmp(b + at, name, nl) == 0) {
			for (k = 0; i < n && (q ? b[i] != q : b[i] > ' ' && b[i] != '>'); i++)
				if (k < max - 1)
					out[k++] = (char)b[i];
			out[k] = '\0';
			found = 1;
		} else
			while (i < n && (q ? b[i] != q : b[i] > ' ' && b[i] != '>'))
				i++;
		if (q)
			i++;
	}
	return i >= n ? -1 : found;
}

/* its viewBox: 1 and v[] (x, y, width, height), or 0 */
static int view_box(const unsigned char *b, size_t n, double *v)
{
	char a[100], *p = a;
	int k;

	if (tag_attr(b, n, "viewBox", a, sizeof a) != 1)
		return 0;
	for (k = 0; k < 4; k++) {
		while (*p == ' ' || *p == ',' || *p == '\n' || *p == '\t' || *p == '\r')
			p++;
		v[k] = strtod(p, &p);
	}
	return v[0] > -1e6 && v[0] < 1e6 && v[1] > -1e6 && v[1] < 1e6
		&& v[2] > 0 && v[2] < 1e6 && v[3] > 0 && v[3] < 1e6;
}

/* the size the <svg tag gives: width and height, or by the viewBox's
 * shape; 300 x 150 for one that says nothing (CSS's own default) */
int svg_probe(const unsigned char *b, size_t n, int *w, int *h)
{
	long at = svg_tag(b, n);
	double sw = 0, sh = 0, v[4];
	char a[60];
	int k;

	if (at < 0)
		return 0;
	b += at;
	n -= (size_t)at;
	if ((k = tag_attr(b, n, "width", a, sizeof a)) < 0)
		return 0;		/* (the tag isn't all there) */
	if (k)
		sw = length(a);
	if (tag_attr(b, n, "height", a, sizeof a) == 1)
		sh = length(a);
	if (!view_box(b, n, v))
		v[2] = v[3] = 0;
	if (sw <= 0 && sh <= 0) {
		sw = v[2] > 0 ? v[2] : 300;
		sh = v[2] > 0 ? v[3] : 150;
	} else if (sw <= 0)
		sw = v[2] > 0 ? sh * v[2] / v[3] : 300;
	else if (sh <= 0)
		sh = v[2] > 0 ? sw * v[3] / v[2] : 150;
	if (sw > IMG_MAX_SIDE || sh > IMG_MAX_SIDE) {
		double f = IMG_MAX_SIDE / (sw > sh ? sw : sh);

		sw *= f;		/* (it is drawn at any size) */
		sh *= f;
	}
	*w = sw < 1 ? 1 : (int)(sw + 0.5);
	*h = sh < 1 ? 1 : (int)(sh + 0.5);
	return 1;
}

/* does the picture say how big it is? */
static int says_size(const unsigned char *b, size_t n)
{
	long at = svg_tag(b, n);
	char a[60];
	double v[4];

	return at >= 0 && (tag_attr(b + at, n - (size_t)at, "width", a, sizeof a) == 1
		|| tag_attr(b + at, n - (size_t)at, "height", a, sizeof a) == 1
		|| view_box(b + at, n - (size_t)at, v));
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

/* --- <use> --- */

static int name_char(int c)
{
	return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')
		|| c == '-' || c == '_' || c == ':' || c == '.';
}

/* the next <use>'s id (its href="#id") in s from *at on: 1, and *at past it */
int svg_next_use(const char *s, size_t n, size_t *at, const char **id, size_t *idn)
{
	size_t i, k;

	for (i = *at; i + 5 < n; i++) {
		if (s[i] != '<' || memcmp(s + i, "<use", 4) != 0 || name_char((unsigned char)s[i + 4]))
			continue;
		for (i += 4; i + 7 < n && s[i] != '>'; i++)
			if (memcmp(s + i, "href=", 5) == 0 && (s[i + 5] == '"' || s[i + 5] == '\'')
				&& s[i + 6] == '#') {
				for (k = i + 7; k < n && s[k] != s[i + 5] && s[k] != '>'; k++)
					;
				*id = s + i + 7;
				*idn = k - (i + 7);
				*at = k;
				if (*idn > 0)
					return 1;
				break;
			}
	}
	return 0;
}

/* the element with that id, from its < to its end: 1, or 0 when there is
 * none (or it isn't closed) */
int svg_by_id(const char *s, size_t n, const char *id, size_t idn, size_t *from, size_t *len)
{
	size_t i, at, nn, k;
	int nest = 0;

	for (i = 1; i + idn + 5 <= n; i++) {
		if (s[i] != 'i' || s[i + 1] != 'd' || s[i + 2] != '='
			|| (s[i + 3] != '"' && s[i + 3] != '\'') || s[i + 4 + idn] != s[i + 3]
			|| memcmp(s + i + 4, id, idn) != 0 || (unsigned char)s[i - 1] > ' ')
			continue;
		for (at = i; at > 0 && s[at] != '<' && s[at] != '>'; at--)
			;
		if (s[at] != '<')
			continue;
		for (nn = 1; at + nn < n && name_char((unsigned char)s[at + nn]); nn++)
			;
		/* its end: tags of its own name count */
		for (k = at; k < n; k++) {
			size_t e;
			int end;

			if (s[k] != '<')
				continue;
			end = k + 1 < n && s[k + 1] == '/';
			if (k + end + nn >= n || memcmp(s + k + 1 + end, s + at + 1, nn - 1) != 0
				|| name_char((unsigned char)s[k + end + nn]))
				continue;
			for (e = k; e < n && s[e] != '>'; e++)
				;
			if (e == n)
				return 0;
			if (end)
				nest--;
			else if (s[e - 1] != '/')
				nest++;
			if (nest <= 0) {
				*from = at;
				*len = e + 1 - at;
				return 1;
			}
			k = e;
		}
		return 0;
	}
	return 0;
}

/* --- NanoSVG's parser, told a few things more --- */

#define USE_DEEP	6		/* a <use> of a <use>... */
#define USE_MAX		400		/* a picture's */

struct reading {
	NSVGparser *p;
	const char *text;		/* as it came (NanoSVG writes in its), or
					 * NULL: it has no <use> */
	size_t n;
	int w, h;
	const struct img_sink *say;	/* what CSS says of it */
	int in_svg, deep, uses;
};

/* NanoSVG's order: red lowest */
static unsigned int rgb(unsigned long c)
{
	return (unsigned int)((c >> 16 & 0xFF) | (c & 0xFF00) | (c & 0xFF) << 16);
}

/* what is only there to be used: not drawn where it stands */
static int only_defined(const char *el)
{
	return strcmp(el, "defs") == 0 || strcmp(el, "symbol") == 0
		|| strcmp(el, "clipPath") == 0 || strcmp(el, "mask") == 0
		|| strcmp(el, "marker") == 0 || strcmp(el, "pattern") == 0;
}

/* what CSS says of the <svg> itself, over its attributes */
static void said(NSVGattrib *a, const struct img_sink *s)
{
	if (s->fill > 0xFFFFFFUL) {
		a->hasFill = s->fill != 0xFFFFFFFFUL;
		a->fillColor = rgb(s->fill);
	}
	if (s->stroke > 0xFFFFFFUL) {
		a->hasStroke = s->stroke != 0xFFFFFFFFUL;
		a->strokeColor = rgb(s->stroke);
	}
	if (s->stroke_w > 0)
		a->strokeWidth = (float)s->stroke_w / 10;
}

static void on_start(void *ud, const char *el, const char **attr);
static void on_end(void *ud, const char *el);
static void on_text(void *ud, const char *s);

static void shift(NSVGparser *p, float x, float y, float scale)
{
	float t[6];

	t[0] = t[3] = scale;
	t[1] = t[2] = 0;
	t[4] = x;
	t[5] = y;
	nsvg__xformPremultiply(nsvg__getAttr(p)->xform, t);
}

static void use(struct reading *q, const char **attr)
{
	NSVGparser *p = q->p;
	const char *id = NULL;
	float x = 0, y = 0, w = 0, h = 0;
	size_t from, len;
	char *t;
	int i;

	for (i = 0; attr[i]; i += 2)
		if (strcmp(attr[i], "href") == 0 || strcmp(attr[i], "xlink:href") == 0)
			id = attr[i + 1];
		else if (strcmp(attr[i], "x") == 0)
			x = (float)nsvg__atof(attr[i + 1]);
		else if (strcmp(attr[i], "y") == 0)
			y = (float)nsvg__atof(attr[i + 1]);
		else if (strcmp(attr[i], "width") == 0 && !strchr(attr[i + 1], '%'))
			w = (float)nsvg__atof(attr[i + 1]);
		else if (strcmp(attr[i], "height") == 0 && !strchr(attr[i + 1], '%'))
			h = (float)nsvg__atof(attr[i + 1]);
	if (q->text == NULL || id == NULL || *id != '#' || q->deep >= USE_DEEP
		|| q->uses >= USE_MAX
		|| !svg_by_id(q->text, q->n, id + 1, strlen(id + 1), &from, &len)
		|| (t = malloc(len + 1)) == NULL)
		return;
	memcpy(t, q->text + from, len);
	t[len] = '\0';
	q->deep++;
	q->uses++;
	nsvg__pushAttr(p);
	nsvg__parseAttribs(p, attr);
	shift(p, x, y, 1);
	if (memcmp(t, "<symbol", 7) == 0) {
		/* its own viewBox, fitted in the <use>'s size (the picture's) */
		double v[4];

		if (view_box((unsigned char *)t, len, v)) {
			float s;

			if (w <= 0)
				w = p->viewWidth > 0 ? p->viewWidth : (float)q->w;
			if (h <= 0)
				h = p->viewHeight > 0 ? p->viewHeight : (float)q->h;
			s = w / (float)v[2] < h / (float)v[3] ? w / (float)v[2] : h / (float)v[3];
			shift(p, (w - (float)v[2] * s) / 2, (h - (float)v[3] * s) / 2, s);
			shift(p, (float)-v[0], (float)-v[1], 1);
		}
		memcpy(t + 1, "g     ", 6);
		for (len -= 2; len > 0 && memcmp(t + len, "</", 2) != 0; len--)
			;
		if (len > 0)
			memcpy(t + len + 2, "g     ", 6);
	}
	nsvg__parseXML(t, on_start, on_end, on_text, q);
	nsvg__popAttr(p);
	free(t);
	q->deep--;
}

static void on_start(void *ud, const char *el, const char **attr)
{
	struct reading *q = ud;
	NSVGparser *p = q->p;

	if (only_defined(el)) {
		if (p->defsFlag < 100)
			p->defsFlag++;
		return;
	}
	if (strcmp(el, "svg") == 0 && q->in_svg++)
		return;			/* (one in it: as a <g> without its place) */
	if (strcmp(el, "use") == 0) {
		if (!p->defsFlag)
			use(q, attr);
		return;
	}
	nsvg__startElement(p, el, attr);
	if (strcmp(el, "svg") == 0)
		said(&p->attr[0], q->say);
}

static void on_end(void *ud, const char *el)
{
	struct reading *q = ud;

	if (only_defined(el)) {
		if (q->p->defsFlag > 0)
			q->p->defsFlag--;
		return;
	}
	if (q->p->defsFlag && strcmp(el, "style") != 0)
		return;			/* (it wasn't opened: a </g>) */
	nsvg__endElement(q->p, el);
}

static void on_text(void *ud, const char *s)
{
	nsvg__content(((struct reading *)ud)->p, s);
}

/* nsvgParse, but the picture w x h (NanoSVG doesn't work out one side from
 * the other), and its viewBox centred in that unless it says otherwise, as
 * SVG has it (NanoSVG's own default stretches it) */
static NSVGimage *parse(char *text, size_t n, int w, int h, const struct img_sink *say)
{
	struct reading q;
	NSVGimage *im;
	NSVGparser *p;
	const char *id;
	size_t at = 0, idn;
	char *copy = NULL;

	if ((p = nsvg__createParser()) == NULL)
		return NULL;
	p->dpi = 96;
	p->alignType = NSVG_ALIGN_MEET;
	p->alignX = p->alignY = NSVG_ALIGN_MID;
	memset(&q, 0, sizeof q);
	q.p = p;
	q.w = w;
	q.h = h;
	q.say = say;
	if (svg_next_use(text, n, &at, &id, &idn) && (copy = malloc(n)) != NULL) {
		memcpy(copy, text, n);
		q.text = copy;
		q.n = n;
	}
	nsvg__parseXML(text, on_start, on_end, on_text, &q);
	free(copy);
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
	char cur[16];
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
	if (!says_size(p->buf, p->len)) {
		in.full_w = w;		/* its units are the screen's */
		in.full_h = h;
	}

	for (i = 0; i < p->len; i++)
		if (p->buf[i] == 0)
			p->buf[i] = ' ';
	p->buf[p->len] = '\0';
	snprintf(cur, sizeof cur, "#%06lx     ", d->sink.fg & 0xFFFFFFUL);
	for (i = 0; i + 12 <= p->len; i++)
		if (p->buf[i] == 'c' && (memcmp(p->buf + i, "currentColor", 12) == 0
			|| memcmp(p->buf + i, "currentcolor", 12) == 0))
			memcpy(p->buf + i, cur, 12);

	if ((im = parse((char *)p->buf, p->len, in.full_w, in.full_h, &d->sink)) == NULL)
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
