/* os_time.c - clock for TOS/x86: the system's 200 Hz counter. */
#include <osbind.h>
#include "os.h"

static long hz200(void) { return *(volatile long *)0x4BA; }

static unsigned long ticks(void)
{
	static unsigned long t0;
	unsigned long t = (unsigned long)Supexec(hz200);

	if (t0 == 0)
		t0 = t;
	return t - t0;
}

unsigned long os_usec(void) { return ticks() * 5000UL; }
unsigned long os_msec(void) { return ticks() * 5UL; }
