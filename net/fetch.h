/*
 * fetch.h - get a document by URL: http, https, gopher, file.
 */
#ifndef MANX_FETCH_H
#define MANX_FETCH_H

#include <stddef.h>
#include "url.h"
#include "certinfo.h"

#define FETCH_MAX_REDIRECTS	10

/* what the fetch delivers, as it goes */
struct fetch_cb {
	void *ctx;
	/* progress, for a status line ("Connecting to ...", "Verifying ..."):
	 * may be NULL */
	void (*status)(void *ctx, const char *msg);
	/* the final response's head is known: may be NULL */
	void (*head)(void *ctx, int status, const char *content_type,
		const char *charset, const char *url);
	/* body bytes of the final response; return -1 to stop */
	int (*body)(void *ctx, const unsigned char *data, size_t len);
	/* each response header of the final response: may be NULL */
	void (*header)(void *ctx, const char *name, const char *value);
	/* forget what was delivered: the fetch is starting over (a broken
	 * transfer retried). May be NULL: then no retry after body bytes. */
	void (*reset)(void *ctx);
};

struct fetch_result {
	int status;			/* HTTP status; 200 for gopher/file */
	char url[URL_MAX];		/* the final URL, after redirects */
	char content_type[128];
	char charset[32];
	long body_bytes;		/* as delivered (decoded) */
	long wire_bytes;		/* as sent (compressed, if it was) */
	int redirects;
	int blocked;			/* refused: the host is on the block list
					   (error names it); nothing was sent */
	/* for the curious (ufetch -v): of the last connection */
	int tls, tls_resumed, tls_leaf_memo, tls_learned, tls_profile, reused,
		reconnected;
	unsigned tls_suite;
	unsigned long t_dns, t_connect, t_handshake, t_verify, t_first, t_body;
	struct chain_info chain;	/* its certificates (certinfo.h) */
	char error[200];		/* set when fetch fails */
};

/*
 * Send credential-free requests before TLS validation finishes (default
 * 1; see conn_open). With 0 every request waits for validation, which on
 * a 68030 makes many servers give up first.
 */
extern int fetch_early_requests;

/* Tracking parameters (url.h) taken out of the URLs redirects lead to
 * (the browser takes them out of the ones it follows and copies). */
extern int fetch_strip_tracking;

/* Keep connections for reuse (default 1). */
extern int fetch_keep_alive;

/* The User-Agent sent: NULL for Manx/VERSION (PLATFORM). A site's own
 * from the sites file comes first either way. */
extern const char *fetch_agent;
/* the User-Agent a request to host carries: the site's own, the setting, Manx's */
const char *fetch_user_agent(const char *host);

/*
 * HTTP Basic authentication. A name and password for the pages under
 * url's directory on its host (what a 401 there asked for, RFC 7617's
 * protection space, as browsers take it): sent with every request that
 * falls under it, after the certificate check. host_pattern instead
 * (sites.h's HOST or .DOMAIN) covers all of a host or domain's pages.
 * Kept for the run only. fetch_auth_forget drops url's (a wrong one).
 */
void fetch_auth_set(const char *url, const char *user, const char *pass);
void fetch_auth_set_host(const char *host_pattern, const char *user,
	const char *pass);
void fetch_auth_forget(const char *url);

/* 0, or -1 with res->error set. method: "GET" or "HEAD". */
int fetch(const char *url, const char *method, const struct fetch_cb *cb,
	struct fetch_result *res);

/* more for a request: a body (a POST), where it came from */
struct fetch_opts {
	const char *body;		/* NULL: none */
	size_t body_len;
	const char *body_type;		/* its Content-Type */
	const char *referer;		/* sent only to the same origin */
	const char *extra;		/* more header lines ("X: y\r\n"...) */
	int no_cookies;			/* none sent (a script's, to another site),
					 * nor names and passwords */
	int secret;			/* what is in it may be: only sent after the
					 * certificate check */
	const char *page_host;		/* a page's picture or sheet: the page's
					   host, so that cookies stay on the
					   page's own site (NULL: this is the page) */
};

/* fetch with opts (may be NULL). A body is never sent before the
 * server's certificate is checked; nor are cookies. After a POST, a 301,
 * 302 or 303 is followed with a GET (as browsers do), a 307/308 with
 * the POST again. */
int fetch_ex(const char *url, const char *method, const struct fetch_opts *opts,
	const struct fetch_cb *cb, struct fetch_result *res);

#endif /* MANX_FETCH_H */
