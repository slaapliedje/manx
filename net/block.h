/*
 * block.h - the hosts the browser won't connect to: advertising and
 * tracking servers. Each one a page names costs a connection, on a
 * 68030 a TLS session of 5-10 s, before it costs anything else; so
 * their requests are refused before DNS, pictures from them show
 * nothing (not even their alt text), their sheets are skipped, and a
 * page there shows about:blocked with a way to go anyway.
 *
 * The list is the built-in one (a few dozen of the commonest) and
 * ~/.manx/block: one host a line, or a hosts-file line ("0.0.0.0 host",
 * so a published list pastes in), # and ! comments. A host blocks its
 * subdomains too. Kept as sorted 32-bit hashes, four bytes an entry.
 */
#ifndef MANX_BLOCK_H
#define MANX_BLOCK_H

/* 0: nothing is blocked (the setting block = off) */
extern int block_enabled;

/* The built-in list, and the file's entries (none is fine). Once. */
void block_load(const char *path);

/* 1 when host (lower case) or a parent domain of it is listed and not
 * allowed for the run; counted. */
int block_host(const char *host);

/* Let this host through for the rest of the run (the user insisted). */
void block_allow(const char *host);

/* How many entries the list has. */
int block_count(void);

/* Requests refused since the count was last reset. */
unsigned block_hits(void);
void block_reset_hits(void);

#endif /* MANX_BLOCK_H */
