/*
 * alloc.c - see alloc.h. A block has its size (a multiple of 8, bit 0: free, bit
 * 1: the one before is free) before it, and while free its neighbours in its
 * list in it and its start at its end. Pools come from Malloc(): the first of
 * 256 KB, each next as large as all before, to 4 MB; a block too large for those
 * has a pool of its own, given back when it is freed.
 */
#include <string.h>
#ifdef ALLOC_TEST
#include <stdlib.h>
#define SYS_GET(n)	malloc(n)
#define SYS_PUT(p)	free(p)
#else
#include <osbind.h>
#define SYS_GET(n)	((void *)Malloc(n))
#define SYS_PUT(p)	Mfree(p)
#endif
#include "alloc.h"

#define FREE	1U
#define PFREE	2U			/* the block before is free */
#define SIZE(b)	((b)->size & ~7U)
#define SL	16			/* lists for each power of 2 */
#define FL	28
#define MIN	16U			/* the least a block has: its links, its start */
#define HEAD	8U			/* before a block (its size in the last 4) */
#define BIG	(1024UL * 1024)
#define POOL	0x504F4F4CU		/* marks a pool's start */

struct block {
	unsigned pad;			/* the block before's start, when it is free */
	unsigned size;
	struct block *next, *prev;	/* (while free) */
};

static struct block *lists[FL][SL];
static unsigned fl_map, sl_map[FL];
static size_t taken;

#define DATA(b)		((void *)((char *)(b) + HEAD))
#define BLOCK(p)	((struct block *)((char *)(p) - HEAD))
#define AFTER(b)	((struct block *)((char *)(b) + HEAD + SIZE(b)))

static int top(unsigned v)
{
	return 31 - __builtin_clz(v);
}

/* the list a block of n belongs in */
static void where(unsigned n, int *f, int *s)
{
	int t = top(n);

	*f = t - 4;			/* (16 the least) */
	*s = (int)(n >> (t - 4)) & 15;
}

static void put(struct block *b)
{
	int f, s;

	where(SIZE(b), &f, &s);
	b->prev = NULL;
	if ((b->next = lists[f][s]) != NULL)
		b->next->prev = b;
	lists[f][s] = b;
	fl_map |= 1U << f;
	sl_map[f] |= 1U << s;
	b->size |= FREE;
	AFTER(b)->pad = (unsigned)(size_t)b;
	AFTER(b)->size |= PFREE;
}

static void take(struct block *b)
{
	int f, s;

	where(SIZE(b), &f, &s);
	if (b->next)
		b->next->prev = b->prev;
	if (b->prev)
		b->prev->next = b->next;
	else if ((lists[f][s] = b->next) == NULL && (sl_map[f] &= ~(1U << s)) == 0)
		fl_map &= ~(1U << f);
	b->size &= ~FREE;
	AFTER(b)->size &= ~PFREE;
}

/* what is past n of block b (in use) set free */
static void trim(struct block *b, unsigned n)
{
	unsigned have = SIZE(b);
	struct block *r, *a;

	if (have < n + HEAD + MIN)
		return;
	b->size = n | (b->size & PFREE);
	r = AFTER(b);
	r->size = have - n - HEAD;
	a = AFTER(r);
	if (a->size & FREE) {
		take(a);
		r->size += HEAD + SIZE(a);
	}
	put(r);
}

/* n bytes more from the system, as one free block: it, or NULL */
static struct block *pool(unsigned n)
{
	size_t want = taken < BIG / 4 ? BIG / 4 : taken > 4 * BIG ? 4 * BIG : taken;
	char *m = NULL;
	struct block *b, *end;

	n = (n + 7) & ~7U;
	want &= ~7UL;
	if (n + 3 * HEAD > want)
		want = n + 3 * HEAD;
	else if ((m = SYS_GET(want)) == NULL)
		want = n + 3 * HEAD;
	if (m == NULL && (m = SYS_GET(want)) == NULL)
		return NULL;
	taken += want;
	/* (its size first, for giving it back; a block in use of no size last) */
	if ((size_t)m & 7) {		/* (never seen; but blocks are aligned) */
		SYS_PUT(m);
		taken -= want;
		return NULL;
	}
	((unsigned *)m)[0] = (unsigned)want;
	((unsigned *)m)[1] = POOL;
	b = (struct block *)(m + HEAD);
	b->size = (unsigned)(want - 3 * HEAD);
	end = AFTER(b);
	end->size = 0;
	put(b);
	return b;
}

void *ta_malloc(size_t size)
{
	unsigned n, r;
	int f, s;
	struct block *b;

	if (size > 0x7FFFFF00UL)
		return NULL;
	n = size < MIN ? MIN : (unsigned)(size + 7) & ~7U;
	if (n >= BIG) {
		/* (a pool of its own: the block after it is the end) */
		if ((b = pool(n + 2 * HEAD)) == NULL)
			return NULL;
		take(b);
		return DATA(b);
	}
	/* a list all of whose blocks are large enough */
	r = n + (1U << (top(n) - 4)) - 1;
	where(r, &f, &s);
	if ((sl_map[f] >> s) == 0) {
		unsigned m = f + 1 < FL ? fl_map >> (f + 1) : 0;

		if (m == 0) {
			if ((b = pool(r)) == NULL)
				return NULL;
			goto got;
		}
		f += 1 + __builtin_ctz(m);
		s = __builtin_ctz(sl_map[f]);
	} else
		s += __builtin_ctz(sl_map[f] >> s);
	b = lists[f][s];
got:
	take(b);
	trim(b, n);
	return DATA(b);
}

void ta_free(void *p)
{
	struct block *b, *a;

	if (p == NULL)
		return;
	b = BLOCK(p);
	a = AFTER(b);
	if (a->size & FREE) {
		take(a);
		b->size += HEAD + SIZE(a);
	}
	if (b->size & PFREE) {
		a = (struct block *)(size_t)b->pad;
		take(a);
		a->size += HEAD + SIZE(b);
		b = a;
	}
	if (SIZE(b) >= BIG && SIZE(AFTER(b)) == 0) {
		/* a whole pool? then the system's again */
		unsigned *m = (unsigned *)((char *)b - HEAD);

		if (!((size_t)b & 7) && m[1] == POOL && m[0] - 3 * HEAD == SIZE(b)) {
			taken -= m[0];
			SYS_PUT(m);
			return;
		}
	}
	put(b);
}

size_t ta_size(const void *p)
{
	return p ? SIZE(BLOCK(p)) : 0;
}

size_t ta_taken(void)
{
	return taken;
}

void *ta_calloc(size_t n, size_t size)
{
	void *p;

	if (size && n > 0x7FFFFF00UL / size)
		return NULL;
	if ((p = ta_malloc(n * size)) != NULL)
		memset(p, 0, n * size);
	return p;
}

void *ta_realloc(void *p, size_t size)
{
	struct block *b, *a;
	unsigned n, have;
	int grown = 0;
	void *q;

	if (p == NULL)
		return ta_malloc(size);
	if (size > 0x7FFFFF00UL)
		return NULL;
	n = size < MIN ? MIN : (unsigned)(size + 7) & ~7U;
	b = BLOCK(p);
	have = SIZE(b);
	a = AFTER(b);
	if (n > have && (a->size & FREE) && have + HEAD + SIZE(a) >= n) {
		take(a);		/* into the free one after it */
		b->size += HEAD + SIZE(a);
		have = SIZE(b);
		grown = 1;
	}
	if (n <= have) {
		/* (a pool of its own stays whole; but not all that was free
		 * beside it is this one's now, up to 4 MB of it) */
		if (have < BIG || grown)
			trim(b, n);
		return p;
	}
	if ((q = ta_malloc(size)) == NULL)
		return NULL;
	memcpy(q, p, have);
	ta_free(p);
	return q;
}
