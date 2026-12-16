/*
 * sock.c - Winsock as BSD sockets (os/sock.h's sock_* calls): the same
 * calls, their errors in errno, descriptors as ints. A socket is a
 * SOCKET handle, which is small enough for an int in practice (the
 * kernel hands out handles well below 2^31). WSAStartup runs before the
 * first socket.
 */
#include <winsock2.h>
#include <ws2tcpip.h>
#include <errno.h>
#include "sock.h"

static int s_started;

void sock_start(void)
{
	WSADATA d;

	if (!s_started) {
		WSAStartup(MAKEWORD(2, 2), &d);
		s_started = 1;
	}
}

/* Winsock's last error as the nearest errno */
static void set_errno(void)
{
	switch (WSAGetLastError()) {
	case WSAEINTR: errno = EINTR; break;
	case WSAEWOULDBLOCK: errno = EAGAIN; break;
	case WSAEBADF: case WSAENOTSOCK: errno = EBADF; break;
	case WSAEMFILE: errno = EMFILE; break;
	case WSAEACCES: errno = EACCES; break;
	case WSAEINVAL: errno = EINVAL; break;
#ifdef EINPROGRESS
	case WSAEINPROGRESS: errno = EINPROGRESS; break;
#endif
#ifdef ECONNREFUSED
	case WSAECONNREFUSED: errno = ECONNREFUSED; break;
#endif
#ifdef ECONNRESET
	case WSAECONNRESET: errno = ECONNRESET; break;
#endif
#ifdef ETIMEDOUT
	case WSAETIMEDOUT: errno = ETIMEDOUT; break;
#endif
#ifdef ENETUNREACH
	case WSAENETUNREACH: errno = ENETUNREACH; break;
#endif
#ifdef EHOSTUNREACH
	case WSAEHOSTUNREACH: errno = EHOSTUNREACH; break;
#endif
	default: errno = EIO; break;
	}
}

int sock_socket(int domain, int type, int protocol)
{
	SOCKET s;

	sock_start();
	s = socket(domain, type, protocol);
	if (s == INVALID_SOCKET) {
		set_errno();
		return -1;
	}
	return (int)s;
}

int sock_connect(int fd, const struct sockaddr *sa, int len)
{
	if (connect((SOCKET)fd, sa, len) == SOCKET_ERROR) {
		set_errno();
		return -1;
	}
	return 0;
}

int sock_sendto(int fd, const void *buf, int n, int flags,
	const struct sockaddr *sa, int len)
{
	int r = sendto((SOCKET)fd, buf, n, flags, sa, len);

	if (r == SOCKET_ERROR) {
		set_errno();
		return -1;
	}
	return r;
}

int sock_recvfrom(int fd, void *buf, int n, int flags, struct sockaddr *sa,
	int *len)
{
	int r = recvfrom((SOCKET)fd, buf, n, flags, sa, len);

	if (r == SOCKET_ERROR) {
		set_errno();
		return -1;
	}
	return r;
}

int sock_read(int fd, void *buf, unsigned n)
{
	int r = recv((SOCKET)fd, buf, (int)n, 0);

	if (r == SOCKET_ERROR) {
		set_errno();
		return -1;
	}
	return r;
}

int sock_write(int fd, const void *buf, unsigned n)
{
	int r = send((SOCKET)fd, buf, (int)n, 0);

	if (r == SOCKET_ERROR) {
		set_errno();
		return -1;
	}
	return r;
}

int sock_close(int fd)
{
	if (closesocket((SOCKET)fd) == SOCKET_ERROR) {
		set_errno();
		return -1;
	}
	return 0;
}

int sock_poll(struct pollfd *p, unsigned long n, int timeout_ms)
{
	int r = WSAPoll(p, (ULONG)n, timeout_ms);

	if (r == SOCKET_ERROR) {
		set_errno();
		return -1;
	}
	return r;
}
