/*
 * image_int.h - what the decoders share: the decoder's common part, a
 * memory budget, and a buffer that gathers a structure of n bytes from
 * input that may come in pieces.
 */
#ifndef MANX_IMAGE_INT_H
#define MANX_IMAGE_INT_H

#include "image.h"

#define IMG_MAX_SIDE	8192		/* no image is wider or taller */

struct img_dec {
	enum img_type type;
	struct img_sink sink;
	size_t cap, used;		/* memory: allowed, taken */
	int result;			/* IMG_OK until the end or an error */
	void *fmt;			/* the format's own state */
	/* gathering: hold[0..held) of want bytes */
	unsigned char *hold;
	size_t held, want, hold_cap;
};

/* memory from the budget (NULL when over it, or out of memory) */
void *img_alloc(struct img_dec *d, size_t n);
void img_release(struct img_dec *d, void *p, size_t n);

/*
 * Gather n bytes from *b (advancing it and *len): the whole structure
 * when they are all there, else NULL (more input needed). n is at most
 * the hold buffer, which grows within the budget.
 */
const unsigned char *img_gather(struct img_dec *d, const unsigned char **b,
	size_t *len, size_t n);

/* the formats */
int gif_new(struct img_dec *d);
int gif_feed(struct img_dec *d, const unsigned char *b, size_t n);
int gif_finish(struct img_dec *d);
void gif_free(struct img_dec *d);

int png_new(struct img_dec *d);
int png_feed(struct img_dec *d, const unsigned char *b, size_t n);
int png_finish(struct img_dec *d);
void png_free(struct img_dec *d);

int jpeg_new(struct img_dec *d);
int jpeg_feed(struct img_dec *d, const unsigned char *b, size_t n);
int jpeg_finish(struct img_dec *d);
void jpeg_free(struct img_dec *d);

int webp_new(struct img_dec *d);
int webp_feed(struct img_dec *d, const unsigned char *b, size_t n);
int webp_finish(struct img_dec *d);
void webp_free(struct img_dec *d);
/* a WebP's canvas size from its chunks' headers */
int webp_probe(const unsigned char *b, size_t n, int *w, int *h);

#ifdef MANX_SVG
int svg_new(struct img_dec *d);
int svg_feed(struct img_dec *d, const unsigned char *b, size_t n);
int svg_finish(struct img_dec *d);
void svg_free(struct img_dec *d);
int svg_sniff(const unsigned char *b, size_t n);
int svg_probe(const unsigned char *b, size_t n, int *w, int *h);
#else
#define svg_new(d)		(-1)
#define svg_feed(d, b, n)	(-1)
#define svg_finish(d)		(-1)
#define svg_free(d)		((void)0)
#define svg_sniff(b, n)		0
#define svg_probe(b, n, w, h)	0
#endif

#endif /* MANX_IMAGE_INT_H */
