/*
 * page.c - see page.h. js/dom.js, a function of M (the functions below), makes
 * the page's globals and returns the object whose functions are called here.
 */
#include <stdio.h>
#include <string.h>
#include "os.h"
#include "tags.h"
#include "css.h"
#include "load.h"
#include "engine.h"
#include "page.h"

extern const char js_dom_text[];	/* js/dom.js (made by the Makefile) */

#define STACK		(400UL * 1024)

struct js_page {
	JSContext *c;
	struct doc *d;
	struct js_host h;
	JSValue in;			/* what dom.js returned */
	int changed;
	unsigned long until;		/* os_msec() a script may run to, 0: none */
	int depth;
	nodeid ran_to;			/* scripts up to here have been seen */
	unsigned char *done;		/* a bit for each node: seen */
	unsigned long done_n;
};

#define PAGE(c)	((struct js_page *)JS_GetContextOpaque(c))
#define F(name)	static JSValue name(JSContext *c, JSValueConst self, int n, JSValueConst *a)

static nodeid arg_id(JSContext *c, JSValueConst v)
{
	int32_t i = 0;

	JS_ToInt32(c, &i, v);
	return i > 0 && (unsigned long)i < PAGE(c)->d->nnodes ? (nodeid)i : 0;
}

/* node id was changed: does it show? */
static void touched(struct js_page *p, nodeid id, int what)
{
	if ((p->changed & what) != what && doc_connected(p->d, id))
		p->changed |= what;
}

/* --- the tree ------------------------------------------------------------------ */

#define LINK(fn, field) F(fn) { nodeid i = arg_id(c, a[0]); \
	return JS_NewInt32(c, i ? PAGE(c)->d->nodes[i].field : 0); }
LINK(m_type, type)
LINK(m_parent, parent)
LINK(m_first, first)
LINK(m_last, last)
LINK(m_next, next)

F(m_prev)
{
	struct doc *d = PAGE(c)->d;
	nodeid i = arg_id(c, a[0]), k, prev = 0;

	if (i == 0 || d->nodes[i].parent == 0)
		return JS_NewInt32(c, 0);
	for (k = d->nodes[d->nodes[i].parent].first; k && k != i; k = d->nodes[k].next)
		prev = k;
	return JS_NewInt32(c, prev);
}

F(m_name)
{
	nodeid i = arg_id(c, a[0]);

	return JS_NewString(c, i ? doc_name(PAGE(c)->d, i) : "");
}

F(m_text)
{
	nodeid i = arg_id(c, a[0]);

	return JS_NewString(c, i ? doc_text(PAGE(c)->d, i) : "");
}

F(m_set_text)
{
	struct js_page *p = PAGE(c);
	nodeid i = arg_id(c, a[0]);
	size_t len;
	const char *s = JS_ToCStringLen(c, &len, a[1]);

	if (s == NULL)
		return JS_EXCEPTION;
	if (i && p->d->nodes[i].type == NODE_TEXT && doc_set_text(p->d, i, s, strlen(s)) == 0)
		touched(p, i, JS_TEXT);
	JS_FreeCString(c, s);
	return JS_UNDEFINED;
}

/* make(name): an element; make(null, text): a text; make(): a fragment */
F(m_make)
{
	struct js_page *p = PAGE(c);
	nodeid i;
	int tag;
	const char *s;

	if (n > 1) {
		if ((s = JS_ToCString(c, a[1])) == NULL)
			return JS_EXCEPTION;
		if ((i = doc_new(p->d, NODE_TEXT, 0)) != 0)
			doc_set_text(p->d, i, s, strlen(s));
	} else if (n > 0 && JS_IsString(a[0])) {
		if ((s = JS_ToCString(c, a[0])) == NULL)
			return JS_EXCEPTION;
		tag = tag_lookup(s);
		if ((i = doc_new(p->d, NODE_ELEM, tag)) != 0 && tag == TAG_UNKNOWN)
			doc_attr_more(p->d, i, ATTR_TAGNAME, s);
	} else {
		i = doc_new(p->d, NODE_ROOT, 0);
		s = NULL;
	}
	JS_FreeCString(c, s);
	if (i == 0)
		return JS_ThrowRangeError(c, "the page has too many elements");
	return JS_NewInt32(c, i);
}

/* a <style> a script made or changed: its rules (those before stay) */
static void read_style(struct js_page *p, nodeid id)
{
	struct doc *d = p->d;
	nodeid k;

	if (d->nodes[id].type != NODE_ELEM || d->nodes[id].tag != TAG_STYLE || !html_stylesheets
		|| (d->sheet == NULL && (d->sheet = css_new()) == NULL))
		return;
	css_whole(d->sheet);
	css_begin(d->sheet, doc_attr(d, id, ATTR_MEDIA), (nodeid)(DOC_MAX_NODES - 1));
	for (k = d->nodes[id].first; k; k = d->nodes[k].next)
		css_feed(d->sheet, doc_text(d, k), strlen(doc_text(d, k)));
	css_end(d->sheet);
}

/* what is put in: its classes made known, its styles read */
static void arrived(struct js_page *p, nodeid id)
{
	struct doc *d = p->d;
	nodeid k;

	if (d->nodes[id].type == NODE_ELEM) {
		if (css_news(d->sheet, doc_attr(d, id, ATTR_ID), doc_attr(d, id, ATTR_CLASS)))
			p->changed |= JS_CLASS;
		read_style(p, id);
	}
	for (k = d->nodes[id].first; k; k = d->nodes[k].next)
		arrived(p, k);
}

F(m_insert)
{
	struct js_page *p = PAGE(c);
	nodeid par = arg_id(c, a[0]), i = arg_id(c, a[1]), before = n > 2 ? arg_id(c, a[2]) : 0;

	if (!par || !i || p->d->nodes[par].type == NODE_TEXT)
		return JS_FALSE;
	touched(p, i, JS_TEXT | JS_NODES);
	if (doc_insert(p->d, par, i, before) < 0)
		return JS_FALSE;
	if (doc_connected(p->d, i)) {
		p->changed |= JS_TEXT | JS_NODES;
		arrived(p, i);
		if (p->d->nodes[i].type == NODE_TEXT)
			read_style(p, par);
	}
	return JS_TRUE;
}

F(m_remove)
{
	struct js_page *p = PAGE(c);
	nodeid i = arg_id(c, a[0]);

	if (i > 1 && p->d->nodes[i].parent) {
		touched(p, i, JS_TEXT | JS_NODES);
		doc_unlink(p->d, i);
		p->d->nodes[i].parent = 0;
	}
	return JS_UNDEFINED;
}

F(m_connected)
{
	nodeid i = arg_id(c, a[0]);

	return JS_NewBool(c, i && doc_connected(PAGE(c)->d, i));
}

/* --- attributes ------------------------------------------------------------------ */

F(m_get)
{
	nodeid i = arg_id(c, a[0]);
	const char *s = JS_ToCString(c, a[1]), *v;
	JSValue r;

	if (s == NULL)
		return JS_EXCEPTION;
	v = i ? doc_get(PAGE(c)->d, i, s) : NULL;
	r = v ? JS_NewString(c, v) : JS_NULL;
	JS_FreeCString(c, s);
	return r;
}

F(m_set)
{
	struct js_page *p = PAGE(c);
	nodeid i = arg_id(c, a[0]);
	const char *s = JS_ToCString(c, a[1]), *v = NULL;

	if (s == NULL || (!JS_IsNull(a[2]) && (v = JS_ToCString(c, a[2])) == NULL)) {
		JS_FreeCString(c, s);
		return JS_EXCEPTION;
	}
	if (i && doc_set(p->d, i, s, v) == 0 && doc_connected(p->d, i)) {
		int tag = p->d->nodes[i].tag;

		/* (a script's marks of its own, data-this and that, show only by
		 * style sheets: so they do count) */
		p->changed |= JS_TEXT;
		if (strcmp(s, "src") == 0 || strcmp(s, "srcset") == 0 || strcmp(s, "type") == 0
			|| tag == TAG_INPUT || tag == TAG_OPTION)
			p->changed |= JS_NODES;
		if (v && (strcmp(s, "class") == 0 || strcmp(s, "id") == 0)
			&& css_news(p->d->sheet, *s == 'i' ? v : NULL, *s == 'c' ? v : NULL))
			p->changed |= JS_CLASS;
	}
	JS_FreeCString(c, s);
	JS_FreeCString(c, v);
	return JS_UNDEFINED;
}

F(m_names)
{
	static char buf[4096];
	nodeid i = arg_id(c, a[0]);
	JSValue r = JS_NewArray(c);
	uint32_t k = 0;
	char *s;

	buf[0] = '\0';
	if (i)
		doc_names(PAGE(c)->d, i, buf, sizeof buf);
	for (s = buf; *s; s += strlen(s) + 1)
		JS_SetPropertyUint32(c, r, k++, JS_NewString(c, s));
	return r;
}

/* --- finding ------------------------------------------------------------------------ */

static int has_class(const char *v, const char *w, size_t n)
{
	while (v && *v) {
		size_t k = strcspn(v, " \t\n\f\r");

		if (k == n && memcmp(v, w, n) == 0)
			return 1;
		v += k;
		v += strspn(v, " \t\n\f\r");
	}
	return 0;
}

F(m_has_class)
{
	nodeid i = arg_id(c, a[0]);
	const char *s = JS_ToCString(c, a[1]);
	int r = i && s && has_class(doc_attr(PAGE(c)->d, i, ATTR_CLASS), s, strlen(s));

	JS_FreeCString(c, s);
	return JS_NewBool(c, r);
}

/* find(root, how, what): the elements under root, in order, whose tag ('t'),
 * class ('c') or id ('i': the first alone) that is; all ('*') */
F(m_find)
{
	struct doc *d = PAGE(c)->d;
	nodeid root = arg_id(c, a[0]), k;
	const char *how = JS_ToCString(c, a[1]), *s = n > 2 ? JS_ToCString(c, a[2]) : NULL;
	size_t len = s ? strlen(s) : 0;
	int tag = how && *how == 't' ? tag_lookup(s ? s : "") : 0, hit;
	JSValue r = JS_NewArray(c);
	uint32_t m = 0;

	for (k = root ? d->nodes[root].first : 0; k && how; ) {
		const struct node *nd = &d->nodes[k];

		if (nd->type == NODE_ELEM) {
			const char *v;

			switch (*how) {
			case 't': hit = nd->tag == tag && (tag != TAG_UNKNOWN
				|| strcmp(doc_name(d, k), s) == 0); break;
			case 'c': hit = has_class(doc_attr(d, k, ATTR_CLASS), s, len); break;
			case 'i': hit = (v = doc_attr(d, k, ATTR_ID)) != NULL && strcmp(v, s) == 0; break;
			default: hit = 1;
			}
			if (hit) {
				JS_SetPropertyUint32(c, r, m++, JS_NewInt32(c, k));
				if (*how == 'i')
					break;
			}
		}
		if (nd->first) {
			k = nd->first;
			continue;
		}
		while (k != root && d->nodes[k].next == 0)
			k = d->nodes[k].parent;
		k = k == root ? 0 : d->nodes[k].next;
	}
	JS_FreeCString(c, how);
	JS_FreeCString(c, s);
	return r;
}

/* --- HTML --------------------------------------------------------------------------- */

struct out {
	char *b;
	size_t n, cap;
	int bad;
};

static void put(struct out *o, const char *s, size_t n)
{
	if (o->n + n + 1 > o->cap) {
		size_t cap = o->cap ? o->cap : 256;
		char *q;

		while (cap < o->n + n + 1)
			cap *= 2;
		if (o->bad || (q = xrealloc(o->b, cap)) == NULL) {
			o->bad = 1;
			return;
		}
		o->b = q;
		o->cap = cap;
	}
	memcpy(o->b + o->n, s, n);
	o->n += n;
}

static void put_esc(struct out *o, const char *s, int attr)
{
	for (; *s; s++) {
		size_t k = strcspn(s, attr ? "&\"" : "&<>");

		put(o, s, k);
		s += k;
		if (*s == '\0')
			break;
		if (*s == '&')
			put(o, "&amp;", 5);
		else if (*s == '<')
			put(o, "&lt;", 4);
		else if (*s == '>')
			put(o, "&gt;", 4);
		else
			put(o, "&quot;", 6);
	}
}

static void write_html(const struct doc *d, nodeid id, struct out *o, int inside)
{
	const struct node *nd = &d->nodes[id];
	const char *name = "";
	nodeid k;

	if (nd->type == NODE_TEXT) {
		int t = d->nodes[nd->parent].tag;

		if (nd->parent && (t == TAG_SCRIPT || t == TAG_STYLE))
			put(o, doc_text(d, id), strlen(doc_text(d, id)));
		else
			put_esc(o, doc_text(d, id), 0);
		return;
	}
	if (!inside && nd->type == NODE_ELEM) {
		char names[4096], *s;

		name = doc_name(d, id);
		put(o, "<", 1);
		put(o, name, strlen(name));
		doc_names(d, id, names, sizeof names);
		for (s = names; *s; s += strlen(s) + 1) {
			const char *v = doc_get(d, id, s);

			put(o, " ", 1);
			put(o, s, strlen(s));
			put(o, "=\"", 2);
			put_esc(o, v ? v : "", 1);
			put(o, "\"", 1);
		}
		put(o, ">", 1);
		if (tag_flags(nd->tag) & TF_VOID)
			return;
	}
	for (k = nd->first; k; k = d->nodes[k].next)
		write_html(d, k, o, 0);
	if (!inside && nd->type == NODE_ELEM) {
		put(o, "</", 2);
		put(o, name, strlen(name));
		put(o, ">", 1);
	}
}

F(m_html)
{
	struct out o = { NULL, 0, 0, 0 };
	nodeid i = arg_id(c, a[0]);
	JSValue r;

	if (i)
		write_html(PAGE(c)->d, i, &o, n > 1 && JS_ToBool(c, a[1]));
	r = JS_NewStringLen(c, o.b ? o.b : "", o.n);
	xfree(o.b);
	return r;
}

/* node k of document s, and what is in it, into d as par's last child (0: in no
 * parent): the copy */
static nodeid copy(struct doc *d, nodeid par, const struct doc *s, nodeid k, int deep)
{
	nodeid id = doc_new(d, s->nodes[k].type, s->nodes[k].tag), j;

	if (id == 0)
		return 0;
	if (s->nodes[k].type == NODE_TEXT) {
		/* (s may be d, its pool about to move) */
		char *t = xstrdup(doc_text(s, k));

		if (t)
			doc_set_text(d, id, t, strlen(t));
		xfree(t);
	} else if (s->nodes[k].type == NODE_ELEM) {
		if (s == d)
			d->nodes[id].data = d->nodes[k].data;	/* (lists aren't changed in
								 * place: they can share one) */
		else {
			const unsigned char *p;
			unsigned long at = d->attr_len;

			for (p = s->attr + s->nodes[k].data; *p; p = ATTR_NEXT(p))
				doc_attr_add(d, *p, (const char *)p + ATTR_HDR);
			doc_attr_end(d);
			d->nodes[id].data = at;
			d->truncated = 0;
		}
	}
	if (par)
		doc_insert(d, par, id, 0);
	for (j = deep ? s->nodes[k].first : 0; j; j = s->nodes[j].next)
		copy(d, id, s, j, 1);
	return id;
}

F(m_clone)
{
	struct doc *d = PAGE(c)->d;
	nodeid i = arg_id(c, a[0]);

	return JS_NewInt32(c, i ? copy(d, 0, d, i, JS_ToBool(c, a[1])) : 0);
}

static nodeid first_tag(const struct doc *d, nodeid id, int tag)
{
	nodeid k, r;

	for (k = d->nodes[id].first; k; k = d->nodes[k].next)
		if (d->nodes[k].tag == tag && d->nodes[k].type == NODE_ELEM)
			return k;
		else if ((r = first_tag(d, k, tag)) != 0)
			return r;
	return 0;
}

/* parse(id, html[, tag]): what the HTML makes (in a <tag>: a table's parts are
 * only read as such there), as id's last children */
F(m_parse)
{
	struct js_page *p = PAGE(c);
	nodeid i = arg_id(c, a[0]), k, from;
	const char *s = JS_ToCString(c, a[1]), *in = n > 2 ? JS_ToCString(c, a[2]) : NULL;
	int tag = in ? tag_lookup(in) : 0;
	const char *pre = tag == TAG_TABLE ? "<table>" : tag == TAG_TBODY || tag == TAG_THEAD
		|| tag == TAG_TFOOT ? "<table><tbody>" : tag == TAG_TR ? "<table><tbody><tr>"
		: tag == TAG_SELECT ? "<select>" : "";
	struct html_load *l = xmalloc(sizeof *l);
	struct doc t;

	if (s && l && i && doc_init(&t, p->d->byte_cap) == 0) {
		t.scripts = DOC_PIECE;
		t.img_w = p->d->img_w;
		html_load_begin(l, &t, "utf-8", 0);
		html_load_feed(l, (const unsigned char *)"<body>", 6);
		html_load_feed(l, (const unsigned char *)pre, strlen(pre));
		html_load_feed(l, (const unsigned char *)s, strlen(s));
		html_load_end(l);
		from = first_tag(&t, 1, *pre ? (tag == TAG_THEAD || tag == TAG_TFOOT ? TAG_TBODY
			: tag) : TAG_BODY);
		for (k = from ? t.nodes[from].first : 0; k; k = t.nodes[k].next)
			if (copy(p->d, i, &t, k, 1) == 0)
				break;
		doc_free(&t);
		if (doc_connected(p->d, i)) {
			p->changed |= JS_TEXT | JS_NODES;
			arrived(p, i);
		}
	}
	xfree(l);
	JS_FreeCString(c, s);
	JS_FreeCString(c, in);
	return JS_UNDEFINED;
}

/* --- the browser ------------------------------------------------------------------------ */

F(m_log)
{
	struct js_page *p = PAGE(c);
	const char *s = JS_ToCString(c, a[0]);

	if (s && p->h.log)
		p->h.log(p->h.ctx, s);
	JS_FreeCString(c, s);
	return JS_UNDEFINED;
}

F(m_now)
{
	return JS_NewFloat64(c, (double)os_msec());
}

F(m_go)
{
	struct js_page *p = PAGE(c);
	const char *s = JS_ToCString(c, a[0]);

	if (s && p->h.go)
		p->h.go(p->h.ctx, s, n > 1 && JS_ToBool(c, a[1]));
	JS_FreeCString(c, s);
	return JS_UNDEFINED;
}

F(m_submit)
{
	struct js_page *p = PAGE(c);

	if (p->h.submit && arg_id(c, a[0]))
		p->h.submit(p->h.ctx, arg_id(c, a[0]));
	return JS_UNDEFINED;
}

F(m_title)
{
	struct js_page *p = PAGE(c);
	const char *s = JS_ToCString(c, a[0]);

	if (s && p->h.title)
		p->h.title(p->h.ctx, s);
	JS_FreeCString(c, s);
	return JS_UNDEFINED;
}

F(m_ask)
{
	struct js_page *p = PAGE(c);
	const char *kind = JS_ToCString(c, a[0]), *s = JS_ToCString(c, a[1]),
		*sug = n > 2 ? JS_ToCString(c, a[2]) : NULL;
	char buf[1024];
	JSValue r = JS_NULL;
	int yes = 0;

	snprintf(buf, sizeof buf, "%s", sug ? sug : "");
	if (kind && s && p->h.ask) {
		unsigned long t0 = os_msec();

		yes = p->h.ask(p->h.ctx, *kind, s, buf, sizeof buf);
		if (p->until)		/* (the user's time, not the script's) */
			p->until += os_msec() - t0;
	}
	if (kind && *kind == 'c')
		r = JS_NewBool(c, yes);
	else if (kind && *kind == 'p' && yes)
		r = JS_NewString(c, buf);
	JS_FreeCString(c, kind);
	JS_FreeCString(c, s);
	JS_FreeCString(c, sug);
	return r;
}

F(m_cookie)
{
	struct js_page *p = PAGE(c);
	static char buf[8192];

	buf[0] = '\0';
	if (n > 0 && !JS_IsUndefined(a[0])) {
		const char *s = JS_ToCString(c, a[0]);

		if (s && p->h.cookie)
			p->h.cookie(p->h.ctx, s);
		JS_FreeCString(c, s);
	} else if (p->h.cookies)
		p->h.cookies(p->h.ctx, buf, sizeof buf);
	return JS_NewString(c, buf);
}

/* field(id, 'v' or 'c'[, value]) */
F(m_field)
{
	struct js_page *p = PAGE(c);
	nodeid i = arg_id(c, a[0]);
	const char *w = JS_ToCString(c, a[1]), *v;
	JSValue r = JS_NULL;

	if (w && i && n > 2) {
		if ((v = JS_ToCString(c, a[2])) != NULL && p->h.set_field) {
			p->h.set_field(p->h.ctx, i, *w, v);
			touched(p, i, JS_TEXT);
		}
		JS_FreeCString(c, v);
	} else if (w && i && p->h.field && (v = p->h.field(p->h.ctx, i, *w)) != NULL)
		r = JS_NewString(c, v);
	JS_FreeCString(c, w);
	return r;
}

/* [width, height, how far down] */
F(m_window)
{
	struct js_page *p = PAGE(c);
	int w = 800, h = 600;
	long top = 0;
	JSValue r = JS_NewArray(c);

	if (p->h.window)
		p->h.window(p->h.ctx, &w, &h, &top);
	JS_SetPropertyUint32(c, r, 0, JS_NewInt32(c, w));
	JS_SetPropertyUint32(c, r, 1, JS_NewInt32(c, h));
	JS_SetPropertyUint32(c, r, 2, JS_NewInt32(c, (int32_t)top));
	return r;
}

F(m_box)
{
	struct js_page *p = PAGE(c);
	nodeid i = arg_id(c, a[0]);
	long b[4];
	JSValue r;
	int k;

	if (!i || !p->h.box || !p->h.box(p->h.ctx, i, b))
		return JS_NULL;
	r = JS_NewArray(c);
	for (k = 0; k < 4; k++)
		JS_SetPropertyUint32(c, r, (uint32_t)k, JS_NewInt32(c, (int32_t)b[k]));
	return r;
}

F(m_scroll)
{
	struct js_page *p = PAGE(c);
	int32_t y = 0;

	JS_ToInt32(c, &y, a[0]);
	if (p->h.scroll)
		p->h.scroll(p->h.ctx, y);
	return JS_UNDEFINED;
}

F(m_focus)
{
	struct js_page *p = PAGE(c);

	if (p->h.focus && arg_id(c, a[0]))
		p->h.focus(p->h.ctx, arg_id(c, a[0]));
	return JS_UNDEFINED;
}

/* listen(id, on): clicks are listened for there */
F(m_listen)
{
	struct js_page *p = PAGE(c);
	nodeid i = arg_id(c, a[0]);
	struct node *nd = i ? &p->d->nodes[i] : NULL;

	if (nd && nd->type == NODE_ELEM && nd->tag != TAG_HTML && nd->tag != TAG_BODY
		&& !(nd->flags & NF_CLICK) != !JS_ToBool(c, a[1])) {
		nd->flags ^= NF_CLICK;
		touched(p, i, JS_TEXT);		/* (it can be selected now) */
	}
	return JS_UNDEFINED;
}

/* request(id, method, url, headers, body or null): true if it is being seen to */
F(m_request)
{
	struct js_page *p = PAGE(c);
	const char *s[4] = { NULL, NULL, NULL, NULL };
	size_t len = 0;
	int32_t id = 0;
	int k, ok = 0;

	JS_ToInt32(c, &id, a[0]);
	for (k = 0; k < 3; k++)
		s[k] = JS_ToCString(c, a[k + 1]);
	if (!JS_IsNull(a[4]) && !JS_IsUndefined(a[4]))
		s[3] = JS_ToCStringLen(c, &len, a[4]);
	if (s[0] && s[1] && s[2] && p->h.request)
		ok = p->h.request(p->h.ctx, id, s[0], s[1], s[2], s[3], len) == 0;
	for (k = 0; k < 4; k++)
		JS_FreeCString(c, s[k]);
	return JS_NewBool(c, ok);
}

F(m_random)
{
	struct js_page *p = PAGE(c);
	unsigned char b[4] = { 1, 2, 3, 4 };

	if (p->h.random)
		p->h.random(p->h.ctx, b, sizeof b);
	return JS_NewUint32(c, (uint32_t)b[0] << 24 | (uint32_t)b[1] << 16 | (uint32_t)b[2] << 8 | b[3]);
}

/* --- running --------------------------------------------------------------------------- */

static int interrupt(JSContext *c, void *o)
{
	struct js_page *p = o;

	return (p->until && (long)(os_msec() - p->until) > 0)
		|| (p->h.stop && p->h.stop(p->h.ctx));
}

static unsigned begin(struct js_page *p)
{
	if (p->depth++ == 0)
		p->until = p->h.run_ms ? (os_msec() + p->h.run_ms) | 1 : 0;
	return js_enter();
}

static void complain(struct js_page *p)
{
	JSValue e = JS_GetException(p->c), st;
	const char *s, *w = NULL;
	char line[1200];

	s = JS_ToCString(p->c, e);
	st = JS_IsObject(e) ? JS_GetPropertyStr(p->c, e, "stack") : JS_UNDEFINED;
	if (JS_IsString(st))
		w = JS_ToCString(p->c, st);
	snprintf(line, sizeof line, "%s%s%s", s ? s : "an error", w && *w ? "\n" : "", w ? w : "");
	if (p->h.log)
		p->h.log(p->h.ctx, line);
	JS_FreeCString(p->c, s);
	JS_FreeCString(p->c, w);
	JS_FreeValue(p->c, st);
	JS_FreeValue(p->c, e);
}

/* back to the browser: first what promises have waiting */
static void end(struct js_page *p, unsigned was)
{
	JSContext *c1;
	int r;

	if (p->depth == 1)
		while ((r = JS_ExecutePendingJob(JS_GetRuntime(p->c), &c1)) != 0)
			if (r < 0) {
				complain(p);
				if (p->until && (long)(os_msec() - p->until) > 0)
					break;
			}
	js_leave(was);
	if (--p->depth == 0) {
		p->until = 0;
		if (p->changed)
			css_touch(p->d->sheet);
	}
}

/* dom.js's function name, called with k values (which are freed) */
static JSValue call(struct js_page *p, const char *name, int k, JSValue *v)
{
	JSValue f = JS_GetPropertyStr(p->c, p->in, name), r;
	int i;

	r = JS_Call(p->c, f, p->in, k, v);
	if (JS_IsException(r)) {
		complain(p);
		r = JS_UNDEFINED;
	}
	JS_FreeValue(p->c, f);
	for (i = 0; i < k; i++)
		JS_FreeValue(p->c, v[i]);
	return r;
}

struct js_page *js_page_open(struct doc *d, const char *url, const struct js_host *h)
{
	static const struct {
		const char *name;
		JSCFunction *f;
		int n;
	} fn[] = {
		{ "type", m_type, 1 }, { "parent", m_parent, 1 }, { "first", m_first, 1 },
		{ "last", m_last, 1 }, { "next", m_next, 1 }, { "prev", m_prev, 1 },
		{ "name", m_name, 1 }, { "text", m_text, 1 }, { "setText", m_set_text, 2 },
		{ "make", m_make, 0 }, { "insert", m_insert, 3 }, { "remove", m_remove, 1 },
		{ "connected", m_connected, 1 }, { "get", m_get, 2 }, { "set", m_set, 3 },
		{ "names", m_names, 1 }, { "hasClass", m_has_class, 2 }, { "find", m_find, 3 },
		{ "html", m_html, 1 }, { "clone", m_clone, 2 }, { "parse", m_parse, 2 },
		{ "log", m_log, 1 }, { "now", m_now, 0 }, { "go", m_go, 1 }, { "submit", m_submit, 1 },
		{ "title", m_title, 1 }, { "ask", m_ask, 2 }, { "cookie", m_cookie, 0 },
		{ "field", m_field, 2 }, { "window", m_window, 0 }, { "box", m_box, 1 },
		{ "scroll", m_scroll, 1 }, { "focus", m_focus, 1 }, { "listen", m_listen, 2 },
		{ "request", m_request, 5 }, { "random", m_random, 0 },
	};
	struct js_page *p = xmalloc(sizeof *p);
	JSValue m, f, v[2];
	unsigned was, i;

	if (p == NULL)
		return NULL;
	memset(p, 0, sizeof *p);
	p->d = d;
	p->h = *h;
	p->in = JS_UNDEFINED;
	was = js_enter();
	p->c = js_open(STACK);
	js_leave(was);
	if (p->c == NULL) {
		xfree(p);
		return NULL;
	}
	JS_SetContextOpaque(p->c, p);
	JS_SetInterruptHandler(JS_GetRuntime(p->c), interrupt, p);
	was = begin(p);
	m = JS_NewObject(p->c);
	for (i = 0; i < sizeof fn / sizeof *fn; i++)
		JS_SetPropertyStr(p->c, m, fn[i].name, JS_NewCFunction(p->c, fn[i].f, fn[i].name,
			fn[i].n));
	f = JS_Eval(p->c, js_dom_text, strlen(js_dom_text), "dom.js", JS_EVAL_TYPE_GLOBAL);
	v[0] = m;
	v[1] = JS_NewString(p->c, url);
	p->in = JS_IsException(f) ? JS_EXCEPTION : JS_Call(p->c, f, JS_UNDEFINED, 2, v);
	if (JS_IsException(p->in))
		complain(p);
	JS_FreeValue(p->c, f);
	JS_FreeValue(p->c, v[0]);
	JS_FreeValue(p->c, v[1]);
	end(p, was);
	if (!JS_IsObject(p->in)) {
		js_page_close(p);
		return NULL;
	}
	return p;
}

void js_page_close(struct js_page *p)
{
	if (p == NULL)
		return;
	JS_FreeValue(p->c, p->in);
	js_close(p->c);
	xfree(p->done);
	xfree(p);
}

/* a <script>'s type: one that runs */
static int runs(const struct doc *d, nodeid id)
{
	const char *t = doc_attr(d, id, ATTR_TYPE);
	char low[40];
	size_t i;

	if (t == NULL || *t == '\0')
		return 1;
	for (i = 0; t[i] && t[i] != ';' && i < sizeof low - 1; i++)
		low[i] = (char)(t[i] >= 'A' && t[i] <= 'Z' ? t[i] + 32 : t[i]);
	low[i] = '\0';
	return strcmp(low, "text/javascript") == 0 || strcmp(low, "application/javascript") == 0
		|| strcmp(low, "application/x-javascript") == 0 || strcmp(low, "text/ecmascript") == 0;
}

nodeid js_page_next(struct js_page *p, const char **src)
{
	struct doc *d = p->d;
	nodeid k = 1;

	if (p->done_n < d->nnodes) {
		unsigned long n = (d->nnodes + 1024) & ~7UL;
		unsigned char *q = xrealloc(p->done, n / 8);

		if (q == NULL)
			return 0;
		memset(q + p->done_n / 8, 0, (n - p->done_n) / 8);
		p->done = q;
		p->done_n = n;
	}
	/* (the page's order, from the start: there may be new ones anywhere) */
	for (;;) {
		if (d->nodes[k].type == NODE_ELEM && d->nodes[k].tag == TAG_SCRIPT
			&& !(p->done[k / 8] & 1 << k % 8)) {
			p->done[k / 8] |= (unsigned char)(1 << k % 8);
			if (runs(d, k)) {
				*src = doc_attr(d, k, ATTR_SRC);
				if (*src && !**src)
					*src = NULL;
				return k;
			}
		}
		if (d->nodes[k].first) {
			k = d->nodes[k].first;
			continue;
		}
		while (k > 1 && d->nodes[k].next == 0)
			k = d->nodes[k].parent;
		if (k <= 1)
			return 0;
		k = d->nodes[k].next;
	}
}

void js_page_run(struct js_page *p, nodeid script, const char *text, size_t n)
{
	const char *src = doc_attr(p->d, script, ATTR_SRC);
	char name[200], *own = NULL;
	unsigned was;
	JSValue v[2], r;

	if (src == NULL || !*src) {
		struct out o = { NULL, 0, 0, 0 };

		write_html(p->d, script, &o, 1);
		put(&o, "", 1);		/* (QuickJS wants a NUL past the end) */
		text = own = o.b;
		n = o.n ? o.n - 1 : 0;
		snprintf(name, sizeof name, "<script %u>", (unsigned)script);
	} else
		snprintf(name, sizeof name, "%.190s", src);
	was = begin(p);
	v[0] = JS_NewInt32(p->c, script);
	JS_FreeValue(p->c, call(p, "current", 1, v));
	if (text) {
		r = JS_Eval(p->c, text, n, name, JS_EVAL_TYPE_GLOBAL);
		if (JS_IsException(r))
			complain(p);
		JS_FreeValue(p->c, r);
	}
	xfree(own);
	v[0] = JS_NewInt32(p->c, 0);
	JS_FreeValue(p->c, call(p, "current", 1, v));
	if (src) {
		v[0] = JS_NewInt32(p->c, script);
		v[1] = JS_NewString(p->c, text ? "load" : "error");
		JS_FreeValue(p->c, call(p, "event", 2, v));
	}
	end(p, was);
}

static void tell(struct js_page *p, const char *what)
{
	unsigned was = begin(p);

	JS_FreeValue(p->c, call(p, what, 0, NULL));
	end(p, was);
}

void js_page_ready(struct js_page *p) { tell(p, "ready"); }
void js_page_loaded(struct js_page *p) { tell(p, "loaded"); }
void js_page_synced(struct js_page *p) { tell(p, "synced"); }

int js_page_event(struct js_page *p, nodeid id, const char *type, const char *arg)
{
	unsigned was = begin(p);
	JSValue v[3], r;
	int prevented;

	v[0] = JS_NewInt32(p->c, id);
	v[1] = JS_NewString(p->c, type);
	v[2] = arg ? JS_NewString(p->c, arg) : JS_UNDEFINED;
	r = call(p, "event", 3, v);
	prevented = JS_ToBool(p->c, r) > 0;
	JS_FreeValue(p->c, r);
	end(p, was);
	return prevented;
}

int js_page_listens(const struct js_page *p, nodeid id)
{
	for (; id; id = p->d->nodes[id].parent)
		if (p->d->nodes[id].flags & NF_CLICK)
			return 1;
	return 0;
}

long js_page_timers(struct js_page *p)
{
	unsigned was = begin(p);
	JSValue r = call(p, "timers", 0, NULL);
	int32_t ms = -1;

	JS_ToInt32(p->c, &ms, r);
	JS_FreeValue(p->c, r);
	end(p, was);
	return ms;
}

void js_page_answer(struct js_page *p, int id, int status, const char *url,
	const char *headers, const char *body, size_t len)
{
	unsigned was = begin(p);
	JSValue v[5];

	v[0] = JS_NewInt32(p->c, id);
	v[1] = JS_NewInt32(p->c, status);
	v[2] = JS_NewString(p->c, url ? url : "");
	v[3] = JS_NewString(p->c, headers ? headers : "");
	v[4] = body ? JS_NewStringLen(p->c, body, len) : JS_NewString(p->c, "");
	JS_FreeValue(p->c, call(p, "answer", 5, v));
	end(p, was);
}

int js_page_changed(struct js_page *p)
{
	int r = p->changed;

	p->changed = 0;
	return r;
}
