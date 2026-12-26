/*
 * tosmath.h - the <math.h> QuickJS asks for: the TOS/x86 SDK declares only some
 * of it, and has none of it to link (js/tosmath.c, and os/tosx86/fmath.c).
 */
#ifndef MANX_TOSMATH_H
#define MANX_TOSMATH_H

#include <math.h>

double trunc(double), scalbn(double, int), expm1(double), log1p(double), log2(double);
double cbrt(double);
long lrint(double);

/* the FPU to 53 bits, as IEEE 754's doubles are (0.1 + 0.2...): what was, to
 * put back */
unsigned short js_fpu_begin(void);
void js_fpu_end(unsigned short cw);

#endif /* MANX_TOSMATH_H */
