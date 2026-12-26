/* test_alloc.c - os/tosx86/alloc.c, hammered: what each block holds stays */
#if defined(__i386__) || defined(__ILP32__)
#define ALLOC_TEST
#include <stdio.h>
#include "../os/tosx86/alloc.c"

static unsigned rnd(void)
{
	static unsigned s = 12345;

	s = s * 1664525u + 1013904223u;
	return s >> 8;
}

static void check_lists(void)
{
	int f, s;
	struct block *b;

	for (f = 0; f < FL; f++)
		for (s = 0; s < SL; s++)
			for (b = lists[f][s]; b; b = b->next) {
				int F_, S_;

				where(SIZE(b), &F_, &S_);
				if (F_ != f || S_ != s || !(b->size & FREE) || !(AFTER(b)->size & PFREE)
					|| AFTER(b)->pad != (unsigned)(size_t)b || (AFTER(b)->size & FREE)
					|| (b->size & PFREE)) {
					printf("FAIL alloc: a free block is wrong\n");
					exit(1);
				}
			}
}

int main(void)
{
	enum { N = 3000 };
	static unsigned char *p[N];
	static size_t n[N];
	long i, k;
	size_t j;

	for (i = 0; i < 2000000; i++) {
		k = rnd() % N;
		if (p[k])
			for (j = 0; j < n[k]; j += n[k] > 4000 ? 509 : 1)
				if (p[k][j] != (unsigned char)(k * 7 + j)) {
					printf("FAIL alloc: block changed (step %ld)\n", i);
					return 1;
				}
		switch (rnd() % 4) {
		case 0: ta_free(p[k]); p[k] = NULL; break;
		case 1:
			if (p[k]) {
				size_t m = rnd() % 300 ? rnd() % 700 : rnd() % 3000000, o = n[k];
				p[k] = ta_realloc(p[k], m);
				for (j = 0; j < m && j < o; j += m > 4000 || o > 4000 ? 509 : 1)
					if (p[k][j] != (unsigned char)(k * 7 + j)) {
						printf("FAIL alloc: realloc lost data (step %ld)\n", i);
						return 1;
					}
				n[k] = m;
				goto fill;
			}
			/* fall through */
		default:
			if (!p[k]) {
				n[k] = rnd() % 200 ? rnd() % 300 : rnd() % 2000000;
				p[k] = ta_malloc(n[k]);
fill:
				if (((size_t)p[k] & 7) || ta_size(p[k]) < n[k]) {
					printf("FAIL alloc: alignment or size\n");
					return 1;
				}
				for (j = 0; j < n[k]; j++)
					p[k][j] = (unsigned char)(k * 7 + j);
			}
		}
		if (i % 5000 == 0)
			check_lists();
	}
	for (k = 0; k < N; k++)
		ta_free(p[k]);
	check_lists();
	{	/* one that grows beside megabytes free takes what it needs only */
		static void *g[24];

		for (i = 0; i < 24; i++)
			g[i] = ta_malloc(900 * 1024);
		for (i = 0; i < 24; i++)
			if (i % 6) {
				ta_free(g[i]);
				g[i] = NULL;
			} else
				g[i] = ta_realloc(g[i], 100);
		for (i = 0; i < 24; i += 6) {
			g[i] = ta_realloc(g[i], 2000);
			if (ta_size(g[i]) > 2100) {
				printf("FAIL alloc: %lu KB for 2\n", (unsigned long)ta_size(g[i]) / 1024);
				return 1;
			}
			ta_free(g[i]);
		}
		check_lists();
	}
	printf("alloc: ok (%lu KB taken at the end)\n", (unsigned long)taken / 1024);
	return 0;
}
#else
#include <stdio.h>
int main(void) { printf("alloc: 32-bit only, not tested here\n"); return 0; }
#endif
