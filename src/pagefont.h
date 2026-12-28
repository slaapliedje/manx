/*
 * pagefont.h - the page's web fonts (@font-face): fetched after its style
 * sheets, one at a time between keys, through the disk cache; a WOFF
 * unpacked; handed to the screen, after which the page is laid out
 * again. Only on screens that draw TrueType (scr_webfonts).
 */
#ifndef MANX_PAGEFONT_H
#define MANX_PAGEFONT_H

#include "doc.h"
#include "url.h"

/* what pfont_step did */
#define PFONT_IDLE	0		/* nothing (left) to fetch */
#define PFONT_WORKED	1		/* fetched one (or failed to): more may follow */
#define PFONT_READ	2		/* a font is in use now: lay the page out again */
#define PFONT_STOPPED	3		/* poll said stop */

/* the webfonts setting (1: fetch them) */
extern int pfont_enabled;

/* A new page: d, its sheets' faces relative to base (or the sheet's own
 * URL), from page_url (the Referer). The last page's fonts go. */
void pfont_begin(const struct doc *d, const struct url *base, const char *page_url);

/* No page any more: its fonts go. */
void pfont_end(void);

/* The next face the sheets ask for. poll(ctx, 0) is called meanwhile: 0
 * to go on, -1 to stop. */
int pfont_step(int (*poll)(void *ctx, int shown), void *ctx);

/* Fetch no more of them (the user said stop). */
void pfont_cancel(void);

#endif /* MANX_PAGEFONT_H */
