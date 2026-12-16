/*
 * sock.h - BSD sockets and poll on every target.
 *
 * AMIX's headers define the socket structures and constants but declare
 * none of the functions (libsocket.a has them), so they are declared here.
 */
#ifndef MANX_SOCK_H
#define MANX_SOCK_H

#ifdef _WIN32
/*
 * Windows: Winsock. Its calls take and give SOCKET handles and report
 * errors through WSAGetLastError, and the C library's read, write and
 * close know nothing of sockets, so os/win32/sock.c wraps each call
 * (descriptors as ints, errors in errno) and the network code names the
 * wrappers, which are the plain calls everywhere else.
 */
#include <winsock2.h>
#include <ws2tcpip.h>
#include <errno.h>
void sock_start(void);		/* WSAStartup, once (before getaddrinfo) */
int sock_socket(int domain, int type, int protocol);
int sock_connect(int fd, const struct sockaddr *sa, int len);
int sock_sendto(int fd, const void *buf, int n, int flags,
	const struct sockaddr *sa, int len);
int sock_recvfrom(int fd, void *buf, int n, int flags, struct sockaddr *sa,
	int *len);
int sock_read(int fd, void *buf, unsigned n);
int sock_write(int fd, const void *buf, unsigned n);
int sock_close(int fd);
int sock_poll(struct pollfd *p, unsigned long n, int timeout_ms);
#else

#include <sys/types.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <poll.h>
#include <errno.h>

#define sock_socket	socket
#define sock_connect	connect
#define sock_sendto	sendto
#define sock_recvfrom	recvfrom
#define sock_read	read
#define sock_write	write
#define sock_close	close
#define sock_poll	poll

#ifdef MANX_SYSV4
int socket(int, int, int);
int connect(int, const struct sockaddr *, int);
int sendto(int, const void *, int, int, const struct sockaddr *, int);
int recvfrom(int, void *, int, int, struct sockaddr *, int *);
int setsockopt(int, int, int, const void *, int);
int shutdown(int, int);
int poll(struct pollfd *, unsigned long, int);
int close(int);
int read(int, void *, unsigned);
int write(int, const void *, unsigned);
#else
#include <unistd.h>
#endif
#endif /* _WIN32 */

/* SVR4 system calls interrupted by a signal can leak ERESTART (and AMIX
 * programs under ASV's amx module see it): treat it like EINTR */
#ifndef ERESTART
#define ERESTART	91
#endif
#define SOCK_RETRY(e)	((e) == EINTR || (e) == ERESTART || (e) == EAGAIN)

#endif /* MANX_SOCK_H */
