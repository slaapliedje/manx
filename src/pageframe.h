/*
 * pageframe.h - the page's <iframe>s (html/frame.h): each one the layout
 * shows (with a source, not hidden by the sheets) has its document
 * fetched after the style sheets, one at a time between keys, through
 * the disk cache, and put in the page under it, after which the page is
 * laid out again. An inline one (srcdoc=) is put in without a fetch.
 * Frames in frames too, a few deep; a frame's scripts are not run.
 */
#ifndef MANX_PAGEFRAME_H
#define MANX_PAGEFRAME_H

#include "doc.h"
#include "url.h"
#include "layout.h"

/* what pfrm_step did */
#define PFRM_IDLE	0		/* nothing (left) to fetch */
#define PFRM_WORKED	1		/* fetched one (or failed to): more may follow */
#define PFRM_READ	2		/* a document is in the page: lay it out again */
#define PFRM_STOPPED	3		/* poll said stop */

/* the frames setting (1: fetch them; 0: their sources as links) */
extern int pfrm_enabled;

/* A new page: d, its frames' sources relative to base, from page_url
 * (the Referer). */
void pfrm_begin(struct doc *d, const struct url *base, const char *page_url);

/* No page any more. */
void pfrm_end(void);

/* The page is laid out (again): the frames it shows now are noted. 1
 * when there are new ones to put in (pfrm_step). */
int pfrm_sync(const struct page *p);

/* The next frame's document. poll(ctx, 0) is called meanwhile: 0 to go
 * on, -1 to stop. */
int pfrm_step(int (*poll)(void *ctx, int shown), void *ctx);

/* the <iframe> whose document pfrm_step last put in (PFRM_READ) */
nodeid pfrm_last(void);

/* how many frames the page shows, how many are in (or given up) */
void pfrm_count(int *total, int *done);

/* how much of the one being fetched is in */
unsigned long pfrm_fetching(void);

/* Fetch no more of them (the user said stop). */
void pfrm_cancel(void);

#endif /* MANX_PAGEFRAME_H */
