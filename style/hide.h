/*
 * hide.h - elements the browser doesn't show: cookie-consent bars and
 * advertising containers, named by CSS selector. Without scripts a
 * consent bar's buttons do nothing and an ad slot is an empty box with
 * a height, so both only take room.
 *
 * The rules are the built-in ones and ~/.manx/hide, a line each, in
 * EasyList's element-hiding syntax: "##selector" everywhere,
 * "example.com,~sub.example.com##selector" on those sites only (~: not
 * there), "example.com#@#selector" an exception that stops a rule
 * there ("#@#selector" alone stops one everywhere, a built-in too). A
 * line that is a bare selector counts as "##selector". ! starts a
 * comment (and [Adblock...] is a list's header). Selectors use what style/css.c matches: tags, ids,
 * classes, [attr], [attr=v], [attr~=v], descendants, > + ~; a rule with
 * a :pseudo-class or ^= *= $= |= is dropped. tools/mkhide.py makes a
 * file from EasyList Cookie or EasyList.
 *
 * The page gets them as one more sheet, last in the cascade, of
 * "selector{display:none!important}" rules (src/manx.c).
 */
#ifndef MANX_HIDE_H
#define MANX_HIDE_H

#include <stddef.h>

/* 0: nothing is hidden (the setting hide = off) */
extern int hide_enabled;

/* The built-in rules, and the file's (none is fine). Once. */
void hide_load(const char *path);

/* The sheet for a page on host (NULL or "": the rules for every site
 * only), xmalloc'd, *len its length; NULL when there is nothing to
 * hide. The caller frees it. */
char *hide_sheet(const char *host, size_t *len);

/* How many rules there are, exceptions included. */
int hide_count(void);

#endif /* MANX_HIDE_H */
