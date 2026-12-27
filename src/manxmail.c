/*
 * manxmail.c - mail on a screen of cells: the mail library
 * (mail/manxmail.h) with a terminfo screen in front of it (manxmail) or
 * an X11 window (xmanxmail: the same program linked with
 * frontend/x11, as xmanx is manx), each message shown through Manx's
 * HTML engine. A program of its own, so the browser stays as small as it
 * is. What is here is only what a screen needs: the drawing, the keys
 * and the mouse, the editor run for a draft.
 *
 *   manxmail [FOLDER]
 *
 * With no account set, the first run asks for one and writes it.
 *
 * Settings, in ~/.manx/config (or MANX_MAIL_IMAP and so on in the
 * environment):
 *   mail_imap = imap.gmail.com	the server: port 993, TLS (host:port)
 *   mail_user = name@gmail.com	the login
 *   mail_html = off		show a message's plain text first
 * The password: the first line of ~/.manx/mailpass, a file only its owner
 * can read (chmod 600) - else asked for. (Gmail: an app password, which
 * needs 2-Step Verification on.)
 *
 * Nothing a message links to is fetched: no pictures, no style sheets
 * (they tell the sender it was read). A link opens in manx (xmanx).
 *
 * xmanxmail's own settings:
 *   mail_geometry = 84x30	the window, in characters (and +X+Y)
 *   mail_xterm = xterm		the terminal the editor runs in (-title, -e)
 *   mail_xedit = nedit		or an editor with a window of its own
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include "os.h"
#include "config.h"
#include "screen.h"
#include "doc.h"
#include "load.h"
#include "layout.h"
#include "tags.h"
#include "utf8.h"
#include "manxmail.h"
#include "css.h"

static struct mail *g_s;		/* the session */
static struct mail_account g_acct;
static int g_sel, g_top;		/* in the list: chosen, first shown */
static char g_status[512];
static int g_quit;
static char g_manx[600];		/* manx, where manxmail was run from */
static int g_win;			/* in a window of its own (xmanxmail) */
static int g_scr;			/* the screen is open */
static int g_pending = -1;		/* a key the message's view left the list */

/* a window's buttons, and what each sends */
static const char *const g_labels[] = {
	"List", "Get Mail", "New", "Reply", "Reply All", "Forward", "Folders"
};
static const int g_keys[] = { 'u', 'g', 'm', 'r', 'a', 'f', 'c' };
#define NLABELS	((int)(sizeof g_keys / sizeof g_keys[0]))

/* the message open */
static struct doc g_doc;
static struct page g_page;
static struct html_load g_load;
static int g_have_page;
static char g_hdr[8][480];
static int g_nhdr;
static long g_vtop, g_link = -1;

static void say(const char *fmt, const char *arg)
{
	snprintf(g_status, sizeof g_status, fmt, arg ? arg : "");
}

/* the next key, the mouse's click, wheel and scrollbar among them; what
 * else a window sends (the pointer moving, a drag) is nothing here */
static int key(void)
{
	for (;;) {
		int k = scr_getkey(-1);

		switch (k) {
		case K_HOVER: case K_DRAG: case K_DRAGEND: case K_MOUSE2:
		case K_MENU: case K_PASTE: case K_FIELD:
			continue;
		case K_RELOAD:
			return 'g';
		}
		return k;
	}
}

/* --- text for the terminal --------------------------------------------- */

/* UTF-8 u into the terminal's character set, at most cols columns */
static void term_fit(const char *u, char *out, size_t n, int cols)
{
	size_t o = 0;
	int c = 0;

	while (*u && o + 6 < n && c < cols) {
		const char *s = u;
		unsigned long cp;
		int w;

		if ((unsigned char)*u < 0x80) {
			if ((unsigned char)*u >= 32)
				out[o++] = *u, c++;
			u++;
			continue;
		}
		cp = utf8_get(&u);
		if (scr_cs == TCS_UTF8) {
			w = ucs_width(cp);
			if (c + w > cols)
				break;
			memcpy(out + o, s, (size_t)(u - s));
			o += (size_t)(u - s);
			c += w;
		} else {
			o += (size_t)translit(cp, scr_cs == TCS_LATIN1, out + o);
			c++;
		}
	}
	out[o] = '\0';
}

static void put_fit(int row, int col, const char *u, int cols, int attr)
{
	char t[1200];

	if (cols <= 0)
		return;
	term_fit(u, t, sizeof t, cols);
	scr_put(row, col, t, (int)strlen(t), attr);
}

static void bar(int row, const char *u)
{
	scr_fill(row, 0, scr_cols, ' ', CA_REV);
	put_fit(row, 0, u, scr_cols, CA_REV | CA_BOLD);
}

static void status(const char *help)
{
	scr_fill(scr_rows - 1, 0, scr_cols, ' ', 0);
	put_fit(scr_rows - 1, 0, g_status[0] ? g_status : help, scr_cols, 0);
}

/* a line editor on the status line: 1 on Enter; mask: show stars */
static int prompt(const char *label, char *buf, size_t n, int mask)
{
	size_t len = strlen(buf);
	int lw = (int)strlen(label);

	for (;;) {
		int k, r = scr_rows - 1, start = 0;
		char shown[400];

		scr_fill(r, 0, scr_cols, ' ', 0);
		scr_put(r, 0, label, lw, CA_BOLD);
		if ((int)len > scr_cols - lw - 2)
			start = (int)len - (scr_cols - lw - 2);
		if (mask) {
			size_t i;

			for (i = 0; i < len - (size_t)start && i < sizeof shown - 1; i++)
				shown[i] = '*';
			shown[i] = '\0';
		} else
			snprintf(shown, sizeof shown, "%s", buf + start);
		scr_put(r, lw, shown, (int)strlen(shown), 0);
		scr_cursor(r, lw + (int)strlen(shown));
		scr_flush(0);
		k = key();
		if (k == '\r') {
			scr_cursor(-1, -1);
			return 1;
		}
		if (k == 27 || k == 3 || k == 7 || k == K_CLOSE) {
			scr_cursor(-1, -1);
			return 0;
		}
		if ((k == 8 || k == 127) && len > 0)
			buf[--len] = '\0';
		else if (k == 21)
			buf[len = 0] = '\0';
		else if (k >= 32 && k < 256 && k != 127 && len + 1 < n) {
			buf[len++] = (char)k;
			buf[len] = '\0';
		}
	}
}

/* a list to choose from (UTF-8 items): its index, or -1 */
static int menu(const char *title, char **items, int n, int cur)
{
	int top = 0;

	for (;;) {
		int rows = scr_rows - 2, i, k;

		if (cur < top)
			top = cur;
		if (cur >= top + rows)
			top = cur - rows + 1;
		scr_erase();
		bar(0, title);
		for (i = 0; i < rows && top + i < n; i++) {
			int a = top + i == cur ? CA_REV : 0;

			scr_fill(1 + i, 0, scr_cols, ' ', a);
			put_fit(1 + i, 2, items[top + i], scr_cols - 2, a);
		}
		say("", NULL);
		status("Enter choose  Esc back");
		scr_scroll(top, rows, n);
		scr_button_on(0, 1);	/* (List: back) */
		scr_flush(0);
		k = key();
		switch (k) {
		case K_MOUSE:
			/* (a click chooses) */
			if (scr_mouse_row < 1 || top + scr_mouse_row - 1 >= n
				|| scr_mouse_row > rows)
				break;
			return top + scr_mouse_row - 1;
		case K_WHEELUP:
			cur = cur > 3 ? cur - 3 : 0;
			break;
		case K_WHEELDN:
			cur = cur + 3 < n ? cur + 3 : n - 1;
			break;
		case K_SCROLL:
			cur = scr_scroll_target < 0 ? 0 : scr_scroll_target >= n ? n - 1
				: (int)scr_scroll_target;
			top = cur;
			break;
		case K_UP: case 'k':
			if (cur > 0)
				cur--;
			break;
		case K_DOWN: case 'j':
			if (cur + 1 < n)
				cur++;
			break;
		case K_PGUP:
			cur = cur > rows ? cur - rows : 0;
			break;
		case K_PGDN:
			cur = cur + rows < n ? cur + rows : n - 1;
			break;
		case '\r': case K_RIGHT:
			return cur;
		case 27: case 'q': case K_LEFT: case K_CLOSE: case 'u':
			return -1;
		}
	}
}

/* --- the server -------------------------------------------------------- */

/* draw what's happening, before a wait on the network */
static void busy(const char *what)
{
	say("%s", what);
	status("");
	scr_flush(0);
}

/* (what the library is about to wait for) */
static void on_progress(void *ctx, const char *what)
{
	(void)ctx;
	busy(what);
}

/* a mailbox (NULL: the one open) from its newest messages; the first
 * chosen when the list is a new one */
static int open_box(const char *box)
{
	unsigned long gen = mail_generation(g_s);
	int rc = mail_open_box(g_s, box);

	if (mail_generation(g_s) != gen)
		g_sel = g_top = 0;
	return rc;
}

/* older ones, when the list's end is reached */
static void fetch_older(void)
{
	if (mail_older(g_s) < 0)
		say("%s", mail_error(g_s));
	else
		say("", NULL);
}

/* --- a message --------------------------------------------------------- */

/* g_doc laid out at the screen's width */
static void relayout(void)
{
	if (g_have_page) {
		layout_free(&g_page);
		g_have_page = 0;
	}
	if (layout_run(&g_page, &g_doc, scr_cols, scr_cs, 0, 0, NULL) == 0)
		g_have_page = 1;
}

static void show_html(const char *html)
{
	doc_free(&g_doc);
	doc_init(&g_doc, 0);
	html_load_begin(&g_load, &g_doc, "utf-8", 0);
	html_load_feed(&g_load, (const unsigned char *)html, strlen(html));
	html_load_end(&g_load);
	relayout();
}

/* the i-th message's text, fetched and laid out */
static void load_message(int i)
{
	const struct mail_open *o = mail_opened(g_s);
	char line[400], *html;
	int a, n = 0;

	g_nhdr = 0;
	g_vtop = 0;
	g_link = -1;
	mail_read(g_s, i, config_bool("mail_html", 1));
	if (o->has_env) {
		mail_addrs_text(o->from, o->nfrom, line, sizeof line);
		snprintf(g_hdr[g_nhdr++], sizeof g_hdr[0], "From: %s", line);
		mail_addrs_text(o->to, o->nto, line, sizeof line);
		if (line[0])
			snprintf(g_hdr[g_nhdr++], sizeof g_hdr[0], "To: %s", line);
		mail_addrs_text(o->cc, o->ncc, line, sizeof line);
		if (line[0])
			snprintf(g_hdr[g_nhdr++], sizeof g_hdr[0], "Cc: %s", line);
		snprintf(g_hdr[g_nhdr++], sizeof g_hdr[0], "Date: %s", o->date);
		snprintf(g_hdr[g_nhdr++], sizeof g_hdr[0], "Subject: %s", o->subject);
	}
	/* the attachments, in the header lines */
	for (a = 0; a < o->nparts && g_nhdr < 8; a++)
		if (o->parts[a].attachment)
			snprintf(g_hdr[g_nhdr++], sizeof g_hdr[0], "Attached [%d]: %s (%s/%s, %lu KB)",
				++n, o->parts[a].name[0] ? o->parts[a].name : "(no name)",
				o->parts[a].type, o->parts[a].subtype,
				(o->parts[a].size * 3 / 4 + 1023) / 1024);
	switch (o->state) {
	case MAIL_LOST:
		say("%s", mail_error(g_s));
		show_html("<p>(the message couldn't be fetched)</p>");
		return;
	case MAIL_NO_TEXT:
		show_html("<p>(no text in this message)</p>");
		return;
	case MAIL_TEXT_LOST:
		say("%s", mail_error(g_s));
		show_html("<p>(the message's text couldn't be fetched)</p>");
		return;
	}
	html = o->html ? o->text : mail_text_html(o->text);
	show_html(html ? html : "");
	if (html != o->text)
		mail_release(html);
	say("", NULL);
}

/* --- writing ------------------------------------------------------------ */

/* the open message's text as it would be quoted: width columns at most,
 * in UTF-8, no blank lines at either end (xfree it; NULL: none) */
static char *page_text(int width)
{
	struct page p;
	struct sbuf b;
	unsigned long i;
	long first = -1, last = -1;

	memset(&p, 0, sizeof p);
	memset(&b, 0, sizeof b);
	if (layout_run(&p, &g_doc, width, TCS_UTF8, 0, 0, NULL) < 0)
		return NULL;
	for (i = 0; i < p.nlines; i++)
		if (p.lines[i].len > 0) {
			if (first < 0)
				first = (long)i;
			last = (long)i;
		}
	for (i = (unsigned long)(first < 0 ? 0 : first); first >= 0 && (long)i <= last; i++) {
		const struct lline *l = &p.lines[i];
		int k;

		if (l->len > 0) {
			for (k = 0; k < l->indent; k++)
				sb_str(&b, " ");
			sb_put(&b, p.text + l->off, l->len);
		}
		sb_str(&b, "\n");
	}
	layout_free(&p);
	return b.s;
}

/* is there a program called name in a directory of $PATH? */
static int on_path(const char *name)
{
	const char *p = getenv("PATH");
	char f[1024];

	if (p == NULL)
		return 0;
	for (;;) {
		size_t n = strcspn(p, ":");

		/* (an empty entry is the current directory) */
		snprintf(f, sizeof f, "%.*s/%s", n ? (int)n : 1, n ? p : ".", name);
		if (access(f, X_OK) == 0)
			return 1;
		if (p[n] == '\0')
			return 0;
		p += n + 1;
	}
}

/* is the editor command ed vim, whatever directory and options? */
static int is_vim(const char *ed)
{
	const char *w, *e, *b;

	for (w = ed; *w == ' '; w++)
		;
	for (e = w; *e && *e != ' '; e++)
		;
	for (b = e; b > w && b[-1] != '/'; b--)
		;
	return (e - b == 3 && strncmp(b, "vim", 3) == 0)
		|| (e - b == 4 && (strncmp(b, "nvim", 4) == 0 || strncmp(b, "gvim", 4) == 0));
}

/* $VISUAL or $EDITOR on path (vim if it is on $PATH, else vi), the
 * terminal handed over meanwhile. vim is told the file is mail, which it
 * can't tell from the name: lines wrap at 72, quotes are coloured.
 * In a window: the editor in a terminal of its own (mail_xterm: xterm),
 * or mail_xedit, one with a window; this one goes on being drawn while
 * that one is written in. */
static int edit_file(const char *path)
{
	const char *ed = getenv("VISUAL"), *xed = g_win ? config_str("mail_xedit", NULL) : NULL;
	char line[700], inner[700];
	pid_t pid;
	int st = 0;

	if (ed == NULL || *ed == '\0')
		ed = getenv("EDITOR");
	if (ed == NULL || *ed == '\0')
		ed = on_path("vim") ? "vim" : "vi";
	/* (through the shell: an editor with options, "emacs -nw") */
	snprintf(line, sizeof line, "%s %s\"$1\"", xed ? xed : ed,
		!xed && is_vim(ed) ? "'+setf mail' " : "");
	inner[0] = '\0';
	if (g_win && !xed) {
		/* (the editor's line reaches the terminal's shell as this
		 * shell's $2: no quotes inside quotes) */
		strcpy(inner, line);
		snprintf(line, sizeof line, "%s -title 'Mail: a message' -e /bin/sh -c "
			"\"$2\" sh \"$1\"", config_str("mail_xterm", "xterm"));
	}
	scr_suspend();
	if ((pid = fork()) == 0) {
		execl("/bin/sh", "sh", "-c", line, "sh", path, inner, (char *)NULL);
		_exit(127);
	}
	if (pid > 0 && g_win) {
		say("Write the message in the editor's window; save it and leave the editor to go on.",
			NULL);
		status("");
		scr_flush(0);
		for (;;) {
			pid_t r = waitpid(pid, &st, WNOHANG);

			if (r == pid || (r < 0 && errno != EINTR))
				break;
			/* (the window's own events meanwhile; closing it waits
			 * for the editor all the same) */
			if (scr_getkey(250) == K_CLOSE) {
				while (waitpid(pid, &st, 0) < 0 && errno == EINTR)
					;
				break;
			}
		}
		say("", NULL);
	} else if (pid > 0)
		while (waitpid(pid, &st, 0) < 0)
			;
	scr_resume();
	return pid > 0 && WIFEXITED(st) && WEXITSTATUS(st) != 127 ? 0 : -1;
}

/* what is about to go: its headers, its first lines; the choice */
static int confirm(const struct mail_draft *d, const char *err)
{
	const char *h[4], *v[4], *p;
	int i, r = 1;

	scr_erase();
	bar(0, "Send this message?");
	h[0] = "To:";
	v[0] = d->to;
	h[1] = "Cc:";
	v[1] = d->cc;
	h[2] = "Bcc:";
	v[2] = d->bcc;
	h[3] = "Subject:";
	v[3] = d->subject;
	for (i = 0; i < 4; i++)
		if (v[i][0] || i == 0 || i == 3) {
			put_fit(r, 0, h[i], 9, CA_BOLD);
			put_fit(r++, 9, v[i][0] ? v[i] : "(none)", scr_cols - 9, 0);
		}
	r++;
	for (p = d->body; *p && r < scr_rows - 3; r++) {
		const char *e = strchr(p, '\n');
		char line[600];
		size_t k = e ? (size_t)(e - p) : strlen(p);

		snprintf(line, sizeof line, "%.*s", (int)(k < sizeof line ? k : sizeof line - 1), p);
		put_fit(r, 0, line, scr_cols, 0);
		p = e ? e + 1 : p + k;
	}
	if (err && err[0])
		put_fit(scr_rows - 2, 0, err, scr_cols, CA_BOLD);
	say("", NULL);
	status("y send   e edit again   n not now (it is kept, for next time)");
	scr_scroll(0, 0, 0);
	scr_flush(0);
	for (;;) {
		int k = key();

		if (k == 'y' || k == 'Y')
			return 'y';
		if (k == 'e' || k == 'E')
			return 'e';
		if (k == 'n' || k == 'N' || k == 27 || k == 'q' || k == K_CLOSE)
			return 'n';
	}
}

/* write a message (kind: MAIL_*, to the open one) and send it */
static void compose(int kind)
{
	char path[600], err[300], *text = NULL, *first = NULL;
	static struct mail_draft d;
	unsigned long reply_uid = 0;
	long sz, mt;
	size_t len;

	if (!g_acct.from_mbox[0]) {
		say("Set mail_from in ~/.manx/config: the address to send from.", NULL);
		return;
	}
	os_datapath(path, sizeof path, "draft");
	if (os_file_info(path, &sz, &mt) == 0) {
		char yn[4] = "";

		if (!prompt("A message from before wasn't sent. Go on with it (y) or start anew (n)? ",
			yn, sizeof yn, 0))
			return;
		if (yn[0] == 'y' || yn[0] == 'Y')
			kind = -1;
	}
	if (kind >= 0) {
		char spath[600], *quoted = NULL;
		unsigned char *sig;
		size_t siglen = 0;

		if (kind != MAIL_NEW) {
			busy("Getting the message ready...");
			quoted = page_text(72);
		}
		/* ~/.manx/signature, after "-- " */
		sig = os_read_file(os_datapath(spath, sizeof spath, "signature"), &siglen);
		first = mail_template(g_s, kind, quoted, (const char *)sig, siglen);
		xfree(quoted);
		xfree(sig);
		if (first == NULL || os_write_file(path, first, strlen(first), 0600) < 0) {
			say("Couldn't write the draft, %.300s.", path);
			mail_release(first);
			return;
		}
		if (kind == MAIL_REPLY || kind == MAIL_REPLY_ALL)
			reply_uid = mail_opened(g_s)->uid;
	}
	err[0] = '\0';
	for (;;) {
		int c, bad;

		if (edit_file(path) < 0) {
			say(g_win ? "Couldn't run the editor in an xterm (mail_xterm, mail_xedit in "
				"~/.manx/config)." : "Couldn't run the editor ($EDITOR, else vim or vi).",
				NULL);
			break;
		}
		xfree(text);
		if ((text = (char *)os_read_file(path, &len)) == NULL) {
			say("The draft is gone (%.300s).", path);
			break;
		}
		if (first && strcmp(text, first) == 0) {
			unlink(path);
			say("Not sent: nothing was written.", NULL);
			break;
		}
		bad = 1;
		if (mail_draft_parse(text, &d, err, sizeof err) == 0) {
			static struct addr a[MAIL_RCPT_MAX];

			if (mail_recipients(&d, a, MAIL_RCPT_MAX, err, sizeof err) > 0) {
				err[0] = '\0';
				bad = 0;
			}
		}
		for (;;) {
			c = confirm(&d, err);
			if (c != 'y')
				break;
			if (bad || mail_send(g_s, &d, err, sizeof err) < 0)
				continue;	/* (err says why: the choice again) */
			/* sent */
			unlink(path);
			if (reply_uid)
				mail_answered(g_s, reply_uid);
			say(err[0] ? "%s" : "Sent.", err);
			xfree(text);
			mail_release(first);
			return;
		}
		if (c == 'n') {
			say("Not sent: it is kept in ~/.manx/draft, for next time.", NULL);
			break;
		}
		/* (e: edited again) */
	}
	xfree(text);
	mail_release(first);
}

/* --- drawing a message ------------------------------------------------- */

static int cell_attr(int sa, int link, long k)
{
	int a = 0;

	if (sa & SA_BOLD)
		a |= CA_BOLD;
	if (sa & (SA_UNDER | SA_FIELD))
		a |= CA_UNDER;
	if (link) {
		a |= CA_LINK;
		if (link - 1 == k)
			a |= CA_REV;
	}
	return a;
}

static void draw_page_line(int row, unsigned long ln)
{
	const struct page *p = &g_page;
	const struct lline *l = &p->lines[ln];
	unsigned long off = l->off, end = l->off + l->len, s = l->span;
	int col = l->indent;

	while (off < end && col < scr_cols) {
		unsigned long next = end;
		const struct lspan *sp;

		s = layout_span_at(p, s, off);
		sp = &p->spans[s];
		if (s + 1 < p->nspans && p->spans[s + 1].off < end)
			next = p->spans[s + 1].off;
		col += scr_put(row, col, p->text + off, (int)(next - off),
			cell_attr(sp->attr, sp->link, g_link) | CA_FG(sp->color));
		off = next;
	}
}

/* the view's rows: the header lines, a blank one, the page's lines */
static long view_rows(void)
{
	return g_nhdr + 1 + (g_have_page ? (long)g_page.nlines : 0);
}

static void draw_message(const struct mail_msg *mg)
{
	int rows = scr_rows - 2, i;

	scr_erase();
	scr_palette(g_page.palette, g_have_page ? g_page.npalette : 0);
	bar(0, mg->subject[0] ? mg->subject : "(no subject)");
	for (i = 0; i < rows; i++) {
		long v = g_vtop + i;

		if (v < g_nhdr) {
			const char *h = g_hdr[v], *c = strchr(h, ':');
			int lw = c ? (int)(c - h) + 1 : 0;

			put_fit(1 + i, 0, h, lw, CA_BOLD);
			put_fit(1 + i, lw, c ? c + 1 : h, scr_cols - lw, 0);
		} else if (v > g_nhdr && g_have_page && v - g_nhdr - 1 < (long)g_page.nlines)
			draw_page_line(1 + i, (unsigned long)(v - g_nhdr - 1));
	}
	status("Space more  u list  n/p next/prev  r reply  a all  f fwd  m new  Tab link  s save");
	scr_scroll(g_vtop, rows, view_rows());
	scr_button_on(0, 1);
	scr_flush(0);
}

/* the link drawn at a row and column of the screen, or -1 */
static long link_at(int row, int col)
{
	const struct page *p = &g_page;
	long v = g_vtop + row - 1 - g_nhdr - 1;
	const struct lline *l;
	unsigned long off, end, s;
	int c;

	if (row < 1 || row > scr_rows - 2 || !g_have_page || v < 0 || v >= (long)p->nlines)
		return -1;
	l = &p->lines[v];
	off = l->off;
	end = l->off + l->len;
	c = l->indent;
	if (col < c)
		return -1;
	while (off < end) {
		const char *u = p->text + off;
		int w = 1;

		if (scr_cs == TCS_UTF8 && (unsigned char)*u >= 0x80)
			w = ucs_width(utf8_get(&u));
		else
			u++;
		if (col < c + w)
			break;
		c += w;
		off = (unsigned long)(u - p->text);
	}
	if (off >= end)
		return -1;
	s = layout_span_at(p, l->span, off);
	return p->spans[s].link ? (long)p->spans[s].link - 1 : -1;
}

/* the next (dir 1) or previous link on screen, else scrolling to one */
static void next_link(int dir)
{
	long rows = scr_rows - 2, k = g_link;

	if (!g_have_page || g_page.nlinks == 0)
		return;
	for (k += dir; k >= 0 && k < (long)g_page.nlinks; k += dir) {
		long row = (long)g_page.links[k].line + g_nhdr + 1;

		if (row >= g_vtop && row < g_vtop + rows) {
			g_link = k;
			return;
		}
		if ((dir > 0 && row >= g_vtop + rows) || (dir < 0 && row < g_vtop)) {
			g_link = k;
			g_vtop = row - rows / 2;
			if (g_vtop < 0)
				g_vtop = 0;
			return;
		}
	}
}

/* a link: in manx, the terminal handed over to it meanwhile (a window: in
 * xmanx) */
static void open_link(void)
{
	const char *href;
	pid_t pid;
	int st = 0;

	if (g_link < 0 || !g_have_page || g_link >= (long)g_page.nlinks)
		return;
	href = doc_attr(&g_doc, g_page.links[g_link].node, ATTR_HREF);
	if (href == NULL || (strncmp(href, "http://", 7) && strncmp(href, "https://", 8)
		&& strncmp(href, "gopher://", 9))) {
		say("Only web links open (this one: %s).", href ? href : "none");
		return;
	}
	if (g_win) {
		/* (a window of its own, not waited for) */
		say(os_spawn(g_manx[0] ? g_manx : "xmanx", href) < 0 ? "Couldn't start xmanx." : "",
			NULL);
		return;
	}
	scr_suspend();
	if ((pid = fork()) == 0) {
		/* (the manx beside this program first: a build tree's) */
		if (g_manx[0])
			execl(g_manx, "manx", href, (char *)NULL);
		execlp("manx", "manx", href, (char *)NULL);
		_exit(127);
	}
	if (pid > 0)
		while (waitpid(pid, &st, 0) < 0)
			;
	scr_resume();
	say(pid > 0 && !(WIFEXITED(st) && WEXITSTATUS(st) == 127) ? "" : "Couldn't start manx.",
		NULL);
}

/* the n-th attachment, saved where the user says */
static void save_attachment(void)
{
	const struct mail_open *o = mail_opened(g_s);
	int n = 0, i, want = 1, k = -1;
	char num[8] = "", name[300];
	size_t len;
	unsigned char *d;
	long sz, mt;

	for (i = 0; i < o->nparts; i++)
		n += o->parts[i].attachment;
	if (n == 0) {
		say("Nothing is attached.", NULL);
		return;
	}
	if (n > 1) {
		if (!prompt("Save which (1-9)? ", num, sizeof num, 0) || (want = atoi(num)) < 1 || want > n)
			return;
	}
	for (i = 0; i < o->nparts && k < 0; i++)
		if (o->parts[i].attachment && --want == 0)
			k = i;
	/* (its own name, but no directories in it) */
	{
		const char *b = strrchr(o->parts[k].name, '/');

		snprintf(name, sizeof name, "%s", b ? b + 1 : o->parts[k].name[0] ? o->parts[k].name
			: "attachment");
		if (name[0] == '.')
			name[0] = '_';
	}
	if (!prompt("Save as: ", name, sizeof name, 0) || !name[0])
		return;
	if (os_file_info(name, &sz, &mt) == 0) {
		char yn[4] = "";

		if (!prompt("It exists. Replace it (y/n)? ", yn, sizeof yn, 0) || yn[0] != 'y')
			return;
	}
	busy("Fetching the attachment...");
	if ((d = mail_part(g_s, k, &len)) == NULL) {
		say("%s", mail_error(g_s));
		return;
	}
	if (os_write_file(name, d, len, 0644) < 0)
		say("Couldn't write %s.", name);
	else {
		char t[400];

		snprintf(t, sizeof t, "Saved %s (%lu KB).", name, (unsigned long)(len + 1023) / 1024);
		say("%s", t);
	}
	xfree(d);
}

/* message g_sel (n and p move it), until back to the list or quitting */
static void read_message(void)
{
	load_message(g_sel);
	for (;;) {
		long rows = scr_rows - 2, max = view_rows() - rows;
		int k;

		if (max < 0)
			max = 0;
		if (g_vtop > max)
			g_vtop = max;
		if (g_vtop < 0)
			g_vtop = 0;
		if (scr_check_size()) {
			relayout();
			continue;
		}
		draw_message(mail_at(g_s, g_sel));
		k = key();
		say("", NULL);
		switch (k) {
		case K_MOUSE:
			if ((g_link = link_at(scr_mouse_row, scr_mouse_col)) >= 0) {
				draw_message(mail_at(g_s, g_sel));
				open_link();
			}
			break;
		case K_WHEELUP:
			g_vtop -= 3;
			break;
		case K_WHEELDN:
			g_vtop += 3;
			break;
		case K_SCROLL:
			g_vtop = scr_scroll_target;
			break;
		case 'g': case 'c':
			/* (the list's: back to it, and there) */
			g_pending = k;
			return;
		case ' ': case K_PGDN:
			g_vtop += rows - 2;
			break;
		case 'b': case K_PGUP:
			g_vtop -= rows - 2;
			break;
		case 'j': case K_DOWN:
			g_vtop++;
			break;
		case 'k': case K_UP:
			g_vtop--;
			break;
		case K_HOME:
			g_vtop = 0;
			break;
		case K_END:
			g_vtop = max;
			break;
		case '\t':
			next_link(1);
			break;
		case K_BTAB:
			next_link(-1);
			break;
		case '\r':
			open_link();
			break;
		case 's':
			save_attachment();
			break;
		case 'm':
			compose(MAIL_NEW);
			break;
		case 'r':
			compose(MAIL_REPLY);
			break;
		case 'a':
			compose(MAIL_REPLY_ALL);
			break;
		case 'f':
			compose(MAIL_FORWARD);
			break;
		case 'n':
			if (g_sel + 1 < mail_count(g_s) || (fetch_older(), g_sel + 1 < mail_count(g_s))) {
				g_sel++;
				load_message(g_sel);
			}
			break;
		case 'p':
			if (g_sel > 0) {
				g_sel--;
				load_message(g_sel);
			}
			break;
		case 'u': case K_LEFT: case 8: case 127: case 'i':
			return;
		case 'q': case K_CLOSE:
			g_quit = 1;
			return;
		}
	}
}

/* --- the list ------------------------------------------------------------ */

static void draw_list(void)
{
	int rows = scr_rows - 2, i, fw = scr_cols / 4;
	char t[700], name[300];
	unsigned long unseen = 0;

	if (fw < 12)
		fw = 12;
	if (fw > 24)
		fw = 24;
	for (i = 0; i < mail_count(g_s); i++)
		unseen += !mail_at(g_s, i)->seen;
	scr_erase();
	mime_mutf7(mail_box(g_s), name, sizeof name);
	snprintf(t, sizeof t, "manxmail  %s  %s  %lu message%s, %lu not read%s", g_acct.user, name,
		mail_exists(g_s), mail_exists(g_s) == 1 ? "" : "s", unseen,
		(unsigned long)mail_count(g_s) < mail_exists(g_s) ? " (of those listed)" : "");
	bar(0, t);
	if (g_sel < g_top)
		g_top = g_sel;
	if (g_sel >= g_top + rows)
		g_top = g_sel - rows + 1;
	for (i = 0; i < rows && g_top + i < mail_count(g_s); i++) {
		const struct mail_msg *mg = mail_at(g_s, g_top + i);
		int r = 1 + i, a = g_top + i == g_sel ? CA_REV : 0;

		scr_fill(r, 0, scr_cols, ' ', a);
		scr_put(r, 0, mg->flagged ? "!" : !mg->seen ? "N" : mg->answered ? "r" : " ", 1,
			a | CA_BOLD);
		put_fit(r, 2, mg->date, 6, a);
		put_fit(r, 9, mg->from[0] ? mg->from : "?", fw, a | (mg->seen ? 0 : CA_BOLD));
		put_fit(r, 10 + fw, mg->subject[0] ? mg->subject : "(no subject)",
			scr_cols - 10 - fw, a | (mg->seen ? 0 : CA_BOLD));
	}
	if (mail_count(g_s) == 0)
		put_fit(2, 2, "(no messages)", scr_cols - 2, 0);
	status("Enter read  m new  r reply  a all  f forward  c folders  g get mail  q quit");
	scr_scroll(g_top, rows, mail_count(g_s));
	scr_button_on(0, 0);
	scr_flush(0);
}

/* the list shown from message top on (the wheel, the scrollbar): the one
 * chosen stays among those shown */
static void list_from(long top)
{
	int rows = scr_rows - 2, n = mail_count(g_s);

	if (top > n - rows)
		top = n - rows;
	if (top < 0)
		top = 0;
	g_top = (int)top;
	if (g_sel < g_top)
		g_sel = g_top;
	if (g_sel >= g_top + rows)
		g_sel = g_top + rows - 1;
	if (g_sel >= n)
		g_sel = n ? n - 1 : 0;
}

static void choose_folder(void)
{
	char **shown;
	int i, k, n = mail_folders(g_s);

	if (n <= 0) {
		say("%s", n < 0 ? mail_error(g_s) : "No folders.");
		return;
	}
	if ((shown = xmalloc((size_t)n * sizeof *shown)) == NULL)
		return;
	for (i = 0; i < n; i++) {
		char u[300];

		mime_mutf7(mail_folder(g_s, i), u, sizeof u);
		shown[i] = xstrdup(u);
	}
	k = menu("Folders", shown, n, 0);
	for (i = 0; i < n; i++)
		xfree(shown[i]);
	xfree(shown);
	if (k >= 0 && open_box(mail_folder(g_s, k)) < 0)
		say("%s", mail_error(g_s));
	else
		say("", NULL);
}

/* the list again from the server, the same message chosen */
static void reload(void)
{
	const struct mail_msg *mg = mail_at(g_s, g_sel);
	unsigned long uid = mg ? mg->uid : 0, gen = mail_generation(g_s);
	int i, rc = mail_refresh(g_s);

	if (mail_generation(g_s) != gen)
		g_sel = g_top = 0;
	if (rc < 0) {
		say("%s", mail_error(g_s));
		return;
	}
	if (mg && (i = mail_index_of(g_s, uid)) >= 0)
		g_sel = i;
}

static void list_loop(void)
{
	while (!g_quit) {
		int rows = scr_rows - 2, k;

		if (mail_stale(g_s))
			reload();
		scr_check_size();
		draw_list();
		if ((k = g_pending) >= 0)
			g_pending = -1;
		else
			k = key();
		say("", NULL);
		switch (k) {
		case K_MOUSE:
			/* a click chooses; on the one chosen, it opens it */
			if (scr_mouse_row < 1 || scr_mouse_row > rows
				|| g_top + scr_mouse_row - 1 >= mail_count(g_s))
				break;
			if (g_sel != g_top + scr_mouse_row - 1)
				g_sel = g_top + scr_mouse_row - 1;
			else
				read_message();
			break;
		case K_WHEELUP:
			list_from((long)g_top - 3);
			break;
		case K_WHEELDN:
			if (g_top + rows + 3 > mail_count(g_s))
				fetch_older();
			list_from((long)g_top + 3);
			break;
		case K_SCROLL:
			list_from(scr_scroll_target);
			break;
		case K_UP: case 'k':
			if (g_sel > 0)
				g_sel--;
			break;
		case K_DOWN: case 'j':
			if (g_sel + 1 < mail_count(g_s))
				g_sel++;
			else
				fetch_older();
			break;
		case K_PGUP:
			g_sel = g_sel > rows ? g_sel - rows : 0;
			break;
		case K_PGDN: case ' ':
			if (g_sel + rows >= mail_count(g_s))
				fetch_older();
			g_sel = g_sel + rows < mail_count(g_s) ? g_sel + rows : mail_count(g_s) - 1;
			break;
		case K_HOME:
			g_sel = 0;
			break;
		case K_END:
			g_sel = mail_count(g_s) ? mail_count(g_s) - 1 : 0;
			break;
		case '\r': case K_RIGHT:
			if (mail_count(g_s) > 0)
				read_message();
			break;
		case 'c':
			choose_folder();
			break;
		case 'g':
			reload();
			break;
		case 'm':
			compose(MAIL_NEW);
			break;
		case 'r': case 'a': case 'f':
			/* (the message is read first: what the reply quotes) */
			if (mail_count(g_s) > 0) {
				load_message(g_sel);
				compose(k == 'r' ? MAIL_REPLY : k == 'a' ? MAIL_REPLY_ALL : MAIL_FORWARD);
			}
			break;
		case 'q': case K_CLOSE:
			g_quit = 1;
			break;
		}
	}
}

/* --- starting ------------------------------------------------------------ */

/* the first line of ~/.manx/mailpass into the account: 0 (none there:
 * ""), -1 when others can read the file */
static int read_pass(void)
{
	char path[600];
	struct stat st;
	unsigned char *d;
	size_t len, i;

	g_acct.pass[0] = '\0';
	if (os_datapath(path, sizeof path, "mailpass") == NULL || stat(path, &st) < 0)
		return 0;
	if (st.st_mode & 077) {
		if (g_scr)
			scr_close();
		fprintf(stderr, "manxmail: others can read %s: chmod 600 it\n", path);
		return -1;
	}
	if ((d = os_read_file(path, &len)) == NULL)
		return 0;
	for (i = 0; i < len && i + 1 < sizeof g_acct.pass && d[i] != '\n' && d[i] != '\r'; i++)
		g_acct.pass[i] = (char)d[i];
	g_acct.pass[i] = '\0';
	memset(d, 0, len);
	xfree(d);
	return 0;
}

static void note(const char *msg)
{
	if (g_scr)
		busy(msg);
	else
		fprintf(stderr, "manxmail: %s\n", msg);
}

static int open_screen(void)
{
	if (doc_init(&g_doc, 0) < 0 || scr_open(config_str("charset", NULL)) < 0)
		return -1;
	g_scr = 1;
	scr_title("Mail");
	return 0;
}

/* --- the first run -------------------------------------------------------- */

/* what was typed (in the screen's character set), as UTF-8 */
static void typed_utf8(const char *s, char *out, size_t n)
{
	size_t o = 0;

	if (scr_cs == TCS_UTF8) {
		snprintf(out, n, "%s", s);
		return;
	}
	for (; *s && o + 3 < n; s++)
		if ((unsigned char)*s < 0x80)
			out[o++] = *s;
		else if (scr_cs == TCS_LATIN1)
			o += (size_t)utf8_put(out + o, (unsigned char)*s);
	out[o] = '\0';
}

/* an answer on the status line, without the blanks around it: 0 when
 * the user left (Esc) */
static int ask(const char *label, char *buf, size_t n)
{
	char t[300] = "", *s = t, *e;

	if (!prompt(label, t, sizeof t, 0))
		return 0;
	while (*s == ' ')
		s++;
	for (e = s + strlen(s); e > s && e[-1] == ' '; e--)
		;
	*e = '\0';
	typed_utf8(s, buf, n);
	return 1;
}

/* what the first run was told: the account, and the lines for the
 * settings file */
static char g_new_host[200], g_new_user[200], g_new_from[420], g_new_conf[1000];

/*
 * No account in the settings: ask for one. It is written (setup_keep)
 * once the server has let it in. 0, or -1: the user left.
 */
static int setup(void)
{
	static const char *const text[] = {
		"No mail account is set up yet. Three questions; once the server has let",
		"you in, the answers are kept in ~/.manx/config (mail_imap, mail_user,",
		"mail_from), where they can be changed later. Esc leaves.",
		"",
		"The server is your provider's IMAP server, reached over TLS on port 993:",
		"imap.gmail.com, imap.fastmail.com, ... (another port: host:port).",
		"",
		"The login is usually your whole mail address. The password is asked for",
		"next; Gmail wants an app password, which needs 2-Step Verification."
	};
	char *host = g_new_host, *user = g_new_user, *add = g_new_conf, name[200], addr[200];
	size_t k;
	int i;

	scr_erase();
	bar(0, "Mail: setting up");
	for (i = 0; i < (int)(sizeof text / sizeof text[0]) && 2 + i < scr_rows - 2; i++)
		put_fit(2 + i, 2, text[i], scr_cols - 2, 0);
	scr_scroll(0, 0, 0);
	do
		if (!ask("IMAP server: ", host, sizeof g_new_host))
			return -1;
	while (!host[0] || strchr(host, ' '));
	do
		if (!ask("Login: ", user, sizeof g_new_user))
			return -1;
	while (!user[0]);
	snprintf(addr, sizeof addr, "%s", strchr(user, '@') ? user : "");
	if (!addr[0] && !ask("Your mail address (what mail is sent from): ", addr, sizeof addr))
		return -1;
	if (!ask("Your name (for From:; may be left empty): ", name, sizeof name))
		return -1;
	snprintf(add, sizeof g_new_conf, "# mail: written by manxmail's first run\nmail_imap = %s\n"
		"mail_user = %s\n", host, user);
	k = strlen(add);
	if (addr[0] && name[0] && !strpbrk(name, "<>\",@"))
		snprintf(g_new_from, sizeof g_new_from, "%s <%s>", name, addr);
	else if (addr[0] && strcmp(addr, user) != 0)
		snprintf(g_new_from, sizeof g_new_from, "%s", addr);
	if (g_new_from[0])
		snprintf(add + k, sizeof g_new_conf - k, "mail_from = %s\n", g_new_from);
	scr_erase();
	return 0;
}

/* ... and the server let it in: the account added to ~/.manx/config */
static void setup_keep(void)
{
	char path[600];
	unsigned char *old;
	size_t len = 0;
	struct sbuf b;

	memset(&b, 0, sizeof b);
	if (os_datapath(path, sizeof path, "config") != NULL) {
		if ((old = os_read_file(path, &len)) != NULL && len > 0) {
			sb_put(&b, (const char *)old, len);
			if (old[len - 1] != '\n')
				sb_str(&b, "\n");
		}
		xfree(old);
		sb_str(&b, g_new_conf);
	}
	if (b.s == NULL || os_write_file(path, b.s, strlen(b.s), 0600) < 0)
		say("Couldn't write the settings (~/.manx/config): they will be asked for again.",
			NULL);
	else
		say("The account is kept in ~/.manx/config.", NULL);
	xfree(b.s);
}

/* the password just typed let the user in: kept in ~/.manx/mailpass if
 * they say so */
static void keep_pass(const char *pass)
{
	char path[600], yn[4] = "", line[sizeof g_acct.pass + 2];

	if (os_datapath(path, sizeof path, "mailpass") == NULL)
		return;
	if (!prompt("Keep the password in ~/.manx/mailpass, not to be asked again (y/n)? ", yn,
		sizeof yn, 0) || (yn[0] != 'y' && yn[0] != 'Y'))
		return;
	snprintf(line, sizeof line, "%s\n", pass);
	if (os_write_file(path, line, strlen(line), 0600) < 0)
		say("Couldn't write %.300s.", path);
	memset(line, 0, sizeof line);
}

static void usage(void)
{
	fprintf(stderr,
		"usage: manxmail [FOLDER]\n"
		"In ~/.manx/config:\n"
		"  mail_imap = imap.gmail.com      the server (host or host:port; 993, TLS)\n"
		"  mail_user = name@gmail.com      the login\n"
		"  mail_from = Ann Lee <ann@gmail.com>   who it's from (mail_user)\n"
		"  mail_smtp = smtp.gmail.com      where it's sent (imap. made smtp.; 465, TLS)\n"
		"  mail_sent = Sent                a folder for a copy of each (Gmail files them)\n"
		"The password: ~/.manx/mailpass (chmod 600), else asked for.\n"
		"(Gmail: an app password; it needs 2-Step Verification.)\n");
}

int main(int argc, char **argv)
{
	char path[600], seed[600], dns[600];
	static char typed[sizeof g_acct.pass];
	const char *err = NULL, *box = argc > 1 ? argv[1] : NULL;
	int first;

	css_boxes = 0;			/* (cells: no boxes drawn) */
	g_win = scr_buttons(g_labels, g_keys, NLABELS);
	if (strrchr(argv[0], '/') && strlen(argv[0]) + 6 < sizeof g_manx) {
		strcpy(g_manx, argv[0]);
		strcpy(strrchr(g_manx, '/') + 1, g_win ? "xmanx" : "manx");
		if (access(g_manx, X_OK) < 0)
			g_manx[0] = '\0';
	}
	if (config_load(os_datapath(path, sizeof path, "config"), &err) < 0) {
		fprintf(stderr, "manxmail: %s\n", err);
		return 2;
	}
	if (argc > 1 && argv[1][0] == '-') {
		usage();
		return 2;
	}
	if (g_win) {
		scr_proportional = 0;	/* (cells, as on a terminal) */
		scr_color = config_bool("color", 1);
		scr_font = config_str("font", NULL);
		scr_geometry = config_str("mail_geometry", "84x30");
	}
	/* no account yet: asked for on the screen. A window is there from
	 * the start, for what is said while it all begins */
	first = config_str("mail_imap", NULL) == NULL || config_str("mail_user", NULL) == NULL;
	if ((first || g_win) && open_screen() < 0) {
		if (first)
			usage();
		fprintf(stderr, "manxmail: needs %s\n", scr_needs);
		return first ? 2 : 1;
	}
	if (first && setup() < 0) {
		scr_close();
		return 1;
	}
	if (first)
		mail_account_set(&g_acct, g_new_host, g_new_user, g_new_from[0] ? g_new_from : NULL,
			config_str("mail_smtp", NULL), config_str("mail_sent", ""),
			config_bool("mail_tls", 1));
	else
		mail_account_set(&g_acct, config_str("mail_imap", NULL),
			config_str("mail_user", ""), config_str("mail_from", NULL),
			config_str("mail_smtp", NULL), config_str("mail_sent", ""),
			config_bool("mail_tls", 1));
	if (read_pass() < 0)
		return 2;
	mail_startup(os_datapath(seed, sizeof seed, "seed"), os_datapath(dns, sizeof dns, "dns"),
		config_str("cafile", NULL), note);
	if (!g_scr && open_screen() < 0) {
		fprintf(stderr, "manxmail: needs %s\n", scr_needs);
		return 1;
	}
	if (!g_acct.pass[0]) {
		if (!prompt("Password: ", g_acct.pass, sizeof g_acct.pass, 1)) {
			scr_close();
			return 1;
		}
		if (first)
			strcpy(typed, g_acct.pass);
	}
	g_s = mail_new(&g_acct, on_progress, NULL);
	memset(g_acct.pass, 0, sizeof g_acct.pass);
	if (g_s == NULL) {
		scr_close();
		fprintf(stderr, "manxmail: out of memory\n");
		return 1;
	}
	if (mail_connect(g_s) < 0 || open_box(box) < 0) {
		char t[400];

		memset(typed, 0, sizeof typed);
		snprintf(t, sizeof t, "%s (a key to leave%s)", mail_error(g_s),
			first ? "; nothing was kept" : "");
		say("%s", t);
		status("");
		scr_flush(0);
		while (key() < 0)
			;
		scr_close();
		fprintf(stderr, "manxmail: %s\n", mail_error(g_s));
		mail_free(g_s);
		return 1;
	}
	say("", NULL);
	if (first) {
		setup_keep();
		if (typed[0]) {
			draw_list();
			keep_pass(typed);
			memset(typed, 0, sizeof typed);
		}
	}
	list_loop();
	scr_close();
	mail_free(g_s);
	mail_shutdown();
	return 0;
}
