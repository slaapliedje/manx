/*
 * test_block - the block list: the built-in hosts, a file's lines
 * (hosts-file lines too), parent domains, the local names left out,
 * allowing a host, the count; and url_same_site.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "os.h"
#include "url.h"
#include "block.h"

static int fails, runs;

static void is(int got, int want, const char *what)
{
	runs++;
	if (got != want) {
		fails++;
		printf("FAIL %s: want %d, got %d\n", what, want, got);
	}
}

int main(void)
{
	char path[64];
	FILE *f;

	sprintf(path, "/tmp/ubblock.%d", (int)getpid());
	f = fopen(path, "w");
	fputs("# a comment\n! another\n\nads.example.com\n"
		"0.0.0.0 tracker.example.org # inline\n"
		"127.0.0.1 localhost\n::1 localhost\n0.0.0.0 0.0.0.0\n"
		"255.255.255.255 broadcasthost\nfe80::1%lo0 localhost\n"
		"UPPER.Example.NET.\n192.168.1.1\nlocalhost.localdomain\n"
		"   indented.example.com   \nads.example.com\n"
		"0.0.0.0 pixel.example.org www.pixel.example.org\n", f);
	fclose(f);
	block_load(path);
	remove(path);

	is(block_count() > 60, 1, "the built-in list is in");
	is(block_host("doubleclick.net"), 1, "a built-in host");
	is(block_host("ad.doubleclick.net"), 1, "its subdomain");
	is(block_host("example.com"), 0, "a host not listed");
	is(block_host("ads.example.com"), 1, "the file's host");
	is(block_host("x.ads.example.com"), 1, "the file's host's subdomain");
	is(block_host("notads.example.com"), 0, "a sibling");
	is(block_host("tracker.example.org"), 1, "a hosts-file line");
	is(block_host("www.tracker.example.org."), 1, "a trailing dot");
	is(block_host("upper.example.net"), 1, "case, and a dot in the file");
	is(block_host("indented.example.com"), 1, "an indented line");
	is(block_host("pixel.example.org"), 1, "a hosts-file line with aliases");
	is(block_host("localhost"), 0, "localhost, never");
	is(block_host("broadcasthost"), 0, "broadcasthost, never");
	is(block_host("localhost.localdomain"), 0, "localhost.localdomain, never");
	is(block_host("com"), 0, "a top-level domain alone");
	is(block_host("0.0.0.0"), 0, "an address");
	is(block_host("192.168.1.1"), 0, "an address in the file is not an entry");
	is(block_host(""), 0, "no host");
	is((int)block_hits(), 9, "the refusals are counted");
	block_reset_hits();
	is((int)block_hits(), 0, "and reset");
	block_allow("ad.doubleclick.net");
	is(block_host("ad.doubleclick.net"), 0, "an allowed host");
	is(block_host("doubleclick.net"), 1, "only that host");
	is(block_host("www.ad.doubleclick.net"), 1, "not its subdomains");
	block_enabled = 0;
	is(block_host("doubleclick.net"), 0, "block = off");
	block_enabled = 1;
	is((int)block_hits(), 2, "allowed and off aren't counted");

	is(url_same_site("www.example.com", "example.com"), 1, "www is the site");
	is(url_same_site("img.cdn.example.com", "example.com"), 1, "deeper too");
	is(url_same_site("example.com", "example.org"), 0, "another domain");
	is(url_same_site("example.com", "notexample.com"), 0, "a longer name");
	is(url_same_site("www.bbc.co.uk", "news.bbc.co.uk"), 1, "co.uk: three labels");
	is(url_same_site("bbc.co.uk", "itv.co.uk"), 0, "co.uk: another site");
	is(url_same_site("www.example.com.au", "example.com.au"), 1, "com.au");
	is(url_same_site("127.0.0.1", "127.0.0.1"), 1, "the same address");
	is(url_same_site("127.0.0.1", "localhost"), 0, "an address and a name");
	is(url_same_site("localhost", "localhost"), 1, "the same single label");
	is(url_same_site("a.github.io", "b.github.io"), 1, "(the guess: one site)");
	is(url_same_site("example.com.", "www.example.com"), 1, "a trailing dot");
	printf("block: %d/%d passed\n", runs - fails, runs);
	return fails != 0;
}
