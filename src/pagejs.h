/*
 * pagejs.h - a page's scripts in the browser: fetched (or from the cache) and
 * run in their order, a piece at a time from the main loop, as pagecss.h has it
 * for style sheets; then their events, timers and requests. The document and
 * the engine are js/page.h's; where the screen comes in, struct js_host is
 * manx.c's to fill.
 */
#ifndef MANX_PAGEJS_H
#define MANX_PAGEJS_H

#include "doc.h"
#include "url.h"
#include "page.h"

/* run pages' scripts (config javascript, default 0: off) */
extern int pagejs_on;
extern long pagejs_max_kb;		/* no script larger, nor all of a page's
					 * together ten times this */
extern long pagejs_run_ms;		/* a script's run, at most, in ms (javascript_ms) */

enum {
	PJS_IDLE,			/* nothing to do before pagejs_wait() ms */
	PJS_RAN,			/* something ran: look at pagejs_changed() */
	PJS_WORKED,			/* something else: call again */
	PJS_STOPPED			/* poll said stop; call again later */
};

/* A new page: d (its scripts flag set as it was read), its links relative to
 * base, from page_url. host: log, submit, title, ask, field, set_field, window,
 * box, scroll, focus, go; the rest is seen to here. */
void pagejs_begin(struct doc *d, const struct url *base, const char *page_url,
	const struct js_host *host);
void pagejs_end(void);

/* The next piece of work. pictures: they are all there (for the page's `load'). */
int pagejs_step(int pictures, int (*poll)(void *ctx, int shown), void *ctx);
/* How many ms until something is due; -1: nothing is. */
long pagejs_wait(void);

/* As js_page_event, js_page_changed... of the page there is (0 when none). */
int pagejs_event(nodeid id, const char *type, const char *arg);
int pagejs_listens(nodeid id);
int pagejs_changed(void);
void pagejs_synced(void);
/* what <canvas> id shows (js_page_canvas) */
const unsigned char *pagejs_canvas(nodeid id, int *w, int *h, unsigned long *version);
int pagejs_running(void);
/* are files of modules all it is waiting for? */
int pagejs_fetching(void);		/* has the page scripts? */

void pagejs_count(int *total, int *done);
void pagejs_cancel(void);		/* the user said stop: nothing more runs */

#endif /* MANX_PAGEJS_H */
