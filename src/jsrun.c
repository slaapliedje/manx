/*
 * jsrun.c - scripts by Manx's JavaScript engine, without a page, and what they
 * cost: jsrun [-o OUTPUT] FILE... print() writes a line, now() is a clock in
 * ms. A file that throws is told of; the next goes on where it left off.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "os.h"
#include "engine.h"

#ifdef MANX_TOS
long _stksize = 1024L * 1024;
#endif

static FILE *out;

static JSValue f_now(JSContext *c, JSValueConst self, int n, JSValueConst *a)
{
	return JS_NewFloat64(c, (double)os_msec());
}

static JSValue f_print(JSContext *c, JSValueConst self, int n, JSValueConst *a)
{
	int i;

	for (i = 0; i < n; i++) {
		const char *s = JS_ToCString(c, a[i]);

		if (s == NULL)
			return JS_EXCEPTION;
		fprintf(out, "%s%s", i ? " " : "", s);
		JS_FreeCString(c, s);
	}
	fputc('\n', out);
	return JS_UNDEFINED;
}

/* what was thrown, and where */
static void complain(JSContext *c)
{
	JSValue e = JS_GetException(c), st = JS_GetPropertyStr(c, e, "stack");
	const char *s = JS_ToCString(c, e), *w = JS_IsUndefined(st) ? NULL : JS_ToCString(c, st);

	fprintf(out, "EXCEPTION: %s\n%s", s ? s : "?", w ? w : "");
	JS_FreeCString(c, s);
	JS_FreeCString(c, w);
	JS_FreeValue(c, st);
	JS_FreeValue(c, e);
}

static int run(JSContext *c, const char *name)
{
	size_t n;
	char *b = (char *)os_read_file(name, &n);
	unsigned long t0, t1;
	JSContext *c1;
	JSValue f, v;
	int bad;

	if (b == NULL) {
		fprintf(out, "%s: can't be read\n", name);
		return 1;
	}
	t0 = os_msec();
	f = JS_Eval(c, b, n, name, JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
	t1 = os_msec();
	xfree(b);
	if ((bad = JS_IsException(f)) != 0)
		complain(c);
	else {
		v = JS_EvalFunction(c, f);
		if ((bad = JS_IsException(v)) != 0)
			complain(c);
		JS_FreeValue(c, v);
		while (JS_ExecutePendingJob(JS_GetRuntime(c), &c1) > 0)
			;
	}
	fprintf(out, "[%s: %lu KB, read in %lu ms, run in %lu ms; %lu KB in use]\n", name,
		(unsigned long)n / 1024, t1 - t0, os_msec() - t1, (unsigned long)mem_in_use() / 1024);
	return bad;
}

int main(int argc, char **argv)
{
	JSContext *c;
	JSValue g;
	unsigned was;
	int i = 1, bad = 0;

	out = stdout;
	if (argc > 3 && strcmp(argv[1], "-o") == 0) {
		if ((out = fopen(argv[2], "w")) == NULL)
			return 2;
		i = 3;
	}
	if (i >= argc) {
		fprintf(stderr, "usage: jsrun [-o OUTPUT] FILE...\n");
		return 2;
	}
	was = js_enter();
	if ((c = js_open(512 * 1024)) == NULL)
		return 2;
	g = JS_GetGlobalObject(c);
	JS_SetPropertyStr(c, g, "print", JS_NewCFunction(c, f_print, "print", 1));
	JS_SetPropertyStr(c, g, "now", JS_NewCFunction(c, f_now, "now", 0));
	JS_FreeValue(c, g);
	for (; i < argc; i++)
		bad |= run(c, argv[i]);
	js_close(c);
	js_leave(was);
	if (mem_in_use() != 0)
		fprintf(out, "%lu bytes never freed\n", (unsigned long)mem_in_use());
	if (out != stdout)
		fclose(out);
	return bad;
}
