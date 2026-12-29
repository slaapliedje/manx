/*
 * page.h - a page's scripts: the document as they see it (js/dom.js, on the
 * functions of js/page.c), their events and timers. No screen and no network
 * here: what they ask of the browser goes through struct js_host.
 */
#ifndef MANX_JS_PAGE_H
#define MANX_JS_PAGE_H

#include <stddef.h>
#include "doc.h"

struct js_page;

/* The browser's side. ctx first; any may be NULL. Strings are the caller's
 * unless said otherwise. */
struct js_host {
	void *ctx;
	void (*log)(void *ctx, const char *line);	/* console, errors */
	void (*go)(void *ctx, const char *url, int replace);	/* location = */
	void (*submit)(void *ctx, nodeid form);
	void (*title)(void *ctx, const char *title);
	/* alert ('a': says it), confirm ('c': 1 yes), prompt ('p': 1, the answer
	 * in buf, which holds what is suggested) */
	int (*ask)(void *ctx, int kind, const char *text, char *buf, size_t n);
	/* document.cookie: all of them, or set one */
	void (*cookies)(void *ctx, char *buf, size_t n);
	void (*cookie)(void *ctx, const char *set);
	/* a field's value ('v'), or tick ('c': "1", ""; a list's: the number of the
	 * option chosen): get: NULL if it isn't a field with one (a tick box's
	 * value is its attribute's) */
	const char *(*field)(void *ctx, nodeid id, int what);
	void (*set_field)(void *ctx, nodeid id, int what, const char *value);
	/* the window, in the page's units; where node id is in it (x, y, w, h), 0
	 * if it isn't shown */
	void (*window)(void *ctx, int *w, int *h, long *top);
	int (*box)(void *ctx, nodeid id, long *box);
	void (*scroll)(void *ctx, long y);
	void (*focus)(void *ctx, nodeid id);
	/* a request: 0 it is being seen to (js_page_answer tells how it ended) */
	int (*request)(void *ctx, int id, const char *method, const char *url,
		const char *headers, const char *body, size_t len);
	void (*random)(void *ctx, unsigned char *b, size_t n);
	/* a WebSocket (id) to url with subprotocols (comma-separated, ""): 0 it is
	 * being opened (js_page_ws_opened/closed tell); send on it; say close
	 * (code 0: none) */
	int (*ws_open)(void *ctx, int id, const char *url, const char *protocols);
	int (*ws_send)(void *ctx, int id, int binary, const void *data, size_t n);
	void (*ws_close)(void *ctx, int id, int code, const char *reason);
	/* A script read before, as the engine keeps it: got (xmalloc'd, its length to
	 * *n, or NULL) and put by a key of its URL (url) and its text. What is got is
	 * believed: it must come from nowhere but put. */
	unsigned char *(*code_get)(void *ctx, const char *key, size_t *n);
	void (*code_put)(void *ctx, const char *key, const char *url, const unsigned char *b,
		size_t n);
	/* asked now and then while a script runs: nonzero to stop it */
	int (*stop)(void *ctx);
	unsigned long run_ms;		/* no script runs longer than this at once
					 * (0: as long as it likes) */
	/* for a <canvas> (either may be NULL): a TrueType font's file (style: 1 bold,
	 * 2 italic, 4 fixed-pitch); the pixels of picture id, R, G, B, A (xmalloc'd),
	 * NULL if it isn't there */
	const unsigned char *(*font)(void *ctx, int style);
	unsigned char *(*pixels)(void *ctx, nodeid id, int *w, int *h);
};

/* d's scripts, the page at url. NULL: no memory. */
struct js_page *js_page_open(struct doc *d, const char *url, const struct js_host *h);
void js_page_close(struct js_page *p);

/* The next script to run, in the page's order: its node, 0 when there is none
 * (scripts put in since count too). *src: where it is, or NULL: its text. */
nodeid js_page_next(struct js_page *p, const char **src);
/* Run it: its text, or what came from src (NULL: it didn't). */
void js_page_run(struct js_page *p, nodeid script, const char *text, size_t n);
/* Modules (<script type=module>, import()): the next file one needs, or NULL. It
 * is given with js_page_module (text NULL: it didn't come), and then what it
 * needs may be wanted; when nothing is, js_page_modules runs those that wait: 0
 * there were none. */
const char *js_page_wants(const struct js_page *p);

/* A data: URL's body (a script's text), xmalloc'd into *out (*n bytes, and a
 * NUL after): 0; -1 when it is no data: URL, or too long (max bytes). */
int js_data_url(const char *url, size_t max, char **out, size_t *n);
void js_page_module(struct js_page *p, const char *url, const char *text, size_t n);
int js_page_modules(struct js_page *p);
/* the document as the scripts left it, as HTML, into the file at path: 0 (a
 * developer's look: MANX_JSDUMP) */
int js_page_html(struct js_page *p, const char *path);
int js_page_busy(const struct js_page *p);	/* is there any of that to do? */
int js_page_waiting(const struct js_page *p);	/* how many files are wanted */
/* No more: DOMContentLoaded; when pictures and all are there, load. */
void js_page_ready(struct js_page *p);
void js_page_loaded(struct js_page *p);

/* An event at node id: 1 when a script says the browser isn't to do what it
 * does. arg: a key's name for keydown..., else NULL. */
int js_page_event(struct js_page *p, nodeid id, const char *type, const char *arg);
/* A scripts-only link or button: is anything listening for clicks there? */
int js_page_listens(const struct js_page *p, nodeid id);

/* Run what is due: how many ms until more is, -1: nothing planned. */
long js_page_timers(struct js_page *p);

/* The browser has taken in what changed (its fields are the page's again). */
void js_page_synced(struct js_page *p);

/* WebSocket id: it is open (with the subprotocol the server chose, ""); a
 * message came; it is closed (code 1006: it broke, or never opened). */
void js_page_ws_opened(struct js_page *p, int id, const char *protocol);
void js_page_ws_message(struct js_page *p, int id, int binary, const unsigned char *data,
	size_t n);
void js_page_ws_closed(struct js_page *p, int id, int code, const char *reason);

/* Request id's answer. status 0: it failed. */
void js_page_answer(struct js_page *p, int id, int status, const char *url,
	const char *headers, const char *body, size_t len);

/* Has a script changed the page since last asked? JS_TEXT: what it shows;
 * JS_NODES: elements, too (fields, pictures, scripts may be new); JS_CLASS: a
 * class or id the style sheets didn't know the page has. */
enum { JS_TEXT = 1, JS_NODES = 2, JS_CLASS = 4, JS_DRAWN = 8 };
/* (JS_DRAWN: a <canvas> was drawn on.) What canvas id shows: its pixels (R, G, B, A),
 * NULL if it is none that was used; *version changes with it. */
const unsigned char *js_page_canvas(const struct js_page *p, nodeid id, int *w, int *h,
	unsigned long *version);
int js_page_changed(struct js_page *p);
/* has a script changed the page since js_page_changed was last asked? (not cleared) */
int js_page_dirty(const struct js_page *p);

#endif /* MANX_JS_PAGE_H */
