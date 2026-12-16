/* os_time.c - clock for Windows: the performance counter. */
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include "os.h"

static LARGE_INTEGER s_freq, s_t0;

static void now(long *sec, long *usec)
{
	LARGE_INTEGER t;

	if (s_freq.QuadPart == 0) {
		QueryPerformanceFrequency(&s_freq);
		QueryPerformanceCounter(&s_t0);
	}
	QueryPerformanceCounter(&t);
	t.QuadPart -= s_t0.QuadPart;
	*sec = (long)(t.QuadPart / s_freq.QuadPart);
	*usec = (long)((t.QuadPart % s_freq.QuadPart) * 1000000 / s_freq.QuadPart);
}

unsigned long os_usec(void)
{
	long s, us;

	now(&s, &us);
	return (unsigned long)s * 1000000UL + (unsigned long)us;
}

unsigned long os_msec(void)
{
	long s, us;

	now(&s, &us);
	return (unsigned long)s * 1000UL + (unsigned long)(us / 1000);
}
