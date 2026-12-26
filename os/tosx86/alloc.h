/*
 * alloc.h - memory in constant time, whatever is in use (a two-level segregated
 * fit: M. Masmano et al., 2004). The C library's malloc() goes through all that
 * is free, and asks the system for 32 KB at a time.
 */
#ifndef MANX_ALLOC_H
#define MANX_ALLOC_H

#include <stddef.h>

void *ta_malloc(size_t n);		/* 8-byte aligned; NULL: none */
void *ta_calloc(size_t n, size_t size);
void *ta_realloc(void *p, size_t n);
void ta_free(void *p);
size_t ta_size(const void *p);		/* how much p really has */
size_t ta_taken(void);			/* from the system, in bytes */

#endif /* MANX_ALLOC_H */
