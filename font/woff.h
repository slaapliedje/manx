/*
 * woff.h - WOFF 1.0 (RFC 8081's predecessor, the W3C's), a font file
 * with its tables zlib-compressed: unpacked to the sfnt it holds.
 * (WOFF2 is Brotli-compressed and restructured: not here.)
 */
#ifndef MANX_WOFF_H
#define MANX_WOFF_H

#include <stddef.h>

/* Is d (n bytes) a WOFF file? */
int woff_is(const unsigned char *d, size_t n);

/* The font file it holds, xmalloc'd into *out (*outn bytes): 0; -1 when
 * it is cut, corrupt or too big. */
int woff_unpack(const unsigned char *d, size_t n, unsigned char **out, size_t *outn);

#endif /* MANX_WOFF_H */
