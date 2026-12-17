/*
 * vp8l.c - WebP lossless (VP8L): an LZ77 of ARGB pixels with canonical
 * Huffman codes, a colour cache, and up to four transforms undone at
 * the end: a spatial predictor, a colour transform, subtract-green, and
 * a palette (whose indices may be packed several to a pixel). Also the
 * alpha plane of a lossy WebP, which is the same stream without its
 * header, the alpha in the green channel.
 *
 * Back-references may reach anywhere earlier in the picture, so it is
 * decoded whole into a buffer of 4 bytes a pixel from the budget: a
 * big one is IMG_TOOBIG. An alpha plane is decoded into one byte a
 * pixel instead whenever its green channel can be had alone: no colour
 * cache, and either no predictor or (as the reference encoder writes
 * them) the other channels all zero.
 *
 * The arithmetic follows the format's reference decoder (libwebp, BSD)
 * exactly, so pixels match it.
 */
#include <string.h>
#include "webp_int.h"

#define MAX_LEN		15		/* the longest Huffman code */
#define FAST_BITS	8		/* codes looked up at once */
#define CL_CODES	19		/* code-length code symbols */
#define LITERALS	256
#define LENGTHS		24
#define DISTS		40

enum { T_PREDICT, T_COLOR, T_SUBGREEN, T_INDEX };

static const unsigned char vp8l_plane[120] = {
	24, 7, 23, 25, 40, 6, 39, 41, 22, 26, 38, 42, 56, 5, 55, 57,
	21, 27, 54, 58, 37, 43, 72, 4, 71, 73, 20, 28, 53, 59, 70, 74,
	36, 44, 88, 69, 75, 52, 60, 3, 87, 89, 19, 29, 86, 90, 35, 45,
	68, 76, 85, 91, 51, 61, 104, 2, 103, 105, 18, 30, 102, 106, 34, 46,
	84, 92, 67, 77, 101, 107, 50, 62, 120, 1, 119, 121, 83, 93, 17, 31,
	100, 108, 66, 78, 118, 122, 33, 47, 117, 123, 49, 63, 99, 109, 82, 94,
	0, 116, 124, 65, 79, 16, 32, 98, 110, 48, 115, 125, 81, 95, 64, 114,
	126, 97, 111, 80, 113, 127, 96, 112,
};
static const unsigned char cl_order[CL_CODES] = {
	17, 18, 0, 1, 2, 3, 4, 5, 16, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15
};
static const unsigned char cl_extra[3] = { 2, 3, 7 };
static const unsigned char cl_offset[3] = { 3, 3, 11 };

/* bits, least significant first */
struct lbits {
	const unsigned char *p, *end;
	unsigned long val;		/* the next bits, low first */
	int n;				/* how many of them */
	int eos;			/* read past the end */
};

/* a canonical Huffman code */
struct huff {
	short single;			/* the only symbol, coded by no bits; or -1 */
	unsigned short count[MAX_LEN + 1];	/* codes of each length */
	unsigned short *sym;		/* the symbols that have a code, in code order */
	int nsym;
	unsigned short fast[1 << FAST_BITS];	/* by the next bits: length << 12 | symbol, 0: longer */
};

struct group {
	struct huff h[5];		/* green/length/cache, red, blue, alpha, distance */
};

/* one image stream's codes */
struct codes {
	int cache_bits;
	unsigned int *cache;
	int meta_bits, meta_w;		/* the Huffman image: which group where */
	unsigned int *meta;
	size_t meta_n;			/* its bytes */
	struct group *groups;
	int ngroups;
};

struct trans {
	int type, bits;
	int xsize, ysize;		/* the picture's size before it (as coded) */
	unsigned int *data;		/* the sub-image, or the palette */
	size_t data_n;
};

struct vp8l {
	struct img_dec *d;
	struct lbits b;
	int w, h;			/* the picture */
	int ntrans, seen;
	struct trans tr[4];
	int alpha_only;			/* an ALPH stream: bytes wanted */
	unsigned int *px;		/* the pixels (w*h), or */
	unsigned char *bytes;		/* the alpha (w*h) */
	size_t alloc;
};

/* --- bits ------------------------------------------------------------- */

static void lb_init(struct lbits *b, const unsigned char *p, size_t n)
{
	b->p = p;
	b->end = p + n;
	b->val = 0;
	b->n = 0;
	b->eos = 0;
}

static void lb_fill(struct lbits *b)
{
	while (b->n <= 24 && b->p < b->end) {
		b->val |= (unsigned long)*b->p++ << b->n;
		b->n += 8;
	}
}

static unsigned lb_read(struct lbits *b, int n)
{
	unsigned r;

	if (n == 0)
		return 0;
	lb_fill(b);
	if (b->n < n) {
		b->eos = 1;
		b->n = n;		/* (zeros) */
	}
	r = (unsigned)(b->val & ((1UL << n) - 1));
	b->val >>= n;
	b->n -= n;
	return r;
}

static void lb_skip(struct lbits *b, int n)
{
	if (b->n < n) {
		b->eos = 1;
		b->n = n;
	}
	b->val >>= n;
	b->n -= n;
}

/* --- Huffman codes ---------------------------------------------------- */

static void huff_free(struct img_dec *d, struct huff *h)
{
	img_release(d, h->sym, (size_t)h->nsym * sizeof *h->sym);
	h->sym = NULL;
	h->nsym = 0;
}

/*
 * From the code lengths of n symbols: 1, 0 when they don't make a
 * complete code, -1 when out of memory. A lone symbol is coded by no
 * bits at all.
 */
static int huff_build(struct img_dec *d, struct huff *h,
	const unsigned char *len, int n)
{
	int i, l, used, left, code;
	int offs[MAX_LEN + 2], next[MAX_LEN + 1];

	memset(h->count, 0, sizeof h->count);
	h->single = -1;
	h->sym = NULL;
	h->nsym = 0;
	for (i = 0; i < n; i++) {
		if (len[i] > MAX_LEN)
			return 0;
		h->count[len[i]]++;
	}
	used = n - h->count[0];
	if (used == 0)
		return 0;
	if (used == 1) {
		for (i = 0; len[i] == 0; i++)
			;
		h->single = (short)i;
		return 1;
	}
	left = 1;
	for (l = 1; l <= MAX_LEN; l++) {
		left <<= 1;
		left -= h->count[l];
		if (left < 0)
			return 0;	/* over-subscribed */
	}
	if (left != 0)
		return 0;		/* incomplete */
	if ((h->sym = img_alloc(d, (size_t)used * sizeof *h->sym)) == NULL)
		return -1;
	h->nsym = used;
	offs[1] = 0;
	for (l = 1; l <= MAX_LEN; l++)
		offs[l + 1] = offs[l] + h->count[l];
	for (i = 0; i < n; i++)
		if (len[i])
			h->sym[offs[len[i]]++] = (unsigned short)i;
	/* the codes themselves, for the short ones' table */
	code = 0;
	for (l = 1; l <= MAX_LEN; l++) {
		code = (code + (l > 1 ? h->count[l - 1] : 0)) << 1;
		next[l] = code;
	}
	memset(h->fast, 0, sizeof h->fast);
	for (i = 0; i < n; i++) {
		int c, r, k;

		if (len[i] == 0 || len[i] > FAST_BITS)
			continue;
		c = next[len[i]]++;
		for (r = 0, k = 0; k < len[i]; k++)	/* reversed: low bit first */
			r = r << 1 | (c >> k & 1);
		for (k = r; k < 1 << FAST_BITS; k += 1 << len[i])
			h->fast[k] = (unsigned short)(len[i] << 12 | i);
	}
	return 1;
}

/* the next symbol, or -1 */
static int huff_read(struct lbits *b, const struct huff *h)
{
	unsigned e;
	int l, code, first, index;

	if (h->single >= 0)
		return h->single;
	lb_fill(b);
	e = h->fast[b->val & ((1 << FAST_BITS) - 1)];
	if (e >> 12) {
		lb_skip(b, e >> 12);
		return e & 0xfff;
	}
	/* a long code: bit by bit, canonically */
	code = first = index = 0;
	for (l = 1; l <= MAX_LEN; l++) {
		int count = h->count[l];

		code |= lb_read(b, 1);
		if (code - first < count)
			return h->sym[index + code - first];
		index += count;
		first += count;
		first <<= 1;
		code <<= 1;
	}
	return -1;
}

/*
 * A code's description: either one or two symbols given outright, or
 * its code lengths, themselves Huffman-coded (with repeat codes).
 * lens has room for max(alphabet, 256).
 */
static int read_code(struct vp8l *v, struct huff *h, int alphabet,
	unsigned char *lens)
{
	struct lbits *b = &v->b;
	int i, r;

	memset(lens, 0, alphabet > 256 ? alphabet : 256);
	if (lb_read(b, 1)) {
		int nsym = lb_read(b, 1) + 1;
		int s = lb_read(b, lb_read(b, 1) ? 8 : 1);

		lens[s] = 1;		/* (may lie past the alphabet: then unused) */
		if (nsym == 2)
			lens[lb_read(b, 8)] = 1;
	} else {
		unsigned char cl[CL_CODES];
		struct huff ch;
		int ncodes = lb_read(b, 4) + 4, max_symbol, sym = 0, prev = 8;

		memset(cl, 0, sizeof cl);
		for (i = 0; i < ncodes; i++)
			cl[cl_order[i]] = lb_read(b, 3);
		if ((r = huff_build(v->d, &ch, cl, CL_CODES)) <= 0)
			return r < 0 ? IMG_TOOBIG : IMG_BAD;
		if (lb_read(b, 1)) {
			int nb = 2 + 2 * lb_read(b, 3);

			max_symbol = 2 + lb_read(b, nb);
			if (max_symbol > alphabet) {
				huff_free(v->d, &ch);
				return IMG_BAD;
			}
		} else
			max_symbol = alphabet;
		while (!b->eos && sym < alphabet) {
			int c;

			if (max_symbol-- == 0)
				break;
			if ((c = huff_read(b, &ch)) < 0)
				break;
			if (c < 16) {
				lens[sym++] = c;
				if (c)
					prev = c;
			} else {
				int slot = c - 16;
				int rep = lb_read(b, cl_extra[slot]) + cl_offset[slot];
				int fill = c == 16 ? prev : 0;

				if (sym + rep > alphabet) {
					huff_free(v->d, &ch);
					return IMG_BAD;
				}
				while (rep-- > 0)
					lens[sym++] = fill;
			}
		}
		huff_free(v->d, &ch);
	}
	if (b->eos)
		return IMG_BAD;
	r = huff_build(v->d, h, lens, alphabet);
	return r < 0 ? IMG_TOOBIG : r == 0 ? IMG_BAD : IMG_OK;
}

static void codes_free(struct vp8l *v, struct codes *c)
{
	int i, j;

	if (c->groups) {
		for (i = 0; i < c->ngroups; i++)
			for (j = 0; j < 5; j++)
				huff_free(v->d, &c->groups[i].h[j]);
		img_release(v->d, c->groups, (size_t)c->ngroups * sizeof *c->groups);
	}
	img_release(v->d, c->meta, c->meta_n);
	if (c->cache)
		img_release(v->d, c->cache, (size_t)(1 << c->cache_bits) * sizeof *c->cache);
	memset(c, 0, sizeof *c);
}

static int sub_size(int size, int bits)
{
	return (size + (1 << bits) - 1) >> bits;
}

static int decode_stream(struct vp8l *v, int xsize, int ysize, int level0,
	unsigned int **sub);

/* The codes of an image stream: perhaps several groups of five, chosen
 * by tile through a sub-image. */
static int read_codes(struct vp8l *v, struct codes *c, int xsize, int ysize,
	int level0)
{
	struct lbits *b = &v->b;
	int n = 1, i, j, r = IMG_OK, cache_size = c->cache_bits ? 1 << c->cache_bits : 0;
	unsigned char *lens;
	size_t lens_n;

	if (level0 && lb_read(b, 1)) {
		int bits = 2 + lb_read(b, 3);
		int hw = sub_size(xsize, bits), hh = sub_size(ysize, bits);
		size_t k, hn = (size_t)hw * hh;

		if ((r = decode_stream(v, hw, hh, 0, &c->meta)) != IMG_OK)
			return r;
		c->meta_n = hn * sizeof *c->meta;
		c->meta_bits = bits;
		c->meta_w = hw;
		for (k = 0; k < hn; k++) {
			c->meta[k] = (c->meta[k] >> 8) & 0xffff;
			if ((int)c->meta[k] >= n)
				n = (int)c->meta[k] + 1;
		}
	}
	if (b->eos)
		return IMG_BAD;
	if ((c->groups = img_alloc(v->d, (size_t)n * sizeof *c->groups)) == NULL)
		return IMG_TOOBIG;
	memset(c->groups, 0, (size_t)n * sizeof *c->groups);
	c->ngroups = n;
	lens_n = LITERALS + LENGTHS + cache_size;
	if ((lens = img_alloc(v->d, lens_n)) == NULL)
		return IMG_TOOBIG;
	for (i = 0; i < n && r == IMG_OK; i++)
		for (j = 0; j < 5 && r == IMG_OK; j++) {
			int alphabet = j == 0 ? LITERALS + LENGTHS + cache_size
				: j == 4 ? DISTS : LITERALS;

			r = read_code(v, &c->groups[i].h[j], alphabet, lens);
		}
	img_release(v->d, lens, lens_n);
	return r;
}

/* --- the pixels ------------------------------------------------------- */

/* a length or distance from its prefix symbol and extra bits */
static int copy_count(struct lbits *b, int sym)
{
	int extra, offset;

	if (sym < 4)
		return sym + 1;
	extra = (sym - 2) >> 1;
	offset = (2 + (sym & 1)) << extra;
	return offset + lb_read(b, extra) + 1;
}

/* a distance code to pixels back: the first 120 are a neighbourhood */
static int plane_dist(int w, int code)
{
	int t, dist;

	if (code > 120)
		return code - 120;
	t = vp8l_plane[code - 1];
	dist = (t >> 4) * w + (8 - (t & 15));
	return dist < 1 ? 1 : dist;
}

#define CACHE_PUT(c, p) \
	((c)->cache[((0x1e35a7bdU * (p)) & 0xffffffffU) >> (32 - (c)->cache_bits)] = (p))

/*
 * The LZ77 stream of w*h pixels. When bytes is set (an alpha stream of
 * palette indices) only the green channel is kept, a byte a pixel.
 */
static int decode_pixels(struct vp8l *v, struct codes *c, unsigned int *px,
	unsigned char *bytes, int w, int h)
{
	struct lbits *b = &v->b;
	size_t total = (size_t)w * h, pos = 0;
	int x = 0, y = 0, tx = -1, ty = -1;
	int cache_size = c->cache_bits ? 1 << c->cache_bits : 0;
	struct group *g = c->groups;

	while (pos < total) {
		int code;
		unsigned int p;

		if (c->meta && (x >> c->meta_bits != tx || y != ty)) {
			tx = x >> c->meta_bits;
			ty = y;
			g = c->groups + c->meta[(y >> c->meta_bits) * c->meta_w + tx];
		}
		if ((code = huff_read(b, &g->h[0])) < 0)
			return IMG_BAD;
		if (code < LITERALS) {
			int red = huff_read(b, &g->h[1]);
			int blue = huff_read(b, &g->h[2]);
			int alpha = huff_read(b, &g->h[3]);

			if ((red | blue | alpha) < 0 || b->eos)
				return IMG_BAD;
			p = (unsigned int)alpha << 24 | (unsigned int)red << 16
				| (unsigned int)code << 8 | (unsigned int)blue;
			if (bytes)
				bytes[pos] = (unsigned char)code;
			else
				px[pos] = p;
			if (c->cache)
				CACHE_PUT(c, p);
			pos++;
			if (++x == w) {
				x = 0;
				y++;
			}
		} else if (code < LITERALS + LENGTHS) {
			int len = copy_count(b, code - LITERALS), dsym, dist, i;

			if ((dsym = huff_read(b, &g->h[4])) < 0)
				return IMG_BAD;
			dist = plane_dist(w, copy_count(b, dsym));
			if (b->eos || (size_t)dist > pos || total - pos < (size_t)len)
				return IMG_BAD;
			if (bytes) {
				for (i = 0; i < len; i++, pos++)
					bytes[pos] = bytes[pos - dist];
			} else if (c->cache) {
				for (i = 0; i < len; i++, pos++) {
					p = px[pos] = px[pos - dist];
					CACHE_PUT(c, p);
				}
			} else {
				for (i = 0; i < len; i++, pos++)
					px[pos] = px[pos - dist];
			}
			x += len;
			while (x >= w) {
				x -= w;
				y++;
			}
		} else if (code < LITERALS + LENGTHS + cache_size) {
			if (b->eos)
				return IMG_BAD;
			p = c->cache[code - LITERALS - LENGTHS];
			px[pos++] = p;
			CACHE_PUT(c, p);
			if (++x == w) {
				x = 0;
				y++;
			}
		} else
			return IMG_BAD;
	}
	return b->eos ? IMG_BAD : IMG_OK;
}

/* --- transforms ------------------------------------------------------- */

static int read_transform(struct vp8l *v, int *xsize, int ysize)
{
	struct lbits *b = &v->b;
	struct trans *t;
	int type = lb_read(b, 2), r = IMG_OK;

	if (v->seen & 1 << type)
		return IMG_BAD;		/* each at most once */
	v->seen |= 1 << type;
	t = &v->tr[v->ntrans++];
	t->type = type;
	t->xsize = *xsize;
	t->ysize = ysize;
	t->data = NULL;
	t->data_n = 0;
	switch (type) {
	case T_PREDICT:
	case T_COLOR:
		t->bits = 2 + lb_read(b, 3);
		r = decode_stream(v, sub_size(t->xsize, t->bits),
			sub_size(ysize, t->bits), 0, &t->data);
		if (r == IMG_OK)
			t->data_n = (size_t)sub_size(t->xsize, t->bits)
				* sub_size(ysize, t->bits) * sizeof *t->data;
		break;
	case T_INDEX: {
		int nc = lb_read(b, 8) + 1, i, final;
		unsigned int *pal;

		t->bits = nc > 16 ? 0 : nc > 4 ? 1 : nc > 2 ? 2 : 3;
		*xsize = sub_size(t->xsize, t->bits);
		if ((r = decode_stream(v, nc, 1, 0, &pal)) != IMG_OK)
			break;
		/* the palette is coded as differences; the rest is zeros */
		final = 1 << (8 >> t->bits);
		t->data_n = (size_t)final * sizeof *t->data;
		if ((t->data = img_alloc(v->d, t->data_n)) == NULL) {
			img_release(v->d, pal, (size_t)nc * sizeof *pal);
			t->data_n = 0;
			return IMG_TOOBIG;
		}
		memset(t->data, 0, t->data_n);
		t->data[0] = pal[0];
		for (i = 1; i < nc; i++) {
			unsigned int a = t->data[i - 1], d = pal[i];

			t->data[i] = (((a & 0xff00ff00U) + (d & 0xff00ff00U)) & 0xff00ff00U)
				| (((a & 0x00ff00ffU) + (d & 0x00ff00ffU)) & 0x00ff00ffU);
		}
		img_release(v->d, pal, (size_t)nc * sizeof *pal);
		break;
	}
	case T_SUBGREEN:
		break;
	}
	return r;
}

/* per-channel sums, bytes wrapping */
static unsigned int add_px(unsigned int a, unsigned int b)
{
	return (((a & 0xff00ff00U) + (b & 0xff00ff00U)) & 0xff00ff00U)
		| (((a & 0x00ff00ffU) + (b & 0x00ff00ffU)) & 0x00ff00ffU);
}

static unsigned int avg2(unsigned int a, unsigned int b)
{
	return (((a ^ b) & 0xfefefefeU) >> 1) + (a & b);
}

static int clip255(int v)
{
	return v < 0 ? 0 : v > 255 ? 255 : v;
}

static unsigned int add_sub_full(unsigned int a, unsigned int b, unsigned int c)
{
	unsigned int r = 0;
	int s;

	for (s = 0; s < 32; s += 8)
		r |= (unsigned int)clip255((int)((a >> s) & 255) + (int)((b >> s) & 255)
			- (int)((c >> s) & 255)) << s;
	return r;
}

static unsigned int add_sub_half(unsigned int a, unsigned int b, unsigned int c)
{
	unsigned int ave = avg2(a, b), r = 0;
	int s;

	for (s = 0; s < 32; s += 8) {
		int x = (int)((ave >> s) & 255), d = x - (int)((c >> s) & 255);

		/* (half toward zero, as the reference's C does) */
		d = d >= 0 ? d / 2 : -((-d) / 2);
		r |= (unsigned int)clip255(x + d) << s;
	}
	return r;
}

static int abs_i(int v)
{
	return v < 0 ? -v : v;
}

static unsigned int select_px(unsigned int a, unsigned int b, unsigned int c)
{
	int s, pa_minus_pb = 0;

	for (s = 0; s < 32; s += 8) {
		int ca = (a >> s) & 255, cb = (b >> s) & 255, cc = (c >> s) & 255;

		pa_minus_pb += abs_i(cb - cc) - abs_i(ca - cc);
	}
	return pa_minus_pb <= 0 ? a : b;
}

/* the prediction from the left, top-left, top and top-right pixels */
static unsigned int predict(int mode, unsigned int l, unsigned int tl,
	unsigned int t, unsigned int tr)
{
	switch (mode) {
	case 1: return l;
	case 2: return t;
	case 3: return tr;
	case 4: return tl;
	case 5: return avg2(avg2(l, tr), t);
	case 6: return avg2(l, tl);
	case 7: return avg2(l, t);
	case 8: return avg2(tl, t);
	case 9: return avg2(t, tr);
	case 10: return avg2(avg2(l, tl), avg2(t, tr));
	case 11: return select_px(t, l, tl);
	case 12: return add_sub_full(l, t, tl);
	case 13: return add_sub_half(l, t, tl);
	default: return 0xff000000U;	/* 0, 14, 15: black */
	}
}

static void undo_predict(const struct trans *t, unsigned int *px)
{
	int w = t->xsize, h = t->ysize, x, y;
	int tiles = sub_size(w, t->bits);
	unsigned int *row = px, *above;

	if (h == 0 || w == 0)
		return;
	row[0] = add_px(row[0], 0xff000000U);
	for (x = 1; x < w; x++)
		row[x] = add_px(row[x], row[x - 1]);
	for (y = 1; y < h; y++) {
		const unsigned int *modes = t->data + (y >> t->bits) * tiles;

		above = row;
		row += w;
		row[0] = add_px(row[0], above[0]);
		for (x = 1; x < w; x++) {
			int mode = (modes[x >> t->bits] >> 8) & 0xf;
			unsigned int tr = x + 1 < w ? above[x + 1] : row[0];

			row[x] = add_px(row[x],
				predict(mode, row[x - 1], above[x - 1], above[x], tr));
		}
	}
}

static int ct_delta(int pred, int color)
{
	/* signed bytes multiplied, >> 5 (arithmetic) */
	pred = (pred & 0x80) ? pred - 256 : pred;
	color = (color & 0x80) ? color - 256 : color;
	return (pred * color) >> 5;
}

static void undo_color(const struct trans *t, unsigned int *px)
{
	int w = t->xsize, h = t->ysize, x, y;
	int tiles = sub_size(w, t->bits);

	for (y = 0; y < h; y++) {
		const unsigned int *m = t->data + (y >> t->bits) * tiles;
		unsigned int *row = px + (size_t)y * w;

		for (x = 0; x < w; x++) {
			unsigned int mult = m[x >> t->bits], a = row[x];
			int g2r = mult & 0xff, g2b = (mult >> 8) & 0xff, r2b = (mult >> 16) & 0xff;
			int green = (a >> 8) & 0xff, red = (a >> 16) & 0xff, blue = a & 0xff;

			red = (red + ct_delta(g2r, green)) & 0xff;
			blue = (blue + ct_delta(g2b, green)) & 0xff;
			blue = (blue + ct_delta(r2b, red)) & 0xff;
			row[x] = (a & 0xff00ff00U) | (unsigned int)red << 16 | (unsigned int)blue;
		}
	}
}

static void undo_subgreen(unsigned int *px, size_t n)
{
	size_t i;

	for (i = 0; i < n; i++) {
		unsigned int a = px[i], g = (a >> 8) & 0xff;
		unsigned int rb = (a & 0x00ff00ffU) + (g << 16 | g);

		px[i] = (a & 0xff00ff00U) | (rb & 0x00ff00ffU);
	}
}

/* indices (perhaps packed) from in to w*h pixels at out, in before out
 * in memory (or in == out when unpacked), rows in order */
static void undo_index(const struct trans *t, const unsigned int *in,
	unsigned int *out)
{
	int w = t->xsize, h = t->ysize, bits = t->bits, x, y;
	int pw = sub_size(w, bits), per = 1 << bits, bpp = 8 >> bits;
	unsigned int mask = (1U << bpp) - 1;

	for (y = 0; y < h; y++) {
		const unsigned int *src = in + (size_t)y * pw;
		unsigned int *dst = out + (size_t)y * w;
		unsigned int packed = 0;

		for (x = 0; x < w; x++) {
			if ((x & (per - 1)) == 0)
				packed = (*src++ >> 8) & 0xff;
			dst[x] = t->data[packed & mask];
			packed >>= bpp;
		}
	}
}

/* the green channel's prediction, the other channels being zero */
static unsigned char predict8(int mode, int l, int tl, int t, int tr)
{
	switch (mode) {
	case 1: return (unsigned char)l;
	case 2: return (unsigned char)t;
	case 3: return (unsigned char)tr;
	case 4: return (unsigned char)tl;
	case 5: return (unsigned char)((((l + tr) >> 1) + t) >> 1);
	case 6: return (unsigned char)((l + tl) >> 1);
	case 7: return (unsigned char)((l + t) >> 1);
	case 8: return (unsigned char)((tl + t) >> 1);
	case 9: return (unsigned char)((t + tr) >> 1);
	case 10: return (unsigned char)((((l + tl) >> 1) + ((t + tr) >> 1)) >> 1);
	case 11: return (unsigned char)(abs_i(l - tl) - abs_i(t - tl) <= 0 ? t : l);
	case 12: return (unsigned char)clip255(l + t - tl);
	case 13: {
		int ave = (l + t) >> 1, d = ave - tl;

		d = d >= 0 ? d / 2 : -((-d) / 2);
		return (unsigned char)clip255(ave + d);
	}
	default: return 0;
	}
}

static void undo_predict_bytes(const struct trans *t, unsigned char *px)
{
	int w = t->xsize, h = t->ysize, x, y;
	int tiles = sub_size(w, t->bits);
	unsigned char *row = px, *above;

	if (h == 0 || w == 0)
		return;
	for (x = 1; x < w; x++)
		row[x] = (unsigned char)(row[x] + row[x - 1]);
	for (y = 1; y < h; y++) {
		const unsigned int *modes = t->data + (y >> t->bits) * tiles;

		above = row;
		row += w;
		row[0] = (unsigned char)(row[0] + above[0]);
		for (x = 1; x < w; x++) {
			int mode = (modes[x >> t->bits] >> 8) & 0xf;
			int tr = x + 1 < w ? above[x + 1] : row[0];

			row[x] = (unsigned char)(row[x]
				+ predict8(mode, row[x - 1], above[x - 1], above[x], tr));
		}
	}
}

static void undo_index_bytes(const struct trans *t, const unsigned char *in,
	unsigned char *out)
{
	int w = t->xsize, h = t->ysize, bits = t->bits, x, y;
	int pw = sub_size(w, bits), per = 1 << bits, bpp = 8 >> bits;
	unsigned int mask = (1U << bpp) - 1;

	for (y = 0; y < h; y++) {
		const unsigned char *src = in + (size_t)y * pw;
		unsigned char *dst = out + (size_t)y * w;
		unsigned int packed = 0;

		for (x = 0; x < w; x++) {
			if ((x & (per - 1)) == 0)
				packed = *src++;
			dst[x] = (unsigned char)(t->data[packed & mask] >> 8);
			packed >>= bpp;
		}
	}
}

/* --- an image stream -------------------------------------------------- */

/*
 * Whether an alpha plane's green channel can be decoded on its own, a
 * byte a pixel: the palette, subtract-green and colour transforms
 * leave green alone or need only it; the predictor needs the other
 * channels too (one of its modes weighs them all), unless they are
 * zero throughout, which every group's codes for them being the lone
 * symbol 0 guarantees.
 */
static int bytes_enough(const struct vp8l *v, const struct codes *c)
{
	int i, j;

	for (i = 0; i < v->ntrans; i++)
		if (v->tr[i].type == T_PREDICT)
			break;
	if (i == v->ntrans)
		return 1;
	for (i = 0; i < c->ngroups; i++)
		for (j = 1; j < 4; j++)
			if (c->groups[i].h[j].single != 0)
				return 0;
	return 1;
}

/*
 * Transforms (the main picture only), colour cache, codes, pixels. The
 * main picture's go to v->px (or v->bytes), allocated here once the
 * transforms say how wide the coded picture is: when a palette packs
 * pixels it is narrower, and the coded pixels are put at the end of the
 * buffer so that unpacking forward never overtakes them. A sub-image
 * comes back in *sub, allocated.
 */
static int decode_stream(struct vp8l *v, int xsize, int ysize, int level0,
	unsigned int **sub)
{
	struct codes c;
	struct lbits *b = &v->b;
	int r = IMG_OK;
	unsigned int *px = NULL;
	unsigned char *bytes = NULL;

	memset(&c, 0, sizeof c);
	if (level0)
		while (r == IMG_OK && lb_read(b, 1))
			r = read_transform(v, &xsize, ysize);
	if (r != IMG_OK)
		return r;
	if (b->eos)
		return IMG_BAD;
	if (lb_read(b, 1)) {
		c.cache_bits = lb_read(b, 4);
		if (c.cache_bits < 1 || c.cache_bits > 11)
			return IMG_BAD;
	}
	if ((r = read_codes(v, &c, xsize, ysize, level0)) != IMG_OK)
		goto out;
	if (c.cache_bits) {
		size_t n = (size_t)(1 << c.cache_bits) * sizeof *c.cache;

		if ((c.cache = img_alloc(v->d, n)) == NULL) {
			r = IMG_TOOBIG;
			goto out;
		}
		memset(c.cache, 0, n);
	}
	if (level0) {
		size_t full = (size_t)v->w * v->h, coded = (size_t)xsize * ysize;

		if (v->alpha_only && c.cache_bits == 0 && bytes_enough(v, &c)) {
			v->alloc = full;
			if ((v->bytes = img_alloc(v->d, v->alloc)) == NULL) {
				r = IMG_TOOBIG;
				goto out;
			}
			bytes = v->bytes + (full - coded);
		} else {
			v->alloc = full * sizeof *v->px;
			if ((v->px = img_alloc(v->d, v->alloc)) == NULL) {
				r = IMG_TOOBIG;
				goto out;
			}
			px = v->px + (full - coded);
		}
	} else {
		if ((*sub = img_alloc(v->d, (size_t)xsize * ysize * sizeof **sub)) == NULL) {
			r = IMG_TOOBIG;
			goto out;
		}
		px = *sub;
	}
	r = decode_pixels(v, &c, px, bytes, xsize, ysize);
	if (r != IMG_OK && !level0) {
		img_release(v->d, *sub, (size_t)xsize * ysize * sizeof **sub);
		*sub = NULL;
	}
out:
	codes_free(v, &c);
	return r;
}

/* the transforms undone, last read first */
static void undo_transforms(struct vp8l *v)
{
	int i, cw = v->w;
	size_t full = (size_t)v->w * v->h;
	unsigned int *cur;
	unsigned char *cur8;

	/* the coded width, after every transform */
	for (i = 0; i < v->ntrans; i++)
		if (v->tr[i].type == T_INDEX)
			cw = sub_size(v->tr[i].xsize, v->tr[i].bits);
	if (v->bytes) {
		cur8 = v->bytes + (full - (size_t)cw * v->h);
		for (i = v->ntrans - 1; i >= 0; i--) {
			struct trans *t = &v->tr[i];

			if (t->type == T_PREDICT)
				undo_predict_bytes(t, cur8);
			else if (t->type == T_INDEX) {
				undo_index_bytes(t, cur8, v->bytes);
				cur8 = v->bytes;
			}
			/* (subtract-green and the colour transform leave green) */
		}
		return;
	}
	cur = v->px + (full - (size_t)cw * v->h);
	for (i = v->ntrans - 1; i >= 0; i--) {
		struct trans *t = &v->tr[i];

		switch (t->type) {
		case T_PREDICT:
			undo_predict(t, cur);
			break;
		case T_COLOR:
			undo_color(t, cur);
			break;
		case T_SUBGREEN:
			undo_subgreen(cur, (size_t)t->xsize * t->ysize);
			break;
		case T_INDEX:
			undo_index(t, cur, v->px);
			cur = v->px;
			break;
		}
	}
}

static void vp8l_free_state(struct vp8l *v)
{
	int i;

	for (i = 0; i < v->ntrans; i++)
		img_release(v->d, v->tr[i].data, v->tr[i].data_n);
	v->ntrans = 0;
}

/* --- entry points ----------------------------------------------------- */

int vp8l_header(const unsigned char *b, size_t n, int *w, int *h, int *alpha)
{
	unsigned long bits;

	if (n < 5 || b[0] != 0x2f)
		return 0;
	bits = (unsigned long)b[1] | (unsigned long)b[2] << 8
		| (unsigned long)b[3] << 16 | (unsigned long)b[4] << 24;
	if (bits >> 29)
		return 0;		/* a later version */
	*w = (int)(bits & 0x3fff) + 1;
	*h = (int)(bits >> 14 & 0x3fff) + 1;
	*alpha = (int)(bits >> 28 & 1);
	return 1;
}

static int run(struct img_dec *d, const unsigned char *b, size_t n, int w,
	int h, int alpha_only, struct vp8l *v)
{
	int r;

	memset(v, 0, sizeof *v);
	v->d = d;
	v->w = w;
	v->h = h;
	v->alpha_only = alpha_only;
	lb_init(&v->b, b, n);
	if (w > IMG_MAX_SIDE || h > IMG_MAX_SIDE)
		return IMG_TOOBIG;
	if ((size_t)w * h > (size_t)-1 / 8)
		return IMG_TOOBIG;
	r = decode_stream(v, w, h, 1, NULL);
	if (r == IMG_OK)
		undo_transforms(v);
	vp8l_free_state(v);
	if (r != IMG_OK) {
		img_release(d, v->px, v->alloc);
		img_release(d, v->bytes, v->alloc);
		v->px = NULL;
		v->bytes = NULL;
	}
	return r;
}

int vp8l_decode(struct img_dec *d, const unsigned char *b, size_t n,
	int w, int h, unsigned int **argb)
{
	struct vp8l v;
	int r;

	if (n < 5)
		return IMG_BAD;
	if ((r = run(d, b + 5, n - 5, w, h, 0, &v)) != IMG_OK)
		return r;
	*argb = v.px;
	return IMG_OK;
}

int vp8l_decode_alpha(struct img_dec *d, const unsigned char *b, size_t n,
	int w, int h, unsigned char **alpha, size_t *alloc)
{
	struct vp8l v;
	int r;

	if ((r = run(d, b, n, w, h, 1, &v)) != IMG_OK)
		return r;
	if (v.bytes == NULL) {
		/* the green channel, compacted in place */
		size_t i, total = (size_t)w * h;
		unsigned char *out = (unsigned char *)v.px;

		for (i = 0; i < total; i++)
			out[i] = (unsigned char)(v.px[i] >> 8);
		v.bytes = out;
	}
	*alpha = v.bytes;
	*alloc = v.alloc;
	return IMG_OK;
}
