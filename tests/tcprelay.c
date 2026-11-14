/*
 * tcprelay.c - a port of this machine relayed to a port of another, for
 * testing mail on a machine that can't run tests/mailserver.py (the TT:
 * no Python): the mail code talks without TLS only to 127.0.0.1, so the
 * fake server on the development machine is relayed to there.
 *
 *   tcprelay LPORT A.B.C.D RPORT [LADDR]
 *
 * Listens on 127.0.0.1:LPORT (or LADDR's: where "localhost" is the
 * machine's own address and there is no loopback, as on some Atari System
 * V setups); each connection (one at a time) is carried to A.B.C.D:RPORT
 * until either end closes. For tests only: what crosses the network is as
 * the client sent it.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "sock.h"

#ifdef MANX_SYSV4
int bind(int, const struct sockaddr *, int);
int listen(int, int);
int accept(int, struct sockaddr *, int *);
#endif

static void address(struct sockaddr_in *sa, const char *ip, int port)
{
	unsigned a = 127, b = 0, c = 0, d = 1;

	if (ip)
		sscanf(ip, "%u.%u.%u.%u", &a, &b, &c, &d);
	memset(sa, 0, sizeof *sa);
	sa->sin_family = AF_INET;
	sa->sin_port = htons((unsigned short)port);
	sa->sin_addr.s_addr = htonl((unsigned long)a << 24 | b << 16 | c << 8 | d);
}

/* everything of buf to fd: 0, or -1 */
static int put(int fd, const char *buf, int n)
{
	while (n > 0) {
		int k = write(fd, buf, (unsigned)n);

		if (k < 0 && SOCK_RETRY(errno))
			continue;
		if (k <= 0)
			return -1;
		buf += k;
		n -= k;
	}
	return 0;
}

int main(int argc, char **argv)
{
	struct sockaddr_in here, there;
	int ls, on = 1;

	if (argc != 4 && argc != 5) {
		fprintf(stderr, "usage: tcprelay LPORT A.B.C.D RPORT [LADDR]\n");
		return 2;
	}
	address(&here, argc == 5 ? argv[4] : NULL, atoi(argv[1]));
	address(&there, argv[2], atoi(argv[3]));
	if ((ls = socket(AF_INET, SOCK_STREAM, 0)) < 0
		|| setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on) < 0
		|| bind(ls, (struct sockaddr *)&here, sizeof here) < 0 || listen(ls, 4) < 0) {
		perror("tcprelay");
		return 1;
	}
	for (;;) {
		struct pollfd p[2];
		static char buf[4096];
		int c, r, i, open = 1;

		if ((c = accept(ls, NULL, NULL)) < 0) {
			if (SOCK_RETRY(errno))
				continue;
			perror("tcprelay: accept");
			return 1;
		}
		if ((r = socket(AF_INET, SOCK_STREAM, 0)) < 0
			|| connect(r, (struct sockaddr *)&there, sizeof there) < 0) {
			perror("tcprelay: connect");
			close(c);
			if (r >= 0)
				close(r);
			continue;
		}
		p[0].fd = c;
		p[1].fd = r;
		while (open) {
			p[0].events = p[1].events = POLLIN;
			p[0].revents = p[1].revents = 0;
			if (poll(p, 2, -1) < 0) {
				if (SOCK_RETRY(errno))
					continue;
				break;
			}
			for (i = 0; i < 2 && open; i++)
				if (p[i].revents) {
					int n = read(p[i].fd, buf, sizeof buf);

					if (n < 0 && SOCK_RETRY(errno))
						continue;
					if (n <= 0 || put(p[1 - i].fd, buf, n) < 0)
						open = 0;
				}
		}
		close(c);
		close(r);
	}
}
