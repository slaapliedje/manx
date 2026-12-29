/*
 * doc.h - a parsed document, compact for small machines: nodes are 16
 * bytes and refer to each other by 16-bit index; text and attributes live
 * in two pools. Everything is freed at once when the page is left.
 */
#ifndef MANX_DOC_H
#define MANX_DOC_H

#include <stddef.h>

typedef unsigned short nodeid;		/* 0 = none */

enum { NODE_FREE = 0, NODE_ELEM = 1, NODE_TEXT = 2, NODE_ROOT = 3 };

struct node {
	unsigned char type;
	unsigned char tag;		/* enum tag, for NODE_ELEM */
	nodeid parent, first, last, next;
	unsigned short flags;		/* NF_ */
	unsigned long data;		/* text or attribute pool offset */
};

/* node flags */
#define NF_COPY		1	/* the parser's copy of a formatting element
				 * (HTML5 opens them again past a block) */
#define NF_CLICK	2	/* a script listens for clicks on it */
#define NF_OPENED	8	/* an <svg>'s insides are nodes, too */
#define NF_REDRAW	16	/* ... and changed: its picture is made again */
#define NF_AGAIN	32	/* its number was another's before (forms_sync) */
#define NF_SHADOW	4	/* a shadow root (TAG_SHADOW) */
#define NF_HOST		64	/* has a shadow root among its children */
#define NF_FRAME	128	/* ... a frame's document (an <iframe>'s, html/frame.h): a
				 * shadow root whose scripts are not the page's */

#define DOC_MAX_NODES	65535U

struct css_sheet;

#define DOC_PIECE	2	/* doc.scripts: HTML a script gave, not yet in a page */

struct doc {
	struct node *nodes;		/* nodes[0] unused, nodes[1] the root */
	unsigned long nnodes, cap_nodes;
	char *text;			/* NUL-terminated UTF-8 runs */
	unsigned long text_len, text_cap;
	unsigned char *attr;		/* (id, value NUL)... 0 per element */
	unsigned long attr_len, attr_cap;	/* (see ATTR_LEN below) */
	nodeid attr_own;		/* whose list alone the last one written is (0: maybe shared) */
	size_t byte_cap;		/* all three together */
	int truncated;			/* hit a limit: the rest was dropped */
	nodeid last_text;		/* the text node that ends the text pool */
	nodeid res_parent;		/* doc_text_reserve's parent */
	int res_extend;			/* ... extending last_text */
	struct css_sheet *sheet;	/* its <style> rules (style/css.h), or NULL */
	nodeid free, free_last;		/* numbers to be had again, by next */
	unsigned long nfree;
	int img_w;			/* pictures are shown up to this wide:
					 * a srcset's choice is made for it as
					 * the page is read (only that one is
					 * kept); 0: none shown, so srcset and
					 * data-src aren't kept at all */
	int scripts;			/* scripts will see it: their text is kept,
					 * and every attribute (ATTR_RAW); what is in
					 * a <noscript> isn't shown */
};

/* An empty document with its root node; byte_cap bounds the memory it
 * may take (0: DOC_DEFAULT_CAP). 0 or -1 (out of memory). The default
 * holds the web's long articles whole on the big builds (a 2 MB Wikipedia
 * article takes 3 MB here), and is what the small machines can give. */
#ifdef MANX_BIG
#define DOC_DEFAULT_CAP	(4096UL * 1024)
#else
#define DOC_DEFAULT_CAP	(1200UL * 1024)
#endif
int doc_init(struct doc *d, size_t byte_cap);
void doc_free(struct doc *d);

/* Add an element as parent's last child; 0 when the document is full.
 * Attributes are added right after, with doc_attr_add, then closed with
 * doc_attr_end. */
nodeid doc_add_elem(struct doc *d, nodeid parent, int tag);
void doc_attr_add(struct doc *d, int attr, const char *value);
/* An element's attributes, from attr + its node's data: each an ATTR_*
 * byte, its value's length in three bytes (high first), the value and a
 * NUL; a 0 byte ends the list. ATTR_LEN(p): the length of the attribute
 * at p (unsigned char *); ATTR_NEXT(p): the one after it. */
#define ATTR_VALUE_MAX	0xFFFFFFUL
#define ATTR_HDR	4
#define ATTR_LEN(p)	((unsigned long)(p)[1] << 16 | (unsigned long)(p)[2] << 8 | (p)[3])
#define ATTR_NEXT(p)	((p) + ATTR_HDR + ATTR_LEN(p) + 1)
void doc_attr_end(struct doc *d);
/* One more for an element read a while ago (its list is written again). */
void doc_attr_more(struct doc *d, nodeid id, int attr, const char *value);

/*
 * Of an <img> or <source> srcset (url [Nw | Nx], ...), the candidate to
 * fetch for a picture shown target units wide: the smallest at least that
 * wide (w), else the widest; with densities (x), the lowest. Not WebP or
 * AVIF, which can't be shown here. Its URL (*len bytes into ss), or NULL.
 */
const char *doc_srcset_pick(const char *ss, int target, size_t *len);

/* The picture an <object> id shows (its data=: a PNG, GIF or JPEG, by its
 * type= or its name), or NULL: it shows what's in it instead. */
const char *doc_object_image(const struct doc *d, nodeid id);

/* Node id and all in it aren't wanted any more (it is in no parent): their
 * numbers are given out again, the longest free first. */
void doc_forget(struct doc *d, nodeid id);
/* The pools without what no node has any more, if that is much. (Strings move, as
 * when they grow.) 1 if it was done. */
int doc_tidy(struct doc *d);

/* Take a node (and what's inside) out of its parent's children; its
 * space stays used until the document is freed. */
void doc_unlink(struct doc *d, nodeid id);

/* Put id (a child of ref's parent) just before ref. */
void doc_move_before(struct doc *d, nodeid id, nodeid ref);

/* Move id (and what's in it) to be parent's last child. */
void doc_reparent(struct doc *d, nodeid id, nodeid parent);

/* Move all of from's children to the end of to's. */
void doc_move_children(struct doc *d, nodeid from, nodeid to);

/* Append text to parent: joined to its last child if that is text and
 * still ends the pool. */
void doc_add_text(struct doc *d, nodeid parent, const char *s, size_t n);

/*
 * Write text straight into the pool (the parser's hot path): reserve room
 * for up to max bytes as parent's text, write them at the pointer, then
 * commit how many were written. NULL when the document is full.
 */
char *doc_text_reserve(struct doc *d, nodeid parent, size_t max);
void doc_text_commit(struct doc *d, size_t written);

/*
 * Changes by a script (js/page.c). Nodes keep their numbers; what is taken out
 * stays, in no parent, and may go back in. Text and attributes are written
 * again at their pool's end - which may move: pointers into it from before a
 * change are no good after it.
 */
nodeid doc_new(struct doc *d, int type, int tag);	/* in no parent; 0: full */
/* id (and what is in it) into parent before its child `before' (0: last);
 * from where it was. 0, or -1: it would be in itself. */
int doc_insert(struct doc *d, nodeid parent, nodeid id, nodeid before);
int doc_set_text(struct doc *d, nodeid id, const char *s, size_t n);
int doc_connected(const struct doc *d, nodeid id);	/* is it in the page? */

/* An attribute by its name in small letters, kept by itself or in ATTR_RAW:
 * its value (a static copy for the latter), or NULL. Set to NULL: taken away. */
const char *doc_get(const struct doc *d, nodeid id, const char *name);
/* its hidden=""; a <dialog> has it until it is open */
const char *doc_hidden(const struct doc *d, nodeid id);
int doc_set(struct doc *d, nodeid id, const char *name, const char *value);
/* Is id folded away: in a <details> that isn't open, and not its <summary>? */
int doc_folded(const struct doc *d, nodeid id);
/* The <details> whose <summary> id is, or is in (0: none; a link or a button in
 * it is itself) */
nodeid doc_fold_of(const struct doc *d, nodeid id);
/* is <details> id open? */
int doc_open(const struct doc *d, nodeid id);
/* One property (key, small letters or --x) of its style="": set (NULL: taken out);
 * 1: changed, 0: it was so, -1: no memory. Its value (*n bytes), or NULL. */
int doc_style_set(struct doc *d, nodeid id, const char *key, const char *value);
const char *doc_style_get(const struct doc *d, nodeid id, const char *key, size_t *n);
/* the names of all it has, each NUL-ended, and an empty one, into out */
void doc_names(const struct doc *d, nodeid id, char *out, size_t n);
/* An element's name: its tag's, or what an unknown one was called. */
const char *doc_name(const struct doc *d, nodeid id);

/* reading */
#define DOC_NODE(d, id)	(&(d)->nodes[id])
const char *doc_text(const struct doc *d, nodeid id);
const char *doc_attr(const struct doc *d, nodeid id, int attr);

/* Shadow trees: a TAG_SHADOW element (NF_SHADOW), first among its host's
 * children (the host NF_HOST), holds what the host shows instead of its own
 * children; a <slot> in it shows those of the host's children whose slot=
 * names it (text, and elements without one, the slot without a name), or
 * what it holds itself when none does. What is drawn walks this flat tree:
 * flat_first, flat_next, flat_parent. */
nodeid doc_shadow(const struct doc *d, nodeid host);	/* its shadow root; 0 none */
int doc_frame_depth(const struct doc *d, nodeid id);	/* frames id is in, 0: the page's own */
nodeid doc_root_of(const struct doc *d, nodeid id);	/* the shadow root id is in; 0: the page */
nodeid doc_slot_of(const struct doc *d, nodeid id);	/* the <slot> a host's child shows in; 0 */
nodeid doc_flat_first(const struct doc *d, nodeid id);
nodeid doc_flat_next(const struct doc *d, nodeid id);
nodeid doc_flat_parent(const struct doc *d, nodeid id);
size_t doc_bytes(const struct doc *d);

/* The text of the first <title>, white space collapsed (static buffer). */
const char *doc_title(const struct doc *d);

/* An indented dump of the tree (to a FILE *), for tests and uparse. */
void doc_dump(const struct doc *d, void *file);

#endif /* MANX_DOC_H */
