/*
 * webp_int.h - between the WebP container (webp.c) and its two codecs:
 * VP8 (vp8.c, the lossy one) and VP8L (vp8l.c, the lossless one).
 *
 * Pixels between them are A<<24 | R<<16 | G<<8 | B in an unsigned int,
 * which is 32 bits on every machine this builds for.
 */
#ifndef MANX_WEBP_INT_H
#define MANX_WEBP_INT_H

#include "image_int.h"

/* VP8L's 5-byte header: 1 when it is one, with the size and whether it
 * says the alpha channel is used. */
int vp8l_header(const unsigned char *b, size_t n, int *w, int *h,
	int *alpha);

/* A whole lossless stream, header included, to w*h pixels allocated
 * from the budget (release w*h*4): IMG_OK, IMG_BAD or IMG_TOOBIG. */
int vp8l_decode(struct img_dec *d, const unsigned char *b, size_t n,
	int w, int h, unsigned int **argb);

/* An ALPH chunk's lossless stream (no header) to w*h bytes of alpha, in
 * a buffer of *alloc bytes (to release). */
int vp8l_decode_alpha(struct img_dec *d, const unsigned char *b, size_t n,
	int w, int h, unsigned char **alpha, size_t *alloc);

/* A VP8 frame's size from its first 10 bytes: 1 when it is a key frame
 * this can decode. */
int vp8_header(const unsigned char *b, size_t n, int *w, int *h);

/*
 * Decode a VP8 frame to the sink as rows of RGBA, the alpha from the
 * plane (w*h bytes) or 255. The frame lies at (ox, oy) on a canvas cw
 * pixels wide (0, 0, w for a plain image), the rest of each row
 * transparent. IMG_END, or an error.
 */
int vp8_decode(struct img_dec *d, const unsigned char *b, size_t n,
	const unsigned char *alpha, int ox, int oy, int cw);

#endif /* MANX_WEBP_INT_H */
