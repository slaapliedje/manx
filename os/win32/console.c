/*
 * console.c - a GUI program's console. xmanx.exe is built for the
 * windows subsystem (no console of its own), so what it prints (manx
 * --version, --update, its complaints) would go nowhere: started from a
 * console, it joins that one.
 */
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <stdio.h>
#include "os.h"

void os_console_attach(void)
{
	if (AttachConsole(ATTACH_PARENT_PROCESS)) {
		freopen("CONOUT$", "w", stdout);
		freopen("CONOUT$", "w", stderr);
		freopen("CONIN$", "r", stdin);
	}
}
