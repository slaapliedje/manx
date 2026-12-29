/*
 * page.c - see page.h. js/dom.js, a function of M (the functions below), makes
 * the page's globals and returns the object whose functions are called here.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include "os.h"
#include "tags.h"
#include "css.h"
#include "load.h"
#include "engine.h"
#include "url.h"
#include "canvas.h"
#include "page.h"

extern const char js_dom_text[];	/* js/dom.js (made by the Makefile) */

#define STACK		(1600UL * 1024)	/* (the program's own: 2.5 MB, gscreen.c) */

/* a module's file: by its full URL */
struct mod {
	char *url, *text;
	size_t n;
	enum { M_WANT, M_HAVE, M_USED, M_FAILED } st;
};
/* a module to run: a script's (its text, or its url), or what import() asks */
struct task {
	nodeid script;			/* 0: an import() */
	char *base, *name, *text;
	size_t n;
	JSValue token;
	int tries;
};

/* a selector, compiled (dom.js's handle): lists of parts, each with its tests, from
 * the right */
struct stest {
	char op;			/* t . = [ ~ | ^ $ * as CSS has them; N not, I is
					 * (sub); F L first, last child; R root; S the
					 * scope; D disabled; J one of dom.js's; { a part starts, how it is
					 * joined to the one before; , a list's end */
	char comb;
	int tag, attr, sub;
	char *name, *val;
	size_t n;
	unsigned long long needs;	/* ({: an element's marks, see marks()) */
};
struct ssel {
	struct stest *t;
	int n;
};

struct cv;
/* a promise rejected with no handler yet: reported when the run ends, unless a
 * handler came by then (as a browser's console does) */
struct rej {
	void *ptr;
	char *msg;
};

struct js_page {
	JSContext *c;
	struct doc *d;
	struct js_host h;
	JSValue in;			/* what dom.js returned */
	int changed;
	int root;			/* <html>'s style was set... */
	unsigned long root_sum;		/* ... css_root_style's */
	unsigned long until;		/* os_msec() a script may run to, 0: none */
	int depth;
	struct rej *rej;		/* rejections not reported yet */
	int nrej, rej_cap;
	nodeid now;			/* the script to run next: js_page_next gave it */
	unsigned char *done;		/* a bit for each node: seen */
	unsigned long done_n;
	char *url;
	struct url base;
	struct mod *mods;
	int nmods, mods_cap;
	struct task *tasks;
	int ntasks, tasks_cap;
	struct ssel *sels;
	int nsels, sels_cap;
	int svgs;			/* some <svg> has NF_REDRAW */
	struct cv *cvs;			/* the canvases drawn on */
	int missed;			/* a module's file wasn't there yet */
	JSValue imap, prefix;		/* an import map's: all, its names with a / last */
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

/* An <svg> is a picture to the rest of Manx, its text in ATTR_SRC (tree_svg). A
 * script that looks into it gets its insides as nodes, made then; one that
 * changes them, or makes an <svg> of its own, has the picture made from them. */
static void svg_open(struct js_page *p, nodeid id);

/* (a shadow root isn't among its host's children to a script: doc.h) */
static int shadow_node(const struct doc *d, nodeid k)
{
	return k && d->nodes[k].type == NODE_ELEM && d->nodes[k].tag == TAG_SHADOW;
}

F(m_first)
{
	nodeid i = arg_id(c, a[0]), k;

	if (i && PAGE(c)->d->nodes[i].tag == TAG_SVG)
		svg_open(PAGE(c), i);
	k = i ? PAGE(c)->d->nodes[i].first : 0;
	if (shadow_node(PAGE(c)->d, k))
		k = PAGE(c)->d->nodes[k].next;
	return JS_NewInt32(c, k);
}

F(m_last)
{
	nodeid i = arg_id(c, a[0]), k;

	if (i && PAGE(c)->d->nodes[i].tag == TAG_SVG)
		svg_open(PAGE(c), i);
	k = i ? PAGE(c)->d->nodes[i].last : 0;
	return JS_NewInt32(c, shadow_node(PAGE(c)->d, k) ? 0 : k);
}

/* node id, or something in it, was changed: is that in an <svg>? */
static void svg_touched(struct js_page *p, nodeid id)
{
	nodeid top = 0;

	for (; id; id = p->d->nodes[id].parent)
		if (p->d->nodes[id].tag == TAG_SVG && p->d->nodes[id].type == NODE_ELEM)
			top = id;
	if (top) {
		p->d->nodes[top].flags |= NF_REDRAW;
		p->svgs = 1;
	}
}

LINK(m_next, next)

F(m_prev)
{
	struct doc *d = PAGE(c)->d;
	nodeid i = arg_id(c, a[0]), k, prev = 0;

	if (i == 0 || d->nodes[i].parent == 0)
		return JS_NewInt32(c, 0);
	for (k = d->nodes[d->nodes[i].parent].first; k && k != i; k = d->nodes[k].next)
		prev = k;
	return JS_NewInt32(c, shadow_node(d, prev) ? 0 : prev);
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
	nodeid k, root = 0;

	if (d->nodes[id].type != NODE_ELEM || d->nodes[id].tag != TAG_STYLE || !html_stylesheets
		|| (d->sheet == NULL && (d->sheet = css_new()) == NULL))
		return;
	for (k = id; k; k = d->nodes[k].parent)
		if (shadow_node(d, k)) {
			root = k;	/* (a shadow tree's: for it alone) */
			break;
		}
	css_whole(d->sheet);
	css_begin(d->sheet, doc_attr(d, id, ATTR_MEDIA), (nodeid)(DOC_MAX_NODES - 1));
	css_scope(d->sheet, root);
	for (k = d->nodes[id].first; k; k = d->nodes[k].next)
		css_feed(d->sheet, doc_text(d, k), strlen(doc_text(d, k)));
	css_end(d->sheet);
	p->changed |= JS_CLASS;		/* (it may give others what they asked for) */
}

/* what is put in: its classes made known, its styles read */
static void arrived(struct js_page *p, nodeid id)
{
	struct doc *d = p->d;
	nodeid k;

	if (d->nodes[id].type == NODE_ELEM) {
		if (css_news(d->sheet, doc_attr(d, id, ATTR_ID), doc_attr(d, id, ATTR_CLASS)))
			p->changed |= JS_CLASS;
		if (d->nodes[id].tag == TAG_SVG) {
			if (d->nodes[id].first || !doc_attr(d, id, ATTR_SRC))
				svg_touched(p, id);
			return;
		}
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
	svg_touched(p, par);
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
		svg_touched(p, p->d->nodes[i].parent);
		doc_unlink(p->d, i);
		p->d->nodes[i].parent = 0;
	}
	return JS_UNDEFINED;
}

/* shadow(host): a shadow root for it (doc.h), its number; 0 when it can't */
F(m_shadow)
{
	struct js_page *p = PAGE(c);
	nodeid host = arg_id(c, a[0]), r;

	if (host == 0 || p->d->nodes[host].type != NODE_ELEM || doc_shadow(p->d, host)
		|| (r = doc_new(p->d, NODE_ELEM, TAG_SHADOW)) == 0)
		return JS_NewInt32(c, 0);
	p->d->nodes[r].flags |= NF_SHADOW;
	p->d->nodes[host].flags |= NF_HOST;
	touched(p, host, JS_TEXT | JS_NODES);
	if (doc_insert(p->d, host, r, p->d->nodes[host].first) < 0)
		return JS_NewInt32(c, 0);
	if (doc_connected(p->d, host))
		p->changed |= JS_TEXT | JS_NODES;
	return JS_NewInt32(c, r);
}

/* shadowOf(host): its shadow root's number, 0 */
F(m_shadow_of)
{
	return JS_NewInt32(c, doc_shadow(PAGE(c)->d, arg_id(c, a[0])));
}

/* slotOf(id): the <slot> a host's child is shown in, 0 */
F(m_slot_of)
{
	return JS_NewInt32(c, doc_slot_of(PAGE(c)->d, arg_id(c, a[0])));
}

/* assigned(slot): the host's children shown in it, in order */
F(m_assigned)
{
	struct doc *d = PAGE(c)->d;
	nodeid sl = arg_id(c, a[0]), k;
	JSValue r = JS_NewArray(c);
	uint32_t m = 0;

	if (sl && d->nodes[sl].type == NODE_ELEM && d->nodes[sl].tag == TAG_SLOT
		&& doc_root_of(d, sl))
		for (k = doc_flat_first(d, sl); k; k = doc_flat_next(d, k))
			if (d->nodes[k].parent != sl)	/* (not what it holds itself) */
				JS_SetPropertyUint32(c, r, m++, JS_NewInt32(c, k));
	return r;
}

/* within(a, b): is b in a? */
F(m_within)
{
	nodeid up = arg_id(c, a[0]), k = arg_id(c, a[1]);

	while (k && k != up)
		k = PAGE(c)->d->nodes[k].parent;
	return JS_NewBool(c, k != 0);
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

/* attribute s of element i was set to v (NULL: taken away) */
static void was_set(struct js_page *p, nodeid i, const char *s, const char *v)
{
	int tag = p->d->nodes[i].tag;

	if (!doc_connected(p->d, i))
		return;
	if (tag != TAG_SVG || strcmp(s, "viewbox") == 0 || strcmp(s, "fill") == 0
		|| strcmp(s, "stroke") == 0)
		svg_touched(p, i);
	/* (a script's marks of its own, data-this and that, show only by
	 * style sheets: so they do count) */
	p->changed |= JS_TEXT;
	if (tag == TAG_HTML && strcmp(s, "style") == 0)
		p->root = 1;
	if (strcmp(s, "src") == 0 || strcmp(s, "srcset") == 0 || strcmp(s, "type") == 0
		|| tag == TAG_INPUT || tag == TAG_OPTION)
		p->changed |= JS_NODES;
	if (v && (strcmp(s, "class") == 0 || strcmp(s, "id") == 0)
		&& css_news(p->d->sheet, *s == 'i' ? v : NULL, *s == 'c' ? v : NULL))
		p->changed |= JS_CLASS;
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
	if (i && doc_set(p->d, i, s, v) == 0)
		was_set(p, i, s, v);
	JS_FreeCString(c, s);
	JS_FreeCString(c, v);
	return JS_UNDEFINED;
}

/* style(id, property): its value in the style="", or null; style(id, property,
 * value or null): set there; true if that changed it */
F(m_style)
{
	struct js_page *p = PAGE(c);
	nodeid i = arg_id(c, a[0]);
	const char *s = JS_ToCString(c, a[1]), *v = NULL;
	JSValue r = JS_NULL;
	size_t len;

	if (s == NULL)
		return JS_EXCEPTION;
	if (JS_IsUndefined(a[2])) {
		if (i && (v = doc_style_get(p->d, i, s, &len)) != NULL)
			r = JS_NewStringLen(c, v, len);
		JS_FreeCString(c, s);
		return r;
	}
	if (!JS_IsNull(a[2]) && (v = JS_ToCString(c, a[2])) == NULL) {
		JS_FreeCString(c, s);
		return JS_EXCEPTION;
	}
	r = JS_FALSE;
	if (i && doc_style_set(p->d, i, s, v) == 1) {
		was_set(p, i, "style", v);
		r = JS_TRUE;
	}
	JS_FreeCString(c, s);
	JS_FreeCString(c, v);
	return r;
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

	if (PAGE(c)->d->nodes[arg_id(c, a[0])].tag == TAG_SVG)
		svg_open(PAGE(c), arg_id(c, a[0]));

	for (k = root ? d->nodes[root].first : 0; k && how; ) {
		const struct node *nd = &d->nodes[k];

		if (nd->type == NODE_ELEM && !shadow_node(d, k)) {	/* (a shadow root isn't an element) */
			const char *v;

			switch (*how) {
			case 't': hit = nd->tag == tag && (tag != TAG_UNKNOWN
				|| strcmp(doc_name(d, k), s) == 0); break;
			case 'c': hit = has_class(doc_attr(d, k, ATTR_CLASS), s, len); break;
			case 'i': hit = (v = doc_attr(d, k, ATTR_ID)) != NULL && strcmp(v, s) == 0; break;
			case 'u': hit = nd->tag == TAG_UNKNOWN; break;
			default: hit = 1;
			}
			if (hit) {
				JS_SetPropertyUint32(c, r, m++, JS_NewInt32(c, k));
				if (*how == 'i')
					break;
			}
		}
		if (nd->first && !shadow_node(d, k)) {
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

#define MARK(h)	(1ULL << (((h) ^ (h) >> 6 ^ (h) >> 12) & 63))

static unsigned long hash(const char *s, size_t n)
{
	unsigned long h = 5381;

	while (n-- > 0)
		h = (h * 33 ^ (unsigned char)*s++) & 0xFFFFFFFFUL;
	return h;
}

/* sel(words): op, name, value of each test: the selector's number, -1 */
F(m_sel)
{
	struct js_page *p = PAGE(c);
	struct ssel *e;
	int64_t k = 0, i;

	JS_GetLength(c, a[0], &k);
	k /= 3;
	if (k <= 0 || k > 6000 || p->nsels == 8000)
		return JS_NewInt32(c, -1);
	if (p->nsels == p->sels_cap) {
		int cap = p->sels_cap ? 2 * p->sels_cap : 64;
		struct ssel *q = xrealloc(p->sels, (size_t)cap * sizeof *q);

		if (q == NULL)
			return JS_NewInt32(c, -1);
		p->sels = q;
		p->sels_cap = cap;
	}
	e = &p->sels[p->nsels];
	e->n = 0;
	if ((e->t = xmalloc((size_t)k * sizeof *e->t)) == NULL)
		return JS_NewInt32(c, -1);
	memset(e->t, 0, (size_t)k * sizeof *e->t);
	p->nsels++;
	for (i = 0; i < k; i++) {
		struct stest *t = &e->t[e->n];
		const char *w[3];
		int j;

		for (j = 0; j < 3; j++) {
			JSValue v = JS_GetPropertyInt64(c, a[0], i * 3 + j);

			w[j] = JS_ToCString(c, v);
			JS_FreeValue(c, v);
		}
		if (w[0] && w[1] && w[2]) {
			t->op = w[0][0];
			t->comb = w[1][0];
			t->tag = t->op == 't' ? tag_lookup(w[1]) : 0;
			t->attr = strchr("=[~|^$*", t->op) ? attr_lookup(w[1]) : 0;
			t->sub = t->op == 'N' || t->op == 'I' || t->op == 'J' ? atoi(w[1]) : 0;
			t->name = xstrdup(w[1]);
			t->val = xstrdup(w[2]);
			t->n = strlen(t->op == '.' ? w[1] : w[2]);
			e->n++;
		}
		for (j = 0; j < 3; j++)
			JS_FreeCString(c, w[j]);
		if (e->n == i || !t->name || !t->val)
			return JS_NewInt32(c, -1);
	}
	{
		/* what an element must have for each part */
		struct stest *at = NULL;

		for (i = 0; i < e->n; i++) {
			struct stest *t = &e->t[i];

			if (t->op == '{')
				at = t;
			else if (at == NULL)
				;
			else if (t->op == 't')
				at->needs |= MARK(t->tag == TAG_UNKNOWN ? hash(t->name, strlen(t->name))
					: (unsigned long)t->tag);
			else if (t->op == '.')
				at->needs |= MARK(hash(t->name, t->n) + 1);
			else if (strchr("=[~|^$*", t->op))
				at->needs |= MARK(t->attr != ATTR_NONE ? 1000UL + (unsigned)t->attr
					: hash(t->name, strlen(t->name)) + 2);
		}
	}
	return JS_NewInt32(c, p->nsels - 1);
}

/* what element id has: a bit each for its name, its classes, its attributes' names
 * (others may have the same) */
static unsigned long long marks(const struct doc *d, nodeid id)
{
	const struct node *nd = &d->nodes[id];
	const char *v = nd->tag == TAG_UNKNOWN ? doc_name(d, id) : NULL, *e;
	unsigned long long m = MARK(v ? hash(v, strlen(v)) : (unsigned long)nd->tag);
	const unsigned char *p;

	for (p = d->attr + nd->data; *p; p = ATTR_NEXT(p)) {
		v = (const char *)p + ATTR_HDR;
		if (*p == ATTR_RAW) {
			for (; *v && (e = strchr(v, '\001')) != NULL; v = e + 1) {
				m |= MARK(hash(v, (size_t)(e - v)) + 2);
				if ((e = strchr(e, '\002')) == NULL)
					break;
			}
			continue;
		}
		m |= MARK(1000UL + *p);
		if (*p == ATTR_CLASS)
			while (*v) {
				v += strspn(v, " \t\r\n\f");
				e = v + strcspn(v, " \t\r\n\f");
				if (e > v)
					m |= MARK(hash(v, (size_t)(e - v)) + 1);
				v = e;
			}
	}
	return m;
}

static int sel_is(const struct js_page *p, int h, nodeid id, nodeid scope);

static nodeid elem_up(const struct doc *d, nodeid id)
{
	id = d->nodes[id].parent;
	return id && d->nodes[id].type == NODE_ELEM ? id : 0;
}

static nodeid elem_before(const struct doc *d, nodeid id)
{
	nodeid par = d->nodes[id].parent, k, was = 0;

	for (k = par ? d->nodes[par].first : 0; k && k != id; k = d->nodes[k].next)
		if (d->nodes[k].type == NODE_ELEM)
			was = k;
	return was;
}

static int test_is(const struct js_page *p, const struct stest *t, nodeid id, nodeid scope)
{
	const struct doc *d = p->d;
	const char *v, *q;
	size_t n;
	nodeid k;

	switch (t->op) {
	case 't':
		return d->nodes[id].tag == t->tag && (t->tag != TAG_UNKNOWN
			|| strcmp(doc_name(d, id), t->name) == 0);
	case '.':
		return has_class(doc_attr(d, id, ATTR_CLASS), t->name, t->n);
	case 'N': return !sel_is(p, t->sub, id, scope);
	case 'I': return sel_is(p, t->sub, id, scope);
	case 'F': return elem_before(d, id) == 0;
	case 'L':
		for (k = d->nodes[id].next; k; k = d->nodes[k].next)
			if (d->nodes[k].type == NODE_ELEM)
				return 0;
		return 1;
	case 'R': return d->nodes[id].tag == TAG_HTML && d->nodes[id].parent == 1;
	case 'J': {
		JSContext *c = p->c;
		JSValue f = JS_GetPropertyStr(c, p->in, "odd"), a[3], r;
		int is;

		a[0] = JS_NewInt32(c, t->sub);
		a[1] = JS_NewInt32(c, id);
		a[2] = JS_NewInt32(c, scope);
		r = JS_Call(c, f, p->in, 3, a);
		if (JS_IsException(r))
			JS_FreeValue(c, JS_GetException(c));
		is = JS_ToBool(c, r) > 0;
		JS_FreeValue(c, r);
		JS_FreeValue(c, f);
		return is;
	}
	case 'S': return id == scope || (scope == 1 && d->nodes[id].tag == TAG_HTML);
	case 'D':
		switch (d->nodes[id].tag) {
		case TAG_BUTTON: case TAG_INPUT: case TAG_SELECT: case TAG_TEXTAREA:
		case TAG_OPTION: case TAG_OPTGROUP: case TAG_FIELDSET:
			return doc_get(d, id, "disabled") != NULL;
		}
		return 0;
	}
	v = t->attr != ATTR_NONE ? doc_attr(d, id, t->attr) : doc_get(d, id, t->name);
	if (v == NULL)
		return 0;
	switch (t->op) {
	case '[': return 1;
	case '=': return strcmp(v, t->val) == 0;
	case '|': return strncmp(v, t->val, t->n) == 0 && (v[t->n] == '\0' || v[t->n] == '-');
	}
	if (t->n == 0)
		return 0;
	switch (t->op) {
	case '^': return strncmp(v, t->val, t->n) == 0;
	case '$': return (n = strlen(v)) >= t->n && strcmp(v + n - t->n, t->val) == 0;
	case '*': return strstr(v, t->val) != NULL;
	case '~':
		for (q = v; (q = strstr(q, t->val)) != NULL; q++)
			if ((q == v || strchr(" \t\r\n\f", q[-1]))
				&& (q[t->n] == '\0' || strchr(" \t\r\n\f", q[t->n])))
				return 1;
		return 0;
	}
	return 0;
}

/* the part at t[i] ({) and those left of it: do they match at id? */
static int part_is(const struct js_page *p, const struct stest *t, int i, nodeid id, nodeid scope)
{
	int comb = t[i].comb;
	nodeid k;

	for (i++; t[i].op != '{' && t[i].op != ','; i++)
		if (!test_is(p, &t[i], id, scope))
			return 0;
	if (t[i].op == ',')
		return 1;
	switch (comb) {
	case '>': return (k = elem_up(p->d, id)) != 0 && part_is(p, t, i, k, scope);
	case '+': return (k = elem_before(p->d, id)) != 0 && part_is(p, t, i, k, scope);
	case '~':
		for (k = elem_before(p->d, id); k; k = elem_before(p->d, k))
			if (part_is(p, t, i, k, scope))
				return 1;
		return 0;
	}
	for (k = elem_up(p->d, id); k; k = elem_up(p->d, k))
		if (part_is(p, t, i, k, scope))
			return 1;
	return 0;
}

static int sel_is(const struct js_page *p, int h, nodeid id, nodeid scope)
{
	const struct ssel *e;
	unsigned long long has;
	int i;

	if (h < 0 || h >= p->nsels || p->d->nodes[id].type != NODE_ELEM)
		return 0;
	e = &p->sels[h];
	has = marks(p->d, id);
	for (i = 0; i < e->n; ) {
		if ((e->t[i].needs & ~has) == 0 && part_is(p, e->t, i, id, scope))
			return 1;
		while (e->t[i].op != ',')
			i++;
		i++;
	}
	return 0;
}

static int arg_int(JSContext *c, JSValueConst v)
{
	int32_t i = -1;

	JS_ToInt32(c, &i, v);
	return i;
}

/* is(selector, element, scope), closest(selector, element): it or what is above
 * it, 0 none; query(selector, root, first): those in root, in order */
F(m_is)
{
	nodeid i = arg_id(c, a[1]);

	return JS_NewBool(c, i && sel_is(PAGE(c), arg_int(c, a[0]), i, arg_id(c, a[2])));
}

F(m_closest)
{
	nodeid i = arg_id(c, a[1]), k;
	int h = arg_int(c, a[0]);

	for (k = i; k && PAGE(c)->d->nodes[k].type == NODE_ELEM && !shadow_node(PAGE(c)->d, k);
		k = PAGE(c)->d->nodes[k].parent)
		if (sel_is(PAGE(c), h, k, i))
			return JS_NewInt32(c, k);
	return JS_NewInt32(c, 0);
}

F(m_query)
{
	struct js_page *p = PAGE(c);
	nodeid root = arg_id(c, a[1]), k;
	int h = arg_int(c, a[0]), one = JS_ToBool(c, a[2]) > 0;
	JSValue r = JS_NewArray(c);
	uint32_t m = 0;

	if (root && p->d->nodes[root].tag == TAG_SVG)
		svg_open(p, root);
	for (k = root ? p->d->nodes[root].first : 0; k; ) {
		const struct doc *d = p->d;

		if (d->nodes[k].type == NODE_ELEM && !shadow_node(d, k) && sel_is(p, h, k, root)) {
			JS_SetPropertyUint32(c, r, m++, JS_NewInt32(c, k));
			if (one)
				break;
		}
		if (d->nodes[k].first && !shadow_node(d, k)) {
			k = d->nodes[k].first;
			continue;
		}
		while (k != root && d->nodes[k].next == 0)
			k = d->nodes[k].parent;
		k = k == root ? 0 : d->nodes[k].next;
	}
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

static int g_dump;			/* write_html for js_page_html: shadow roots too */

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
	for (k = nd->first; k; k = d->nodes[k].next) {
		if (shadow_node(d, k)) {
			/* (not in its host's HTML; the page's dump has it as it
			 * would be declared) */
			static const char open[] = "<template shadowrootmode=\"open\">";

			if (!g_dump)
				continue;
			put(o, open, sizeof open - 1);
			write_html(d, k, o, 1);
			put(o, "</template>", 11);
			continue;
		}
		write_html(d, k, o, 0);
	}
	if (!inside && nd->type == NODE_ELEM) {
		put(o, "</", 2);
		put(o, name, strlen(name));
		put(o, ">", 1);
	}
}

static void svg_open_all(struct js_page *p, nodeid id)
{
	nodeid k;

	if (p->d->nodes[id].type == NODE_ELEM && p->d->nodes[id].tag == TAG_SVG)
		svg_open(p, id);
	for (k = p->d->nodes[id].first; k; k = p->d->nodes[k].next)
		svg_open_all(p, k);
}

F(m_html)
{
	struct out o = { NULL, 0, 0, 0 };
	nodeid i = arg_id(c, a[0]);
	JSValue r;

	if (i)
		svg_open_all(PAGE(c), i);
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
		if (s == d) {
			d->attr_own = 0;	/* (they share the list) */
			d->nodes[id].data = d->nodes[k].data;
		} else {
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
		if (!shadow_node(s, j))		/* (a clone has none) */
			copy(d, id, s, j, 1);
	return id;
}

/* used(): elements and texts there are */
F(m_used)
{
	const struct doc *d = PAGE(c)->d;

	return JS_NewInt32(c, (int)(d->nnodes - 2 - d->nfree));
}

/* loose(): the tops of all that is in no page; top(id): the top of what id is in */
F(m_loose)
{
	const struct doc *d = PAGE(c)->d;
	JSValue r = JS_NewArray(c);
	unsigned long i;
	uint32_t k = 0;

	for (i = 2; i < d->nnodes; i++)
		if (d->nodes[i].type != NODE_FREE && d->nodes[i].parent == 0)
			JS_SetPropertyUint32(c, r, k++, JS_NewInt32(c, (int)i));
	return r;
}

F(m_top)
{
	nodeid i = arg_id(c, a[0]);

	while (i && PAGE(c)->d->nodes[i].parent)
		i = PAGE(c)->d->nodes[i].parent;
	return JS_NewInt32(c, i);
}

F(m_gc)
{
	JS_RunGC(JS_GetRuntime(c));
	return JS_UNDEFINED;
}

/* is a script that is still to run under id? */
static int awaited(const struct js_page *p, nodeid id)
{
	nodeid k;
	int i;

	for (i = -1; i < p->ntasks; i++)
		for (k = i < 0 ? p->now : p->tasks[i].script; k; k = p->d->nodes[k].parent)
			if (k == id)
				return 1;
	return 0;
}

static void forget(struct js_page *p, nodeid id)
{
	nodeid k;

	if (id / 8U < p->done_n / 8)
		p->done[id / 8] &= (unsigned char)~(1 << id % 8);
	for (k = p->d->nodes[id].first; k; k = p->d->nodes[k].next)
		forget(p, k);
}

/* forget(ids): nothing can reach these any more: their numbers are free */
F(m_forget)
{
	struct js_page *p = PAGE(c);
	int64_t len = 0, i;
	int any = 0;

	JS_GetLength(c, a[0], &len);
	for (i = 0; i < len; i++) {
		JSValue v = JS_GetPropertyInt64(c, a[0], i);
		nodeid id = arg_id(c, v);

		JS_FreeValue(c, v);
		if (id < 2 || p->d->nodes[id].type == NODE_FREE || p->d->nodes[id].parent
			|| awaited(p, id))
			continue;
		forget(p, id);
		doc_forget(p->d, id);
		any = 1;
	}
	if (doc_tidy(p->d) || any) {
		p->changed |= JS_TEXT | JS_NODES;	/* (all that is known by number) */
		css_touch(p->d->sheet);
	}
	return JS_UNDEFINED;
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
		svg_touched(p, i);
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

static void svg_open(struct js_page *p, nodeid id)
{
	struct doc *d = p->d, t;
	const char *s = doc_attr(d, id, ATTR_SRC), *e, *q;
	struct out o = { NULL, 0, 0, 0 };
	struct html_load *l;
	nodeid from, k;

	if (d->nodes[id].flags & NF_OPENED)
		return;
	d->nodes[id].flags |= NF_OPENED;
	if (d->nodes[id].first || s == NULL || strncmp(s, "data:image/svg+xml,", 19) != 0
		|| (s = strchr(s, '>')) == NULL)
		return;
	/* <x/> as <x></x>: to HTML, which knows none of its names, it is open */
	put(&o, "<body>", 6);
	for (s++; *s; s = e) {
		if (*s != '<') {
			e = s + strcspn(s, "<%");
			if (e > s)
				put(&o, s, (size_t)(e - s));
			if (*e == '%') {	/* (%25) */
				put(&o, "%", 1);
				e += strncmp(e, "%25", 3) == 0 ? 3 : 1;
			}
			continue;
		}
		for (e = s + 1; *e && *e != '>'; e++)
			if (*e == '"' || *e == '\'') {
				if ((q = strchr(e + 1, *e)) == NULL)
					break;
				e = q;
			}
		if (*e != '>')
			break;
		e++;
		if (e[-2] == '/') {
			put(&o, s, (size_t)(e - 2 - s));
			put(&o, "></", 3);
			put(&o, s + 1, strcspn(s + 1, " \t\r\n/>"));
			put(&o, ">", 1);
		} else if (strncmp(s, "</svg", 5) != 0 || strstr(e, "</svg"))
			put(&o, s, (size_t)(e - s));
	}
	l = xmalloc(sizeof *l);
	if (l && o.b && !o.bad && doc_init(&t, d->byte_cap) == 0) {
		t.scripts = DOC_PIECE;
		html_load_begin(l, &t, "utf-8", 0);
		html_load_feed(l, (const unsigned char *)o.b, o.n);
		html_load_end(l);
		from = first_tag(&t, 1, TAG_BODY);
		for (k = from ? t.nodes[from].first : 0; k; k = t.nodes[k].next)
			if (copy(d, id, &t, k, 1) == 0)
				break;
		doc_free(&t);
	}
	xfree(l);
	xfree(o.b);
}

/* SVG's names have capitals, which HTML forgets */
static const char *svg_case(const char *n)
{
	static const char *const w[] = { "viewBox", "linearGradient", "radialGradient", "clipPath",
		"gradientUnits", "gradientTransform", "preserveAspectRatio", "clipPathUnits",
		"patternUnits", "patternTransform", "maskUnits", "textPath", "foreignObject",
		"spreadMethod", NULL };
	int i, k;

	for (i = 0; w[i]; i++) {
		for (k = 0; n[k] && (w[i][k] | 32) == n[k]; k++)
			;
		if (n[k] == '\0' && w[i][k] == '\0')
			return w[i];
	}
	return n;
}

static void put_svg(const struct doc *d, nodeid id, struct out *o)
{
	const char *name;
	char names[2048], *s;
	nodeid k;

	if (d->nodes[id].type == NODE_TEXT) {
		put_esc(o, doc_text(d, id), 0);
		return;
	}
	if (d->nodes[id].type != NODE_ELEM)
		return;
	name = svg_case(doc_name(d, id));
	put(o, "<", 1);
	put(o, name, strlen(name));
	doc_names(d, id, names, sizeof names);
	for (s = names; *s; s += strlen(s) + 1) {
		const char *v = doc_get(d, id, s), *n = svg_case(s);

		put(o, " ", 1);
		put(o, n, strlen(n));
		put(o, "=\"", 2);
		put_esc(o, v ? v : "", 1);
		put(o, "\"", 1);
	}
	put(o, ">", 1);
	for (k = d->nodes[id].first; k; k = d->nodes[k].next)
		put_svg(d, k, o);
	put(o, "</", 2);
	put(o, name, strlen(name));
	put(o, ">", 1);
}

/* the pictures of the <svg>s that were changed */
static void svg_pictures(struct js_page *p)
{
	struct doc *d = p->d;
	unsigned long i;

	p->svgs = 0;
	for (i = 2; i < d->nnodes; i++) {
		struct out o = { NULL, 0, 0, 0 }, u = { NULL, 0, 0, 0 };
		const char *s, *e, *was;

		if (!(d->nodes[i].flags & NF_REDRAW) || !doc_connected(d, (nodeid)i))
			continue;		/* (not in the page: when it is) */
		svg_open(p, (nodeid)i);
		d->nodes[i].flags &= (unsigned short)~NF_REDRAW;
		d->nodes[i].flags |= NF_OPENED;
		put_svg(d, (nodeid)i, &o);
		put(&o, "", 1);
		put(&u, "data:image/svg+xml,", 19);
		for (s = o.b; s && *s; s = e) {
			e = s + strcspn(s, "%");
			put(&u, s, (size_t)(e - s));
			if (*e) {
				put(&u, "%25", 3);
				e++;
			}
		}
		put(&u, "", 1);
		was = doc_attr(d, (nodeid)i, ATTR_SRC);
		if (o.b && u.b && !o.bad && !u.bad && (was == NULL || strcmp(was, u.b) != 0)) {
			doc_set(d, (nodeid)i, "src", u.b);
			p->changed |= JS_TEXT | JS_NODES;
		}
		xfree(o.b);
		xfree(u.b);
	}
}

#ifdef MANX_SVG
/* --- <canvas> ------------------------------------------------------------------------- */

struct cv {
	struct canvas c;
	nodeid node;			/* 0: in no page */
	struct js_page *p;		/* NULL: the page is gone */
	struct cv *next;
};

static JSClassID cv_class;

static void cv_gone(JSRuntime *rt, JSValueConst v)
{
	struct cv *q = JS_GetOpaque(v, cv_class), **at;

	(void)rt;
	if (q == NULL)
		return;
	if (q->p)
		for (at = &q->p->cvs; *at; at = &(*at)->next)
			if (*at == q) {
				*at = q->next;
				break;
			}
	canvas_free(&q->c);
	xfree(q);
}

static const JSClassDef cv_def = { "Canvas", .finalizer = cv_gone };

static struct cv *cv_arg(JSContext *c, JSValueConst v)
{
	return JS_GetOpaque2(c, v, cv_class);
}

/* it was drawn on */
static JSValue cv_done(struct js_page *p, struct cv *q)
{
	if (q->node && !(p->changed & JS_DRAWN) && doc_connected(p->d, q->node))
		p->changed |= JS_DRAWN;
	return JS_UNDEFINED;
}

/* the numbers of a Float32Array */
static const float *floats(JSContext *c, JSValueConst v, size_t *n)
{
	size_t at = 0, len = 0, each = 0, all = 0;
	JSValue b;
	const unsigned char *d;

	*n = 0;
	if (!JS_IsObject(v))
		return NULL;
	b = JS_GetTypedArrayBuffer(c, v, &at, &len, &each);
	if (JS_IsException(b)) {
		JS_FreeValue(c, JS_GetException(c));
		return NULL;
	}
	d = JS_GetArrayBuffer(c, &all, b);
	JS_FreeValue(c, b);		/* (v has it still) */
	if (d == NULL || each != 4)
		return NULL;
	*n = len / 4;
	return (const float *)(const void *)(d + at);
}

static float num(JSContext *c, JSValueConst v)
{
	double d = 0;

	if (JS_ToFloat64(c, &d, v) < 0)
		JS_FreeValue(c, JS_GetException(c));
	return d > 1e9 ? 1e9f : d > -1e9 ? (float)d : d <= -1e9 ? -1e9f : 0;
}

/* cvnew(id, w, h): pixels for canvas id (0: for none in the page), or null */
F(m_cvnew)
{
	struct js_page *p = PAGE(c);
	struct cv *q, *o;
	JSValue v;

	if ((q = xmalloc(sizeof *q)) == NULL)
		return JS_NULL;
	memset(q, 0, sizeof *q);
	if (canvas_init(&q->c, (int)num(c, a[1]), (int)num(c, a[2])) < 0) {
		xfree(q);
		return JS_NULL;
	}
	v = JS_NewObjectClass(c, cv_class);
	if (JS_IsException(v)) {
		canvas_free(&q->c);
		xfree(q);
		return v;
	}
	q->node = arg_id(c, a[0]);
	for (o = p->cvs; o && q->node; o = o->next)
		if (o->node == q->node) {	/* (a new size: these are its pixels now) */
			q->c.version = o->c.version + 1;
			o->node = 0;
		}
	q->p = p;
	q->next = p->cvs;
	p->cvs = q;
	JS_SetOpaque(v, q);
	if (q->node && doc_connected(p->d, q->node))
		p->changed |= JS_TEXT | JS_NODES | JS_DRAWN;
	return v;
}

#define STOPS_MAX	32

/* cvpath(canvas, path, look, paint): look: stroke, even-odd, alpha, operation, width,
 * cap, join, miter limit, dash offset, dashes...; paint: a colour (R lowest), or
 * 1 linear, 2 radial, a matrix, then each stop's place, R, G, B, A */
F(m_cvpath)
{
	struct cv *q = cv_arg(c, a[0]);
	struct cv_paint paint;
	struct cv_look look;
	struct cv_stop st[STOPS_MAX];
	size_t np, nl, nc, i;
	const float *path, *l, *g;
	uint32_t col = 0;

	if (q == NULL)
		return JS_EXCEPTION;
	path = floats(c, a[1], &np);
	l = floats(c, a[2], &nl);
	if (path == NULL || l == NULL || nl < 9)
		return JS_UNDEFINED;
	memset(&paint, 0, sizeof paint);
	if ((g = floats(c, a[3], &nc)) != NULL && nc >= 7) {
		paint.kind = (int)g[0];
		memcpy(paint.xf, g + 1, sizeof paint.xf);
		for (i = 7; i + 5 <= nc && paint.nstops < STOPS_MAX; i += 5) {
			st[paint.nstops].at = g[i];
			st[paint.nstops++].rgba = (unsigned long)(g[i + 1]) | (unsigned long)(g[i + 2]) << 8
				| (unsigned long)(g[i + 3]) << 16 | (unsigned long)(g[i + 4]) << 24;
		}
		paint.stops = st;
	} else {
		JS_ToUint32(c, &col, a[3]);
		paint.rgba = col;
	}
	memset(&look, 0, sizeof look);
	look.stroke = l[0] != 0;
	look.evenodd = l[1] != 0;
	look.alpha = l[2];
	look.op = (int)l[3];
	look.width = l[4];
	look.cap = (int)l[5];
	look.join = (int)l[6];
	look.miter = l[7];
	look.dash_at = l[8];
	look.dash = l + 9;
	look.ndash = (int)(nl - 9);
	canvas_path(&q->c, path, np, &paint, &look);
	return cv_done(PAGE(c), q);
}

/* cvrect(canvas, x, y, w, h, colour, alpha, operation): true, or false: as a path */
F(m_cvrect)
{
	struct cv *q = cv_arg(c, a[0]);
	uint32_t col = 0;

	if (q == NULL)
		return JS_EXCEPTION;
	JS_ToUint32(c, &col, a[5]);
	if (!canvas_rect(&q->c, num(c, a[1]), num(c, a[2]), num(c, a[3]), num(c, a[4]), col,
		num(c, a[6]), (int)num(c, a[7])))
		return JS_FALSE;
	cv_done(PAGE(c), q);
	return JS_TRUE;
}

/* cvclip(canvas, path or null, evenodd) */
F(m_cvclip)
{
	struct cv *q = cv_arg(c, a[0]);
	static const float none[1] = { 3 };
	size_t np;
	const float *path;

	if (q == NULL)
		return JS_EXCEPTION;
	if (JS_IsNull(a[1])) {
		canvas_clip(&q->c, NULL, 0, 0);
		return JS_UNDEFINED;
	}
	path = floats(c, a[1], &np);
	canvas_clip(&q->c, path && np ? path : none, path && np ? np : 1, JS_ToBool(c, a[2]));
	return JS_UNDEFINED;
}

/* cvdraw(canvas, another or a picture's id, part, matrix, alpha, operation, smooth):
 * [w, h] of it, or null: it isn't there; with no part: only that */
F(m_cvdraw)
{
	struct js_page *p = PAGE(c);
	struct cv *q = cv_arg(c, a[0]), *from = NULL;
	const unsigned char *px;
	unsigned char *own = NULL;
	const float *part, *m;
	size_t n1, n2;
	int w = 0, h = 0;
	JSValue r;

	if (q == NULL)
		return JS_EXCEPTION;
	if (JS_IsObject(a[1])) {
		if ((from = cv_arg(c, a[1])) == NULL)
			return JS_EXCEPTION;
		w = from->c.w;
		h = from->c.h;
		px = from->c.px;
		if (from == q) {		/* (itself: as it was) */
			if ((own = xmalloc((size_t)w * (size_t)h * 4)) != NULL)
				memcpy(own, px, (size_t)w * (size_t)h * 4);
			px = own;
		}
	} else
		px = own = p->h.pixels && arg_id(c, a[1]) ? p->h.pixels(p->h.ctx, arg_id(c, a[1]), &w, &h) : NULL;
	if (px == NULL)
		return JS_NULL;
	part = floats(c, a[2], &n1);
	m = floats(c, a[3], &n2);
	if (part && m && n1 >= 4 && n2 >= 6) {
		canvas_picture(&q->c, px, w, h, part, m, num(c, a[4]), (int)num(c, a[5]), JS_ToBool(c, a[6]));
		cv_done(p, q);
	}
	xfree(own);
	r = JS_NewArray(c);
	JS_SetPropertyUint32(c, r, 0, JS_NewInt32(c, w));
	JS_SetPropertyUint32(c, r, 1, JS_NewInt32(c, h));
	return r;
}

/* cvget(canvas, x, y, w, h): their bytes, as an ArrayBuffer */
F(m_cvget)
{
	struct cv *q = cv_arg(c, a[0]);
	int32_t v[4] = { 0, 0, 0, 0 };
	unsigned char *b;
	JSValue r;
	int i, y;

	if (q == NULL)
		return JS_EXCEPTION;
	for (i = 0; i < 4; i++)
		JS_ToInt32(c, &v[i], a[i + 1]);
	if (v[2] < 1 || v[3] < 1 || (long)v[2] > CANVAS_MAX / v[3]
		|| (b = xmalloc((size_t)v[2] * (size_t)v[3] * 4)) == NULL)
		return JS_NULL;
	memset(b, 0, (size_t)v[2] * (size_t)v[3] * 4);
	for (y = 0; y < v[3]; y++) {
		long sy = (long)v[1] + y, l = v[0] < 0 ? -(long)v[0] : 0, e = (long)q->c.w - v[0];

		if (e > v[2])
			e = v[2];
		if (sy >= 0 && sy < q->c.h && l < e)
			memcpy(b + ((size_t)y * (size_t)v[2] + (size_t)l) * 4,
				q->c.px + ((size_t)sy * (size_t)q->c.w + (size_t)(v[0] + l)) * 4, (size_t)(e - l) * 4);
	}
	r = JS_NewArrayBufferCopy(c, b, (size_t)v[2] * (size_t)v[3] * 4);
	xfree(b);
	return r;
}

/* cvput(canvas, Uint8ClampedArray, w, x, y, left, top, right, bottom): those of its
 * pixels, x and y where its first goes */
F(m_cvput)
{
	struct cv *q = cv_arg(c, a[0]);
	int32_t v[7] = { 0, 0, 0, 0, 0, 0, 0 };
	size_t at = 0, len = 0, each = 0, all = 0;
	const unsigned char *d;
	JSValue b;
	int i;
	long x, y;

	if (q == NULL)
		return JS_EXCEPTION;
	for (i = 0; i < 7; i++)
		JS_ToInt32(c, &v[i], a[i + 2]);
	b = JS_GetTypedArrayBuffer(c, a[1], &at, &len, &each);
	if (JS_IsException(b))
		return b;
	d = JS_GetArrayBuffer(c, &all, b);
	JS_FreeValue(c, b);
	if (d == NULL || v[0] < 1)
		return JS_UNDEFINED;
	for (y = v[4] < 0 ? 0 : v[4]; y < v[6]; y++)
		for (x = v[3] < 0 ? 0 : v[3]; x < v[5] && x < v[0]; x++) {
			size_t o = ((size_t)y * (size_t)v[0] + (size_t)x) * 4;
			long tx = x + v[1], ty = y + v[2];

			if (o + 4 > len)
				goto out;
			if (tx >= 0 && ty >= 0 && tx < q->c.w && ty < q->c.h)
				memcpy(q->c.px + ((size_t)ty * (size_t)q->c.w + (size_t)tx) * 4, d + at + o, 4);
		}
out:
	q->c.version++;
	return cv_done(PAGE(c), q);
}

/* cvtext(style, size, text, true): its outline, a Float32Array's buffer; without
 * the last, how wide it is */
F(m_cvtext)
{
	struct js_page *p = PAGE(c);
	int32_t style = 0;
	const unsigned char *f;
	const char *s;
	float *path;
	size_t np = 0;
	JSValue r;

	JS_ToInt32(c, &style, a[0]);
	if ((s = JS_ToCString(c, a[2])) == NULL)
		return JS_EXCEPTION;
	f = p->h.font ? p->h.font(p->h.ctx, style) : NULL;
	if (!JS_ToBool(c, a[3]))
		/* (without a font: as good a guess as any) */
		r = JS_NewFloat64(c, f ? (double)canvas_text_width(f, num(c, a[1]), s)
			: (double)strlen(s) * (double)num(c, a[1]) / 2);
	else {
		path = canvas_text(f, num(c, a[1]), s, &np);
		r = path && np ? JS_NewArrayBufferCopy(c, (const uint8_t *)path, np * sizeof *path) : JS_NULL;
		xfree(path);
	}
	JS_FreeCString(c, s);
	return r;
}

/* cvpng(canvas): a PNG file's bytes */
F(m_cvpng)
{
	struct cv *q = cv_arg(c, a[0]);
	size_t len = 0;
	unsigned char *b;
	JSValue r;

	if (q == NULL)
		return JS_EXCEPTION;
	b = canvas_png(&q->c, &len);
	r = b ? JS_NewArrayBufferCopy(c, b, len) : JS_NULL;
	xfree(b);
	return r;
}

static void cv_setup(JSContext *c)
{
	JSRuntime *rt = JS_GetRuntime(c);

	JS_NewClassID(rt, &cv_class);
	if (!JS_IsRegisteredClass(rt, cv_class))
		JS_NewClass(rt, cv_class, &cv_def);
}

static void cv_leave(struct js_page *p)
{
	struct cv *q;

	for (q = p->cvs; q; q = q->next)
		q->p = NULL;
	p->cvs = NULL;
}

const unsigned char *js_page_canvas(const struct js_page *p, nodeid id, int *w, int *h,
	unsigned long *version)
{
	const struct cv *q;

	for (q = p ? p->cvs : NULL; q; q = q->next)
		if (q->node == id) {
			*w = q->c.w;
			*h = q->c.h;
			*version = q->c.version + 1;
			return q->c.px;
		}
	return NULL;
}
#else
#define cv_setup(c)	((void)0)
#define cv_leave(p)	((void)0)

const unsigned char *js_page_canvas(const struct js_page *p, nodeid id, int *w, int *h,
	unsigned long *version)
{
	(void)p;
	(void)id;
	(void)w;
	(void)h;
	(void)version;
	return NULL;
}
#endif

/* color(name): a colour's name, or #rgb: 0xRRGGBB, or -1 */
F(m_color)
{
	const char *s = JS_ToCString(c, a[0]);
	unsigned long rgb = 0;
	int ok = s && css_attr_color(s, &rgb);

	JS_FreeCString(c, s);
	return JS_NewInt32(c, ok ? (int32_t)(rgb & 0xFFFFFFUL) : -1);
}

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

F(m_ws_open)
{
	struct js_page *p = PAGE(c);
	const char *url = JS_ToCString(c, a[1]), *protocols = JS_ToCString(c, a[2]);
	int32_t id = 0;
	int ok = 0;

	JS_ToInt32(c, &id, a[0]);
	if (url && protocols && p->h.ws_open)
		ok = p->h.ws_open(p->h.ctx, id, url, protocols) == 0;
	JS_FreeCString(c, url);
	JS_FreeCString(c, protocols);
	return JS_NewBool(c, ok);
}

F(m_ws_send)
{
	struct js_page *p = PAGE(c);
	int32_t id = 0, binary = 0;
	int ok = 0;

	JS_ToInt32(c, &id, a[0]);
	JS_ToInt32(c, &binary, a[1]);
	if (p->h.ws_send == NULL)
		return JS_FALSE;
	if (binary) {
		size_t n = 0;
		uint8_t *b = JS_GetArrayBuffer(c, &n, a[2]);

		if (b == NULL)
			return JS_EXCEPTION;
		ok = p->h.ws_send(p->h.ctx, id, 1, b, n) == 0;
	} else {
		size_t n = 0;
		const char *t = JS_ToCStringLen(c, &n, a[2]);

		if (t == NULL)
			return JS_EXCEPTION;
		ok = p->h.ws_send(p->h.ctx, id, 0, t, n) == 0;
		JS_FreeCString(c, t);
	}
	return JS_NewBool(c, ok);
}

F(m_ws_close)
{
	struct js_page *p = PAGE(c);
	const char *reason = JS_ToCString(c, a[2]);
	int32_t id = 0, code = 0;

	JS_ToInt32(c, &id, a[0]);
	JS_ToInt32(c, &code, a[1]);
	if (reason && p->h.ws_close)
		p->h.ws_close(p->h.ctx, id, code, reason);
	JS_FreeCString(c, reason);
	return JS_UNDEFINED;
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

/* a promise rejected with nobody to catch it: kept, and said in the log when
 * the run ends, unless a handler came by then (as a browser's console does) */
static void rejected(JSContext *c, JSValueConst promise, JSValueConst reason, bool is_handled,
	void *opaque)
{
	struct js_page *p = opaque;
	void *ptr = JS_VALUE_GET_PTR(promise);
	const char *s, *w = NULL;
	JSValue st;
	char line[1200];
	int i;

	if (is_handled) {
		for (i = 0; i < p->nrej; i++)
			if (p->rej[i].ptr == ptr) {
				xfree(p->rej[i].msg);
				p->rej[i] = p->rej[--p->nrej];
				break;
			}
		return;
	}
	if (p->h.log == NULL)
		return;
	if (p->nrej == p->rej_cap) {
		int cap = p->rej_cap ? 2 * p->rej_cap : 8;
		struct rej *q = xrealloc(p->rej, (size_t)cap * sizeof *q);

		if (q == NULL)
			return;
		p->rej = q;
		p->rej_cap = cap;
	}
	s = JS_ToCString(c, reason);
	st = JS_IsObject(reason) ? JS_GetPropertyStr(c, reason, "stack") : JS_UNDEFINED;
	if (JS_IsString(st))
		w = JS_ToCString(c, st);
	snprintf(line, sizeof line, "(unhandled rejection) %s%s%s", s ? s : "an error",
		w && *w ? "\n" : "", w ? w : "");
	JS_FreeCString(c, s);
	JS_FreeCString(c, w);
	JS_FreeValue(c, st);
	if ((p->rej[p->nrej].msg = xstrdup(line)) != NULL) {
		p->rej[p->nrej].ptr = ptr;
		p->nrej++;
	}
}

static void rej_flush(struct js_page *p)
{
	int i;

	for (i = 0; i < p->nrej; i++) {
		if (p->h.log)
			p->h.log(p->h.ctx, p->rej[i].msg);
		xfree(p->rej[i].msg);
	}
	p->nrej = 0;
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
		rej_flush(p);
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

/* --- modules ------------------------------------------------------------------------
 * The engine wants a module's file the moment it is asked for, and getting it takes
 * a while. So a file is looked through for what it imports as soon as it is there,
 * and nothing is run before all of that is, too. What the search didn't see is
 * found when the engine asks: that try is given up, and made again later. */

#define MODS_MAX	2000
#define TRIES		60

/* <base href>, or the page */
static void find_base(struct js_page *p)
{
	unsigned long i;
	struct url page;
	const char *h;

	if (url_parse(p->url, &page) != URL_OK)
		memset(&page, 0, sizeof page);
	p->base = page;
	for (i = 2; i < p->d->nnodes; i++)
		if (p->d->nodes[i].type == NODE_ELEM && p->d->nodes[i].tag == TAG_BASE
			&& (h = doc_attr(p->d, (nodeid)i, ATTR_HREF)) != NULL) {
			if (url_resolve(&page, h, &p->base) < 0)
				p->base = page;
			return;
		}
}

/* is it a URL's beginning (or a bare name, which only an import map knows)? */
static int url_like(const char *s)
{
	return *s == '/' || strncmp(s, "./", 2) == 0 || strncmp(s, "../", 3) == 0
		|| strncmp(s, "https:", 6) == 0 || strncmp(s, "http:", 5) == 0
		|| strncmp(s, "file:", 5) == 0;
}

static int full(const struct url *base, const char *s, char *out)
{
	static struct url u;

	return url_like(s) && url_resolve(base, s, &u) >= 0
		&& url_format(&u, out, URL_MAX, 0) >= 0;
}

/* what spec means in the module at base: its URL to out (URL_MAX), 0; -1 */
static int resolve(struct js_page *p, const char *base, const char *spec, char *out)
{
	static struct url b;
	JSContext *c = p->c;
	JSValue v;
	const char *s;
	int is = 0, ok = 0;

	if (strlen(spec) >= URL_MAX)
		return -1;
	if (base == NULL || !url_like(base) || url_parse(base, &b) != URL_OK)
		b = p->base;		/* (an inline script's) */
	if (full(&b, spec, out) == 0) {
		if (url_like(spec))
			return -1;
		snprintf(out, URL_MAX, "%s", spec);
	} else
		is = 1;
	if (JS_IsUndefined(p->imap))
		return is ? 0 : -1;
	v = JS_GetPropertyStr(c, p->imap, out);
	if (JS_IsString(v) && (s = JS_ToCString(c, v)) != NULL) {
		snprintf(out, URL_MAX, "%s", s);
		JS_FreeCString(c, s);
		ok = 1;
	} else {
		int64_t n = 0, i;
		size_t best = 0;
		static char to[URL_MAX];

		JS_GetLength(c, p->prefix, &n);
		for (i = 0; i < n; i++) {
			JSValue k = JS_GetPropertyInt64(c, p->prefix, i);

			if ((s = JS_ToCString(c, k)) != NULL) {
				size_t l = strlen(s);

				if (l > best && strncmp(out, s, l) == 0) {
					JSValue t = JS_GetPropertyStr(c, p->imap, s);
					const char *ts = JS_ToCString(c, t);

					if (ts) {
						snprintf(to, sizeof to, "%s%s", ts, out + l);
						best = l;
					}
					JS_FreeCString(c, ts);
					JS_FreeValue(c, t);
				}
				JS_FreeCString(c, s);
			}
			JS_FreeValue(c, k);
		}
		if (best) {
			strcpy(out, to);
			ok = 1;
		}
	}
	JS_FreeValue(c, v);
	return ok || is ? 0 : -1;
}

/* <script type=importmap>: names and what they stand for, both made full URLs */
static void import_map(struct js_page *p, nodeid id)
{
	static char k1[URL_MAX], v1[URL_MAX];
	JSContext *c = p->c;
	struct out o = { NULL, 0, 0, 0 };
	JSPropertyEnum *e = NULL;
	uint32_t n = 0, i;
	unsigned was = begin(p);
	JSValue j, m;
	int64_t np = 0;

	write_html(p->d, id, &o, 1);
	put(&o, "", 1);
	j = o.b ? JS_ParseJSON(c, o.b, o.n - 1, "<import map>") : JS_UNDEFINED;
	xfree(o.b);
	if (JS_IsException(j))
		complain(p);
	if (JS_IsObject(j)) {
		if (JS_IsUndefined(p->imap)) {
			p->imap = JS_NewObjectProto(c, JS_NULL);
			p->prefix = JS_NewArray(c);
		}
		JS_GetLength(c, p->prefix, &np);
		m = JS_GetPropertyStr(c, j, "imports");
		if (JS_IsObject(m) && JS_GetOwnPropertyNames(c, &e, &n, m,
			JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY) == 0) {
			for (i = 0; i < n; i++) {
				const char *k = JS_AtomToCString(c, e[i].atom);
				JSValue v = JS_GetProperty(c, m, e[i].atom);
				const char *s = JS_IsString(v) ? JS_ToCString(c, v) : NULL;

				if (k && s && strlen(k) < URL_MAX && full(&p->base, s, v1)) {
					if (!full(&p->base, k, k1))
						strcpy(k1, k);
					JS_SetPropertyStr(c, p->imap, k1, JS_NewString(c, v1));
					if (*k1 && k1[strlen(k1) - 1] == '/')
						JS_SetPropertyInt64(c, p->prefix, np++, JS_NewString(c, k1));
				}
				JS_FreeCString(c, k);
				JS_FreeCString(c, s);
				JS_FreeValue(c, v);
			}
			JS_FreePropertyEnum(c, e, n);
		}
		JS_FreeValue(c, m);
	}
	JS_FreeValue(c, j);
	end(p, was);
}

static struct mod *mod_find(struct js_page *p, const char *url)
{
	int i;

	for (i = 0; i < p->nmods; i++)
		if (strcmp(p->mods[i].url, url) == 0)
			return &p->mods[i];
	return NULL;
}

/* url is needed: wanted, if it isn't known */
static struct mod *mod_want(struct js_page *p, const char *url)
{
	struct mod *m = mod_find(p, url);

	if (m) {
		if (m->st == M_USED && m->text == NULL)
			m->st = M_WANT;		/* (asked for again) */
		return m;
	}
	if (p->nmods == MODS_MAX)
		return NULL;
	if (p->nmods == p->mods_cap) {
		int cap = p->mods_cap ? 2 * p->mods_cap : 32;
		struct mod *q = xrealloc(p->mods, (size_t)cap * sizeof *q);

		if (q == NULL)
			return NULL;
		p->mods = q;
		p->mods_cap = cap;
	}
	m = &p->mods[p->nmods];
	memset(m, 0, sizeof *m);
	if ((m->url = xstrdup(url)) == NULL)
		return NULL;
	m->st = M_WANT;
	p->nmods++;
	return m;
}

static int word(char ch)
{
	return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9')
		|| ch == '_' || ch == '$' || ch == '.' || (unsigned char)ch >= 128;
}

/* What text (NUL past its end) imports, wanted: each from "x" and import "x". One
 * in a string or a comment too many does no harm. */
static void look(struct js_page *p, const char *base, const char *text)
{
	static char spec[URL_MAX], url[URL_MAX];
	static const char *const w[2] = { "from", "import" };
	const char *s, *e;
	int i;

	for (i = 0; i < 2; i++)
		for (s = text; (s = strstr(s, w[i])) != NULL; ) {
			const char *at = s;
			char q;

			s += strlen(w[i]);
			if (at > text && word(at[-1]))
				continue;
			while (*s == ' ' || *s == '\n' || *s == '\r' || *s == '\t')
				s++;
			if ((q = *s) != '"' && q != '\'')
				continue;
			for (e = s + 1; *e && *e != q && *e != '\n' && e - s < URL_MAX; e++)
				;
			if (*e != q || e == s + 1)
				continue;
			memcpy(spec, s + 1, (size_t)(e - s - 1));
			spec[e - s - 1] = '\0';
			s = e + 1;
			if (resolve(p, base, spec, url) == 0)
				mod_want(p, url);
		}
}

int js_data_url(const char *url, size_t max, char **out, size_t *n)
{
	const char *p, *comma;
	size_t len, k, i;
	int b64;
	char *b;

	if (strncmp(url, "data:", 5) != 0 || (comma = strchr(url + 5, ',')) == NULL)
		return -1;
	p = comma + 1;
	b64 = comma - url >= 12 && strncmp(comma - 7, ";base64", 7) == 0;
	len = strlen(p);
	if (len > max || (b = xmalloc(len + 1)) == NULL)
		return -1;
	if (b64) {
		/* RFC 4648, padding and whitespace passed over */
		unsigned long acc = 0;
		int bits = 0;

		for (i = 0, k = 0; i < len; i++) {
			int ch = (unsigned char)p[i], v;

			if (ch >= 'A' && ch <= 'Z')
				v = ch - 'A';
			else if (ch >= 'a' && ch <= 'z')
				v = ch - 'a' + 26;
			else if (ch >= '0' && ch <= '9')
				v = ch - '0' + 52;
			else if (ch == '+' || ch == '-')
				v = 62;
			else if (ch == '/' || ch == '_')
				v = 63;
			else
				continue;
			acc = acc << 6 | (unsigned long)v;
			bits += 6;
			if (bits >= 8) {
				bits -= 8;
				b[k++] = (char)(acc >> bits & 0xFF);
			}
		}
	} else {
		for (i = 0, k = 0; i < len; i++) {
			if (p[i] == '%' && i + 2 < len && isxdigit((unsigned char)p[i + 1])
				&& isxdigit((unsigned char)p[i + 2])) {
				char h[3];

				h[0] = p[i + 1];
				h[1] = p[i + 2];
				h[2] = '\0';
				b[k++] = (char)strtol(h, NULL, 16);
				i += 2;
			} else
				b[k++] = p[i];
		}
	}
	b[k] = '\0';
	*out = b;
	*n = k;
	return 0;
}

#define DATA_MODULE_MAX	(4UL * 1024 * 1024)

static char *m_normalize(JSContext *c, const char *base, const char *name, void *o)
{
	static char url[URL_MAX];

	if (strncmp(name, "data:", 5) == 0)
		return js_strdup(c, name);	/* (its own text: nothing to fetch) */
	if (resolve(o, base, name, url) < 0) {
		JS_ThrowTypeError(c, "no module is known as \"%.200s\"", name);
		return NULL;
	}
	return js_strdup(c, url);
}

/* two sums of b, for telling texts apart (no defence: a key has the URL, too) */
static void sums(const unsigned char *b, size_t n, unsigned *x, unsigned *y)
{
	unsigned p = 2166136261U, q = 5381;
	size_t i;

	for (i = 0; i < n; i++) {
		p = (p ^ b[i]) * 16777619U;
		q = (q << 5) + q + b[i];
	}
	*x = p;
	*y = q ^ q >> 15;
}

#define CODE_LEAST	1500		/* shorter ones are read as fast as looked for */

/* sum: of a kept script (b, n bytes) and the key it is kept by, so that neither a
 * damaged one is taken nor another's */
static void kept_sum(const char *key, const unsigned char *b, size_t n, unsigned *sum)
{
	unsigned x, y;

	sums((const unsigned char *)key, strlen(key), &x, &y);
	sums(b, n, &sum[0], &sum[1]);
	sum[0] ^= x;
	sum[1] += y;
}

/* text (n bytes, NUL after them), from the URL name, read by the engine but not
 * run: kept from last time, or now, and kept for the next. (Reading a module reads
 * those it imports, by way of this again: nothing static here.) */
static JSValue compiled(struct js_page *p, const char *text, size_t n, const char *name, int type)
{
	JSContext *c = p->c;
	unsigned x, y, sum[2], was[2];
	unsigned char *b;
	char *key = NULL;
	size_t bn, kn;
	JSValue f;

	if (n >= CODE_LEAST && p->h.code_get && p->h.code_put
		&& (strncmp(name, "https:", 6) == 0 || strncmp(name, "http:", 5) == 0)
		&& (key = xmalloc(kn = strlen(name) + 100)) != NULL) {
		sums((const unsigned char *)text, n, &x, &y);
		snprintf(key, kn, "manx-code:%s:%d:%d:%08x%08x:%lu:%s", JS_GetVersion(),
			(int)sizeof(void *), type, x, y, (unsigned long)n, name);
		if ((b = p->h.code_get(p->h.ctx, key, &bn)) != NULL) {
			f = JS_UNDEFINED;
			if (bn > 8) {
				kept_sum(key, b, bn - 8, sum);
				memcpy(was, b + bn - 8, 8);
				if (sum[0] == was[0] && sum[1] == was[1])
					f = JS_ReadObject(c, b, bn - 8, JS_READ_OBJ_BYTECODE);
			}
			xfree(b);
			if (JS_IsException(f))
				JS_FreeValue(c, JS_GetException(c));
			else if (!JS_IsUndefined(f)) {
				xfree(key);
				return f;
			}
		}
	}
	f = JS_Eval(c, text, n, name, type | JS_EVAL_FLAG_COMPILE_ONLY);
	if (key && !JS_IsException(f)) {
		uint8_t *o = JS_WriteObject(c, &bn, f, JS_WRITE_OBJ_BYTECODE
			| JS_WRITE_OBJ_STRIP_SOURCE);

		if (o == NULL)
			JS_FreeValue(c, JS_GetException(c));
		else {
			if ((b = xmalloc(bn + 8)) != NULL) {
				memcpy(b, o, bn);
				kept_sum(key, b, bn, sum);
				memcpy(b + bn, sum, 8);
				p->h.code_put(p->h.ctx, key, name, b, bn + 8);
				xfree(b);
			}
			js_free(c, o);
		}
	}
	xfree(key);
	return f;
}

static JSModuleDef *m_load(JSContext *c, const char *name, void *o)
{
	struct js_page *p = o;
	struct mod *m;
	JSModuleDef *def;
	JSValue f, meta;

	if (strncmp(name, "data:", 5) == 0) {
		/* a data: URL module: compiled from the URL itself */
		char *text;
		size_t n;

		if (js_data_url(name, DATA_MODULE_MAX, &text, &n) < 0) {
			JS_ThrowTypeError(c, "the module %.100s... can't be read", name);
			return NULL;
		}
		f = compiled(p, text, n, "data:", JS_EVAL_TYPE_MODULE);
		xfree(text);
		if (JS_IsException(f))
			return NULL;
		def = JS_VALUE_GET_PTR(f);
		JS_FreeValue(c, f);
		meta = JS_GetImportMeta(c, def);
		if (JS_IsObject(meta))
			JS_SetPropertyStr(c, meta, "url", JS_NewString(c, name));
		JS_FreeValue(c, meta);
		return def;
	}
	m = mod_want(p, name);
	if (m == NULL || m->st == M_FAILED || m->st == M_WANT) {
		if (m && m->st == M_WANT)
			p->missed = 1;
		JS_ThrowTypeError(c, "the module %.300s can't be had", name);
		return NULL;
	}
	f = compiled(p, m->text, m->n, name, JS_EVAL_TYPE_MODULE);
	if (JS_IsException(f))
		return NULL;
	def = JS_VALUE_GET_PTR(f);
	JS_FreeValue(c, f);		/* (the engine's list has it) */
	meta = JS_GetImportMeta(c, def);
	if (JS_IsObject(meta))
		JS_SetPropertyStr(c, meta, "url", JS_NewString(c, name));
	JS_FreeValue(c, meta);
	return def;
}

static struct task *task_new(struct js_page *p)
{
	struct task *t;

	if (p->ntasks == p->tasks_cap) {
		int cap = p->tasks_cap ? 2 * p->tasks_cap : 16;

		if ((t = xrealloc(p->tasks, (size_t)cap * sizeof *t)) == NULL)
			return NULL;
		p->tasks = t;
		p->tasks_cap = cap;
	}
	t = &p->tasks[p->ntasks++];
	memset(t, 0, sizeof *t);
	t->token = JS_UNDEFINED;
	return t;
}

static void task_free(struct task *t)
{
	xfree(t->base);
	xfree(t->name);
	xfree(t->text);
}

/* import(name) in the script at base */
static void m_import(JSContext *c, const char *base, const char *name, JSValue token,
	JSValueConst attrs, void *o)
{
	static char url[URL_MAX];
	struct js_page *p = o;
	struct task *t;

	if (strncmp(name, "data:", 5) == 0) {
		/* (its text is in the name: a task, no fetching) */
		if ((t = task_new(p)) == NULL)
			JS_ThrowTypeError(c, "no memory");
		else {
			t->base = xstrdup(base);
			t->name = xstrdup(name);
			t->token = token;
			return;
		}
	} else if (resolve(p, base, name, url) < 0)
		JS_ThrowTypeError(c, "no module is known as \"%.200s\"", name);
	else if ((t = task_new(p)) == NULL)
		JS_ThrowTypeError(c, "no memory");
	else {
		t->base = xstrdup(base);
		t->name = xstrdup(url);
		t->token = token;
		mod_want(p, url);
		return;
	}
	JS_FinishDynamicImport(c, token, JS_EXCEPTION, JS_GetException(c));
}

/* <script type=module>: it waits for its files */
static void module_script(struct js_page *p, nodeid id)
{
	static char url[URL_MAX];
	const char *src = doc_attr(p->d, id, ATTR_SRC);
	struct task *t = task_new(p);

	if (t == NULL)
		return;
	t->script = id;
	if (src && strncmp(src, "data:", 5) == 0) {
		t->name = xstrdup(src);		/* (its text is the name: nothing to fetch) */
	} else if (src && *src) {
		static struct url u;

		if (url_resolve(&p->base, src, &u) < 0 || url_format(&u, url, sizeof url, 0) < 0)
			snprintf(url, sizeof url, "%.1000s", src);
		t->name = xstrdup(url);
		mod_want(p, url);
	} else {
		struct out o = { NULL, 0, 0, 0 };

		write_html(p->d, id, &o, 1);
		put(&o, "", 1);
		t->text = o.b;
		t->n = o.n ? o.n - 1 : 0;
		if (o.b)
			look(p, NULL, o.b);
	}
}

int js_page_html(struct js_page *p, const char *path)
{
	struct out o = { NULL, 0, 0, 0 };
	FILE *f;

	if (p == NULL || p->d == NULL)
		return -1;
	g_dump = 1;
	write_html(p->d, 1, &o, 1);
	g_dump = 0;
	if (o.b == NULL || (f = fopen(path, "wb")) == NULL) {
		xfree(o.b);
		return -1;
	}
	fwrite(o.b, 1, o.n, f);
	fclose(f);
	xfree(o.b);
	return 0;
}

const char *js_page_wants(const struct js_page *p)
{
	int i;

	for (i = 0; i < p->nmods; i++)
		if (p->mods[i].st == M_WANT)
			return p->mods[i].url;
	return NULL;
}

int js_page_busy(const struct js_page *p)
{
	return p->ntasks > 0 || js_page_wants(p) != NULL;
}

int js_page_waiting(const struct js_page *p)
{
	int i, n = 0;

	for (i = 0; i < p->nmods; i++)
		n += p->mods[i].st == M_WANT;
	return n;
}

void js_page_module(struct js_page *p, const char *url, const char *text, size_t n)
{
	struct mod *m = mod_find(p, url);
	unsigned was;

	if (m == NULL)
		return;
	xfree(m->text);
	m->text = text ? xmalloc(n + 1) : NULL;
	if (m->text == NULL) {
		m->st = M_FAILED;
		return;
	}
	memcpy(m->text, text, n);
	m->text[n] = '\0';
	m->n = n;
	m->st = M_HAVE;
	was = begin(p);
	{
		/* (the table may move: not m from here) */
		char *t = m->text, *u = m->url;

		look(p, u, t);
	}
	end(p, was);
}

/* run task t: 0 a file is missing after all */
static int task_run(struct js_page *p, struct task *t)
{
	JSContext *c = p->c;
	JSValue r, v[3];

	p->missed = 0;
	if (t->script && t->text) {
		char name[80];

		snprintf(name, sizeof name, "<script %u>", (unsigned)t->script);
		r = JS_Eval(c, t->text, t->n, name, JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
		if (!JS_IsException(r)) {
			JSValue meta = JS_GetImportMeta(c, JS_VALUE_GET_PTR(r));

			if (JS_IsObject(meta))
				JS_SetPropertyStr(c, meta, "url", JS_NewString(c, p->url));
			JS_FreeValue(c, meta);
			if (JS_ResolveModule(c, r) < 0) {
				JS_FreeValue(c, r);
				r = JS_EXCEPTION;
			} else
				r = JS_EvalFunction(c, r);
		}
	} else
		r = JS_LoadModule(c, NULL, t->name, JS_UNDEFINED);
	if (p->missed && ++t->tries < TRIES) {
		if (JS_IsException(r))
			JS_FreeValue(c, JS_GetException(c));
		JS_FreeValue(c, r);
		return 0;
	}
	if (!t->script) {
		JS_FinishDynamicImport(c, t->token, r, JS_IsException(r) ? JS_GetException(c)
			: JS_UNDEFINED);
		return 1;
	}
	v[0] = JS_NewInt32(c, t->script);
	if (JS_IsException(r)) {
		v[1] = JS_UNDEFINED;
		v[2] = JS_GetException(c);
	} else {
		v[1] = r;
		v[2] = JS_UNDEFINED;
	}
	JS_FreeValue(c, call(p, "module", 3, v));
	return 1;
}

int js_page_modules(struct js_page *p)
{
	struct task t;
	unsigned was;
	int i;

	if (p->ntasks == 0 || js_page_wants(p))
		return 0;
	t = p->tasks[0];
	memmove(p->tasks, p->tasks + 1, (size_t)--p->ntasks * sizeof t);
	was = begin(p);
	if (!task_run(p, &t)) {
		/* (its place is the first still) */
		if (task_new(p)) {
			memmove(p->tasks + 1, p->tasks, (size_t)(p->ntasks - 1) * sizeof t);
			p->tasks[0] = t;
			end(p, was);
			return 1;
		}
		if (!t.script)
			JS_FinishDynamicImport(p->c, t.token, JS_EXCEPTION, JS_UNDEFINED);
	}
	task_free(&t);
	end(p, was);
	if (p->ntasks == 0)
		for (i = 0; i < p->nmods; i++)
			if (p->mods[i].st == M_HAVE) {
				/* (the engine has what it is; asked for again, it is
				 * fetched again) */
				xfree(p->mods[i].text);
				p->mods[i].text = NULL;
				p->mods[i].st = M_USED;
			}
	return 1;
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
		{ "connected", m_connected, 1 }, { "within", m_within, 2 }, { "get", m_get, 2 }, { "set", m_set, 3 }, { "style", m_style, 3 }, { "color", m_color, 1 },
#ifdef MANX_SVG
		{ "cvnew", m_cvnew, 3 }, { "cvpath", m_cvpath, 4 }, { "cvrect", m_cvrect, 8 }, { "cvclip", m_cvclip, 3 },
		{ "cvdraw", m_cvdraw, 7 }, { "cvget", m_cvget, 5 }, { "cvput", m_cvput, 9 }, { "cvtext", m_cvtext, 4 },
		{ "cvpng", m_cvpng, 1 },
#endif
		{ "names", m_names, 1 }, { "hasClass", m_has_class, 2 }, { "find", m_find, 3 },
		{ "html", m_html, 1 }, { "clone", m_clone, 2 }, { "parse", m_parse, 2 },
		{ "log", m_log, 1 }, { "now", m_now, 0 }, { "go", m_go, 1 }, { "submit", m_submit, 1 },
		{ "title", m_title, 1 }, { "ask", m_ask, 2 }, { "cookie", m_cookie, 0 },
		{ "field", m_field, 2 }, { "window", m_window, 0 }, { "box", m_box, 1 },
		{ "scroll", m_scroll, 1 }, { "focus", m_focus, 1 }, { "listen", m_listen, 2 },
		{ "request", m_request, 5 }, { "shadow", m_shadow, 1 },
		{ "wsOpen", m_ws_open, 3 }, { "wsSend", m_ws_send, 3 }, { "wsClose", m_ws_close, 3 },
		{ "shadowOf", m_shadow_of, 1 }, { "slotOf", m_slot_of, 1 }, { "assigned", m_assigned, 1 },
		{ "used", m_used, 0 }, { "loose", m_loose, 0 }, { "top", m_top, 1 }, { "gc", m_gc, 0 },
		{ "forget", m_forget, 1 },
		{ "sel", m_sel, 1 }, { "is", m_is, 3 }, { "closest", m_closest, 2 }, { "query", m_query, 3 }, { "random", m_random, 0 },
	};
	struct js_page *p = xmalloc(sizeof *p);
	JSValue m, f, v[2];
	unsigned was, i;

	if (p == NULL)
		return NULL;
	memset(p, 0, sizeof *p);
	p->d = d;
	p->h = *h;
	p->in = p->imap = p->prefix = JS_UNDEFINED;
	p->url = xstrdup(url);
	if (p->url == NULL) {
		xfree(p);
		return NULL;
	}
	find_base(p);
	was = js_enter();
	p->c = js_open(STACK);
	js_leave(was);
	if (p->c == NULL) {
		xfree(p->url);
		xfree(p);
		return NULL;
	}
	JS_SetContextOpaque(p->c, p);
	cv_setup(p->c);
	JS_SetInterruptHandler(JS_GetRuntime(p->c), interrupt, p);
	JS_SetHostPromiseRejectionTracker(JS_GetRuntime(p->c), rejected, p);
	JS_SetModuleLoaderFunc(JS_GetRuntime(p->c), m_normalize, m_load, p);
	JS_SetDynamicImportFunc(JS_GetRuntime(p->c), m_import, p);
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
	cv_leave(p);
	JS_FreeValue(p->c, p->in);
	JS_FreeValue(p->c, p->imap);
	JS_FreeValue(p->c, p->prefix);
	while (p->ntasks > 0) {
		JS_FreeValue(p->c, p->tasks[--p->ntasks].token);
		task_free(&p->tasks[p->ntasks]);
	}
	js_close(p->c);
	while (p->nrej > 0)
		xfree(p->rej[--p->nrej].msg);
	xfree(p->rej);
	while (p->nmods > 0) {
		xfree(p->mods[--p->nmods].url);
		xfree(p->mods[p->nmods].text);
	}
	while (p->nsels > 0) {
		struct ssel *e = &p->sels[--p->nsels];

		while (e->n > 0) {
			xfree(e->t[--e->n].name);
			xfree(e->t[e->n].val);
		}
		xfree(e->t);
	}
	xfree(p->sels);
	xfree(p->mods);
	xfree(p->tasks);
	xfree(p->url);
	xfree(p->done);
	xfree(p);
}

/* a <script>'s type: one that runs; 2 a module, 3 an import map */
static int runs(const struct doc *d, nodeid id)
{
	const char *t = doc_attr(d, id, ATTR_TYPE);
	char low[40];
	size_t i;

	if (t == NULL || *t == '\0')
		return doc_get(d, id, "nomodule") == NULL;	/* (for browsers without) */
	for (i = 0; t[i] && t[i] != ';' && i < sizeof low - 1; i++)
		low[i] = (char)(t[i] >= 'A' && t[i] <= 'Z' ? t[i] + 32 : t[i]);
	low[i] = '\0';
	if (strcmp(low, "module") == 0)
		return 2;
	if (strcmp(low, "importmap") == 0)
		return 3;
	if (doc_get(d, id, "nomodule"))
		return 0;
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
			switch (runs(d, k)) {
			case 2: module_script(p, k); break;
			case 3: import_map(p, k); break;
			case 1:
				*src = doc_attr(d, k, ATTR_SRC);
				if (*src && !**src)
					*src = NULL;
				return p->now = k;
			}
		}
		/* (not into a <template>: its scripts are a clone's, run then;
		 * nor a frame's document: its scripts are another page's) */
		if (d->nodes[k].first && !(d->nodes[k].type == NODE_ELEM
			&& (d->nodes[k].tag == TAG_TEMPLATE
			|| (d->nodes[k].tag == TAG_SHADOW && (d->nodes[k].flags & NF_FRAME))))) {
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
	static char name[URL_MAX];
	static struct url u;
	char *own = NULL;
	unsigned was;
	JSValue v[2], r;

	if (src == NULL || !*src) {
		struct out o = { NULL, 0, 0, 0 };

		write_html(p->d, script, &o, 1);
		put(&o, "", 1);		/* (QuickJS wants a NUL past the end) */
		text = own = o.b;
		n = o.n ? o.n - 1 : 0;
		snprintf(name, sizeof name, "<script %u>", (unsigned)script);
	} else if (url_resolve(&p->base, src, &u) < 0 || url_format(&u, name, sizeof name, 0) < 0)
		snprintf(name, sizeof name, "%.190s", src);
	was = begin(p);
	v[0] = JS_NewInt32(p->c, script);
	JS_FreeValue(p->c, call(p, "current", 1, v));
	if (text) {
		/* (its own name for a file: an inline one's isn't its alone) */
		r = compiled(p, text, n, name, JS_EVAL_TYPE_GLOBAL);
		if (!JS_IsException(r))
			r = JS_EvalFunction(p->c, r);
		if (JS_IsException(r))
			complain(p);
		JS_FreeValue(p->c, r);
	}
	xfree(own);
	v[0] = JS_NewInt32(p->c, 0);
	JS_FreeValue(p->c, call(p, "current", 1, v));
	p->now = 0;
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

	JS_FreeValue(p->c, r);
	end(p, was);
	/* the microtasks end() ran plan timers too (a React render is one, after
	 * a state change): the nearest is asked for again, now that they have */
	was = begin(p);
	r = call(p, "nextTimer", 0, NULL);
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

void js_page_ws_opened(struct js_page *p, int id, const char *protocol)
{
	unsigned was = begin(p);
	JSValue v[2];

	v[0] = JS_NewInt32(p->c, id);
	v[1] = JS_NewString(p->c, protocol ? protocol : "");
	JS_FreeValue(p->c, call(p, "wsOpened", 2, v));
	end(p, was);
}

void js_page_ws_message(struct js_page *p, int id, int binary, const unsigned char *data,
	size_t n)
{
	unsigned was = begin(p);
	JSValue v[2];

	v[0] = JS_NewInt32(p->c, id);
	v[1] = binary ? JS_NewArrayBufferCopy(p->c, data, n)
		: JS_NewStringLen(p->c, (const char *)data, n);
	JS_FreeValue(p->c, call(p, "wsMessage", 2, v));
	end(p, was);
}

void js_page_ws_closed(struct js_page *p, int id, int code, const char *reason)
{
	unsigned was = begin(p);
	JSValue v[3];

	v[0] = JS_NewInt32(p->c, id);
	v[1] = JS_NewInt32(p->c, code);
	v[2] = JS_NewString(p->c, reason ? reason : "");
	JS_FreeValue(p->c, call(p, "wsClosed", 3, v));
	end(p, was);
}

int js_page_dirty(const struct js_page *p)
{
	return p->changed != 0;
}

int js_page_changed(struct js_page *p)
{
	int r;

	if (p->svgs)
		svg_pictures(p);
	if (p->root) {
		struct doc *d = p->d;
		nodeid k = d->nodes[1].first;
		unsigned long was = p->root_sum;

		p->root = 0;
		while (k && d->nodes[k].tag != TAG_HTML)
			k = d->nodes[k].next;
		if (k && html_stylesheets && (d->sheet || (d->sheet = css_new()) != NULL)) {
			p->root_sum = css_root_style(d->sheet, doc_attr(d, k, ATTR_STYLE), was);
			if (p->root_sum && p->root_sum != was)
				p->changed |= JS_CLASS;
		}
	}
	r = p->changed;
	p->changed = 0;
	return r;
}
