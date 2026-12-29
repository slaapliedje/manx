/*
 * frame.h - an <iframe>'s document in the page. It is parsed into a
 * shadow root of its own under the <iframe> (TAG_SHADOW, NF_SHADOW and
 * NF_FRAME; the <iframe> NF_HOST), which the layout shows in the
 * <iframe>'s box (the flat tree, doc.h) and whose style sheets hold in
 * it alone (css_scope): the page's don't reach in, nor do the page's
 * scripts see in (js/page.c), and its own scripts are not run
 * (js_page_next). Its links, pictures and forms are made absolute as it
 * comes, so that they are the page's from then on; its <title> isn't the
 * page's (doc_title). Who fetches them: src/pageframe.c.
 */
#ifndef MANX_FRAME_H
#define MANX_FRAME_H

#include <stddef.h>
#include "doc.h"

/*
 * The n bytes of url's document (http_charset: the Content-Type's, or
 * NULL; plain: text/plain) as host's document: the shadow root made, or
 * 0 (host has one already, or the document is full). url may be NULL
 * (then nothing in it is made absolute).
 */
nodeid frame_graft(struct doc *d, nodeid host, const char *url,
	const char *http_charset, int plain, const unsigned char *b, size_t n);

/* a picture as host's document: <img src=url> in the shadow root */
nodeid frame_graft_image(struct doc *d, nodeid host, const char *url);

#endif /* MANX_FRAME_H */
