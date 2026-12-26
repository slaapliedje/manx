/*
 * os_files.c - the browser's data directory and whole-file helpers
 * (every target: plain stdio and POSIX calls SVR4 has too).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/types.h>
#include <sys/stat.h>
#include "os.h"

#ifdef MANX_SYSV4
int rename(const char *, const char *);
int unlink(const char *);
int chmod(const char *, mode_t);
pid_t fork(void);
int execlp(const char *, const char *, ...);
void _exit(int);
#else
#include <unistd.h>
#endif
#ifdef MANX_TOS
#include <osbind.h>
#endif
#if defined(__sgi)
#include <sys/systeminfo.h>
#elif defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <direct.h>
#define mkdir(p, m)	_mkdir(p)
#elif !defined(MANX_SYSV4) && !defined(MANX_HELIOS)
#include <sys/utsname.h>
#endif
#if !defined(_WIN32) && !defined(MANX_HELIOS)
#include <sys/wait.h>
#endif

const char *os_cpu(void)
{
#if defined(MANX_SYSV4) || defined(MANX_HELIOS)
	return "68030";			/* (what the build is for) */
#elif defined(__sgi)
	/* IRIX: "R10000 2.7", the chip and its revision */
	static char cpu[64];
	char b[64];

	if (cpu[0] == '\0') {
		if (sysinfo(_MIPS_SI_PROCESSORS, b, sizeof b) > 0) {
			b[strcspn(b, " ")] = '\0';
			snprintf(cpu, sizeof cpu, "MIPS %s", b);
		} else
			strcpy(cpu, "MIPS");
	}
	return cpu;
#elif defined(MANX_TOS)
#ifdef __x86_64__
	return "x86_64";
#else
	return "x86";
#endif
#elif defined(_WIN32)
	SYSTEM_INFO si;

	GetNativeSystemInfo(&si);
	switch (si.wProcessorArchitecture) {
	case PROCESSOR_ARCHITECTURE_AMD64: return "x86_64";
	case PROCESSOR_ARCHITECTURE_INTEL: return "x86";
	case 12: return "ARM64";	/* (PROCESSOR_ARCHITECTURE_ARM64) */
	}
	return "this computer's";
#else
	static struct utsname u;

	if (u.machine[0] == '\0' && uname(&u) < 0)
		return "this computer's";
	return u.machine;
#endif
}

const char *os_datadir(void)
{
	static char dir[512];
	static int done;
	const char *e;

	if (done)
		return dir[0] ? dir : NULL;
	done = 1;
	if ((e = getenv("MANX_HOME")) != NULL && *e && strlen(e) < sizeof dir)
		strcpy(dir, e);
#ifdef _WIN32
	/* Windows: %APPDATA%\Manx, where programs keep their own files */
	else if ((e = getenv("APPDATA")) != NULL && *e && strlen(e) + sizeof "/Manx" < sizeof dir)
		sprintf(dir, "%s/Manx", e);
	else if ((e = getenv("USERPROFILE")) != NULL && *e && strlen(e) + sizeof "/.manx" < sizeof dir)
		sprintf(dir, "%s/.manx", e);
#elif defined(MANX_TOS)
	else {
		/* TOS: the folder it was started from, when that has its
		 * fonts, else C:\MANX (one user, and HOME is seldom set) */
		char path[256], *q;
		struct stat st;

		path[0] = '\0';
		Dgetpath(path, 0);
		snprintf(dir, sizeof dir - 8, "%c:%s", (char)('A' + Dgetdrv()), path);
		for (q = dir; *q; q++)
			if (*q == '\\')
				*q = '/';
		if (q > dir && q[-1] == '/')
			*--q = '\0';
		strcpy(q, "/FONTS");
		if (stat(dir, &st) == 0 && S_ISDIR(st.st_mode))
			*q = '\0';
		else
			strcpy(dir, "C:/MANX");
	}
#else
	else if ((e = getenv("HOME")) != NULL && *e && strlen(e) + sizeof "/.manx" < sizeof dir)
#ifdef MANX_HELIOS
		sprintf(dir, "%s/manx", e);	/* (GEMDOS: no names starting '.') */
#else
		sprintf(dir, "%s/.manx", strcmp(e, "/") == 0 ? "" : e);
#endif
#endif
#ifndef MANX_TOS
	else
		return NULL;
#endif
#ifdef _WIN32
	{
		/* (forward slashes throughout: Windows takes them, and the
		 * code splits paths on them) */
		char *q;

		for (q = dir; *q; q++)
			if (*q == '\\')
				*q = '/';
	}
#endif
	mkdir(dir, 0700);		/* fails harmlessly if it exists */
	{
		struct stat st;

		if (stat(dir, &st) < 0 || !S_ISDIR(st.st_mode)) {
			dir[0] = '\0';
			return NULL;
		}
	}
	return dir;
}

char *os_datapath(char *buf, size_t n, const char *name)
{
	const char *d = os_datadir();

	if (d == NULL || strlen(d) + 1 + strlen(name) + 1 > n)
		return NULL;
	sprintf(buf, "%s/%s", d, name);
	return buf;
}

const char *os_downloads_dir(void)
{
	static char dir[512];
	static int done;
	struct stat st;
	const char *e;

	if (done)
		return dir[0] ? dir : NULL;
	done = 1;
	/* the user's Downloads, where there is one */
#ifdef _WIN32
	e = getenv("USERPROFILE");
#elif defined(MANX_HELIOS)
	e = NULL;
#else
	e = getenv("HOME");
#endif
	if (e && *e && strlen(e) + sizeof "/Downloads" < sizeof dir) {
		sprintf(dir, "%s/Downloads", e);
		if (stat(dir, &st) == 0 && S_ISDIR(st.st_mode))
			return dir;
	}
	/* else one of Manx's own */
	if (os_datapath(dir, sizeof dir, "downloads") == NULL) {
		dir[0] = '\0';
		return NULL;
	}
	mkdir(dir, 0755);
	if (stat(dir, &st) < 0 || !S_ISDIR(st.st_mode)) {
		dir[0] = '\0';
		return NULL;
	}
	return dir;
}

int os_spawn(const char *prog, const char *arg)
{
#ifdef _WIN32
	STARTUPINFOA si;
	PROCESS_INFORMATION pi;
	char cmd[1400];

	if (strlen(prog) + strlen(arg) + 8 > sizeof cmd || strchr(arg, '"'))
		return -1;
	strcpy(cmd, "\"");
	strcat(cmd, prog);
	strcat(cmd, "\" \"");
	strcat(cmd, arg);
	strcat(cmd, "\"");
	memset(&si, 0, sizeof si);
	si.cb = sizeof si;
	if (!CreateProcessA(NULL, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi))
		return -1;
	CloseHandle(pi.hThread);
	CloseHandle(pi.hProcess);
	return 0;
#elif defined(MANX_HELIOS)
	(void)prog;
	(void)arg;
	return -1;
#elif defined(MANX_TOS)
	/* TOS: no fork; Pexec 100 starts it beside this program */
	char tail[128];
	size_t n = strlen(arg);

	if (n > 124)
		return -1;
	tail[0] = (char)n;
	memcpy(tail + 1, arg, n + 1);
	return Pexec(100, prog, tail, 0L) < 0 ? -1 : 0;
#else
	pid_t pid = fork();
	int st;

	if (pid < 0)
		return -1;
	if (pid == 0) {
		/* a grandchild, so that no one has to wait for it */
		if (fork() == 0) {
			execlp(prog, prog, arg, (char *)0);
			_exit(127);
		}
		_exit(0);
	}
	while (waitpid(pid, &st, 0) < 0)
		;
	return 0;
#endif
}

int os_file_info(const char *path, long *size, long *mtime)
{
	struct stat st;

	if (stat(path, &st) < 0)
		return -1;
	if (size)
		*size = (long)st.st_size;
	if (mtime)
		*mtime = (long)st.st_mtime;
	return 0;
}

int os_write_file(const char *path, const void *data, size_t len, int mode)
{
	char tmp[600];
	FILE *f;
	int ok;

	if (strlen(path) + 5 > sizeof tmp)
		return -1;
#if defined(MANX_HELIOS) || defined(MANX_TOS)
	/* GEMDOS keeps 8.3 names, so "x.html.tmp" would be "x.htm" itself:
	 * the extension is replaced instead */
	{
		const char *slash = strrchr(path, '/'), *dot = strrchr(path, '.');

		if (dot == NULL || (slash != NULL && dot < slash))
			dot = path + strlen(path);
		sprintf(tmp, "%.*s.tmp", (int)(dot - path), path);
	}
#else
	sprintf(tmp, "%s.tmp", path);
#endif
	f = fopen(tmp, "wb");
	if (f == NULL)
		return -1;
	chmod(tmp, (mode_t)mode);
	ok = fwrite(data, 1, len, f) == len;
	ok = (fclose(f) == 0) && ok;
#if defined(MANX_HELIOS) || defined(_WIN32) || defined(MANX_TOS)
	if (ok)
		unlink(path);	/* (GEMDOS's and Windows' rename won't replace a file) */
#endif
	if (!ok || rename(tmp, path) < 0) {
		unlink(tmp);
		return -1;
	}
	return 0;
}

unsigned char *os_read_file(const char *path, size_t *len)
{
	FILE *f = fopen(path, "rb");
	unsigned char *buf;
	long size;

	if (f == NULL)
		return NULL;
	if (os_file_info(path, &size, NULL) < 0 || size < 0) {
		fclose(f);
		return NULL;
	}
	buf = xmalloc((size_t)size + 1);
	if (buf == NULL || fread(buf, 1, (size_t)size, f) != (size_t)size) {
		xfree(buf);
		fclose(f);
		return NULL;
	}
	fclose(f);
	buf[size] = '\0';
	*len = (size_t)size;
	return buf;
}

void os_x509_now(unsigned long *days, unsigned long *seconds)
{
	unsigned long t = (unsigned long)time(NULL);

	/* 719528 days from 1 January 0 to 1 January 1970 */
	*days = t / 86400UL + 719528UL;
	*seconds = t % 86400UL;
}
