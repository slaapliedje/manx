/*
 * sfnt.h - TrueType and OpenType font files (sfnt): what a browser needs
 * to know of one before handing it to the screen.
 */
#ifndef MANX_SFNT_H
#define MANX_SFNT_H

#include <stddef.h>

/* Is d (n bytes) a font file: TrueType, OpenType, or Apple's 'true'? */
int sfnt_is(const unsigned char *d, size_t n);

/* Its family name (the name table's, as Windows knows it), UTF-8 into
 * buf: 1; 0 when it has none. */
int sfnt_family(const unsigned char *d, size_t n, char *buf, size_t bufn);

#endif /* MANX_SFNT_H */
