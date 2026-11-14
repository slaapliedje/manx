/*
 * session.c - mail as a library (manxmail.h): the account, the mailbox
 * open and its list, the message read, the draft sent. Whatever shows it
 * is somewhere else.
 */
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <time.h>
#include <unistd.h>
#include "os.h"
#include "entropy.h"
#include "dns.h"
#include "tls.h"
#include "conn.h"
#include "imap.h"
#include "smtp.h"
#include "manxmail.h"

struct mail {
	struct mail_account a;
	struct imap m;
	mail_progress say;
	void *ctx;
	char box[300];			/* as the server names it */
	struct mail_msg *msgs;		/* newest first */
	int n, cap;
	int stale;			/* the list may be out of date */
	unsigned long gen;
	struct mail_open open;
	char **names;			/* the mailboxes, when last asked */
	int nnames;
	char *body;			/* the fetched part (a copy) */
	size_t body_len;
	const char *want;		/* BODY[...] looked for */
	struct smtp smtp;
	char err[300];
};

/* --- the process ------------------------------------------------------- */

int mail_startup(const char *seed_path, const char *dns_path, const char *cafile,
	void (*note)(const char *msg))
{
	signal(SIGPIPE, SIG_IGN);
	entropy_init(seed_path);
	if (dns_path)
		dns_cache_init(dns_path);
	return tls_init(cafile ? cafile : tls_find_bundle(), note);
}

void mail_shutdown(void)
{
	entropy_save();
}

void mail_release(void *p)
{
	xfree(p);
}

/* --- small things ------------------------------------------------------ */

/* s into out (n bytes), cut short at a character's start if need be */
static void copy_to(char *out, size_t n, const char *s)
{
	size_t k = strlen(s);

	if (n == 0)
		return;
	if (k >= n) {
		k = n - 1;
		while (k > 0 && ((unsigned char)s[k] & 0xC0) == 0x80)
			k--;
	}
	memcpy(out, s, k);
	out[k] = '\0';
}

static int lower_c(int c)
{
	return c >= 'A' && c <= 'Z' ? c + 32 : c;
}

static int same_mbox(const char *a, const char *b)
{
	while (*a && lower_c((unsigned char)*a) == lower_c((unsigned char)*b))
		a++, b++;
	return *a == '\0' && *b == '\0';
}

/* does s begin with w, case aside? */
static int ci_begins(const char *s, const char *w)
{
	while (*w)
		if (lower_c((unsigned char)*s++) != lower_c((unsigned char)*w++))
			return 0;
	return 1;
}

static int is_me(const struct mail *s, const char *mbox)
{
	return same_mbox(mbox, s->a.from_mbox) || same_mbox(mbox, s->a.user);
}

/* what is about to be waited for */
static void busy(struct mail *s, const char *what)
{
	if (s->say)
		s->say(s->ctx, what);
}

/* the server's (or the connection's) reason is the session's: -1 */
static int lost(struct mail *s)
{
	snprintf(s->err, sizeof s->err, "%s", s->m.err);
	return -1;
}

/* --- an account -------------------------------------------------------- */

/* "host:port" into host and port (left alone when there is none) */
static void host_port(char *host, unsigned *port)
{
	char *colon = strrchr(host, ':');

	if (colon != NULL) {
		*port = (unsigned)atoi(colon + 1);
		*colon = '\0';
	}
}

void mail_account_set(struct mail_account *a, const char *imap, const char *user,
	const char *from, const char *smtp, const char *sent, int tls)
{
	struct addr me[1];

	memset(a, 0, sizeof *a);
	a->port = 993;
	a->smtp_port = 465;
	a->tls = tls;
	snprintf(a->host, sizeof a->host, "%s", imap ? imap : "");
	host_port(a->host, &a->port);
	snprintf(a->user, sizeof a->user, "%s", user ? user : "");
	snprintf(a->from, sizeof a->from, "%s", from ? from : strchr(a->user, '@') ? a->user : "");
	if (addr_parse(a->from, me, 1, NULL, 0) == 1)
		strcpy(a->from_mbox, me[0].mbox);
	if (smtp != NULL)
		snprintf(a->smtp, sizeof a->smtp, "%s", smtp);
	else if (strncmp(a->host, "imap.", 5) == 0)
		snprintf(a->smtp, sizeof a->smtp, "smtp.%s", a->host + 5);
	host_port(a->smtp, &a->smtp_port);
	snprintf(a->sent, sizeof a->sent, "%s", sent ? sent : "");
}

/* --- a session --------------------------------------------------------- */

struct mail *mail_new(const struct mail_account *a, mail_progress say, void *ctx)
{
	struct mail *s = xmalloc(sizeof *s);

	if (s == NULL)
		return NULL;
	memset(s, 0, sizeof *s);
	s->a = *a;
	s->say = say;
	s->ctx = ctx;
	strcpy(s->box, "INBOX");
	s->open.shown = -1;
	return s;
}

void mail_free(struct mail *s)
{
	int i;

	if (s == NULL)
		return;
	imap_close(&s->m);
	for (i = 0; i < s->nnames; i++)
		xfree(s->names[i]);
	xfree(s->names);
	xfree(s->msgs);
	xfree(s->open.text);
	xfree(s->body);
	memset(s, 0, sizeof *s);	/* (the password with it) */
	xfree(s);
}

const char *mail_error(const struct mail *s)
{
	return s->err;
}

int mail_connect(struct mail *s)
{
	char what[300];

	snprintf(what, sizeof what, "Connecting to %s...", s->a.host);
	busy(s, what);
	imap_close(&s->m);
	if (imap_open(&s->m, s->a.host, s->a.port, s->a.tls) < 0)
		return lost(s);
	busy(s, "Logging in...");
	if (imap_auth(&s->m, s->a.user, s->a.pass) < 0)
		return lost(s);
	return 0;
}

/* connected again after the connection went (a server drops one left
 * idle half an hour or so), the mailbox selected again */
static int reconnect(struct mail *s)
{
	unsigned long had = s->m.exists, uv = s->m.uidvalidity;

	if (mail_connect(s) < 0)
		return -1;
	if (imap_select(&s->m, s->box, 0) < 0)
		return lost(s);
	if (s->m.exists != had || s->m.uidvalidity != uv)
		s->stale = 1;
	return 0;
}

/* a command; if the connection had gone, connected again and the command
 * tried once more (they are all ones that can be: FETCH, STORE +FLAGS,
 * LIST, NOOP) */
static int cmd(struct mail *s, imap_cb cb, const char *fmt, ...)
{
	va_list ap;
	int rc;

	if (s->m.c == NULL && reconnect(s) < 0)
		return -1;
	va_start(ap, fmt);
	rc = imap_vcmd(&s->m, cb, s, fmt, ap);
	va_end(ap);
	if (rc < 0 && s->m.c == NULL && reconnect(s) == 0) {
		va_start(ap, fmt);
		rc = imap_vcmd(&s->m, cb, s, fmt, ap);
		va_end(ap);
	}
	return rc < 0 ? lost(s) : 0;
}

/* --- dates ------------------------------------------------------------- */

/* days since 1970-01-01 of a date (month 1-12) */
static long days_from_civil(long y, int m, int d)
{
	long era, yoe, doy;

	y -= m <= 2;
	era = (y >= 0 ? y : y - 399) / 400;
	yoe = y - era * 400;
	doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
	return era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
}

static const char s_mon[] = "JanFebMarAprMayJunJulAugSepOctNovDec";

/* "14-Oct-2026 08:00:00 -0600" (INTERNALDATE) as seconds since 1970, or
 * -1 when it isn't one */
static long internal_date(const char *d)
{
	int day, m, year, hh, mm, ss, zone;
	char ms[4], sign;

	if (sscanf(d, " %d-%3s-%d %d:%d:%d %c%4d", &day, ms, &year, &hh, &mm, &ss, &sign,
		&zone) != 8)
		return -1;
	for (m = 0; m < 12 && strncmp(s_mon + 3 * m, ms, 3) != 0; m++)
		;
	if (m == 12)
		return -1;
	return (long)((days_from_civil(year, m + 1, day) * 24 + hh) * 3600L + mm * 60L + ss
		- (sign == '-' ? -1 : 1) * ((zone / 100) * 3600L + (zone % 100) * 60L));
}

void mail_short_date(long when, char *out, size_t n)
{
	time_t w = (time_t)when, now = time(NULL);
	struct tm t, today, *tp;

	if (n == 0)
		return;
	out[0] = '\0';
	if (when == -1 || (tp = localtime(&now)) == NULL)
		return;
	today = *tp;
	if ((tp = localtime(&w)) == NULL)
		return;
	t = *tp;
	if (t.tm_year == today.tm_year && t.tm_yday == today.tm_yday)
		snprintf(out, n, "%02d:%02d", t.tm_hour, t.tm_min);
	else if (t.tm_year == today.tm_year)
		snprintf(out, n, "%.3s %2d", s_mon + 3 * t.tm_mon, t.tm_mday);
	else
		snprintf(out, n, "%d", t.tm_year + 1900);
}

/* --- addresses --------------------------------------------------------- */

/* an address list's first: its name, else mailbox@host (UTF-8) */
static void first_addr(struct imap *m, struct ival *list, char *out, size_t n)
{
	struct ival *a = iv_at(m, list, 0);
	char name[200], box[120], host[120], raw[200], t[460];

	out[0] = '\0';
	if (a == NULL)
		return;
	iv_str(iv_at(m, a, 0), raw, sizeof raw);
	mime_header(raw, strlen(raw), name, sizeof name);
	iv_str(iv_at(m, a, 2), box, sizeof box);
	iv_str(iv_at(m, a, 3), host, sizeof host);
	if (name[0])
		snprintf(t, sizeof t, "%s", name);
	else
		snprintf(t, sizeof t, "%s@%s", box, host);
	copy_to(out, n, t);
}

/* an ENVELOPE's address list into out (max): how many */
static int env_addrs(struct imap *m, struct ival *list, struct addr *out, int max)
{
	unsigned long i;
	int n = 0;

	for (i = 0; list && list->type == IV_LIST && i < list->n && n < max; i++) {
		struct ival *a = iv_at(m, list, i);
		char raw[200], box[120], host[120];

		iv_str(iv_at(m, a, 2), box, sizeof box);
		iv_str(iv_at(m, a, 3), host, sizeof host);
		if (!box[0] || !host[0])
			continue;		/* (a group's start or end) */
		iv_str(iv_at(m, a, 0), raw, sizeof raw);
		mime_header(raw, strlen(raw), out[n].name, sizeof out[n].name);
		snprintf(out[n].mbox, sizeof out[n].mbox, "%s@%s", box, host);
		n++;
	}
	return n;
}

void mail_addrs_text(const struct addr *a, int n, char *out, size_t on)
{
	struct sbuf b;
	int i;

	memset(&b, 0, sizeof b);
	for (i = 0; i < n; i++) {
		if (i)
			sb_str(&b, ", ");
		if (a[i].name[0] && strpbrk(a[i].name, "()<>[]:;@\\,.\"")) {
			const char *c;

			sb_str(&b, "\"");
			for (c = a[i].name; *c; c++) {
				if (*c == '"' || *c == '\\')
					sb_str(&b, "\\");
				sb_put(&b, c, 1);
			}
			sb_str(&b, "\" <");
		} else if (a[i].name[0]) {
			sb_str(&b, a[i].name);
			sb_str(&b, " <");
		}
		sb_str(&b, a[i].mbox);
		if (a[i].name[0])
			sb_str(&b, ">");
	}
	copy_to(out, on, b.s ? b.s : "");
	xfree(b.s);
}

/* --- the list ---------------------------------------------------------- */

static struct mail_msg *msg_at_seq(struct mail *s, unsigned long seq)
{
	int i;

	for (i = 0; i < s->n; i++)
		if (s->msgs[i].seq == seq)
			return &s->msgs[i];
	return NULL;
}

static void flags_of(struct imap *m, struct ival *fl, struct mail_msg *mg)
{
	unsigned long i;

	mg->seen = mg->flagged = mg->answered = 0;
	for (i = 0; fl && i < fl->n; i++) {
		struct ival *f = iv_at(m, fl, i);

		if (iv_is(f, "\\Seen"))
			mg->seen = 1;
		else if (iv_is(f, "\\Flagged"))
			mg->flagged = 1;
		else if (iv_is(f, "\\Answered"))
			mg->answered = 1;
	}
}

/* * N FETCH (UID u FLAGS (...) INTERNALDATE "..." ENVELOPE (...)) */
static void on_list_fetch(void *ctx, struct imap *m, struct ival *v, unsigned long n)
{
	struct mail *s = ctx;
	struct ival *what = iv_next(m, v), *items = iv_next(m, what), *k;
	struct mail_msg *mg;
	unsigned long seq = iv_num(v);

	if (n < 3 || !iv_is(what, "FETCH") || items == NULL || items->type != IV_LIST)
		return;
	if ((mg = msg_at_seq(s, seq)) == NULL) {
		if (s->n == s->cap) {
			int c = s->cap ? s->cap * 2 : 64;
			struct mail_msg *q = xrealloc(s->msgs, (size_t)c * sizeof *q);

			if (q == NULL)
				return;
			s->msgs = q;
			s->cap = c;
		}
		mg = &s->msgs[s->n++];
		memset(mg, 0, sizeof *mg);
		mg->seq = seq;
		mg->when = -1;
	}
	for (k = iv_at(m, items, 0); k && iv_next(m, k); k = iv_next(m, iv_next(m, k))) {
		struct ival *val = iv_next(m, k);
		char raw[400];

		if (iv_is(k, "UID"))
			mg->uid = iv_num(val);
		else if (iv_is(k, "FLAGS"))
			flags_of(m, val, mg);
		else if (iv_is(k, "INTERNALDATE")) {
			mg->when = internal_date(iv_str(val, raw, sizeof raw));
			mail_short_date(mg->when, mg->date, sizeof mg->date);
		} else if (iv_is(k, "ENVELOPE")) {
			iv_str(iv_at(m, val, 1), raw, sizeof raw);
			mime_header(raw, strlen(raw), mg->subject, sizeof mg->subject);
			first_addr(m, iv_at(m, val, 2), mg->from, sizeof mg->from);
		}
	}
}

static int by_seq_down(const void *a, const void *b)
{
	const struct mail_msg *x = a, *y = b;

	return x->seq < y->seq ? 1 : x->seq > y->seq ? -1 : 0;
}

/* messages lo..hi (sequence numbers) into the list */
static int fetch_range(struct mail *s, unsigned long lo, unsigned long hi)
{
	if (cmd(s, on_list_fetch, "FETCH %lu:%lu (UID FLAGS INTERNALDATE ENVELOPE)", lo, hi) < 0)
		return -1;
	qsort(s->msgs, (size_t)s->n, sizeof *s->msgs, by_seq_down);
	return 0;
}

int mail_open_box(struct mail *s, const char *box)
{
	char what[400], name[sizeof s->box];

	snprintf(name, sizeof name, "%s", box ? box : s->box);
	snprintf(what, sizeof what, "Opening %s...", name);
	busy(s, what);
	if (s->m.c == NULL && reconnect(s) < 0)
		return -1;
	if (imap_select(&s->m, name, 0) < 0)
		return lost(s);
	strcpy(s->box, name);
	s->n = 0;
	s->gen++;
	if (s->m.exists == 0)
		return 0;
	busy(s, "Fetching the messages...");
	return fetch_range(s, s->m.exists > MAIL_PAGE ? s->m.exists - MAIL_PAGE + 1 : 1,
		s->m.exists);
}

const char *mail_box(const struct mail *s)
{
	return s->box;
}

unsigned long mail_exists(const struct mail *s)
{
	return s->m.exists;
}

int mail_refresh(struct mail *s)
{
	s->stale = 0;
	if (cmd(s, NULL, "NOOP") < 0)
		return -1;
	return mail_open_box(s, NULL);
}

int mail_stale(const struct mail *s)
{
	return s->stale;
}

unsigned long mail_generation(const struct mail *s)
{
	return s->gen;
}

int mail_count(const struct mail *s)
{
	return s->n;
}

const struct mail_msg *mail_at(const struct mail *s, int i)
{
	return i >= 0 && i < s->n ? &s->msgs[i] : NULL;
}

int mail_index_of(const struct mail *s, unsigned long uid)
{
	int i;

	for (i = 0; i < s->n; i++)
		if (s->msgs[i].uid == uid)
			return i;
	return -1;
}

int mail_older(struct mail *s)
{
	unsigned long oldest = s->n ? s->msgs[s->n - 1].seq : 0;

	if (oldest <= 1)
		return 0;
	busy(s, "Fetching older messages...");
	return fetch_range(s, oldest > MAIL_PAGE ? oldest - MAIL_PAGE : 1, oldest - 1);
}

/* --- mailboxes --------------------------------------------------------- */

static void on_list(void *ctx, struct imap *m, struct ival *v, unsigned long n)
{
	struct mail *s = ctx;
	struct ival *name;
	char raw[300];
	char **q;
	int i;

	if (n < 4 || !iv_is(v, "LIST"))
		return;
	name = iv_next(m, iv_next(m, iv_next(m, v)));	/* (flags, delimiter) */
	if (name == NULL)
		return;
	iv_str(name, raw, sizeof raw);
	for (i = 0; i < s->nnames; i++)
		if (strcmp(s->names[i], raw) == 0)
			return;		/* (a LIST tried again) */
	if ((q = xrealloc(s->names, (size_t)(s->nnames + 1) * sizeof *q)) == NULL)
		return;
	s->names = q;
	if ((s->names[s->nnames] = xstrdup(raw)) != NULL)
		s->nnames++;
}

int mail_folders(struct mail *s)
{
	int i;

	busy(s, "Fetching the folders...");
	for (i = 0; i < s->nnames; i++)
		xfree(s->names[i]);
	s->nnames = 0;
	if (cmd(s, on_list, "LIST \"\" \"*\"") < 0)
		return -1;
	return s->nnames;
}

const char *mail_folder(const struct mail *s, int i)
{
	return i >= 0 && i < s->nnames ? s->names[i] : NULL;
}

/* --- a message --------------------------------------------------------- */

static void on_struct(void *ctx, struct imap *m, struct ival *v, unsigned long n)
{
	struct mail *s = ctx;
	struct mail_open *o = &s->open;
	struct ival *items = iv_next(m, iv_next(m, v)), *k;

	if (n < 3 || items == NULL || items->type != IV_LIST)
		return;
	for (k = iv_at(m, items, 0); k && iv_next(m, k); k = iv_next(m, iv_next(m, k))) {
		struct ival *val = iv_next(m, k);

		if (iv_is(k, "BODYSTRUCTURE"))
			o->nparts = mime_parts(m, val, o->parts, MAIL_MAX_PARTS);
		else if (iv_is(k, "ENVELOPE")) {
			char raw[400], *c;

			o->nfrom = env_addrs(m, iv_at(m, val, 2), o->from, 4);
			o->nreply_to = env_addrs(m, iv_at(m, val, 4), o->reply_to, 4);
			o->nto = env_addrs(m, iv_at(m, val, 5), o->to, MAIL_ADDRS);
			o->ncc = env_addrs(m, iv_at(m, val, 6), o->cc, MAIL_ADDRS);
			iv_str(iv_at(m, val, 0), o->date, sizeof o->date);
			iv_str(iv_at(m, val, 1), raw, sizeof raw);
			mime_header(raw, strlen(raw), o->subject, sizeof o->subject);
			iv_str(iv_at(m, val, 9), o->msgid, sizeof o->msgid);
			for (c = o->msgid; *c; c++)
				if ((unsigned char)*c <= ' ' || (unsigned char)*c >= 127)
					*c = '_';	/* (it goes in a header) */
			for (c = o->date; *c; c++)
				if ((unsigned char)*c < ' ')
					*c = ' ';
			o->has_env = 1;
		}
	}
}

/* the BODY[section] of a FETCH: copied into s->body */
static void on_body(void *ctx, struct imap *m, struct ival *v, unsigned long n)
{
	struct mail *s = ctx;
	struct ival *items = iv_next(m, iv_next(m, v)), *k;
	size_t wl = strlen(s->want);

	if (n < 3 || items == NULL || items->type != IV_LIST)
		return;
	for (k = iv_at(m, items, 0); k && iv_next(m, k); k = iv_next(m, iv_next(m, k))) {
		struct ival *val = iv_next(m, k);

		if (k->type == IV_ATOM && k->len >= wl && memcmp(k->s, s->want, wl) == 0
			&& (val->type == IV_STR || val->type == IV_NIL)) {
			xfree(s->body);
			s->body_len = val->type == IV_STR ? val->len : 0;
			if ((s->body = xmalloc(s->body_len + 1)) != NULL) {
				memcpy(s->body, val->s, s->body_len);
				s->body[s->body_len] = '\0';
			}
		}
	}
}

/* part p of message uid, its transfer encoding undone (*len); NULL */
static unsigned char *fetch_part(struct mail *s, unsigned long uid, const struct mpart *p,
	size_t *len)
{
	char want[48];
	unsigned char *d = NULL;

	snprintf(want, sizeof want, "BODY[%s]", p->section);
	s->want = want;
	xfree(s->body);
	s->body = NULL;
	if (cmd(s, on_body, "UID FETCH %lu (BODY.PEEK[%s])", uid, p->section) == 0
		&& s->body != NULL)
		d = mime_decode(p, s->body, s->body_len, len);
	xfree(s->body);
	s->body = NULL;
	s->want = NULL;
	if (d == NULL)
		snprintf(s->err, sizeof s->err, "%s", s->m.err[0] ? s->m.err : "out of memory");
	return d;
}

int mail_read(struct mail *s, int i, int html)
{
	struct mail_open *o = &s->open;
	struct mail_msg *mg;
	unsigned long uid;
	unsigned char *d;
	size_t len;
	char *u;
	int k;

	if (i < 0 || i >= s->n) {
		snprintf(s->err, sizeof s->err, "no such message");
		return -1;
	}
	uid = s->msgs[i].uid;
	xfree(o->text);
	memset(o, 0, sizeof *o);
	o->uid = uid;
	o->shown = -1;
	o->state = MAIL_LOST;
	busy(s, "Fetching the message...");
	if (cmd(s, on_struct, "UID FETCH %lu (BODYSTRUCTURE ENVELOPE)", uid) < 0)
		return -1;
	if ((k = mime_pick(o->parts, o->nparts, html)) < 0) {
		o->state = MAIL_NO_TEXT;
		return 0;
	}
	o->state = MAIL_TEXT_LOST;
	if ((d = fetch_part(s, uid, &o->parts[k], &len)) == NULL)
		return -1;
	u = mime_utf8(o->parts[k].charset[0] ? o->parts[k].charset : "us-ascii", d, len);
	xfree(d);
	if (u == NULL) {
		snprintf(s->err, sizeof s->err, "out of memory");
		return -1;
	}
	o->text = u;
	o->shown = k;
	o->html = strcmp(o->parts[k].subtype, "html") == 0;
	o->state = MAIL_TEXT;
	/* (the list is where it was: nothing above lists) */
	mg = &s->msgs[i];
	if (!mg->seen && cmd(s, NULL, "UID STORE %lu +FLAGS.SILENT (\\Seen)", uid) == 0)
		mg->seen = 1;
	return 0;
}

const struct mail_open *mail_opened(const struct mail *s)
{
	return &s->open;
}

unsigned char *mail_part(struct mail *s, int k, size_t *len)
{
	if (k < 0 || k >= s->open.nparts) {
		snprintf(s->err, sizeof s->err, "no such part");
		return NULL;
	}
	return fetch_part(s, s->open.uid, &s->open.parts[k], len);
}

char *mail_text_html(const char *u)
{
	struct sbuf b;
	const char *p = u;

	memset(&b, 0, sizeof b);
	sb_str(&b, "<div>");
	while (*p) {
		if ((strncmp(p, "http://", 7) == 0 || strncmp(p, "https://", 8) == 0)
			&& (p == u || p[-1] == ' ' || p[-1] == '\n' || p[-1] == '(' || p[-1] == '<')) {
			const char *e = p;
			const char *q;

			while (*e && *e != ' ' && *e != '\n' && *e != '\r' && *e != '>'
				&& *e != '"' && *e != '<')
				e++;
			while (e > p && (e[-1] == '.' || e[-1] == ',' || e[-1] == ')'))
				e--;
			sb_str(&b, "<a href=\"");
			for (q = p; q < e; q++)
				if (*q == '&')
					sb_str(&b, "&amp;");
				else
					sb_put(&b, q, 1);
			sb_str(&b, "\">");
			for (q = p; q < e; q++)
				if (*q == '&')
					sb_str(&b, "&amp;");
				else
					sb_put(&b, q, 1);
			sb_str(&b, "</a>");
			p = e;
			continue;
		}
		switch (*p) {
		case '&':
			sb_str(&b, "&amp;");
			break;
		case '<':
			sb_str(&b, "&lt;");
			break;
		case '>':
			sb_str(&b, "&gt;");
			break;
		case '\r':
			break;
		case '\n':
			sb_str(&b, "<br>\n");
			break;
		default:
			sb_put(&b, p, 1);
		}
		p++;
	}
	sb_str(&b, "</div>");
	return b.s;
}

/* --- writing ----------------------------------------------------------- */

/* text's lines each after prefix (an empty line: the prefix without its
 * trailing spaces) */
static void quote(struct sbuf *b, const char *text, const char *prefix)
{
	size_t pl = strlen(prefix), bare = pl;

	while (bare > 0 && prefix[bare - 1] == ' ')
		bare--;
	while (text && *text) {
		size_t k = strcspn(text, "\n");

		if (k == 0)
			sb_put(b, prefix, bare);
		else {
			sb_put(b, prefix, pl);
			sb_put(b, text, k);
		}
		sb_str(b, "\n");
		text += k;
		if (*text == '\n')
			text++;
	}
}

/* the open message's References with its own Message-ID after, for a
 * reply's (the newest kept when there are too many) */
static void references(struct mail *s, char *out, size_t n)
{
	char want[] = "BODY[HEADER.FIELDS";
	struct sbuf b;
	const char *p;

	memset(&b, 0, sizeof b);
	s->want = want;
	xfree(s->body);
	s->body = NULL;
	if (cmd(s, on_body, "UID FETCH %lu (BODY.PEEK[HEADER.FIELDS (REFERENCES)])",
		s->open.uid) == 0 && s->body != NULL && (p = strchr(s->body, ':')) != NULL) {
		/* unfolded, one space between ids, nothing but printable ASCII */
		for (p++; *p; p++) {
			if ((unsigned char)*p > ' ' && (unsigned char)*p < 127)
				sb_put(&b, p, 1);
			else if (b.len && b.s[b.len - 1] != ' ')
				sb_str(&b, " ");
		}
	}
	xfree(s->body);
	s->body = NULL;
	s->want = NULL;
	if (b.len && b.s[b.len - 1] != ' ')
		sb_str(&b, " ");
	sb_str(&b, s->open.msgid);
	p = b.s ? b.s : "";
	while (strlen(p) + 1 > n && strchr(p + 1, '<'))
		p = strchr(p + 1, '<');
	copy_to(out, n, p);
	xfree(b.s);
}

char *mail_template(struct mail *s, int kind, const char *quoted,
	const char *sig, size_t siglen)
{
	const struct mail_open *o = &s->open;
	char to[1600] = "", cc[1600] = "", subj[400], refs[1000];
	struct sbuf out, *b = &out;

	memset(b, 0, sizeof *b);
	subj[0] = '\0';
	if (kind == MAIL_REPLY || kind == MAIL_REPLY_ALL) {
		const struct addr *r = o->nreply_to ? o->reply_to : o->from;
		int nr = o->nreply_to ? o->nreply_to : o->nfrom, n = 0, i, j;
		struct addr *list = NULL;

		mail_addrs_text(r, nr, to, sizeof to);
		if (kind == MAIL_REPLY_ALL && (list = xmalloc(2 * MAIL_ADDRS * sizeof *list)) == NULL)
			return NULL;
		for (i = 0; kind == MAIL_REPLY_ALL && i < o->nto + o->ncc; i++) {
			const struct addr *a = i < o->nto ? &o->to[i] : &o->cc[i - o->nto];

			if (is_me(s, a->mbox))
				continue;
			for (j = 0; j < nr && !same_mbox(r[j].mbox, a->mbox); j++)
				;
			if (j < nr)
				continue;
			for (j = 0; j < n && !same_mbox(list[j].mbox, a->mbox); j++)
				;
			if (j == n)
				list[n++] = *a;
		}
		mail_addrs_text(list, n, cc, sizeof cc);
		xfree(list);
		snprintf(subj, sizeof subj, "%s%s", ci_begins(o->subject, "Re:") ? "" : "Re: ",
			o->subject);
	} else if (kind == MAIL_FORWARD)
		snprintf(subj, sizeof subj, "%s%s", ci_begins(o->subject, "Fwd:") ? "" : "Fwd: ",
			o->subject);
	sb_str(b, "To: ");
	sb_str(b, to);
	sb_str(b, "\nCc: ");
	sb_str(b, cc);
	sb_str(b, "\nBcc: \nSubject: ");
	sb_str(b, subj);
	sb_str(b, "\n");
	if ((kind == MAIL_REPLY || kind == MAIL_REPLY_ALL) && o->msgid[0]) {
		references(s, refs, sizeof refs);
		sb_str(b, "In-Reply-To: ");
		sb_str(b, o->msgid);
		sb_str(b, "\nReferences: ");
		sb_str(b, refs);
		sb_str(b, "\n");
	}
	sb_str(b, "\n");
	if (kind == MAIL_REPLY || kind == MAIL_REPLY_ALL) {
		char who[300];

		mail_addrs_text(o->from, o->nfrom > 0 ? 1 : 0, who, sizeof who);
		sb_str(b, "\n\nOn ");
		sb_str(b, o->date);
		sb_str(b, ", ");
		sb_str(b, o->from[0].name[0] ? o->from[0].name : who);
		sb_str(b, " wrote:\n");
		quote(b, quoted, "> ");
	} else if (kind == MAIL_FORWARD) {
		char line[1600];

		sb_str(b, "\n\n---------- Forwarded message ----------\nFrom: ");
		mail_addrs_text(o->from, o->nfrom, line, sizeof line);
		sb_str(b, line);
		sb_str(b, "\nDate: ");
		sb_str(b, o->date);
		sb_str(b, "\nSubject: ");
		sb_str(b, o->subject);
		sb_str(b, "\nTo: ");
		mail_addrs_text(o->to, o->nto, line, sizeof line);
		sb_str(b, line);
		sb_str(b, "\n\n");
		quote(b, quoted, "");
	} else
		sb_str(b, "\n");
	if (sig != NULL) {
		sb_str(b, "\n-- \n");
		sb_put(b, sig, siglen);
		if (siglen && sig[siglen - 1] != '\n')
			sb_str(b, "\n");
	}
	if (b->oom) {
		xfree(b->s);
		return NULL;
	}
	return b->s;
}

int mail_draft_parse(char *text, struct mail_draft *d, char *err, size_t en)
{
	char *p = text, *o = text;

	memset(d, 0, sizeof *d);
	for (; *p; p++)
		if (*p != '\r')
			*o++ = *p;
	*o = '\0';
	p = text;
	while (*p && *p != '\n') {
		char *e = p, *colon, *v, name[24];
		size_t k;

		/* the header, its following lines that begin with a space on it */
		for (;;) {
			e = strchr(e, '\n');
			if (e == NULL) {
				e = p + strlen(p);
				break;
			}
			if (e[1] == ' ' || e[1] == '\t') {
				*e = ' ';
				continue;
			}
			break;
		}
		colon = memchr(p, ':', (size_t)(e - p));
		if (colon == NULL || colon - p >= (long)sizeof name) {
			snprintf(err, en, "\"%.40s\" isn't a header: the text goes after an empty line",
				p);
			return -1;
		}
		for (k = 0; p + k < colon; k++)
			name[k] = (char)lower_c((unsigned char)p[k]);
		name[k] = '\0';
		for (v = colon + 1; v < e && (*v == ' ' || *v == '\t'); v++)
			;
		k = (size_t)(e - v);
		while (k > 0 && (v[k - 1] == ' ' || v[k - 1] == '\t'))
			k--;
#define TAKE(f) snprintf(d->f, sizeof d->f, "%.*s", (int)k, v)
		if (strcmp(name, "to") == 0)
			TAKE(to);
		else if (strcmp(name, "cc") == 0)
			TAKE(cc);
		else if (strcmp(name, "bcc") == 0)
			TAKE(bcc);
		else if (strcmp(name, "subject") == 0)
			TAKE(subject);
		else if (strcmp(name, "in-reply-to") == 0)
			TAKE(irt);
		else if (strcmp(name, "references") == 0)
			TAKE(refs);
		else {
			snprintf(err, en, "manxmail doesn't send a \"%s:\" header (a typo?)", name);
			return -1;
		}
#undef TAKE
		p = *e ? e + 1 : e;
	}
	d->body = *p == '\n' ? p + 1 : p;
	return 0;
}

int mail_recipients(const struct mail_draft *d, struct addr *out, int max, char *err, size_t en)
{
	const char *f[3];
	struct addr *a;
	char bad[120];
	int n = 0, i, j, k;

	if ((a = xmalloc(64 * sizeof *a)) == NULL) {
		snprintf(err, en, "out of memory");
		return -1;
	}
	f[0] = d->to;
	f[1] = d->cc;
	f[2] = d->bcc;
	for (i = 0; i < 3; i++) {
		if ((k = addr_parse(f[i], a, 64, bad, sizeof bad)) < 0) {
			snprintf(err, en, "\"%s\" isn't an address", bad);
			xfree(a);
			return -1;
		}
		for (j = 0; j < k; j++) {
			int x;

			for (x = 0; x < n && !same_mbox(out[x].mbox, a[j].mbox); x++)
				;
			if (x == n && n < max)
				out[n++] = a[j];
		}
	}
	xfree(a);
	if (n == 0)
		snprintf(err, en, "it isn't to anyone (To:)");
	return n;
}

/* "<random.time@the-from-address's-domain>" */
static void make_msgid(const struct mail *s, char *out, size_t n)
{
	unsigned char r[32];
	char hex[25];
	const char *at = strchr(s->a.from_mbox, '@');
	int i;

	if (entropy_extract(r) < 0) {
		unsigned long x = os_usec() ^ (unsigned long)getpid() << 16;

		for (i = 0; i < 12; i++, x = x * 1103515245UL + 12345)
			r[i] = (unsigned char)(x >> 16);
	}
	for (i = 0; i < 12; i++)
		sprintf(hex + 2 * i, "%02x", r[i]);
	snprintf(out, n, "<%s.%lx@%s>", hex, (unsigned long)time(NULL),
		at ? at + 1 : "manxmail.invalid");
}

int mail_send(struct mail *s, const struct mail_draft *d, char *err, size_t en)
{
	struct addr *to;
	char *rcpt[MAIL_RCPT_MAX], date[40], msgid[160];
	struct outmsg o;
	char *msg;
	size_t len;
	int n, i;

	if (!s->a.from_mbox[0]) {
		snprintf(err, en, "there is no address to send from");
		return -1;
	}
	if ((to = xmalloc(MAIL_RCPT_MAX * sizeof *to)) == NULL) {
		snprintf(err, en, "out of memory");
		return -1;
	}
	if ((n = mail_recipients(d, to, MAIL_RCPT_MAX, err, en)) <= 0) {
		xfree(to);
		return -1;
	}
	for (i = 0; i < n; i++)
		rcpt[i] = to[i].mbox;
	mail_date((long)time(NULL), date);
	make_msgid(s, msgid, sizeof msgid);
	memset(&o, 0, sizeof o);
	o.from = s->a.from;
	o.to = d->to;
	o.cc = d->cc;
	o.subject = d->subject;
	o.date = date;
	o.msgid = msgid;
	o.in_reply_to = d->irt;
	o.references = d->refs;
	o.body = d->body;
	if ((msg = mail_build(&o, &len)) == NULL) {
		snprintf(err, en, "out of memory");
		xfree(to);
		return -1;
	}
	if (!s->a.smtp[0]) {
		snprintf(err, en, "set mail_smtp in ~/.manx/config: the server to send through");
		xfree(msg);
		xfree(to);
		return -1;
	}
	snprintf(err, en, "Sending to %s...", s->a.smtp);
	busy(s, err);
	if (smtp_open(&s->smtp, s->a.smtp, s->a.smtp_port, s->a.tls) < 0
		|| smtp_auth(&s->smtp, s->a.user, s->a.pass) < 0
		|| smtp_send(&s->smtp, s->a.from_mbox, rcpt, n, msg, len) < 0) {
		snprintf(err, en, "%s", s->smtp.err);
		smtp_close(&s->smtp);
		xfree(msg);
		xfree(to);
		return -1;
	}
	smtp_close(&s->smtp);
	xfree(to);
	err[0] = '\0';
	if (s->a.sent[0]) {
		char what[400];

		snprintf(what, sizeof what, "Filing a copy in %s...", s->a.sent);
		busy(s, what);
		if ((s->m.c == NULL && reconnect(s) < 0)
			|| imap_append(&s->m, s->a.sent, "\\Seen", msg, len) < 0)
			snprintf(err, en, "Sent, but no copy filed in %.40s: %.150s", s->a.sent,
				s->m.err);
	}
	xfree(msg);
	return 0;
}

int mail_answered(struct mail *s, unsigned long uid)
{
	int i;

	if (cmd(s, NULL, "UID STORE %lu +FLAGS.SILENT (\\Answered)", uid) < 0)
		return -1;
	if ((i = mail_index_of(s, uid)) >= 0)
		s->msgs[i].answered = 1;
	return 0;
}
