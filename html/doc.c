/*
 * doc.c - see doc.h.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "os.h"
#include "tags.h"
#include "css.h"
#include "doc.h"

int doc_init(struct doc *d, size_t byte_cap)
{
	memset(d, 0, sizeof *d);
	d->byte_cap = byte_cap ? byte_cap : DOC_DEFAULT_CAP;
	/* small to start with: pages grow them, and a cap must hold them */
	d->cap_nodes = 64;
	d->nodes = xmalloc(d->cap_nodes * sizeof *d->nodes);
	d->text_cap = 1024;
	d->text = xmalloc(d->text_cap);
	d->attr_cap = 256;
	d->attr = xmalloc(d->attr_cap);
	if (!d->nodes || !d->text || !d->attr) {
		doc_free(d);
		return -1;
	}
	memset(&d->nodes[0], 0, 2 * sizeof *d->nodes);
	d->nodes[1].type = NODE_ROOT;
	d->nnodes = 2;
	d->text[0] = '\0';
	d->text_len = 1;		/* offset 0 = "" */
	d->attr[0] = 0;
	d->attr_len = 1;		/* offset 0 = no attributes */
	return 0;
}

void doc_free(struct doc *d)
{
	css_free(d->sheet);
	xfree(d->nodes);
	xfree(d->text);
	xfree(d->attr);
	memset(d, 0, sizeof *d);
}

size_t doc_bytes(const struct doc *d)
{
	return d->cap_nodes * sizeof *d->nodes + d->text_cap + d->attr_cap;
}

/* grow one of the pools to hold `need` units, within the byte cap */
static int grow(struct doc *d, void **p, unsigned long *cap, unsigned long need,
	size_t unit)
{
	unsigned long ncap = *cap;
	void *np;
	size_t other;

	if (need <= *cap)
		return 0;
	while (ncap < need)
		ncap *= 2;
	other = doc_bytes(d) - *cap * unit;
	if (other + ncap * unit > d->byte_cap) {
		/* the doubling doesn't fit: take exactly what's left */
		if (other + need * unit > d->byte_cap) {
			d->truncated = 1;
			return -1;
		}
		ncap = (unsigned long)((d->byte_cap - other) / unit);
	}
	np = xrealloc(*p, ncap * unit);
	if (np == NULL) {
		d->truncated = 1;
		return -1;
	}
	*p = np;
	*cap = ncap;
	return 0;
}

static nodeid new_node(struct doc *d, nodeid parent, int type)
{
	struct node *n, *p;
	nodeid id;

	if (d->truncated || d->nnodes > DOC_MAX_NODES - 1) {
		d->truncated = 1;
		return 0;
	}
	if (grow(d, (void **)&d->nodes, &d->cap_nodes, d->nnodes + 1,
		sizeof *d->nodes) < 0)
		return 0;
	id = (nodeid)d->nnodes++;
	n = &d->nodes[id];
	memset(n, 0, sizeof *n);
	n->type = (unsigned char)type;
	n->parent = parent;
	p = &d->nodes[parent];
	if (p->last)
		d->nodes[p->last].next = id;
	else
		p->first = id;
	p->last = id;
	return id;
}

nodeid doc_add_elem(struct doc *d, nodeid parent, int tag)
{
	nodeid id = new_node(d, parent, NODE_ELEM);

	if (id == 0)
		return 0;
	d->nodes[id].tag = (unsigned char)tag;
	/* the attribute list starts here; doc_attr_end closes it */
	if (grow(d, (void **)&d->attr, &d->attr_cap, d->attr_len + 1, 1) < 0) {
		d->nodes[id].data = 0;
		return id;
	}
	d->nodes[id].data = d->attr_len;
	return id;
}

void doc_unlink(struct doc *d, nodeid id)
{
	struct node *n = &d->nodes[id];
	struct node *p = &d->nodes[n->parent];
	nodeid k, prev = 0;

	for (k = p->first; k && k != id; k = d->nodes[k].next)
		prev = k;
	if (k == 0)
		return;
	if (prev)
		d->nodes[prev].next = n->next;
	else
		p->first = n->next;
	if (p->last == id)
		p->last = prev;
	n->next = 0;
	d->last_text = 0;		/* text may not join what's gone */
}

void doc_move_before(struct doc *d, nodeid id, nodeid ref)
{
	nodeid parent = d->nodes[ref].parent, k, prev = 0;
	nodeid keep = d->last_text;

	if (d->nodes[id].parent != parent || id == ref)
		return;
	doc_unlink(d, id);
	d->last_text = keep;
	for (k = d->nodes[parent].first; k && k != ref; k = d->nodes[k].next)
		prev = k;
	if (k == 0)
		return;
	d->nodes[id].next = ref;
	if (prev)
		d->nodes[prev].next = id;
	else
		d->nodes[parent].first = id;
}

/* id as parent's last child */
static void append_child(struct doc *d, nodeid parent, nodeid id)
{
	struct node *p = &d->nodes[parent];

	d->nodes[id].parent = parent;
	d->nodes[id].next = 0;
	if (p->last)
		d->nodes[p->last].next = id;
	else
		p->first = id;
	p->last = id;
}

void doc_reparent(struct doc *d, nodeid id, nodeid parent)
{
	nodeid keep = d->last_text;

	doc_unlink(d, id);
	d->last_text = keep;
	append_child(d, parent, id);
}

void doc_move_children(struct doc *d, nodeid from, nodeid to)
{
	nodeid k = d->nodes[from].first, next;

	d->nodes[from].first = d->nodes[from].last = 0;
	for (; k; k = next) {
		next = d->nodes[k].next;
		append_child(d, to, k);
	}
}

static int is_ws(char c)
{
	return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f';
}


/* --- changes by a script ------------------------------------------------------ */

void doc_forget(struct doc *d, nodeid id)
{
	nodeid k, next;

	for (k = d->nodes[id].first; k; k = next) {
		next = d->nodes[k].next;
		doc_forget(d, k);
	}
	memset(&d->nodes[id], 0, sizeof d->nodes[id]);	/* (NODE_FREE) */
	if (d->free_last)
		d->nodes[d->free_last].next = id;
	else
		d->free = id;
	d->free_last = id;
	d->nfree++;
	d->last_text = 0;
}

static const struct doc *tidied;

static int by_data(const void *a, const void *b)
{
	unsigned long x = tidied->nodes[*(const nodeid *)a].data;
	unsigned long y = tidied->nodes[*(const nodeid *)b].data;

	return x < y ? -1 : x > y;
}

static unsigned long list_len(const unsigned char *p)
{
	const unsigned char *a = p;

	while (*p)
		p = ATTR_NEXT(p);
	return (unsigned long)(p - a) + 1;
}

int doc_tidy(struct doc *d)
{
	nodeid *l;
	unsigned long i, n = 0, text = 1, attr = 1, was, at;
	char *t = NULL;
	unsigned char *a = NULL;
	int pass;

	if (d->text_len + d->attr_len < 512UL * 1024
		|| (l = xmalloc(d->nnodes * sizeof *l)) == NULL)
		return 0;
	for (i = 1; i < d->nnodes; i++)
		if ((d->nodes[i].type == NODE_ELEM || d->nodes[i].type == NODE_TEXT)
			&& d->nodes[i].data)
			l[n++] = (nodeid)i;
	/* (copies of an element share its list: together, once sorted) */
	tidied = d;
	qsort(l, n, sizeof *l, by_data);
	for (pass = 0; pass < 2; pass++) {
		unsigned long last[2] = { 0, 0 }, to[2] = { 0, 0 };

		text = attr = 1;
		for (i = 0; i < n; i++) {
			struct node *nd = &d->nodes[l[i]];
			int k = nd->type == NODE_TEXT;

			was = nd->data;
			if (was != last[k]) {
				last[k] = was;
				at = k ? strlen(d->text + was) + 1 : list_len(d->attr + was);
				if (pass)
					memcpy(k ? (void *)(t + text) : (void *)(a + attr),
						k ? (void *)(d->text + was) : (void *)(d->attr + was), at);
				to[k] = k ? text : attr;
				if (k)
					text += at;
				else
					attr += at;
			}
			if (pass)
				nd->data = to[k];
		}
		if (pass == 0) {
			/* (worth it from a third) */
			if ((text + attr) / 2 * 3 > d->text_len + d->attr_len
				|| (t = xmalloc(text + text / 4 + 64)) == NULL
				|| (a = xmalloc(attr + attr / 4 + 64)) == NULL) {
				xfree(t);
				xfree(l);
				return 0;
			}
			t[0] = '\0';
			a[0] = 0;
		}
	}
	xfree(l);
	xfree(d->text);
	xfree(d->attr);
	d->text = t;
	d->attr = a;
	d->text_len = text;
	d->attr_len = attr;
	d->attr_own = 0;
	d->text_cap = text + text / 4 + 64;
	d->attr_cap = attr + attr / 4 + 64;
	d->last_text = 0;
	return 1;
}

nodeid doc_new(struct doc *d, int type, int tag)
{
	struct node *n;
	nodeid id;

	if ((id = d->free) != 0) {
		n = &d->nodes[id];
		if ((d->free = n->next) == 0)
			d->free_last = 0;
		d->nfree--;
		memset(n, 0, sizeof *n);
		n->type = (unsigned char)type;
		n->tag = (unsigned char)tag;
		n->flags = NF_AGAIN;
		return id;
	}
	if (d->nnodes > DOC_MAX_NODES - 1 || grow(d, (void **)&d->nodes, &d->cap_nodes,
		d->nnodes + 1, sizeof *d->nodes) < 0) {
		d->truncated = 0;	/* (the page is still whole) */
		return 0;
	}
	id = (nodeid)d->nnodes++;
	n = &d->nodes[id];
	memset(n, 0, sizeof *n);
	n->type = (unsigned char)type;
	n->tag = (unsigned char)tag;
	return id;			/* (data 0: no text, no attributes) */
}

int doc_insert(struct doc *d, nodeid parent, nodeid id, nodeid before)
{
	nodeid k, prev = 0;

	for (k = parent; k; k = d->nodes[k].parent)
		if (k == id)
			return -1;
	if (before == id)
		before = d->nodes[id].next;
	if (d->nodes[id].parent)
		doc_unlink(d, id);
	d->last_text = 0;
	for (k = d->nodes[parent].first; k && k != before; k = d->nodes[k].next)
		prev = k;
	if (k == 0) {
		append_child(d, parent, id);
		return 0;
	}
	d->nodes[id].parent = parent;
	d->nodes[id].next = before;
	if (prev)
		d->nodes[prev].next = id;
	else
		d->nodes[parent].first = id;
	return 0;
}

int doc_set_text(struct doc *d, nodeid id, const char *s, size_t n)
{
	d->last_text = 0;
	if (d->nodes[id].data && n <= strlen(d->text + d->nodes[id].data)) {
		memmove(d->text + d->nodes[id].data, s, n);
		d->text[d->nodes[id].data + n] = '\0';
		return 0;
	}
	if (grow(d, (void **)&d->text, &d->text_cap, d->text_len + n + 1, 1) < 0) {
		d->truncated = 0;
		return -1;
	}
	memcpy(d->text + d->text_len, s, n);
	d->text[d->text_len + n] = '\0';
	d->nodes[id].data = d->text_len;
	d->text_len += n + 1;
	return 0;
}

int doc_connected(const struct doc *d, nodeid id)
{
	while (id > 1)
		id = d->nodes[id].parent;
	return id == 1;
}

/* attribute attr of id set (NULL: gone): its list again, at the end */
static int attr_put(struct doc *d, nodeid id, int attr, const char *value)
{
	unsigned long from = d->nodes[id].data, at = d->attr_len, end = from, was = from;
	size_t n = value ? strlen(value) : 0;
	int own;

	if (n > ATTR_VALUE_MAX)
		return -1;
	while (d->attr[end])
		end += ATTR_HDR + ATTR_LEN(d->attr + end) + 1;
	own = d->attr_own == id && was && end + 1 == at;
	if (grow(d, (void **)&d->attr, &d->attr_cap, at + (end - from) + n + ATTR_HDR + 2, 1) < 0) {
		d->truncated = 0;
		return -1;
	}
	while (d->attr[from]) {
		unsigned long k = ATTR_HDR + ATTR_LEN(d->attr + from) + 1;

		if (d->attr[from] != attr) {
			memcpy(d->attr + d->attr_len, d->attr + from, k);
			d->attr_len += k;
		}
		from += k;
	}
	if (value) {
		unsigned char *p = d->attr + d->attr_len;

		p[0] = (unsigned char)attr;
		p[1] = (unsigned char)(n >> 16);
		p[2] = (unsigned char)(n >> 8);
		p[3] = (unsigned char)n;
		memcpy(p + ATTR_HDR, value, n + 1);
		d->attr_len += ATTR_HDR + n + 1;
	}
	d->attr[d->attr_len++] = 0;
	d->nodes[id].data = at;
	if (own) {
		/* (its old list was the last, and only its: in its place) */
		memmove(d->attr + was, d->attr + at, d->attr_len - at);
		d->attr_len -= at - was;
		d->nodes[id].data = was;
	}
	d->attr_own = id;
	return 0;
}

/* name's entry in ATTR_RAW's value v: its value (*n bytes), or NULL */
static const char *raw_find(const char *v, const char *name, size_t *n)
{
	size_t k = strlen(name);

	while (v && *v) {
		const char *e = strchr(v, '\002');

		if (e == NULL)
			break;
		if (strncmp(v, name, k) == 0 && v[k] == '\001') {
			*n = (size_t)(e - v) - k - 1;
			return v + k + 1;
		}
		v = e + 1;
	}
	return NULL;
}

const char *doc_get(const struct doc *d, nodeid id, const char *name)
{
	static char *buf;
	static size_t cap;
	int a = attr_lookup(name);
	const char *v;
	size_t n;

	if (a != ATTR_NONE)
		return doc_attr(d, id, a);
	if ((v = raw_find(doc_attr(d, id, ATTR_RAW), name, &n)) == NULL)
		return NULL;
	if (n + 1 > cap) {
		char *q = xrealloc(buf, n + 256);

		if (q == NULL)
			return NULL;
		buf = q;
		cap = n + 256;
	}
	memcpy(buf, v, n);
	buf[n] = '\0';
	return buf;
}

int doc_set(struct doc *d, nodeid id, const char *name, const char *value)
{
	int a = attr_lookup(name), r;
	const char *old, *v;
	size_t n, k = strlen(name), vn = value ? strlen(value) : 0, on;
	char *b, *w;

	if (d->nodes[id].type != NODE_ELEM || k == 0 || strpbrk(name, "\001\002 \t\n")
		|| (value && strpbrk(value, "\001\002")))
		return -1;
	if (a != ATTR_NONE)
		return attr_put(d, id, a, value);
	/* ATTR_RAW without it, and with it at the end */
	old = doc_attr(d, id, ATTR_RAW);
	on = old ? strlen(old) : 0;
	if ((b = xmalloc(on + k + vn + 3)) == NULL)
		return -1;
	w = b;
	if ((v = raw_find(old, name, &n)) != NULL) {
		const char *from = v - k - 1;

		memcpy(w, old, (size_t)(from - old));
		w += from - old;
		memcpy(w, v + n + 1, (size_t)(old + on - (v + n + 1)));
		w += old + on - (v + n + 1);
	} else {
		memcpy(w, old ? old : "", on);
		w += on;
	}
	if (value) {
		memcpy(w, name, k);
		w += k;
		*w++ = '\001';
		memcpy(w, value, vn);
		w += vn;
		*w++ = '\002';
	}
	*w = '\0';
	r = attr_put(d, id, ATTR_RAW, *b ? b : NULL);
	/* and for style sheets, its words */
	if (r == 0 && attr_other(name)) {
		char words[1024];
		const char *p = b;
		size_t o = 0;

		while (*p) {
			const char *m = strchr(p, '\001'), *e = strchr(p, '\002');
			size_t nk = (size_t)(m - p), all = (size_t)(e - p), i;
			char nm[64];

			if (nk < sizeof nm) {
				memcpy(nm, p, nk);
				nm[nk] = '\0';
				if (attr_other(nm) && o + 2 * nk + 3 < sizeof words) {
					memcpy(words + o, p, nk);
					o += nk;
					words[o++] = ' ';
					if (all <= 64 && o + all + 2 < sizeof words) {
						for (i = 0; i < all; i++)
							words[o++] = p[i] == '\001' ? '='
								: is_ws(p[i]) ? '\002' : p[i];
						words[o++] = ' ';
					}
				}
			}
			p = e + 1;
		}
		words[o] = '\0';
		r = attr_put(d, id, ATTR_OTHERS, o ? words : NULL);
	}
	xfree(b);
	return r;
}

void doc_names(const struct doc *d, nodeid id, char *out, size_t n)
{
	const unsigned char *p;
	size_t o = 0;

	if (d->nodes[id].type == NODE_ELEM)
		for (p = d->attr + d->nodes[id].data; *p; p = ATTR_NEXT(p)) {
			const char *v = (const char *)p + ATTR_HDR, *nm = attr_name(*p), *e;

			if (*p == ATTR_RAW) {
				for (; *v && (e = strchr(v, '\001')) != NULL; v = strchr(e, '\002') + 1)
					if (o + (size_t)(e - v) + 2 < n) {
						memcpy(out + o, v, (size_t)(e - v));
						o += (size_t)(e - v);
						out[o++] = '\0';
					}
			} else if (*p == ATTR_SRC && d->nodes[id].tag == TAG_SVG) {
				;	/* (tree_svg's: not the page's) */
			} else if (strchr(nm, ':') == NULL && o + strlen(nm) + 2 < n) {
				strcpy(out + o, nm);
				o += strlen(nm) + 1;
			}
		}
	out[o] = '\0';
}

const char *doc_name(const struct doc *d, nodeid id)
{
	const char *v;

	if (d->nodes[id].tag == TAG_UNKNOWN && (v = doc_attr(d, id, ATTR_TAGNAME)) != NULL)
		return v;
	return tag_name(d->nodes[id].tag);
}

/* a picture this can show (not by its name AVIF) */
static int showable(const char *u, const char *ue)
{
	const char *q = u;

	while (q < ue && *q != '?' && *q != '#')
		q++;
	if (q - u >= 5) {
		char t[6];
		int i;

		for (i = 0; i < 5; i++)
			t[i] = (char)(q[i - 5] >= 'A' && q[i - 5] <= 'Z' ? q[i - 5] + 32 : q[i - 5]);
		t[5] = '\0';
		if (strcmp(t, ".avif") == 0)
			return 0;
	}
	return 1;
}

const char *doc_srcset_pick(const char *ss, int target, size_t *len)
{
	const char *p = ss, *bw = NULL, *wide = NULL, *bx = NULL;
	size_t bw_n = 0, wide_n = 0, bx_n = 0;
	long bw_v = 0, wide_v = 0, bx_v = 0;

	while (*p) {
		const char *u, *ue, *q;
		long v = 0, frac = 0;
		int fd = 0;

		while (is_ws(*p) || *p == ',')
			p++;
		if (*p == '\0')
			break;
		u = p;
		while (*p && !is_ws(*p))
			p++;
		ue = p;
		if (ue[-1] == ',') {
			/* (commas right after the URL: no descriptor) */
			while (ue > u && ue[-1] == ',')
				ue--;
			q = ue;
		} else {
			while (is_ws(*p))
				p++;
			q = p;
			while (*p && *p != ',')
				p++;
		}
		if (ue == u || !showable(u, ue))
			continue;
		while (*q >= '0' && *q <= '9' && v < 100000)
			v = v * 10 + (*q++ - '0');
		if (*q == '.')
			for (q++; *q >= '0' && *q <= '9'; q++)
				if (fd < 3) {
					frac = frac * 10 + (*q - '0');
					fd++;
				}
		while (fd < 3) {
			frac *= 10;
			fd++;
		}
		if (*q == 'w' && v > 0) {
			if (v >= target && (bw == NULL || v < bw_v)) {
				bw = u;
				bw_n = (size_t)(ue - u);
				bw_v = v;
			}
			if (wide == NULL || v > wide_v) {
				wide = u;
				wide_n = (size_t)(ue - u);
				wide_v = v;
			}
		} else {
			long x = *q == 'x' ? v * 1000 + frac : 1000;

			if (bx == NULL || x < bx_v) {
				bx = u;
				bx_n = (size_t)(ue - u);
				bx_v = x;
			}
		}
	}
	if (bw) {
		*len = bw_n;
		return bw;
	}
	if (wide) {
		*len = wide_n;
		return wide;
	}
	*len = bx_n;
	return bx;
}

static int ends_ci(const char *s, size_t n, const char *suf)
{
	size_t k = strlen(suf), i;

	if (n < k)
		return 0;
	for (i = 0; i < k; i++) {
		char c = s[n - k + i];

		if (c >= 'A' && c <= 'Z')
			c = (char)(c - 'A' + 'a');
		if (c != suf[i])
			return 0;
	}
	return 1;
}

#ifdef MANX_SVG
#define IS_SVG(t)	(strncmp(t, "image/svg+xml", 13) == 0)
#else
#define IS_SVG(t)	0
#endif

const char *doc_object_image(const struct doc *d, nodeid id)
{
	const char *v = doc_attr(d, id, ATTR_DATA), *t = doc_attr(d, id, ATTR_TYPE);
	size_t n;

	if (d->nodes[id].tag != TAG_OBJECT || v == NULL || *v == '\0')
		return NULL;
	if (t && *t)
		return strncmp(t, "image/png", 9) == 0 || strncmp(t, "image/gif", 9) == 0
			|| strncmp(t, "image/jpeg", 10) == 0 || strncmp(t, "image/jpg", 9) == 0
			|| strncmp(t, "image/webp", 10) == 0 || IS_SVG(t) ? v : NULL;
	if (strncmp(v, "data:", 5) == 0)
		return strncmp(v + 5, "image/png", 9) == 0 || strncmp(v + 5, "image/gif", 9) == 0
			|| strncmp(v + 5, "image/jpeg", 10) == 0 || strncmp(v + 5, "image/jpg", 9) == 0
			|| strncmp(v + 5, "image/webp", 10) == 0 || IS_SVG(v + 5) ? v : NULL;
	n = strcspn(v, "?#");
	return ends_ci(v, n, ".png") || ends_ci(v, n, ".gif") || ends_ci(v, n, ".jpg")
		|| ends_ci(v, n, ".jpeg") || ends_ci(v, n, ".webp")
		|| (IS_SVG("image/svg+xml") && ends_ci(v, n, ".svg")) ? v : NULL;
}

void doc_attr_add(struct doc *d, int attr, const char *value)
{
	size_t n = strlen(value);

	if (d->truncated)
		return;
	/* pictures' choices: none kept where none are shown; of a srcset
	 * the one candidate fetched (whole lists took big pages' memory) */
	if (attr == ATTR_SRCSET || attr == ATTR_DATA_SRCSET || attr == ATTR_DATA_SRC) {
		if (d->img_w <= 0)
			return;
		if (attr != ATTR_DATA_SRC && (value = doc_srcset_pick(value, d->img_w, &n)) == NULL)
			return;
	}
	if (n > ATTR_VALUE_MAX)
		n = ATTR_VALUE_MAX;
	if (grow(d, (void **)&d->attr, &d->attr_cap, d->attr_len + n + 6, 1) < 0)
		return;
	/* (its length first: a lookup steps over the others' values
	 * without reading them) */
	d->attr[d->attr_len++] = (unsigned char)attr;
	d->attr[d->attr_len++] = (unsigned char)(n >> 16);
	d->attr[d->attr_len++] = (unsigned char)(n >> 8);
	d->attr[d->attr_len++] = (unsigned char)n;
	memcpy(d->attr + d->attr_len, value, n);
	d->attr[d->attr_len + n] = '\0';
	d->attr_len += n + 1;
}

void doc_attr_end(struct doc *d)
{
	if (grow(d, (void **)&d->attr, &d->attr_cap, d->attr_len + 1, 1) < 0) {
		/* keep the list terminated in the space already there */
		if (d->attr_len)
			d->attr[d->attr_len - 1] = 0;
		return;
	}
	d->attr[d->attr_len++] = 0;
}

void doc_attr_more(struct doc *d, nodeid id, int attr, const char *value)
{
	unsigned long from = d->nodes[id].data, to = from, at;

	if (d->truncated)
		return;
	while (d->attr[to])
		to += ATTR_HDR + ATTR_LEN(d->attr + to) + 1;
	at = d->attr_len;
	if (grow(d, (void **)&d->attr, &d->attr_cap,
		at + (to - from) + strlen(value) + ATTR_HDR + 2, 1) < 0)
		return;
	memcpy(d->attr + at, d->attr + from, to - from);
	d->attr_len += to - from;
	doc_attr_add(d, attr, value);
	doc_attr_end(d);
	d->nodes[id].data = at;
}

void doc_add_text(struct doc *d, nodeid parent, const char *s, size_t n)
{
	nodeid last = d->nodes[parent].last;

	if (n == 0 || d->truncated)
		return;
	if (grow(d, (void **)&d->text, &d->text_cap, d->text_len + n + 1, 1) < 0)
		return;
	if (last && last == d->last_text && d->nodes[last].type == NODE_TEXT) {
		/* extend: overwrite the NUL */
		memcpy(d->text + d->text_len - 1, s, n);
		d->text_len += n;
		d->text[d->text_len - 1] = '\0';
		return;
	}
	last = new_node(d, parent, NODE_TEXT);
	if (last == 0)
		return;
	d->nodes[last].data = d->text_len;
	memcpy(d->text + d->text_len, s, n);
	d->text_len += n + 1;
	d->text[d->text_len - 1] = '\0';
	d->last_text = last;
}

char *doc_text_reserve(struct doc *d, nodeid parent, size_t max)
{
	nodeid last = d->nodes[parent].last;

	if (d->truncated
		|| grow(d, (void **)&d->text, &d->text_cap, d->text_len + max + 1, 1) < 0)
		return NULL;
	d->res_parent = parent;
	d->res_extend = last && last == d->last_text
		&& d->nodes[last].type == NODE_TEXT;
	/* extending writes over the old NUL */
	return d->text + d->text_len - (d->res_extend ? 1 : 0);
}

void doc_text_commit(struct doc *d, size_t written)
{
	nodeid id;

	if (written == 0) {
		if (d->res_extend)
			d->text[d->text_len - 1] = '\0';
		return;
	}
	if (d->res_extend) {
		d->text_len += written;
		d->text[d->text_len - 1] = '\0';
		return;
	}
	id = new_node(d, d->res_parent, NODE_TEXT);
	if (id == 0)
		return;
	d->nodes[id].data = d->text_len;
	d->text_len += written + 1;
	d->text[d->text_len - 1] = '\0';
	d->last_text = id;
}

const char *doc_text(const struct doc *d, nodeid id)
{
	return d->nodes[id].type == NODE_TEXT ? d->text + d->nodes[id].data : "";
}

const char *doc_attr(const struct doc *d, nodeid id, int attr)
{
	const unsigned char *p;

	if (d->nodes[id].type != NODE_ELEM)
		return NULL;
	p = d->attr + d->nodes[id].data;
	while (p < d->attr + d->attr_len && *p) {
		if (*p == attr)
			return (const char *)p + ATTR_HDR;
		p = ATTR_NEXT(p);
	}
	return NULL;
}

/* --- shadow trees (doc.h) ------------------------------------------------ */

static int is_shadow(const struct doc *d, nodeid k)
{
	return d->nodes[k].type == NODE_ELEM && d->nodes[k].tag == TAG_SHADOW;
}

nodeid doc_shadow(const struct doc *d, nodeid host)
{
	nodeid k;

	if (host == 0 || !(d->nodes[host].flags & NF_HOST))
		return 0;
	for (k = d->nodes[host].first; k; k = d->nodes[k].next)
		if (is_shadow(d, k))
			return k;
	return 0;
}

int doc_frame_depth(const struct doc *d, nodeid id)
{
	int n = 0;

	for (; id > 1; id = d->nodes[id].parent)
		if (is_shadow(d, id) && (d->nodes[id].flags & NF_FRAME))
			n++;
	return n;
}

nodeid doc_root_of(const struct doc *d, nodeid id)
{
	for (id = d->nodes[id].parent; id; id = d->nodes[id].parent)
		if (is_shadow(d, id))
			return id;
	return 0;
}

/* the name a host's child goes to a slot by: its slot=; "" without, and text */
static const char *slot_name(const struct doc *d, nodeid id)
{
	const char *v = d->nodes[id].type == NODE_ELEM ? doc_attr(d, id, ATTR_SLOT) : NULL;

	return v ? v : "";
}

/* the first <slot> called name in root's tree (not in shadow trees within) */
static nodeid find_slot(const struct doc *d, nodeid root, const char *name)
{
	nodeid k = d->nodes[root].first;

	while (k) {
		const struct node *n = &d->nodes[k];

		if (n->type == NODE_ELEM && n->tag == TAG_SLOT) {
			const char *v = doc_attr(d, k, ATTR_NAME);

			if (strcmp(v ? v : "", name) == 0)
				return k;
		}
		if (n->first && !is_shadow(d, k)) {
			k = n->first;
			continue;
		}
		while (k != root && d->nodes[k].next == 0)
			k = d->nodes[k].parent;
		k = k == root ? 0 : d->nodes[k].next;
	}
	return 0;
}

nodeid doc_slot_of(const struct doc *d, nodeid id)
{
	nodeid p = d->nodes[id].parent, r;

	if (p == 0 || is_shadow(d, id) || (r = doc_shadow(d, p)) == 0)
		return 0;
	return find_slot(d, r, slot_name(d, id));
}

nodeid doc_flat_first(const struct doc *d, nodeid id)
{
	const struct node *n = &d->nodes[id];
	nodeid r, k;

	if (n->type != NODE_ELEM)
		return n->first;
	if (n->tag == TAG_SLOT && (r = doc_root_of(d, id)) != 0) {
		const char *name = doc_attr(d, id, ATTR_NAME);
		nodeid host = d->nodes[r].parent;

		name = name ? name : "";
		if (find_slot(d, r, name) == id)
			for (k = d->nodes[host].first; k; k = d->nodes[k].next)
				if (!is_shadow(d, k) && strcmp(slot_name(d, k), name) == 0)
					return k;
		return n->first;		/* nothing for it: what it holds */
	}
	if ((r = doc_shadow(d, id)) != 0)
		return d->nodes[r].first;
	return n->first;
}

nodeid doc_flat_next(const struct doc *d, nodeid id)
{
	nodeid p = d->nodes[id].parent, k;

	if (p && (d->nodes[p].flags & NF_HOST) && !is_shadow(d, id) && doc_shadow(d, p)) {
		/* a host's child, shown in a slot: the next in the same one */
		const char *name = slot_name(d, id);

		for (k = d->nodes[id].next; k; k = d->nodes[k].next)
			if (!is_shadow(d, k) && strcmp(slot_name(d, k), name) == 0)
				return k;
		return 0;
	}
	return d->nodes[id].next;
}

nodeid doc_flat_parent(const struct doc *d, nodeid id)
{
	nodeid p = d->nodes[id].parent, sl;

	if (p == 0)
		return 0;
	if (is_shadow(d, p))
		return d->nodes[p].parent;
	if ((d->nodes[p].flags & NF_HOST) && (sl = doc_slot_of(d, id)) != 0)
		return sl;
	return p;
}

/* (not into a shadow root: a frame's <title> isn't the page's) */
static nodeid find_tag(const struct doc *d, nodeid id, int tag)
{
	nodeid c;

	for (; id; id = d->nodes[id].next) {
		if (d->nodes[id].type == NODE_ELEM && d->nodes[id].tag == tag)
			return id;
		if (d->nodes[id].type == NODE_ELEM && d->nodes[id].tag == TAG_SHADOW)
			continue;
		if ((c = find_tag(d, d->nodes[id].first, tag)) != 0)
			return c;
	}
	return 0;
}

const char *doc_title(const struct doc *d)
{
	static char buf[256];
	nodeid t = find_tag(d, d->nodes[1].first, TAG_TITLE), c;
	size_t n = 0;
	int space = 1;

	buf[0] = '\0';
	if (t == 0)
		return buf;
	for (c = d->nodes[t].first; c; c = d->nodes[c].next) {
		const char *s = doc_text(d, c);

		for (; *s && n < sizeof buf - 1; s++) {
			int ws = *s == ' ' || *s == '\n' || *s == '\t' || *s == '\r';

			if (ws) {
				if (!space)
					buf[n++] = ' ';
				space = 1;
			} else {
				buf[n++] = *s;
				space = 0;
			}
		}
	}
	while (n && buf[n - 1] == ' ')
		n--;
	buf[n] = '\0';
	return buf;
}

static void dump(const struct doc *d, nodeid id, int depth, FILE *f)
{
	for (; id; id = d->nodes[id].next) {
		const struct node *n = &d->nodes[id];

		fprintf(f, "%*s", depth * 2, "");
		if (n->type == NODE_TEXT) {
			const char *s = doc_text(d, id);

			fputc('"', f);
			for (; *s; s++)
				if (*s == '\n')
					fputs("\\n", f);
				else if (*s == '"')
					fputs("\\\"", f);
				else
					fputc(*s, f);
			fputs("\"\n", f);
			continue;
		}
		fprintf(f, "<%s", tag_name(n->tag));
		{
			const unsigned char *p = d->attr + n->data;

			while (p < d->attr + d->attr_len && *p) {
				fprintf(f, " %s=\"%s\"", attr_name(*p), p + ATTR_HDR);
				p = ATTR_NEXT(p);
			}
		}
		fputs(">\n", f);
		dump(d, n->first, depth + 1, f);
	}
}

void doc_dump(const struct doc *d, void *file)
{
	dump(d, d->nodes[1].first, 0, file);
	if (d->truncated)
		fputs("[truncated]\n", file);
}

const char *doc_hidden(const struct doc *d, nodeid id)
{
	const char *h = doc_attr(d, id, ATTR_HIDDEN);

#ifdef MANX_BIG
	if (h == NULL && d->nodes[id].tag == TAG_DIALOG) {
		const char *v = doc_attr(d, id, ATTR_OTHERS);

		if (v == NULL || (strncmp(v, "open ", 5) != 0 && strstr(v, " open ") == NULL))
			return "";
	}
#endif
	return h;
}

/* --- style="", a property at a time ------------------------------------------- */

struct decl {
	const char *k, *v;		/* its name and its value, trimmed */
	size_t kn, vn;
};

/* the next declaration from *p on: 1, or 0 at the end */
static int next_decl(const char **p, struct decl *o)
{
	const char *s = *p, *c, *e;

	while (*s) {
		int paren = 0, quote = 0;

		while (is_ws(*s) || *s == ';')
			s++;
		for (c = NULL, e = s; *e; e++) {
			if (*e == '\\' && e[1])
				e++;
			else if (quote)
				quote = *e == quote ? 0 : quote;
			else if (*e == '"' || *e == '\'')
				quote = *e;
			else if (*e == '(')
				paren++;
			else if (*e == ')' && paren > 0)
				paren--;
			else if (*e == ';' && paren == 0)
				break;
			else if (*e == ':' && c == NULL)
				c = e;
		}
		if (c && c > s) {
			o->k = s;
			for (o->kn = (size_t)(c - s); o->kn && is_ws(s[o->kn - 1]); o->kn--)
				;
			for (c++; c < e && is_ws(*c); c++)
				;
			o->v = c;
			for (o->vn = (size_t)(e - c); o->vn && is_ws(c[o->vn - 1]); o->vn--)
				;
			*p = e;
			return 1;
		}
		s = e;
	}
	*p = s;
	return 0;
}

static int is_prop(const struct decl *o, const char *key, size_t n)
{
	size_t i;

	if (o->kn != n)
		return 0;
	if (n > 2 && key[0] == '-' && key[1] == '-')
		return memcmp(o->k, key, n) == 0;
	for (i = 0; i < n; i++)
		if ((o->k[i] >= 'A' && o->k[i] <= 'Z' ? o->k[i] + 32 : o->k[i]) != key[i])
			return 0;
	return 1;
}

const char *doc_style_get(const struct doc *d, nodeid id, const char *key, size_t *n)
{
	const char *p = doc_attr(d, id, ATTR_STYLE), *r = NULL;
	size_t k = strlen(key);
	struct decl o;

	while (p && next_decl(&p, &o))
		if (is_prop(&o, key, k)) {
			r = o.v;		/* (the last counts) */
			*n = o.vn;
		}
	return r;
}

/* "k: v; " at w: where it ends */
static char *put_decl(char *w, const char *k, size_t kn, const char *v, size_t vn)
{
	size_t i;
	int low = !(kn > 2 && k[0] == '-' && k[1] == '-');

	for (i = 0; i < kn; i++)
		*w++ = (char)(low && k[i] >= 'A' && k[i] <= 'Z' ? k[i] + 32 : k[i]);
	*w++ = ':';
	*w++ = ' ';
	memcpy(w, v, vn);
	w += vn;
	*w++ = ';';
	*w++ = ' ';
	return w;
}

int doc_style_set(struct doc *d, nodeid id, const char *key, const char *value)
{
	const char *old, *p;
	size_t k = strlen(key), vn = value ? strlen(value) : 0, n;
	struct decl o;
	char *b, *w;
	int done = 0, r;

	old = doc_style_get(d, id, key, &n);
	if (old == NULL ? value == NULL : value && n == vn && memcmp(old, value, n) == 0)
		return 0;
	/* (each may grow by the three signs it was written without) */
	p = doc_attr(d, id, ATTR_STYLE);
	for (n = 0, old = p; p && next_decl(&p, &o); )
		n += o.kn + o.vn + 4;
	if ((b = xmalloc(n + k + vn + 5)) == NULL)
		return -1;
	w = b;
	for (p = old; p && next_decl(&p, &o); )
		if (!is_prop(&o, key, k))
			w = put_decl(w, o.k, o.kn, o.v, o.vn);
		else if (value && !done) {
			w = put_decl(w, key, k, value, vn);
			done = 1;
		}
	if (value && !done)
		w = put_decl(w, key, k, value, vn);
	if (w > b)
		w--;
	*w = '\0';
	r = doc_set(d, id, "style", *b ? b : NULL);
	xfree(b);
	return r == 0 ? 1 : -1;
}

/* --- <details> --------------------------------------------------------------- */

/* the <summary> of a <details>: its first (0: it has none) */
static nodeid summary_of(const struct doc *d, nodeid id)
{
	nodeid k;

	for (k = d->nodes[id].first; k; k = d->nodes[k].next)
		if (d->nodes[k].type == NODE_ELEM && d->nodes[k].tag == TAG_SUMMARY)
			return k;
	return 0;
}

int doc_open(const struct doc *d, nodeid id)
{
	/* (among the words kept for style sheets: there without scripts too) */
	const char *v = doc_attr(d, id, ATTR_OTHERS);

	for (; v && *v; v += strcspn(v, " "), v += *v == ' ')
		if (strncmp(v, "open", 4) == 0 && (v[4] == ' ' || v[4] == '\0'))
			return 1;
	return 0;
}

int doc_folded(const struct doc *d, nodeid id)
{
#ifdef MANX_BIG
	nodeid p = d->nodes[id].parent, s;

	/* (one without a summary couldn't be opened: it is) */
	return p && d->nodes[p].type == NODE_ELEM && d->nodes[p].tag == TAG_DETAILS
		&& (s = summary_of(d, p)) != 0 && s != id && !doc_open(d, p);
#else
	(void)d;
	(void)id;
	return 0;
#endif
}

nodeid doc_fold_of(const struct doc *d, nodeid id)
{
#ifdef MANX_BIG
	for (; id && d->nodes[id].type == NODE_ELEM; id = d->nodes[id].parent) {
		int t = d->nodes[id].tag;
		nodeid p = d->nodes[id].parent;

		if (t == TAG_SUMMARY)
			return p && d->nodes[p].type == NODE_ELEM && d->nodes[p].tag == TAG_DETAILS
				&& summary_of(d, p) == id ? p : 0;
		if (t == TAG_A || t == TAG_BUTTON)
			return 0;
	}
#else
	(void)d;
	(void)id;
#endif
	return 0;
}
