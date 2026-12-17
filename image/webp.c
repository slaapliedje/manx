/*
 * webp.c - WebP: a RIFF file holding a lossy VP8 key frame (vp8.c), a
 * lossless VP8L stream (vp8l.c), or, in the extended form, either with
 * an alpha plane (an ALPH chunk, raw or lossless-coded, perhaps
 * filtered) and metadata; of an animation the first frame, on its
 * canvas. The file is kept (within the budget) and decoded when it
 * ends.
 */
#include <string.h>
#include "webp_int.h"

struct webp {
	unsigned char *buf;
	size_t len, cap;
};

/* a chunk's header */
struct chunk {
	const unsigned char *data;
	size_t len;
	char id[5];
};

static unsigned long le32(const unsigned char *p)
{
	return (unsigned long)p[0] | (unsigned long)p[1] << 8
		| (unsigned long)p[2] << 16 | (unsigned long)p[3] << 24;
}

static unsigned long le24(const unsigned char *p)
{
	return (unsigned long)p[0] | (unsigned long)p[1] << 8 | (unsigned long)p[2] << 16;
}

/* the chunk at *at of b[0..n): 1 and *at moved past it (sizes clamped
 * to what is there), or 0 at the end */
static int next_chunk(const unsigned char *b, size_t n, size_t *at,
	struct chunk *c)
{
	unsigned long len;

	if (*at + 8 > n)
		return 0;
	memcpy(c->id, b + *at, 4);
	c->id[4] = 0;
	len = le32(b + *at + 4);
	c->data = b + *at + 8;
	c->len = len > n - *at - 8 ? n - *at - 8 : (size_t)len;
	*at += 8 + c->len + (c->len & 1);
	return 1;
}

/*
 * What a WebP holds. The picture's chunks (perhaps an animation's first
 * frame's) and the canvas it lies on. 1, or 0 when the bytes don't say
 * (yet, or at all).
 */
struct layout {
	int cw, ch;			/* the canvas */
	int fx, fy, fw, fh;		/* the frame on it */
	int alpha;			/* alpha may be present */
	struct chunk pic;		/* "VP8 " or "VP8L" */
	struct chunk alph;		/* "ALPH", or len 0 */
};

static int frame_size(const struct chunk *pic, int *w, int *h)
{
	int alpha;

	if (strcmp(pic->id, "VP8L") == 0)
		return vp8l_header(pic->data, pic->len, w, h, &alpha);
	return vp8_header(pic->data, pic->len, w, h);
}

static int layout(const unsigned char *b, size_t n, struct layout *l)
{
	size_t at = 12;
	struct chunk c;
	int found = 0;

	memset(l, 0, sizeof *l);
	if (n < 12 || memcmp(b, "RIFF", 4) != 0 || memcmp(b + 8, "WEBP", 4) != 0)
		return 0;
	while (!found && next_chunk(b, n, &at, &c)) {
		if (strcmp(c.id, "VP8 ") == 0 || strcmp(c.id, "VP8L") == 0) {
			l->pic = c;
			found = 1;
		} else if (strcmp(c.id, "VP8X") == 0) {
			if (c.len < 10)
				return 0;
			l->alpha = (c.data[0] & 0x10) != 0;
			l->cw = (int)le24(c.data + 4) + 1;
			l->ch = (int)le24(c.data + 7) + 1;
		} else if (strcmp(c.id, "ALPH") == 0)
			l->alph = c;
		else if (strcmp(c.id, "ANMF") == 0) {
			/* the first frame: its place, then its own chunks */
			size_t fat = 16;
			struct chunk fc;

			if (c.len < 16)
				return 0;
			l->fx = (int)le24(c.data) * 2;
			l->fy = (int)le24(c.data + 3) * 2;
			while (!found && next_chunk(c.data, c.len, &fat, &fc)) {
				if (strcmp(fc.id, "ALPH") == 0)
					l->alph = fc;
				else if (strcmp(fc.id, "VP8 ") == 0 || strcmp(fc.id, "VP8L") == 0) {
					l->pic = fc;
					found = 1;
				}
			}
			if (!found)
				return 0;
		}
	}
	if (!found || !frame_size(&l->pic, &l->fw, &l->fh))
		return 0;
	if (l->cw == 0) {		/* no VP8X: the picture is the canvas */
		l->cw = l->fw;
		l->ch = l->fh;
	}
	if (l->fx + l->fw > l->cw || l->fy + l->fh > l->ch)
		return 0;
	if (strcmp(l->pic.id, "VP8L") == 0) {
		int w, h;

		vp8l_header(l->pic.data, l->pic.len, &w, &h, &l->alpha);
		l->alph.len = 0;	/* (only the lossy kind takes one) */
	} else
		l->alpha = l->alph.len > 0;
	return 1;
}

int webp_probe(const unsigned char *b, size_t n, int *w, int *h)
{
	struct layout l;

	if (!layout(b, n, &l))
		return 0;
	*w = l.cw;
	*h = l.ch;
	return 1;
}

/* --- the alpha plane -------------------------------------------------- */

/* the plane's rows were coded as differences from a neighbour */
static void unfilter(unsigned char *a, int w, int h, int filter)
{
	int x, y;
	unsigned char *row = a, *prev = NULL;

	for (y = 0; y < h; y++, prev = row, row += w) {
		if (prev == NULL || filter == 1) {
			/* horizontal (and every first row): from the left, the
			 * first pixel from above (or 0) */
			unsigned char pred = prev ? prev[0] : 0;

			for (x = 0; x < w; x++)
				pred = row[x] = (unsigned char)(pred + row[x]);
		} else if (filter == 2) {
			for (x = 0; x < w; x++)
				row[x] = (unsigned char)(prev[x] + row[x]);
		} else {
			unsigned char top = prev[0], tl = top, left = top;

			for (x = 0; x < w; x++) {
				int g;

				top = prev[x];
				g = left + top - tl;
				g = g < 0 ? 0 : g > 255 ? 255 : g;
				left = (unsigned char)(row[x] + g);
				tl = top;
				row[x] = left;
			}
		}
	}
}

static int alpha_plane(struct img_dec *d, const struct chunk *c, int w, int h,
	unsigned char **plane, size_t *alloc)
{
	int method, filter, r;
	size_t total = (size_t)w * h;

	if (c->len < 1)
		return IMG_BAD;
	method = c->data[0] & 3;
	filter = (c->data[0] >> 2) & 3;
	if (method > 1 || (c->data[0] >> 6) != 0)
		return IMG_BAD;
	if (method == 0) {
		if (c->len - 1 < total)
			return IMG_BAD;
		if ((*plane = img_alloc(d, total)) == NULL)
			return IMG_TOOBIG;
		*alloc = total;
		memcpy(*plane, c->data + 1, total);
	} else if ((r = vp8l_decode_alpha(d, c->data + 1, c->len - 1, w, h,
		plane, alloc)) != IMG_OK)
		return r;
	if (filter)
		unfilter(*plane, w, h, filter);
	return IMG_OK;
}

/* --- the decoder ------------------------------------------------------ */

int webp_new(struct img_dec *d)
{
	struct webp *p = img_alloc(d, sizeof *p);

	if (p == NULL)
		return IMG_TOOBIG;
	memset(p, 0, sizeof *p);
	d->fmt = p;
	return IMG_OK;
}

void webp_free(struct img_dec *d)
{
	struct webp *p = d->fmt;

	if (p == NULL)
		return;
	img_release(d, p->buf, p->cap);
	img_release(d, p, sizeof *p);
	d->fmt = NULL;
}

int webp_feed(struct img_dec *d, const unsigned char *b, size_t n)
{
	struct webp *p = d->fmt;

	if (p->len + n > p->cap) {
		size_t c = p->cap ? p->cap * 2 : 16384;
		unsigned char *q;

		while (c < p->len + n)
			c *= 2;
		if ((q = img_alloc(d, c)) == NULL) {
			c = p->len + n;
			if ((q = img_alloc(d, c)) == NULL)
				return IMG_TOOBIG;
		}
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

/* a lossless picture's pixels to the sink, on the canvas */
static int emit_argb(struct img_dec *d, const unsigned int *px,
	const struct layout *l, int use_alpha)
{
	size_t rn = (size_t)l->cw * 4;
	unsigned char *row = img_alloc(d, rn);
	int x, y, r = IMG_END;

	if (row == NULL)
		return IMG_TOOBIG;
	memset(row, 0, rn);
	for (y = 0; y < l->fh && r == IMG_END; y++) {
		unsigned char *o = row + (size_t)l->fx * 4;

		for (x = 0; x < l->fw; x++, px++, o += 4) {
			o[0] = (unsigned char)(*px >> 16);
			o[1] = (unsigned char)(*px >> 8);
			o[2] = (unsigned char)*px;
			o[3] = use_alpha ? (unsigned char)(*px >> 24) : 255;
		}
		if (d->sink.row(d->sink.ctx, l->fy + y, row) < 0)
			r = IMG_STOP;
	}
	img_release(d, row, rn);
	return r;
}

int webp_finish(struct img_dec *d)
{
	struct webp *p = d->fmt;
	struct layout l;
	struct img_info in;
	int shift = 0, r;

	if (!layout(p->buf, p->len, &l))
		return IMG_BAD;
	if (l.cw > IMG_MAX_SIDE || l.ch > IMG_MAX_SIDE)
		return IMG_TOOBIG;
	memset(&in, 0, sizeof in);
	in.w = in.full_w = l.cw;
	in.h = in.full_h = l.ch;
	in.alpha = l.alpha || l.fw < l.cw || l.fh < l.ch;
	if (d->sink.size(d->sink.ctx, &in, &shift) < 0)
		return IMG_STOP;
	if (strcmp(l.pic.id, "VP8L") == 0) {
		unsigned int *px;

		if ((r = vp8l_decode(d, l.pic.data, l.pic.len, l.fw, l.fh, &px)) != IMG_OK)
			return r;
		r = emit_argb(d, px, &l, l.alpha);
		img_release(d, px, (size_t)l.fw * l.fh * sizeof *px);
		return r;
	} else {
		unsigned char *alpha = NULL;
		size_t alloc = 0;

		if (l.alph.len
			&& (r = alpha_plane(d, &l.alph, l.fw, l.fh, &alpha, &alloc)) != IMG_OK)
			return r;
		r = vp8_decode(d, l.pic.data, l.pic.len, alpha, l.fx, l.fy, l.cw);
		img_release(d, alpha, alloc);
		return r;
	}
}
