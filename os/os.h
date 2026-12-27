/*
 * os.h - what the browser needs from the operating system, with one
 * implementation per target (os/host, os/sysv4).
 */
#ifndef MANX_OS_H
#define MANX_OS_H

#include <stddef.h>

#ifdef MANX_HELIOS
/* Helios's C library has no snprintf: os/sysv4/snprintf.c supplies it */
#include <stdarg.h>
int snprintf(char *buf, size_t n, const char *fmt, ...);
int vsnprintf(char *buf, size_t n, const char *fmt, va_list ap);
/* keys from Helios's console, waiting at most ms (os/helios/conin.c) */
int os_con_read(char *buf, int n, int ms);
#endif

/* Monotonic-enough wall clock in microseconds since the first call.
 * 32 bits of microseconds wrap after 71 minutes: callers take
 * differences of nearby readings only. */
unsigned long os_usec(void);

/* Milliseconds since the first call (wraps after 49 days). */
unsigned long os_msec(void);

/* The processor this runs on, for the start page: "68030", "MIPS R10000",
 * "x86_64" (os/os_files.c). */
const char *os_cpu(void);

/* --- files (os/os_files.c, all targets) --- */

/* The browser's own directory: $MANX_HOME, else $HOME/.manx (created, mode
 * 700). NULL when neither can be used. */
const char *os_datadir(void);

/* datadir/name into buf; NULL when it doesn't fit or there is no
 * datadir. */
char *os_datapath(char *buf, size_t n, const char *name);

/* Size and modification time of a file: 0, or -1 if it can't be read. */
/* where downloads go: the user's Downloads directory when there is one,
 * else one of Manx's own (made); NULL: none */
const char *os_downloads_dir(void);

/* run prog with one argument, apart from this program (not waited for):
 * 0, or -1 where it can't (Helios) or fails to start */
int os_spawn(const char *prog, const char *arg);

int os_file_info(const char *path, long *size, long *mtime);

/* Write a whole file safely: to path.tmp, then renamed over path.
 * mode as for chmod. 0 or -1. */
int os_write_file(const char *path, const void *data, size_t len, int mode);

/* Read a whole file into a malloc'd buffer (xmalloc); NULL on error. */
unsigned char *os_read_file(const char *path, size_t *len);

/* Days since 1 January of year 0 (proleptic Gregorian) and seconds of
 * the day, now (UTC): BearSSL's X.509 time scale. */
void os_x509_now(unsigned long *days, unsigned long *seconds);

#ifdef _WIN32
/* The roots Windows trusts (its ROOT store), as a PEM bundle roots.pem in
 * the browser's directory (os/win32/roots.c): its path, or NULL. */
const char *os_root_bundle(void);
/* Windows only: does the system trust this chain (n DER certificates, the server's
 * first) for web servers? 1, and the root it ends at (xmalloc'd). It has few roots at
 * hand and fetches others when asked like this. The server's name isn't looked at. */
int os_chain_root(const unsigned char *const *der, const size_t *len, int n,
	unsigned char **root, size_t *root_len);
/* A GUI program started from a console prints to that console
 * (os/win32/console.c); call first thing. */
void os_console_attach(void);
#endif
/* --- memory (os/mem.c, all targets) --- */

/* malloc/realloc/free with a global cap (mem_set_cap) and statistics:
 * a request that would pass the cap fails (returns NULL). */
void *xmalloc(size_t n);
void *xrealloc(void *p, size_t n);
void xfree(void *p);
char *xstrdup(const char *s);
void mem_set_cap(size_t bytes);		/* 0: no cap */
size_t mem_in_use(void);
size_t mem_peak(void);
size_t mem_size(const void *p);		/* how much p was asked for */

#endif /* MANX_OS_H */
