/*
 * test_proxy - the proxy setting: what conn_set_proxy takes, and which
 * hosts no_proxy keeps direct. (The connections themselves:
 * tests/test_proxy.py.)
 */
#include <stdio.h>
#include <string.h>
#include "conn.h"

static int fails, runs;

static void is(int got, int want, const char *what)
{
	runs++;
	if (got != want) {
		fails++;
		printf("FAIL %s: want %d, got %d\n", what, want, got);
	}
}

/* want: the proxy's name, or NULL for direct */
static void via(const char *host, const char *want)
{
	const char *got = conn_proxy_for(host);

	runs++;
	if ((got == NULL) != (want == NULL) || (got && strcmp(got, want) != 0)) {
		fails++;
		printf("FAIL %s: want %s, got %s\n", host, want ? want : "direct",
			got ? got : "direct");
	}
}

int main(void)
{
	is(conn_set_proxy("gw.lan:3128", ""), 0, "host:port");
	via("example.com", "gw.lan:3128");
	via("localhost", "gw.lan:3128");
	is(conn_set_proxy("http://192.168.3.1:8080/", "localhost, 127.0.0.1 .lan"), 0,
		"http:// form");
	via("example.com", "192.168.3.1:8080");
	via("localhost", NULL);
	via("LOCALHOST", NULL);
	via("localhost.example.com", "192.168.3.1:8080");
	via("127.0.0.1", NULL);
	via("127.0.0.10", "192.168.3.1:8080");
	via("pi.lan", NULL);
	via("a.b.lan", NULL);
	via("xlan", "192.168.3.1:8080");
	via("lan.example.com", "192.168.3.1:8080");
	is(conn_set_proxy("gw:1", "example.com"), 0, "a bare domain");
	via("example.com", NULL);
	via("www.example.com", NULL);
	via("notexample.com", "gw:1");
	is(conn_set_proxy("gw:1", "*"), 0, "star");
	via("anything.test", NULL);
	is(conn_set_proxy("gw", ""), -1, "no port");
	is(conn_set_proxy("gw:", ""), -1, "empty port");
	is(conn_set_proxy("gw:abc", ""), -1, "bad port");
	is(conn_set_proxy("gw:70000", ""), -1, "port too big");
	is(conn_set_proxy("gw:0", ""), -1, "port 0");
	is(conn_set_proxy("https://gw:3128", ""), -1, "a proxy over TLS");
	is(conn_set_proxy("socks5://gw:1080", ""), -1, "SOCKS");
	is(conn_set_proxy("user:pw@gw:3128", ""), -1, "a password");
	is(conn_set_proxy(":3128", ""), -1, "no host");
	via("example.com", NULL);
	is(conn_set_proxy("", ""), 0, "off");
	via("example.com", NULL);
	is(conn_set_proxy(NULL, NULL), 0, "off (NULL)");
	via("example.com", NULL);
	printf("test_proxy: %d of %d checks failed\n", fails, runs);
	return fails != 0;
}
