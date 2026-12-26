/*
 * engine.h - QuickJS-ng (third_party/quickjs-ng) in Manx: its memory from
 * xmalloc(), and so under Manx's cap.
 */
#ifndef MANX_JS_ENGINE_H
#define MANX_JS_ENGINE_H

#include "quickjs.h"

/* A runtime with one context, or NULL. stack: how deep C may go for scripts, in
 * bytes (the program's own must be larger). */
JSContext *js_open(size_t stack);
void js_close(JSContext *c);

/* Around everything run in it: on TOS/x86 the FPU computes in doubles there,
 * as scripts expect, not in 64 bits. js_leave() is given what js_enter() was. */
unsigned js_enter(void);
void js_leave(unsigned was);

#endif /* MANX_JS_ENGINE_H */
