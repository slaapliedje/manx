/*
 * canvas.c - drawing on a <canvas> (canvas.h).
 */
#include "canvas.h"

#ifdef MANX_SVG
#include <stdio.h>
#include <string.h>
#include <math.h>
#include "os.h"
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wall"
#pragma GCC diagnostic ignored "-Wextra"
#pragma GCC diagnostic ignored "-Wunused-function"
#endif
#include "../third_party/nanosvg/nanosvg.h"
#include "../third_party/nanosvg/nanosvgrast.h"
#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_malloc(n, u)	((void)(u), xmalloc(n))
#define STBTT_free(p, u)	((void)(u), xfree(p))
#include "../third_party/stb/stb_truetype.h"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

#define FAR_OUT	16000.0f		/* pixels: nothing is drawn so far out */

int canvas_init(struct canvas *c, int w, int h)
{
	memset(c, 0, sizeof *c);
	if (w < 1 || h < 1 || (long)w > CANVAS_MAX / h)
		return -1;
	if ((c->px = xmalloc((size_t)w * (size_t)h * 4)) == NULL)
		return -1;
	memset(c->px, 0, (size_t)w * (size_t)h * 4);
	c->w = w;
	c->h = h;
	return 0;
}

void canvas_free(struct canvas *c)
{
	xfree(c->px);
	xfree(c->clip);
	nsvgDeleteRasterizer(c->ra);
	memset(c, 0, sizeof *c);
}

/* --- one pixel on another ------------------------------------------------------- */

static int d255(int v)
{
	return (v + 128 + ((v + 128) >> 8)) >> 8;
}

/* s (its alpha sa already with all there is to it) on d */
static void on_pixel(unsigned char *d, const unsigned char *s, int sa, int op)
{
	int da = d[3], fs, fd, a, i;

	if (op == CV_OVER) {
		if (sa == 0)
			return;
		if (sa == 255 || da == 0) {
			d[0] = s[0];
			d[1] = s[1];
			d[2] = s[2];
			d[3] = (unsigned char)sa;
			return;
		}
	}
	fs = 255;
	fd = 255 - sa;
	switch (op) {
	case CV_IN: fs = da; fd = 0; break;
	case CV_OUT: fs = 255 - da; fd = 0; break;
	case CV_ATOP: fs = da; break;
	case CV_DEST_OVER: fs = 255 - da; fd = 255; break;
	case CV_DEST_IN: fs = 0; fd = sa; break;
	case CV_DEST_OUT: fs = 0; break;
	case CV_DEST_ATOP: fs = 255 - da; fd = sa; break;
	case CV_LIGHTER: fd = 255; break;
	case CV_COPY: fd = 0; break;
	case CV_XOR: fs = 255 - da; break;
	default: break;
	}
	fs = d255(sa * fs);
	fd = d255(da * fd);
	a = fs + fd;
	if (a > 255)
		a = 255;
	for (i = 0; i < 3; i++) {
		int sv = s[i], v;

		if (op >= CV_MULTIPLY) {
			int b = d[i], m = op == CV_MULTIPLY ? d255(sv * b)
				: op == CV_SCREEN ? sv + b - d255(sv * b)
				: op == CV_DARKEN ? (sv < b ? sv : b) : (sv > b ? sv : b);

			sv = d255(sv * (255 - da) + m * da);
		}
		v = a ? (sv * fs + d[i] * fd + a / 2) / a : 0;
		d[i] = (unsigned char)(v > 255 ? 255 : v);
	}
	d[3] = (unsigned char)a;
}

/* does what isn't drawn on change, too? */
static int all_over(int op)
{
	return op == CV_IN || op == CV_OUT || op == CV_DEST_IN || op == CV_DEST_ATOP || op == CV_COPY;
}

/* the layer px (w x h, at x, y) on it */
static void put_layer(struct canvas *c, const unsigned char *px, int x, int y, int w, int h,
	float alpha, int op)
{
	int i, j, al = (int)(alpha * 256.0f + 0.5f);

	for (j = 0; j < h; j++) {
		unsigned char *d = c->px + ((size_t)(y + j) * (size_t)c->w + (size_t)x) * 4;
		const unsigned char *s = px + (size_t)j * (size_t)w * 4;
		const unsigned char *k = c->clip ? c->clip + (size_t)(y + j) * (size_t)c->w + x : NULL;

		for (i = 0; i < w; i++, d += 4, s += 4) {
			int sa = s[3] * al >> 8;

			if (k && k[i] < 255) {
				unsigned char was[4];

				if (k[i] == 0)
					continue;
				if (all_over(op)) {
					/* (as much of it as the clip lets) */
					int q, e = k[i];

					memcpy(was, d, 4);
					on_pixel(d, s, sa, op);
					for (q = 0; q < 4; q++)
						d[q] = (unsigned char)d255(d[q] * e + was[q] * (255 - e));
					continue;
				}
				sa = d255(sa * k[i]);
			}
			on_pixel(d, s, sa, op);
		}
	}
	c->version++;
}

/* --- paths ----------------------------------------------------------------------- */

static float tame(float v)
{
	return v > FAR_OUT ? FAR_OUT : v > -FAR_OUT ? v : -FAR_OUT;	/* (not a number: too) */
}

/* the path as NanoSVG has them, all points at the end of its first block; box: what it
 * takes in. NULL: nothing in it */
static NSVGpath *build(const float *p, size_t n, float *box, void **mem)
{
	size_t i, np = 0, subs = 1, k;
	NSVGpath *a, *first = NULL, *cur = NULL;
	float *pt, sx = 0, sy = 0, x = 0, y = 0;

	for (i = 0; i < n; ) {
		int op = (int)p[i];

		i += op == 2 ? 7 : op == 3 ? 1 : 3;
		np += 3;
		subs += op == 0 || op == 3;
	}
	if (i != n || n == 0 || (a = xmalloc(subs * sizeof *a + (np + subs) * 2 * sizeof(float))) == NULL)
		return NULL;
	*mem = a;
	pt = (float *)(void *)(a + subs);
	box[0] = box[1] = FAR_OUT;
	box[2] = box[3] = -FAR_OUT;
#define POINT(X, Y) do { float px_ = tame(X), py_ = tame(Y); pt[0] = px_; pt[1] = py_; pt += 2; cur->npts++; \
	if (px_ < box[0]) box[0] = px_; \
	if (py_ < box[1]) box[1] = py_; \
	if (px_ > box[2]) box[2] = px_; \
	if (py_ > box[3]) box[3] = py_; } while (0)
#define START(X, Y) do { NSVGpath *n_ = a++; memset(n_, 0, sizeof *n_); if (cur) cur->next = n_; else first = n_; \
	cur = n_; cur->pts = pt; POINT(X, Y); } while (0)
	for (i = 0; i < n; ) {
		int op = (int)p[i];

		if (op == 0) {
			sx = x = p[i + 1];
			sy = y = p[i + 2];
			i += 3;
			/* (only once something is drawn from there) */
			k = i;
			if (k < n && (int)p[k] != 0 && (int)p[k] != 3)
				START(x, y);
			continue;
		}
		if (cur == NULL) {
			if (op == 3) {
				i++;
				continue;
			}
			START(x, y);
		}
		if (op == 1) {
			float ex = p[i + 1], ey = p[i + 2];

			POINT(x + (ex - x) / 3, y + (ey - y) / 3);
			POINT(ex - (ex - x) / 3, ey - (ey - y) / 3);
			POINT(ex, ey);
			x = ex;
			y = ey;
			i += 3;
		} else if (op == 2) {
			POINT(p[i + 1], p[i + 2]);
			POINT(p[i + 3], p[i + 4]);
			x = p[i + 5];
			y = p[i + 6];
			POINT(x, y);
			i += 7;
		} else {
			cur->closed = 1;
			x = sx;
			y = sy;
			i++;
			if (i < n && (int)p[i] != 0 && (int)p[i] != 3)
				START(x, y);
		}
	}
	if (first == NULL) {
		xfree(*mem);
		*mem = NULL;
	}
	return first;
}

/* the path in a layer of its own (xmalloc'd), *r where that is; NULL: nothing to see */
static unsigned char *layer(struct canvas *c, const float *p, size_t n,
	const struct cv_paint *paint, const struct cv_look *look, int *r)
{
	NSVGshape s;
	NSVGimage im;
	NSVGgradient *g = NULL;
	NSVGpaint *to;
	void *mem = NULL;
	unsigned char *px = NULL;
	float box[4], more = 1;
	int i;

	memset(&s, 0, sizeof s);
	memset(&im, 0, sizeof im);
	if ((s.paths = build(p, n, box, &mem)) == NULL)
		return NULL;
	if (look->stroke)
		more += look->width * (look->join == 0 && look->miter > 1 ? look->miter : 1.5f);
	for (i = 0; i < 4; i++) {
		float v = (float)floor(box[i] + (i < 2 ? -more : more + 1));
		int max = i & 1 ? c->h : c->w;

		r[i] = v < 0 ? 0 : v > (float)max ? max : (int)v;
	}
	r[2] -= r[0];
	r[3] -= r[1];
	if (r[2] < 1 || r[3] < 1)
		goto out;
	if (c->ra == NULL && (c->ra = nsvgCreateRasterizer()) == NULL)
		goto out;
	if ((px = xmalloc((size_t)r[2] * (size_t)r[3] * 4)) == NULL)
		goto out;
	im.width = (float)c->w;
	im.height = (float)c->h;
	im.shapes = &s;
	s.flags = NSVG_FLAGS_VISIBLE;
	s.opacity = 1;
	s.paintOrder = NSVG_PAINT_FILL | NSVG_PAINT_STROKE << 2 | NSVG_PAINT_MARKERS << 4;
	s.fillRule = look->evenodd ? NSVG_FILLRULE_EVENODD : NSVG_FILLRULE_NONZERO;
	to = look->stroke ? &s.stroke : &s.fill;
	if (paint->kind && paint->nstops > 0
		&& (g = xmalloc(sizeof *g + sizeof(NSVGgradientStop) * (size_t)paint->nstops)) != NULL) {
		memset(g, 0, sizeof *g);
		memcpy(g->xform, paint->xf, sizeof g->xform);
		/* (it asks for a pixel's corner: its middle) */
		g->xform[4] += (g->xform[0] + g->xform[2]) / 2;
		g->xform[5] += (g->xform[1] + g->xform[3]) / 2;
		g->spread = NSVG_SPREAD_PAD;
		g->nstops = paint->nstops;
		for (i = 0; i < paint->nstops; i++) {
			g->stops[i].offset = paint->stops[i].at;
			g->stops[i].color = (unsigned)paint->stops[i].rgba;
		}
		to->type = paint->kind == 2 ? NSVG_PAINT_RADIAL_GRADIENT : NSVG_PAINT_LINEAR_GRADIENT;
		to->gradient = g;
	} else {
		to->type = NSVG_PAINT_COLOR;
		to->color = (unsigned)(paint->kind ? 0 : paint->rgba);
	}
	if (look->stroke) {
		s.strokeWidth = look->width;
		s.miterLimit = look->miter;
		s.strokeLineCap = look->cap == 1 ? NSVG_CAP_ROUND : look->cap == 2 ? NSVG_CAP_SQUARE : NSVG_CAP_BUTT;
		s.strokeLineJoin = look->join == 1 ? NSVG_JOIN_ROUND : look->join == 2 ? NSVG_JOIN_BEVEL : NSVG_JOIN_MITER;
		s.strokeDashOffset = look->dash_at;
		s.strokeDashCount = (char)(look->ndash > 8 ? 8 : look->ndash);
		for (i = 0; i < s.strokeDashCount; i++)
			s.strokeDashArray[i] = look->dash[i];
	}
	nsvgRasterize(c->ra, &im, (float)-r[0], (float)-r[1], 1, px, r[2], r[3], r[2] * 4);
out:
	xfree(g);
	xfree(mem);
	return px;
}

void canvas_path(struct canvas *c, const float *p, size_t n, const struct cv_paint *paint,
	const struct cv_look *look)
{
	int r[4];
	unsigned char *px = layer(c, p, n, paint, look, r);

	if (all_over(look->op)) {
		/* (all of it takes part) */
		unsigned char *all = xmalloc((size_t)c->w * (size_t)c->h * 4);
		int j;

		if (all) {
			memset(all, 0, (size_t)c->w * (size_t)c->h * 4);
			for (j = 0; px && j < r[3]; j++)
				memcpy(all + ((size_t)(r[1] + j) * (size_t)c->w + (size_t)r[0]) * 4,
					px + (size_t)j * (size_t)r[2] * 4, (size_t)r[2] * 4);
			put_layer(c, all, 0, 0, c->w, c->h, look->alpha, look->op);
		}
		xfree(all);
	} else if (px)
		put_layer(c, px, r[0], r[1], r[2], r[3], look->alpha, look->op);
	xfree(px);
}

static int is_whole(double v)		/* (as a double: TOS's library has no float ones) */
{
	return floor(v) == v;
}

int canvas_rect(struct canvas *c, float x, float y, float w, float h, unsigned long rgba,
	float alpha, int op)
{
	int x0, y0, x1, y1, i, j, sa;
	unsigned char s[4];

	if (w < 0) {
		x += w;
		w = -w;
	}
	if (h < 0) {
		y += h;
		h = -h;
	}
	x = tame(x);
	y = tame(y);
	w = tame(x + w);		/* (where it ends) */
	h = tame(y + h);
	if (all_over(op) || !is_whole(x) || !is_whole(y) || !is_whole(w) || !is_whole(h))
		return 0;
	x0 = x < 0 ? 0 : (int)x;
	y0 = y < 0 ? 0 : (int)y;
	x1 = w > (float)c->w ? c->w : (int)w;
	y1 = h > (float)c->h ? c->h : (int)h;
	for (i = 0; i < 4; i++)
		s[i] = (unsigned char)(rgba >> (8 * i));
	sa = s[3] * (int)(alpha * 256.0f + 0.5f) >> 8;
	for (j = y0; j < y1; j++) {
		unsigned char *d = c->px + ((size_t)j * (size_t)c->w + (size_t)x0) * 4;
		const unsigned char *k = c->clip ? c->clip + (size_t)j * (size_t)c->w : NULL;

		for (i = x0; i < x1; i++, d += 4)
			on_pixel(d, s, k ? d255(sa * k[i]) : sa, op);
	}
	c->version++;
	return 1;
}

void canvas_clip(struct canvas *c, const float *p, size_t n, int evenodd)
{
	struct cv_paint paint;
	struct cv_look look;
	unsigned char *px;
	size_t all = (size_t)c->w * (size_t)c->h, i;
	int r[4] = { 0, 0, 0, 0 }, x, y;

	if (p == NULL) {
		xfree(c->clip);
		c->clip = NULL;
		return;
	}
	memset(&paint, 0, sizeof paint);
	memset(&look, 0, sizeof look);
	paint.rgba = 0xFFFFFFFFUL;
	look.evenodd = evenodd;
	px = layer(c, p, n, &paint, &look, r);
	if (px == NULL)
		r[2] = r[3] = 0;
	if (c->clip == NULL) {
		if ((c->clip = xmalloc(all)) == NULL) {
			xfree(px);
			return;
		}
		memset(c->clip, 255, all);
	}
	for (i = 0, y = 0; y < c->h; y++)
		for (x = 0; x < c->w; x++, i++) {
			int in = x >= r[0] && y >= r[1] && x < r[0] + r[2] && y < r[1] + r[3];

			c->clip[i] = (unsigned char)(in ? d255(c->clip[i]
				* px[((size_t)(y - r[1]) * (size_t)r[2] + (size_t)(x - r[0])) * 4 + 3]) : 0);
		}
	xfree(px);
}

/* --- pictures -------------------------------------------------------------------- */

void canvas_picture(struct canvas *c, const unsigned char *px, int w, int h, const float *part,
	const float *m, float alpha, int op, int smooth)
{
	float det = m[0] * m[3] - m[1] * m[2], inv[6], x0 = FAR_OUT, y0 = FAR_OUT, x1 = -FAR_OUT, y1 = -FAR_OUT;
	int i, x, y, l, t, r, b;
	unsigned char *out;

	if (det == 0 || !((float)fabs(det) < 1e12f))
		return;
	inv[0] = m[3] / det;
	inv[1] = -m[1] / det;
	inv[2] = -m[2] / det;
	inv[3] = m[0] / det;
	inv[4] = (m[2] * m[5] - m[3] * m[4]) / det;
	inv[5] = (m[1] * m[4] - m[0] * m[5]) / det;
	for (i = 0; i < 4; i++) {
		float sx = part[0] + (i & 1 ? part[2] : 0), sy = part[1] + (i & 2 ? part[3] : 0);
		float dx = tame(m[0] * sx + m[2] * sy + m[4]), dy = tame(m[1] * sx + m[3] * sy + m[5]);

		x0 = dx < x0 ? dx : x0;
		x1 = dx > x1 ? dx : x1;
		y0 = dy < y0 ? dy : y0;
		y1 = dy > y1 ? dy : y1;
	}
	l = x0 < 0 ? 0 : (int)(float)floor(x0 + 0.5f);
	t = y0 < 0 ? 0 : (int)(float)floor(y0 + 0.5f);
	r = (int)(float)floor(x1 + 0.5f);
	b = (int)(float)floor(y1 + 0.5f);
	if (all_over(op)) {
		l = t = 0;
		r = c->w;
		b = c->h;
	}
	r = r > c->w ? c->w : r;
	b = b > c->h ? c->h : b;
	if (l >= r || t >= b || (out = xmalloc((size_t)(r - l) * 4)) == NULL)
		return;
	/* (as it is, or bigger by whole pixels: nothing to smooth) */
	if ((float)fabs(m[0] - 1) < 1e-4f && (float)fabs(m[3] - 1) < 1e-4f && m[1] == 0 && m[2] == 0
		&& (float)fabs(m[4] - (float)floor(m[4] + 0.5f)) < 1e-3f && (float)fabs(m[5] - (float)floor(m[5] + 0.5f)) < 1e-3f)
		smooth = 0;
	for (y = t; y < b; y++) {
		for (x = l; x < r; x++) {
			float fx = (float)x + 0.5f, fy = (float)y + 0.5f;
			float sx = inv[0] * fx + inv[2] * fy + inv[4], sy = inv[1] * fx + inv[3] * fy + inv[5];
			unsigned char *o = out + (x - l) * 4;

			if (!(sx >= part[0] && sy >= part[1] && sx < part[0] + part[2] && sy < part[1] + part[3]
				&& sx >= 0 && sy >= 0 && sx < (float)w && sy < (float)h)) {
				o[0] = o[1] = o[2] = o[3] = 0;
				continue;
			}
			if (!smooth)
				memcpy(o, px + ((size_t)(int)sy * (size_t)w + (size_t)(int)sx) * 4, 4);
			else {
				int ix, iy, k, wx, wy, a = 0, sum[3] = { 0, 0, 0 };

				sx = sx < 0.5f ? 0 : sx - 0.5f;
				sy = sy < 0.5f ? 0 : sy - 0.5f;
				ix = (int)sx;
				iy = (int)sy;
				wx = (int)((sx - (float)ix) * 64);
				wy = (int)((sy - (float)iy) * 64);
				for (k = 0; k < 4; k++) {
					int qx = ix + (k & 1), qy = iy + (k >> 1);
					int f = (k & 1 ? wx : 64 - wx) * (k >> 1 ? wy : 64 - wy);
					const unsigned char *q = px + ((size_t)(qy < h ? qy : h - 1) * (size_t)w
						+ (size_t)(qx < w ? qx : w - 1)) * 4;

					f = f * q[3] >> 4;	/* (up to 65280) */
					a += f;
					sum[0] += q[0] * (f >> 4);
					sum[1] += q[1] * (f >> 4);
					sum[2] += q[2] * (f >> 4);
				}
				for (k = 0; k < 3; k++) {
					int v = a >> 4 ? sum[k] / (a >> 4) : 0;

					o[k] = (unsigned char)(v > 255 ? 255 : v);
				}
				o[3] = (unsigned char)(a >> 8);
			}
		}
		put_layer(c, out, l, y, r - l, 1, alpha, op);
	}
	xfree(out);
}

/* --- text ------------------------------------------------------------------------- */

static int next_char(const char **s)
{
	const unsigned char *p = (const unsigned char *)*s;
	int c = *p++, n = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;

	if (n)
		c &= 0x3F >> n;
	while (n-- > 0 && (*p & 0xC0) == 0x80)
		c = c << 6 | (*p++ & 0x3F);
	*s = (const char *)p;
	return c;
}

static int font(const unsigned char *ttf, stbtt_fontinfo *f)
{
	return ttf && stbtt_InitFont(f, ttf, stbtt_GetFontOffsetForIndex(ttf, 0));
}

float canvas_text_width(const unsigned char *ttf, float size, const char *s)
{
	stbtt_fontinfo f;
	float x = 0;
	int adv, lsb, c, was = 0;

	if (!font(ttf, &f))
		return 0;
	while (*s) {
		c = next_char(&s);
		stbtt_GetCodepointHMetrics(&f, c, &adv, &lsb);
		x += (float)(adv + (was ? stbtt_GetCodepointKernAdvance(&f, was, c) : 0));
		was = c;
	}
	return x * stbtt_ScaleForMappingEmToPixels(&f, size);
}

float *canvas_text(const unsigned char *ttf, float size, const char *s, size_t *np)
{
	stbtt_fontinfo f;
	float *out = NULL, *q, x = 0, k;
	size_t n = 0, cap = 0;
	int adv, lsb, c, was = 0, i;

	*np = 0;
	if (!font(ttf, &f))
		return NULL;
	k = stbtt_ScaleForMappingEmToPixels(&f, size);
	while (*s) {
		stbtt_vertex *v = NULL;
		int nv;
		float px = 0, py = 0;

		c = next_char(&s);
		stbtt_GetCodepointHMetrics(&f, c, &adv, &lsb);
		if (was)
			x += (float)stbtt_GetCodepointKernAdvance(&f, was, c) * k;
		was = c;
		nv = stbtt_GetCodepointShape(&f, c, &v);
		if (n + (size_t)nv * 8 + 1 > cap) {
			cap = (n + (size_t)nv * 8 + 1) * 2;
			if ((q = xrealloc(out, cap * sizeof *out)) == NULL) {
				stbtt_FreeShape(&f, v);
				break;
			}
			out = q;
		}
#define X(a)	(x + (float)(a) * k)
#define Y(a)	((float)(a) * -k)
		for (i = 0; i < nv; i++) {
			float ex = X(v[i].x), ey = Y(v[i].y);

			if (v[i].type == STBTT_vmove) {
				if (i)
					out[n++] = 3;
				out[n++] = 0;
			} else if (v[i].type == STBTT_vline)
				out[n++] = 1;
			else {
				float cx = X(v[i].cx), cy = Y(v[i].cy);

				out[n++] = 2;
				if (v[i].type == STBTT_vcubic) {
					out[n++] = cx;
					out[n++] = cy;
					out[n++] = X(v[i].cx1);
					out[n++] = Y(v[i].cy1);
				} else {
					out[n++] = px + (cx - px) * 2 / 3;
					out[n++] = py + (cy - py) * 2 / 3;
					out[n++] = ex + (cx - ex) * 2 / 3;
					out[n++] = ey + (cy - ey) * 2 / 3;
				}
			}
			out[n++] = px = ex;
			out[n++] = py = ey;
		}
		if (nv)
			out[n++] = 3;
		stbtt_FreeShape(&f, v);
		x += (float)adv * k;
	}
	*np = n;
	return out;
}

/* --- as a file --------------------------------------------------------------------- */

static unsigned long crc(unsigned long c, const unsigned char *b, size_t n)
{
	int k;

	for (c ^= 0xFFFFFFFFUL; n--; b++)
		for (c ^= *b, k = 0; k < 8; k++)
			c = c & 1 ? 0xEDB88320UL ^ c >> 1 : c >> 1;
	return c ^ 0xFFFFFFFFUL;
}

static unsigned char *be32(unsigned char *p, unsigned long v)
{
	p[0] = (unsigned char)(v >> 24);
	p[1] = (unsigned char)(v >> 16);
	p[2] = (unsigned char)(v >> 8);
	p[3] = (unsigned char)v;
	return p + 4;
}

unsigned char *canvas_png(const struct canvas *c, size_t *n)
{
	size_t row = (size_t)c->w * 4 + 1, raw = row * (size_t)c->h, blocks = raw / 65535 + 1, at;
	unsigned char *b = xmalloc(raw + blocks * 5 + 80), *p = b, *id;
	unsigned long a1 = 1, a2 = 0;

	if (b == NULL)
		return NULL;
	memcpy(p, "\211PNG\r\n\032\n", 8);
	p = be32(p + 8, 13);
	memcpy(p, "IHDR", 4);
	be32(be32(p + 4, (unsigned long)c->w), (unsigned long)c->h);
	memcpy(p + 12, "\010\006\0\0\0", 5);
	p = be32(p + 17, crc(0, p, 17));
	id = p;
	p += 4;
	memcpy(p, "IDAT\170\001", 6);
	p += 6;
	for (at = 0; at < raw; at++) {
		size_t x = at % row, y = at / row;
		unsigned char v = x ? c->px[y * (row - 1) + x - 1] : 0;

		if (at % 65535 == 0) {
			size_t k = raw - at > 65535 ? 65535 : raw - at;

			*p++ = k == raw - at;
			*p++ = (unsigned char)k;
			*p++ = (unsigned char)(k >> 8);
			*p++ = (unsigned char)~k;
			*p++ = (unsigned char)(~k >> 8);
		}
		*p++ = v;
		a1 = (a1 + v) % 65521;
		a2 = (a2 + a1) % 65521;
	}
	p = be32(p, a2 << 16 | a1);
	be32(id, (unsigned long)(p - id) - 8);
	p = be32(p, crc(0, id + 4, (size_t)(p - id) - 4));
	p = be32(p, 0);
	memcpy(p, "IEND", 4);
	p = be32(p + 4, crc(0, (const unsigned char *)"IEND", 4));
	*n = (size_t)(p - b);
	return b;
}
#else
typedef int canvas_none;	/* (nothing here) */
#endif
