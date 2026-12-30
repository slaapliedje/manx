/*
 * view.c - the page as shown: its layout for the screen's shape, the
 * lines in view, the selected link, the links under the pointer, text
 * selected, finds, the status line's text.
 */
#include "internal.h"

int br_plain_h(void)
{
	const struct lmetrics *m = V.m;
	int a;

	return m ? m->height(m->ctx, 0, 0, &a) : 1;
}


/* the page's lines that fit on the screen from line top (past the end,
 * as many plain lines as would) */
int br_lines_fit(long top)
{
	int h = V.pane_h, y = 0, n = 0;
	long ln;

	if (V.m == NULL)
		return h;
	if (g_have_page && g_page.heights)
		for (ln = top < 0 ? 0 : top; ln < (long)g_page.nlines; ln++) {
			y += g_page.heights[ln].height;
			if (y > h)
				return n > 0 ? n : 1;
			n++;
		}
	n += (h - y) / br_plain_h();
	return n > 0 ? n : 1;
}


int br_view_rows(void)
{
	return br_lines_fit(g_top);
}


void br_message(const char *fmt, const char *arg)
{
	snprintf(g_msg, sizeof g_msg, fmt, arg ? arg : "");
}


/* how wide n bytes at s are in span sp's look: text in its font, or the
 * images the bytes stand for */
int br_run_w(const struct page *p, const struct lspan *sp, const char *s, int n)
{
	const struct lmetrics *m = V.m;

	if (sp->face & LF_IMAGE)
		return layout_images_w(p, s, n);
	return m->width(m->ctx, sp->attr, sp->face | sp->family << 8, s, n);
}


/* the top of line ln of page p, below its first's (its foot, past the
 * last) */
long br_line_top(struct page *p, unsigned long ln)
{
	const long *t = layout_tops(p);

	if (t == NULL)
		return 0;
	return t[ln < p->nlines ? ln : p->nlines];
}


/* page p's layers in the order they're drawn: by z, the document's among
 * equals (NULL: none, or no memory) */
long *br_layer_order(const struct page *p)
{
	unsigned long i, k;
	long *ord;

	if (p->nlayers == 0 || (ord = xmalloc(p->nlayers * sizeof *ord)) == NULL)
		return NULL;
	for (i = 0; i < p->nlayers; i++) {
		/* (insertion: there are few) */
		for (k = i; k > 0 && p->layers[ord[k - 1]].z > p->layers[i].z; k--)
			ord[k] = ord[k - 1];
		ord[k] = (long)i;
	}
	return ord;
}


/* where layer ly of page p goes in the pane: its line 0's top (p's at y0,
 * x0 across), and across; h: the pane's height */
long br_layer_y(struct page *p, const struct llayer *ly, long y0, int h)
{
	if (ly->fixed == 1)
		return ly->dy;
	if (ly->fixed == 2)
		return h + ly->dy;
	return y0 + br_line_top(p, ly->line) + ly->dy;
}


/* what the status line says about a selected form field */
void br_describe_field(nodeid node, char *buf, size_t n)
{
	const struct field *f = g_have_forms ? forms_field(&g_forms, node) : NULL;
	const char *name = doc_attr(&g_doc, node, ATTR_NAME);

	if (f == NULL) {
		snprintf(buf, n, "A form field.");
		return;
	}
	switch (f->type) {
	case FT_TEXT: case FT_PASSWORD: case FT_TEXTAREA:
		snprintf(buf, n, "%s field%s%.40s: Enter to type in it",
			f->type == FT_PASSWORD ? "Password" : "Text",
			name ? " " : "", name ? name : "");
		break;
	case FT_CHECKBOX: case FT_RADIO:
		snprintf(buf, n, "%s: Enter to %s", f->type == FT_CHECKBOX ?
			"Checkbox" : "Option", f->type == FT_CHECKBOX ?
			(f->checked ? "clear it" : "tick it") : "choose it");
		break;
	case FT_SELECT:
		snprintf(buf, n, "A list: Enter to choose");
		break;
	case FT_SUBMIT: case FT_IMAGE: {
		const char *a = f->form ? doc_attr(&g_doc, f->form, ATTR_ACTION) : NULL;
		const char *m = f->form ? doc_attr(&g_doc, f->form, ATTR_METHOD) : NULL;

		snprintf(buf, n, "Button: Enter sends the form%s%.200s%s",
			a && *a ? " to " : "", a && *a ? a : "",
			m && (m[0] == 'p' || m[0] == 'P') ? " (POST)" : "");
		break;
	}
	case FT_RESET:
		snprintf(buf, n, "Button: Enter resets the form");
		break;
	default:
		snprintf(buf, n, pagejs_running() ? "A button" : "A button that needs JavaScript");
	}
}


/* what the status line says of link k: its URL, or the field it is */
void br_link_status(long k, char *buf, size_t n)
{
	const struct llink *l = &g_page.links[k];
	const char *h = l->kind == LK_HREF ?
		doc_attr(&g_doc, l->node, br_link_attr(l->node)) : NULL;
	struct url *u = xmalloc(sizeof *u);

	buf[0] = '\0';
	if (h && u && url_resolve(&g_base, h, u) == URL_OK)
		url_format(u, buf, n, 1);
	else if (l->kind == LK_FIELD)
		br_describe_field(l->node, buf, n);
	else if (l->kind == LK_CLICK)
		snprintf(buf, n, "%s", !doc_fold_of(&g_doc, l->node) ? "(a script's)"
			: doc_open(&g_doc, doc_fold_of(&g_doc, l->node))
			? "Enter closes this" : "Enter opens this");
	xfree(u);
}


/* the status line's text into buf (n bytes): the message, the link's
 * URL, how far the pictures are... */
void br_status_text(char *buf, size_t n)
{
	if (g_msg[0])
		snprintf(buf, n, "%s", g_msg);
	else if (g_hover >= 0 && (unsigned long)g_hover < g_page.nlinks)
		br_link_status(g_hover, buf, n);	/* (under the pointer) */
	else if (g_sel >= 0 && (unsigned long)g_sel < g_page.nlinks
		&& (g_sel_shown || !(g_css_busy || g_img_busy || g_frm_busy)))
		/* the selected link's URL (in a window, while the page's
		 * pictures are coming and no key has moved among the links:
		 * how far they are instead) */
		br_link_status(g_sel, buf, n);
	else if (g_css_busy || g_img_busy || g_frm_busy) {
		/* (and how much of the one being fetched is in: on a slow
		 * link a fetch is minutes, and this shows it moving) */
		unsigned long b = g_css_busy ? pcss_fetching() : g_frm_busy ? pfrm_fetching()
			: pimg_fetching();
		char prog[40];
		int total, done;

		if (g_css_busy)
			pcss_count(&total, &done);
		else if (g_frm_busy)
			pfrm_count(&total, &done);
		else
			pimg_count(&total, &done);
		prog[0] = '\0';
		if (b)
			snprintf(prog, sizeof prog, "  %lu KB", b / 1024);
		snprintf(buf, n, "%s%s%s %d of %d%s  (z: stop)", g_info,
			g_info[0] ? "  " : "", g_css_busy ? "style sheets"
			: g_frm_busy ? "frames" : "images",
			done, total, prog);
	} else if (br_js_now()) {
		int total, done;

		pagejs_count(&total, &done);
		snprintf(buf, n, "%s%sscripts %d of %d  (z: stop)", g_info,
			g_info[0] ? "  " : "", done, total);
	} else
		snprintf(buf, n, "%s", g_info);
	if (block_hits() && !g_msg[0] && strlen(buf) + 24 < n)
		sprintf(buf + strlen(buf), "%s%u blocked", buf[0] ? "  " : "",
			block_hits());
}


/* what the title row calls tab t: its page's title, else its URL */
const char *br_tab_label(const struct tab *t)
{
	const char *s = "";

	if (t == T && g_have_page)
		s = doc_title(&g_doc);
	if (!*s && t->hpos >= 0) {
		const struct hist *h = &t->hist[t->hpos];

		s = h->title && h->title[0] ? h->title : h->url;
	}
	return s ? s : "";
}


/* --- the page ------------------------------------------------------------ */

static struct lmetrics g_lm;		/* the screen's, with images' sizes */

int br_image_size(void *ctx, nodeid node, int *w, int *h)
{
	(void)ctx;
	return pimg_size(node, w, h);
}


/* how the page is measured: the screen's metrics and, when it shows
 * them, images' own sizes; NULL on a terminal */
const struct lmetrics *br_page_metrics(void)
{
	const struct lmetrics *m = V.m;

	if (m == NULL)
		return NULL;
	g_lm = *m;
	g_lm.image = g_images && V.images ? br_image_size : NULL;
	g_lm.image_ctx = NULL;
	g_lm.view_h = V.pane_h;
	return &g_lm;
}


void br_relayout(long max_lines)
{
	if (g_doc.sheet)
		css_checked_by(g_doc.sheet, br_h_checked, NULL);
	if (g_have_page)
		layout_free(&g_page);
	if (layout_run_m(&g_page, &g_doc, V.m ? V.pane_w : V.cols,
		V.cs, (unsigned long)max_lines, 0, g_have_forms ? &g_forms : NULL,
		br_page_metrics()) < 0) {
		g_have_page = 0;
		br_message("out of memory for the layout", NULL);
		return;
	}
	g_have_page = 1;
	/* (frames shown now whose documents aren't in yet) */
	if (pfrm_sync(&g_page))
		g_frm_busy = 1;
	/* (sizes may have changed: images to decode again) */
	if (g_lm.image) {
		pimg_bgs(&g_page);
		g_img_busy = 1;
	}
}


long br_max_top(void)
{
	long m;

	if (V.m && g_page.heights) {
		/* the top from which the last lines fill the pane */
		int y = 0, h = V.pane_h;

		for (m = (long)g_page.nlines - 1; m >= 0; m--) {
			y += g_page.heights[m].height;
			if (y > h)
				return m + 1;
		}
		return 0;
	}
	m = (long)g_page.nlines - br_view_rows();
	return m < 0 ? 0 : m;
}


/* where a page down from line top goes: the last line shown whole at the
 * top (one line in common); a line on at the least, as when the one at
 * the top alone fills the pane (a tall picture) */
long br_page_down_from(long top)
{
	int n = br_lines_fit(top);

	return top + (n > 1 ? n - 1 : 1);
}


/* ... and a page up: the line at the top shown whole at the bottom */
long br_page_up_from(long top)
{
	long ln = top;

	if (V.m && g_have_page && g_page.heights
		&& top >= 0 && top < (long)g_page.nlines) {
		int h = V.pane_h, y = g_page.heights[top].height;

		for (ln = top; ln > 0; ln--) {
			y += g_page.heights[ln - 1].height;
			if (y > h)
				break;
		}
	} else
		ln = top - (br_lines_fit(top) - 1);
	return ln < top ? ln : top - 1;
}


int br_link_visible(long k)
{
	long ln;

	if (k < 0 || (unsigned long)k >= g_page.nlinks)
		return 0;
	ln = (long)g_page.links[k].line;
	return ln >= g_top && ln < g_top + br_view_rows();
}


/* the first link on screen (or -1) */
long br_first_visible(void)
{
	unsigned long k;

	for (k = 0; k < g_page.nlinks; k++)
		if ((long)g_page.links[k].line >= g_top)
			return br_link_visible((long)k) ? (long)k : -1;
	return -1;
}


void br_scroll_to(long top)
{
	if (top > br_max_top())
		top = br_max_top();
	if (top < 0)
		top = 0;
	if (top != g_top && g_have_page && g_lm.image) {
		/* (images left off the screen for lack of room there, or
		 * dropped from it, may be in view now) */
		g_img_busy = 1;
	}
	g_top = top;
	if (!br_link_visible(g_sel))
		g_sel = br_first_visible();
}


/* --- form fields -------------------------------------------------------- */

/* keep the place when a field's value changes the layout */
void br_relayout_keep(void)
{
	long t = g_top, k = g_sel;

	br_relayout(0);
	br_scroll_to(t);
	if (br_link_visible(k))
		g_sel = k;
}


/* the link index of a field (or -1) */
long br_link_of(nodeid node)
{
	unsigned long k;

	for (k = 0; k < g_page.nlinks; k++)
		if (g_page.links[k].node == node)
			return (long)k;
	return -1;
}


void br_select_link(long k)
{
	if (k < 0)
		return;
	g_sel = k;
	if (!br_link_visible(k)) {
		br_scroll_to((long)g_page.links[k].line - br_view_rows() / 3);
		g_sel = k;
	}
}


/* the columns text of n bytes takes on the screen */
int br_text_cols(const char *t, size_t n)
{
	const char *e = t + n;
	int c = 0;

	if (V.cs != TCS_UTF8)
		return (int)n;
	while (t < e)
		c += ucs_width(utf8_get(&t));
	return c;
}


/* the link (0-based) under screen row/col, or -1 */
long br_link_at(int row, int col)
{
	const struct page *p = &g_page;
	const struct lline *l;
	long ln = g_top + row - 1;
	unsigned long off, end, s;
	int c;

	if (!g_have_page || row < 1 || row > br_view_rows() || ln >= (long)p->nlines)
		return -1;
	l = &p->lines[ln];
	off = l->off;
	end = l->off + l->len;
	s = l->span;
	c = l->indent;
	while (off < end) {
		unsigned long next = end;
		const struct lspan *sp;
		int w;

		s = layout_span_at(p, s, off);
		sp = &p->spans[s];
		if (s + 1 < p->nspans && p->spans[s + 1].off < end)
			next = p->spans[s + 1].off;
		w = br_text_cols(p->text + off, (size_t)(next - off));
		if (col >= c && col < c + w)
			return sp->link ? (long)sp->link - 1 : -1;
		c += w;
		off = next;
	}
	return -1;
}


/* the link (0-based) of line ln of page p (the page, or a layer) at x
 * across it, yr below the line's top (a line above, its tall content
 * reaching down: only what does), or -1 */
long br_link_on_line(const struct page *p, long ln, int x, long yr, int what)
{
	const struct lline *l = &p->lines[ln];
	unsigned long off = l->off, end = l->off + l->len, s = l->span;
	int c = l->indent;

	while (off < end) {
		unsigned long next = end;
		const struct lspan *sp;
		int w;

		s = layout_span_at(p, s, off);
		sp = &p->spans[s];
		if (s + 1 < p->nspans && p->spans[s + 1].off < end)
			next = p->spans[s + 1].off;
		w = br_run_w(p, sp, p->text + off, (int)(next - off));
		if (x >= c && x < c + w) {
			/* (a descender's worth below its baseline) */
			if (yr >= p->heights[ln].height
				&& yr > (sp->asc ? sp->asc : p->heights[ln].ascent) + 4)
				return -1;
			if (what)		/* (the element there) */
				return sp->node ? (long)sp->node : -1;
			return sp->link ? (long)sp->link - 1 : -1;
		}
		c += w;
		off = next;
	}
	return -1;
}


/* the link (0-based) under x, y of the pane in page p's layers, the top
 * one first (p's line 0's top at y0, x0 across; h: the pane's height),
 * or -1 */
long br_layer_link_at(struct page *p, int x0, long y0, int x, int y, int h, int what)
{
	long *ord = br_layer_order(p), k = -1, i;

	if (ord == NULL)
		return -1;
	for (i = (long)p->nlayers - 1; i >= 0 && k < 0; i--) {
		struct llayer *ly = &p->layers[ord[i]];
		struct page *lp = &ly->pg;
		long ly0 = br_layer_y(p, ly, y0, h), top;
		int lx = (ly->fixed ? 0 : x0) + ly->x;
		unsigned long ln;

		if ((k = br_layer_link_at(lp, lx, ly0, x, y, h, what)) >= 0 || lp->heights == NULL)
			continue;
		for (ln = 0; ln < lp->nlines && k < 0; ln++) {
			top = ly0 + br_line_top(lp, ln);
			if (y >= top && y < top + lp->heights[ln].height + lp->heights[ln].over)
				k = br_link_on_line(lp, (long)ln, x - lx, y - top, what);
		}
	}
	xfree(ord);
	return k;
}


/* the link (0-based) under x, y of the pane, in fonts; or -1. what 1:
 * the element there (its node), or -1 */
long br_link_at_px(int x, int y, int what)
{
	const struct page *p = &g_page;
	const long *tops;
	long ln, k;
	int ly = 0;

	if (!g_have_page || !p->heights || x < 0 || y < 0)
		return -1;
	/* (positioned elements: over the rest) */
	if (p->nlayers && (tops = layout_tops(&g_page)) != NULL
		&& (k = br_layer_link_at(&g_page, 0, -tops[g_top], x, y, V.pane_h, what)) >= 0)
		return k;
	for (ln = g_top; ln < (long)p->nlines; ln++) {
		if (y < ly + p->heights[ln].height)
			break;
		ly += p->heights[ln].height;
	}
	if (ln >= (long)p->nlines)
		return -1;
	if ((k = br_link_on_line(p, ln, x, y - ly, what)) >= 0)
		return k;
	/* a tall cell's line (a picture) reaching down from a band above */
	if (p->max_over > 0 && (tops = layout_tops(&g_page)) != NULL) {
		long ya = tops[g_top] + y, l2;

		for (l2 = ln - 1; l2 >= 0 && ya - tops[l2 + 1] < p->max_over; l2--)
			if (ya < tops[l2 + 1] + p->heights[l2].over
				&& (k = br_link_on_line(p, l2, x, ya - tops[l2], what)) >= 0)
				return k;
	}
	return -1;
}


/* next link on screen (dir 1) or previous (-1), scrolling when there is
 * none on screen */
void br_move_link(int dir)
{
	long k = g_sel, rows = br_view_rows();

	if (k < 0)
		k = dir > 0 ? -1 : (long)g_page.nlinks;
	for (k += dir; k >= 0 && k < (long)g_page.nlinks; k += dir) {
		long ln = (long)g_page.links[k].line;

		if (br_link_visible(k)) {
			g_sel = k;
			return;
		}
		if ((dir > 0 && ln >= g_top + rows) || (dir < 0 && ln < g_top))
			break;
	}
	/* none on screen that way: scroll a page, taking the next link if
	 * it's there */
	if (dir > 0 && g_top >= br_max_top()) {
		br_bell();
		return;
	}
	if (dir < 0 && g_top == 0) {
		br_bell();
		return;
	}
	br_scroll_to(dir > 0 ? br_page_down_from(g_top) : br_page_up_from(g_top));
	if (k >= 0 && k < (long)g_page.nlinks && br_link_visible(k))
		g_sel = k;
}


/* Tab: the next link anywhere */
void br_jump_link(int dir)
{
	long k = g_sel + dir;

	if (g_page.nlinks == 0) {
		br_bell();
		return;
	}
	if (k < 0)
		k = (long)g_page.nlinks - 1;
	if (k >= (long)g_page.nlinks)
		k = 0;
	g_sel = k;
	if (!br_link_visible(k)) {
		g_top = (long)g_page.links[k].line - br_view_rows() / 3;
		br_scroll_to(g_top);
		g_sel = k;
	}
}


/* --- the pointer, new windows, saving, the source, the history ----------- */

/* the pointer has moved to x, y of the pane (row, col; x -1: it left):
 * the link under it, for the status line, and the pointer a hand over it;
 * 1 when the page changed (:hover) and is to be drawn */
int br_hover_moved(int x, int y, int row, int col)
{
	long k = -1, node = -1;
	int changed = 0;

	if (x >= 0 && g_have_page) {
		k = V.m ? br_link_at_px(x, y, 0) : br_link_at(row, col);
		if (V.m)
			node = br_link_at_px(x, y, 1);
	}
	/* (:hover: a menu may open or close) */
	if (g_doc.sheet && css_hover(g_doc.sheet, &g_doc, node > 0 ? (nodeid)node : 0)) {
		br_relayout_keep();
		changed = 1;
	}
	if (k != g_hover) {
		g_hover = k;
		br_pointer(k >= 0);
	}
	return changed;
}


/* --- a selection: text dragged over ------------------------------------- */

int br_sel_any(void)
{
	return g_sel_a >= 0 && g_sel_b >= 0 && g_sel_a != g_sel_b;
}


unsigned long br_sel_lo(void)
{
	return (unsigned long)(g_sel_a < g_sel_b ? g_sel_a : g_sel_b);
}


unsigned long br_sel_hi(void)
{
	return (unsigned long)(g_sel_a < g_sel_b ? g_sel_b : g_sel_a);
}


/* how wide n bytes at s are in span sp's look: units in fonts, else
 * columns */
int br_sel_w(const struct page *p, const struct lspan *sp, const char *s, int n)
{
	return V.m ? br_run_w(p, sp, s, n) : br_text_cols(s, (size_t)n);
}


/* the byte of line ln nearest x across it (units in fonts, else
 * columns): a character's near edge, or the line's end */
long br_sel_byte_on_line(long ln, int x)
{
	const struct page *p = &g_page;
	const struct lline *l = &p->lines[ln];
	unsigned long off = l->off, end = l->off + l->len, s = l->span;
	int c = l->indent;

	if (x < c)
		return (long)off;
	while (off < end) {
		unsigned long next = end;
		const struct lspan *sp;
		const char *t, *q, *prev;
		int w, pw = 0, qw;

		s = layout_span_at(p, s, off);
		sp = &p->spans[s];
		if (s + 1 < p->nspans && p->spans[s + 1].off < end)
			next = p->spans[s + 1].off;
		t = p->text + off;
		w = br_sel_w(p, sp, t, (int)(next - off));
		if (x >= c + w) {
			c += w;
			off = next;
			continue;
		}
		/* in this run: a picture is one thing; text, character by
		 * character, the nearer edge of the one under x */
		if (sp->face & LF_IMAGE)
			return x < c + w / 2 ? (long)off : (long)next;
		for (q = t; q < p->text + next; ) {
			prev = q;
			if (V.cs == TCS_UTF8)
				utf8_get(&q);
			else
				q++;
			qw = br_sel_w(p, sp, t, (int)(q - t));
			if (x < c + (pw + qw) / 2)
				return (long)(prev - p->text);
			pw = qw;
		}
		return (long)next;
	}
	return (long)end;
}


/* the byte of g_page.text under x, y of the pane (in fonts) or screen
 * row, col (cells), or -1. Above or below the pane: the line beyond
 * that edge, and *dir says which way the page should scroll to show
 * it. */
long br_sel_point(int x, int y, int row, int col, int *dir)
{
	const struct page *p = &g_page;
	long ln, last = (long)p->nlines - 1;

	*dir = 0;
	if (!g_have_page || p->nlines == 0)
		return -1;
	if (V.m && p->heights) {
		int ly = 0, h = V.pane_h;

		if (y < 0) {
			*dir = -1;
			ln = g_top > 0 ? g_top - 1 : 0;
			return (long)p->lines[ln].off;
		}
		for (ln = g_top; ln <= last; ln++) {
			if (y < ly + p->heights[ln].height)
				break;
			ly += p->heights[ln].height;
			if (ly >= h) {
				*dir = 1;
				break;
			}
		}
		if (ln > last)
			ln = last;
		if (*dir || ln > last)
			return (long)(p->lines[ln].off + p->lines[ln].len);
		return br_sel_byte_on_line(ln, x);
	}
	if (row < 1) {
		*dir = -1;
		ln = g_top > 0 ? g_top - 1 : 0;
		return (long)p->lines[ln].off;
	}
	if (row > br_view_rows()) {
		*dir = 1;
		ln = g_top + br_view_rows();
		if (ln > last)
			ln = last;
		return (long)(p->lines[ln].off + p->lines[ln].len);
	}
	ln = g_top + row - 1;
	if (ln > last)
		return (long)(p->lines[last].off + p->lines[last].len);
	return br_sel_byte_on_line(ln, col);
}


/* the selected text: the lines' parts of it, a newline between lines,
 * pictures left out; into buf (n bytes), its length */
/* the page's text between offsets lo and hi, a line a line, into buf */
size_t br_page_text(char *buf, size_t n, unsigned long lo, unsigned long hi)
{
	const struct page *p = &g_page;
	unsigned long ln;
	size_t len = 0;
	int first = 1;

	for (ln = 0; ln < p->nlines && len + 1 < n; ln++) {
		const struct lline *l = &p->lines[ln];
		unsigned long off = l->off, end = l->off + l->len, s = l->span;

		if (end < lo || off > hi || (l->len == 0 && (off <= lo || off >= hi)))
			continue;
		if (!first)
			buf[len++] = '\n';
		first = 0;
		while (off < end && len + 1 < n) {
			unsigned long next = end, a, e;
			const struct lspan *sp;

			s = layout_span_at(p, s, off);
			sp = &p->spans[s];
			if (s + 1 < p->nspans && p->spans[s + 1].off < end)
				next = p->spans[s + 1].off;
			a = off > lo ? off : lo;
			e = next < hi ? next : hi;
			if (a < e && !(sp->face & LF_IMAGE)) {
				if (e - a > n - 1 - len)
					e = a + (n - 1 - len);
				memcpy(buf + len, p->text + a, e - a);
				len += e - a;
			}
			off = next;
		}
	}
	buf[len] = '\0';
	return len;
}


size_t br_sel_text(char *buf, size_t n)
{
	return br_page_text(buf, n, br_sel_lo(), br_sel_hi());
}


/* the selection to other programs: the primary selection (dragged) or
 * the clipboard (copied) */
void br_sel_copy(int primary)
{
	char *buf;
	size_t cap, n, chars = 0, i;

	if (!br_sel_any())
		return;
	cap = br_sel_hi() - br_sel_lo() + g_page.nlines + 1;
	if ((buf = xmalloc(cap)) == NULL)
		return;
	n = br_sel_text(buf, cap);
	br_copy(buf, n, primary);
	if (!primary) {
		char what[40];

		for (i = 0; i < n; i++)
			if (((unsigned char)buf[i] & 0xC0) != 0x80)
				chars++;
		sprintf(what, "%lu character%s", (unsigned long)chars,
			chars == 1 ? "" : "s");
		br_message("Copied %s.", what);
	}
	xfree(buf);
}


void br_sel_clear(void)
{
	g_sel_a = g_sel_b = -1;
	g_selecting = 0;
}


/* the button moving on the page (K_DRAG), and let go (K_DRAGEND): the
 * selection from where it went down to where it is, scrolling when it
 * is held above or below the pane */
void br_drag_moved(int ax, int ay, int arow, int acol, int x, int y, int row,
	int col, int end)
{
	int dir;
	long b;

	if (!g_have_page)
		return;
	if (!g_selecting) {
		g_sel_a = br_sel_point(ax, ay, arow, acol, &dir);
		g_sel_b = g_sel_a;
		g_selecting = 1;
		g_hover = -1;
		br_pointer(0);
	}
	b = br_sel_point(x, y, row, col, &dir);
	if (dir)
		br_scroll_to(g_top + dir);
	if (b >= 0)
		g_sel_b = b;
	if (end) {
		g_selecting = 0;
		br_sel_copy(1);
	}
}


/* Ctrl-A: the whole page */
void br_select_all(void)
{
	if (!g_have_page || g_page.text_len == 0)
		return;
	g_sel_a = 0;
	g_sel_b = (long)g_page.text_len;
	g_selecting = 0;
	br_sel_copy(1);
}


/* --- find ------------------------------------------------------------ */

int br_lower(int c)
{
	return c >= 'A' && c <= 'Z' ? c + 32 : c;
}


void br_find(int dir)
{
	const struct page *p = &g_page;
	size_t k = strlen(g_find);
	long ln, start, count;
	unsigned long from;

	if (!k || !g_have_page || p->nlines == 0)
		return;
	/* from just after (or before) the last match, else the screen top */
	start = g_find_line >= 0 && g_find_line >= g_top
		&& g_find_line < g_top + br_view_rows() ? g_find_line : g_top;
	from = g_find_line == start ? (unsigned long)g_find_off : 0;
	for (count = 0, ln = start; count <= (long)p->nlines; count++) {
		const struct lline *l = &p->lines[ln];
		unsigned long o, end = l->off + l->len;
		unsigned long hit = 0;
		int found = 0;

		for (o = l->off; o + k <= end; o++) {
			size_t i;

			if (count == 0 && (dir > 0 ? o <= from && from
				&& g_find_line == start : o >= from
				&& g_find_line == start))
				continue;
			for (i = 0; i < k; i++)
				if (br_lower((unsigned char)p->text[o + i])
					!= br_lower((unsigned char)g_find[i]))
					break;
			if (i == k) {
				hit = o;
				found = 1;
				if (dir > 0)
					break;
			}
		}
		if (found) {
			g_find_line = ln;
			g_find_off = (long)hit;
			if (ln < g_top || ln >= g_top + br_view_rows())
				br_scroll_to(ln - br_view_rows() / 3);
			return;
		}
		ln += dir;
		if (ln >= (long)p->nlines)
			ln = 0;
		if (ln < 0)
			ln = (long)p->nlines - 1;
	}
	g_find_line = -1;
	br_message("\"%s\" not found.", g_find);
}


/* lay out again, keeping the same text at the top (lines may have moved) */
void br_relayout_same_text(void)
{
	unsigned long off = g_have_page && g_top < (long)g_page.nlines ?
		g_page.lines[g_top].off : 0;
	int at_top = g_top == 0;
	long i;

	br_relayout(0);
	g_sel_a = g_sel_b = -1;	/* (its bytes have moved) */
	g_selecting = 0;
	/* (at the top it stays there: its first lines may have no text) */
	for (i = 0; !at_top && i + 1 < (long)g_page.nlines
		&& g_page.lines[i + 1].off <= off; i++)
		;
	g_top = i;
	br_scroll_to(g_top);
}
