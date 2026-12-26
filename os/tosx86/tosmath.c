/*
 * tosmath.c - see tosmath.h. The x87's own instructions, their steps in its 64
 * bits whatever the rest of the program computes in.
 */
#include "tosmath.h"

#undef signbit
#define NEG(x)	__builtin_signbit(x)

typedef long double L;

static unsigned short fpu(unsigned short clear, unsigned short set)
{
	unsigned short old, cw;

	__asm__ volatile("fnstcw %0" : "=m" (old));
	cw = (unsigned short)((old & ~clear) | set);
	__asm__ volatile("fldcw %0" : : "m" (cw));
	return old;
}

unsigned short js_fpu_begin(void)
{
	return fpu(0x0300, 0x0200);
}

void js_fpu_end(unsigned short cw)
{
	__asm__ volatile("fldcw %0" : : "m" (cw));
}

#define WIDE	unsigned short cw_ = fpu(0x0300, 0x0300)
#define DONE	js_fpu_end(cw_)

static L rint_l(L x, unsigned short mode)	/* mode: bits 10, 11 */
{
	unsigned short old = fpu(0x0C00, mode);

	__asm__ volatile("frndint" : "+t" (x));
	js_fpu_end(old);
	return x;
}

static L scale(L x, L n)
{
	__asm__("fscale" : "+t" (x) : "u" (n));
	return x;
}

static L ylog2(L y, L x)		/* y * log2(x) */
{
	__asm__("fyl2x" : "+t" (x) : "u" (y) : "st(1)");
	return x;
}

static L ylog2p1(L y, L x)		/* y * log2(1 + x), x small */
{
	__asm__("fyl2xp1" : "+t" (x) : "u" (y) : "st(1)");
	return x;
}

static L two_m1(L x)			/* 2^x - 1, |x| <= 1 */
{
	__asm__("f2xm1" : "+t" (x));
	return x;
}

static L two_to(L x)
{
	L n;

	if (x > 20000)
		return __builtin_infl();
	if (x < -20000)
		return 0;
	n = rint_l(x, 0);
	return scale(two_m1(x - n) + 1, n);
}

#define LN2	0.693147180559945309417232121458L

/* e^x - 1 (m1) or e^x: x log2(e), its product in two parts, or the last bits of
 * a big one are lost */
static L e_to(L x, int m1)
{
	static const L hi = 1.4426950402557849884033203125L,
		lo = 6.331784189566043761655660e-10L;
	L n, f;

	if (x > 12000)
		return __builtin_infl();
	if (x < -12000)
		return m1 ? -1 : 0;
	n = rint_l(x * (hi + lo), 0);
	{
		L xh = scale(rint_l(scale(x, 17), 0), -17), xl = x - xh;

		f = (xh * hi - n) + (xl * hi + x * lo);
	}
	f = two_m1(f);
	if (m1)
		return n == 0 ? f : scale(f, n) + (scale(1, n) - 1);
	return scale(f + 1, n);
}

double trunc(double x) { return (double)rint_l(x, 0x0C00); }
double rint(double x) { return (double)rint_l(x, 0); }
long lrint(double x) { return (long)rint_l(x, 0); }
double scalbn(double x, int n) { return (double)scale(x, n); }
double exp(double x)
{
	WIDE;
	L r = x != x ? x : e_to(x, 0);

	DONE;
	return (double)r;
}

double expm1(double x)
{
	WIDE;
	L r = x != x || x == 0 ? x : e_to(x, 1);

	DONE;
	return (double)r;
}

static double logs(double x, L unit)
{
	WIDE;
	L r = ylog2(unit, x);

	DONE;
	return (double)r;
}

double log(double x) { return x < 0 ? __builtin_nan("") : logs(x, LN2); }
double log2(double x) { return x < 0 ? __builtin_nan("") : logs(x, 1); }
double log10(double x) { return x < 0 ? __builtin_nan("") : logs(x, 0.301029995663981195213738894724L); }

double log1p(double x)
{
	WIDE;
	L r = x < -1 ? __builtin_nanl("") : x == 0 ? x : x > -0.29 && x < 0.41
		? ylog2p1(LN2, x) : ylog2(LN2, 1 + (L)x);

	DONE;
	return (double)r;
}

double fmod(double x, double y)
{
	L r = x;

	if (y != y || x != x || x - x != 0 || y == 0)
		return __builtin_nan("");
	if (y - y != 0)
		return x;
	__asm__("1: fprem\n\tfnstsw %%ax\n\ttestb $4, %%ah\n\tjnz 1b" : "+t" (r) : "u" ((L)y)
		: "ax", "cc");
	return (double)r;
}

double pow(double x, double y)
{
	unsigned short cw;
	L r, b;
	int neg = 0, whole;

	if (y == 0 || x == 1)
		return 1;
	if (x != x || y != y)
		return x + y;
	whole = (L)y == rint_l(y, 0x0C00);
	if (y - y != 0) {			/* (to an infinity) */
		double a = __builtin_fabs(x);

		return a == 1 ? 1 : (a > 1) == (y > 0) ? __builtin_inf() : 0;
	}
	if (NEG(x)) {
		if (whole)
			neg = fmod(y, 2) != 0;
		else if (x != 0 && x - x == 0)
			return __builtin_nan("");
		x = -x;
	}
	if (x == 0 || x - x != 0) {
		r = (x == 0) == (y > 0) ? 0 : __builtin_infl();
		return (double)(neg ? -r : r);
	}
	cw = fpu(0x0300, 0x0300);
	if (whole && y >= -64 && y <= 64) {
		/* multiplied out: exact where a double is */
		unsigned n = (unsigned)(y < 0 ? -y : y);

		for (r = 1, b = x; n; n >>= 1, b *= b)
			if (n & 1)
				r *= b;
		if (y < 0)
			r = 1 / r;
	} else {
		/* 2^(y log2 x): log2 x as its whole part and the rest */
		int e;
		L m = __builtin_frexp(x, &e), l, n;

		if (m < 0.70710678118654752440L) {
			m *= 2;
			e--;
		}
		l = ylog2p1(1, m - 1);
		n = rint_l((L)y * e + y * l, 0);
		b = (L)y * e - n;
		r = n > 17000 ? __builtin_infl() : n < -17000 ? 0
			: scale(two_to(b + y * l), n);
	}
	js_fpu_end(cw);
	return (double)(neg ? -r : r);
}

double cbrt(double x)
{
	WIDE;
	L a = x < 0 ? -(L)x : x, r = x;

	if (x != 0 && x - x == 0) {
		r = two_to(ylog2(1, a) / 3);
		r -= (r * r * r - a) / (3 * r * r);
		if (x < 0)
			r = -r;
	}
	DONE;
	return (double)r;
}

double hypot(double x, double y)
{
	L r = (L)x * x + (L)y * y;

	if (__builtin_isinf(x) || __builtin_isinf(y))
		return __builtin_inf();
	__asm__("fsqrt" : "+t" (r));
	return (double)r;
}

double atan(double x)
{
	L r;

	__asm__("fpatan" : "=t" (r) : "0" (1.0L), "u" ((L)x) : "st(1)");
	return (double)r;
}

double asin(double x)
{
	WIDE;
	L c = (1 - (L)x) * (1 + (L)x), r;

	__asm__("fsqrt" : "+t" (c));
	__asm__("fpatan" : "=t" (r) : "0" (c), "u" ((L)x) : "st(1)");
	DONE;
	return (double)r;
}

double sinh(double x)
{
	WIDE;
	L a = x < 0 ? -(L)x : x, e = x != x ? x : e_to(a, 1), r;

	r = x == 0 ? 0 : a > 11000 ? __builtin_infl() : (e + e / (e + 1)) / 2;
	DONE;
	return (double)(NEG(x) ? -r : r);
}

double cosh(double x)
{
	WIDE;
	L e = x != x ? x : e_to(x < 0 ? -(L)x : x, 0), r = (e + 1 / e) / 2;

	DONE;
	return (double)r;
}

double tanh(double x)
{
	WIDE;
	L a = x < 0 ? -(L)x : x, e, r;

	if (a > 22)
		r = 1;
	else {
		e = x != x ? x : e_to(2 * a, 1);
		r = e / (e + 2);
	}
	DONE;
	return (double)(NEG(x) ? -r : r);
}

double asinh(double x)
{
	WIDE;
	L a = x < 0 ? -(L)x : x, s = a * a + 1, r;

	__asm__("fsqrt" : "+t" (s));
	r = x == 0 || x - x != 0 ? a : log1p((double)(a + a * a / (1 + s)));
	DONE;
	return (double)(NEG(x) ? -r : r);
}

double acosh(double x)
{
	WIDE;
	L s = ((L)x - 1) * ((L)x + 1), r;

	__asm__("fsqrt" : "+t" (s));
	r = x < 1 ? __builtin_nanl("") : x - x != 0 ? x : ylog2(LN2, (L)x + s);
	DONE;
	return (double)r;
}

double atanh(double x)
{
	double r = log1p(2 * __builtin_fabs(x) / (1 - __builtin_fabs(x))) / 2;

	return NEG(x) ? -r : r;
}
