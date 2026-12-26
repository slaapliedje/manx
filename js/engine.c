/* engine.c - see engine.h. */
#include <string.h>
#include "os.h"
#include "engine.h"
#ifdef MANX_TOS
#include "tosx86/tosmath.h"
#endif

/* (collected when this much more is in use, not at every 256 KB) */
#define GC_AT	(4UL * 1024 * 1024)

static void *m_calloc(void *o, size_t n, size_t size)
{
	void *p;

	if (size && n > (size_t)-1 / 2 / size)
		return NULL;
	if ((p = xmalloc(n * size)) != NULL)
		memset(p, 0, n * size);
	return p;
}

static void *m_malloc(void *o, size_t n)
{
	return xmalloc(n);
}

static void m_free(void *o, void *p)
{
	xfree(p);
}

static void *m_realloc(void *o, void *p, size_t n)
{
	return xrealloc(p, n);
}

static const JSMallocFunctions funcs = { m_calloc, m_malloc, m_free, m_realloc, mem_size };

JSContext *js_open(size_t stack)
{
	JSRuntime *r = JS_NewRuntime2(&funcs, NULL);
	JSContext *c;

	if (r == NULL)
		return NULL;
	JS_SetMaxStackSize(r, stack);
	JS_SetGCThreshold(r, GC_AT);
	if ((c = JS_NewContext(r)) == NULL)
		JS_FreeRuntime(r);
	return c;
}

void js_close(JSContext *c)
{
	JSRuntime *r;

	if (c == NULL)
		return;
	r = JS_GetRuntime(c);
	JS_FreeContext(c);
	JS_FreeRuntime(r);
}

unsigned js_enter(void)
{
#ifdef MANX_TOS
	return js_fpu_begin();
#else
	return 0;
#endif
}

void js_leave(unsigned was)
{
#ifdef MANX_TOS
	js_fpu_end((unsigned short)was);
#else
	(void)was;
#endif
}
