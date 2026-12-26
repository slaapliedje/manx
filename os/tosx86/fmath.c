/*
 * fmath.c - the few of <math.h>'s functions that image/svg.c needs: the TOS/x86
 * SDK has no libm. The FPU's own instructions do them.
 */
#define F1(name, op) \
	double name(double x) { __asm__(op : "+t" (x)); return x; } \
	float name##f(float x) { return (float)name(x); }

F1(sqrt, "fsqrt")
F1(fabs, "fabs")

/* (fsin and fcos take up to 2^63: brought near 0 first, for what is far) */
static long double near0(long double x)
{
	const long double pi2 = 6.283185307179586476925287L;

	__asm__("1: fprem1\n\tfnstsw %%ax\n\ttestb $4, %%ah\n\tjnz 1b"
		: "+t" (x) : "u" (pi2) : "ax", "cc");
	return x;
}

double sin(double x)
{
	long double v = near0(x);

	__asm__("fsin" : "+t" (v));
	return (double)v;
}

double cos(double x)
{
	long double v = near0(x);

	__asm__("fcos" : "+t" (v));
	return (double)v;
}

double tan(double x)
{
	return sin(x) / cos(x);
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
	return x < 0 ? -floor(-x + 0.5) : floor(x + 0.5);
}

double fmod(double x, double y)
{
	long double v = x;

	__asm__("1: fprem\n\tfnstsw %%ax\n\ttestb $4, %%ah\n\tjnz 1b"
		: "+t" (v) : "u" ((long double)y) : "ax", "cc");
	return (double)v;
}

/* x to the y, for a positive x (a number's exponent) */
double pow(double x, double y)
{
	long double l, i, r;

	if (y == 0)
		return 1;
	if (!(x > 0))
		return 0;
	__asm__("fyl2x" : "=t" (l) : "0" ((long double)x), "u" ((long double)y) : "st(1)");
	if (l > 16000)
		l = 16000;
	if (l < -16000)
		l = -16000;
	i = l;
	__asm__("frndint" : "+t" (i));
	r = l - i;
	__asm__("f2xm1" : "+t" (r));
	r += 1;
	__asm__("fscale" : "+t" (r) : "u" (i));
	return (double)r;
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
