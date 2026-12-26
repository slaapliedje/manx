/*
 * fmath.c - the few of <math.h>'s functions that image/svg.c needs: the TOS/x86
 * SDK has no libm. The FPU's own instructions do them.
 */
#include "tosmath.h"

#define F1(name, op) \
	double name(double x) { __asm__(op : "+t" (x)); return x; } \
	float name##f(float x) { return (float)name(x); }

F1(sqrt, "fsqrt")
F1(fabs, "fabs")

/* x less the nearest multiple of pi/2 (which: *q, modulo 4), pi/2 in three
 * parts: the FPU's own pi has 66 bits, too few near a multiple of it. (Past
 * 2^31 of them, by the FPU's after all.) */
static long double near0(long double x, int *q)
{
	static const long double c1 = 1.570796326734125614166259765625L, c2 = 6.0771005063039659765955491366185015067458e-11L,
		c3 = 2.0222662487959507323996846200947577164762e-21L;
	unsigned short old, cw;
	long double n;

	__asm__("fnstcw %0" : "=m" (old));
	cw = (unsigned short)((old & ~0x0C00) | 0x0300);
	__asm__ volatile("fldcw %0" : : "m" (cw));
	if (x > 3e9L || x < -3e9L)
		__asm__("1: fprem1\n\tfnstsw %%ax\n\ttestb $4, %%ah\n\tjnz 1b"
			: "+t" (x) : "u" (4 * (c1 + c2)) : "ax", "cc");
	n = x / (c1 + c2);
	__asm__("frndint" : "+t" (n));
	x = ((x - n * c1) - n * c2) - n * c3;
	*q = (int)((long long)n & 3);
	__asm__ volatile("fldcw %0" : : "m" (old));
	return x;
}

static double circle(double x, int q)
{
	int k;
	long double v = near0(x, &k);

	k += q;
	if (k & 1)
		__asm__("fcos" : "+t" (v));
	else
		__asm__("fsin" : "+t" (v));
	return (double)(k & 2 ? -v : v);
}

double sin(double x)
{
	return x == 0 ? x : x - x != 0 ? x - x : circle(x, 0);
}

double cos(double x)
{
	return x - x != 0 ? x - x : circle(x, 1);
}

double tan(double x)
{
	int k;
	long double v, c;

	if (x == 0 || x - x != 0)
		return x == 0 ? x : x - x;
	v = near0(x, &k);
	__asm__("fsincos" : "=t" (c), "=u" (v) : "0" (v));
	return (double)(k & 1 ? -c / v : v / c);
}

double atan2(double y, double x)
{
	long double r;

	__asm__("fpatan" : "=t" (r) : "0" ((long double)x), "u" ((long double)y) : "st(1)");
	return (double)r;
}

double acos(double x)
{
	return atan2(sqrt((1 - x) * (1 + x)), x);
}

/* rounded as mode (the control word's bits 10 and 11) says */
static double rounded(double x, unsigned short mode)
{
	unsigned short old, cw;

	__asm__("fnstcw %0" : "=m" (old));
	cw = (unsigned short)((old & ~0x0C00) | mode);
	__asm__("fldcw %1\n\tfrndint\n\tfldcw %2" : "+t" (x) : "m" (cw), "m" (old));
	return x;
}

double floor(double x)
{
	return rounded(x, 0x0400);
}

double ceil(double x)
{
	return rounded(x, 0x0800);
}

double round(double x)
{
	double t = rounded(x, 0x0C00), d = x - t;

	return d >= 0.5 ? t + 1 : d <= -0.5 ? t - 1 : t;
}

float sinf(float x) { return (float)sin(x); }
float cosf(float x) { return (float)cos(x); }
float tanf(float x) { return (float)tan(x); }
float acosf(float x) { return (float)acos(x); }
float atan2f(float y, float x) { return (float)atan2(y, x); }
float floorf(float x) { return (float)floor(x); }
float ceilf(float x) { return (float)ceil(x); }
float roundf(float x) { return (float)round(x); }
float fmodf(float x, float y) { return (float)fmod(x, y); }
