/*
 * frame.c - see frame.h.
 */
#include <stdio.h>
#include <string.h>
#include "os.h"
#include "tags.h"
#include "load.h"
#include "url.h"
#include "frame.h"

/* the shadow root, first among host's children, flagged */
static nodeid make_root(struct doc *d, nodeid host, const char *url)
{
	nodeid root;

	if (host <= 1 || host >= d->nnodes || d->nodes[host].type != NODE_ELEM
		|| doc_shadow(d, host))
		return 0;
	if ((root = doc_add_elem(d, host, TAG_SHADOW)) == 0)
		return 0;
	if (url && *url)
		doc_attr_add(d, ATTR_SRC, url);
	doc_attr_end(d);
	d->nodes[root].flags |= NF_SHADOW | NF_FRAME;
	d->nodes[host].flags |= NF_HOST;
	if (d->nodes[host].first != root)
		doc_move_before(d, root, d->nodes[host].first);
	return root;
}

/* the attributes that hold URLs (a form's action: "" is the document's own) */
static const struct {
	int attr;
	const char *name;
} urls[] = {
	{ ATTR_HREF, "href" }, { ATTR_SRC, "src" }, { ATTR_ACTION, "action" },
	{ ATTR_DATA_SRC, "data-src" }, { ATTR_BACKGROUND, "background" },
	{ ATTR_DATA, "data" },
};

/* is v a URL to leave as it is? */
static int leave_alone(int attr, const char *v)
{
	if (*v == '\0')
		return attr != ATTR_ACTION;
	if (attr == ATTR_HREF && *v == '#')
		return 1;		/* (an anchor in the page) */
	return strncmp(v, "javascript:", 11) == 0 || strncmp(v, "data:", 5) == 0
		|| strncmp(v, "blob:", 5) == 0 || strncmp(v, "about:", 6) == 0
		|| strncmp(v, "mailto:", 7) == 0;
}

/* every URL under root absolute against base (a form's empty action:
 * the document's own URL, own) */
static void absolute(struct doc *d, nodeid root, const struct url *base,
	const struct url *own, struct url *u, char *buf)
{
	nodeid k = d->nodes[root].first;
	size_t i;

	while (k) {
		if (d->nodes[k].type == NODE_ELEM && d->nodes[k].data)
			for (i = 0; i < sizeof urls / sizeof urls[0]; i++) {
				const char *v = doc_attr(d, k, urls[i].attr);

				if (v == NULL || leave_alone(urls[i].attr, v)
					|| url_resolve(*v ? base : own, v, u) != URL_OK
					|| url_format(u, buf, URL_MAX, 1) != URL_OK
					|| strcmp(buf, v) == 0)
					continue;
				doc_set(d, k, urls[i].name, buf);
			}
		if (d->nodes[k].first) {
			k = d->nodes[k].first;
			continue;
		}
		while (k != root && d->nodes[k].next == 0)
			k = d->nodes[k].parent;
		k = k == root ? 0 : d->nodes[k].next;
	}
}

nodeid frame_graft(struct doc *d, nodeid host, const char *url,
	const char *http_charset, int plain, const unsigned char *b, size_t n)
{
	struct html_load *l = xmalloc(sizeof *l);
	struct url *base = xmalloc(sizeof *base), *own = xmalloc(sizeof *own);
	struct url *u = xmalloc(sizeof *u);
	char *buf = xmalloc(URL_MAX);
	nodeid root = 0;

	if (l && base && own && u && buf && (root = make_root(d, host, url)) != 0) {
		html_load_begin_in(l, d, root, http_charset, plain);
		html_load_feed(l, b, n);
		html_load_end(l);
		if (url && url_parse(url, own) == URL_OK) {
			/* (its links are relative to its <base href>, else to it) */
			*base = *own;
			if (l->tree.base_href[0]
				&& url_resolve(own, l->tree.base_href, u) == URL_OK)
				*base = *u;
			absolute(d, root, base, own, u, buf);
		}
	}
	xfree(buf);
	xfree(u);
	xfree(own);
	xfree(base);
	xfree(l);
	return root;
}

nodeid frame_graft_image(struct doc *d, nodeid host, const char *url)
{
	nodeid root = make_root(d, host, url);

	if (root && doc_add_elem(d, root, TAG_IMG)) {
		doc_attr_add(d, ATTR_SRC, url);
		doc_attr_end(d);
	}
	return root;
}
