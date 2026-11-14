/*
 * mailcli.c - the mail library (mail/manxmail.h) with no screen in front
 * of it: a second front end, linked with libmanxmail.a alone, that shows
 * what a front end needs and lets tests/test_maillib.py check the library
 * against tests/mailserver.py.
 *
 *   mailcli HOST:PORT USER PASSWORD [-smtp HOST:PORT] [-from ADDR]
 *           [-sent BOX] [-box BOX] COMMAND
 *
 *   list              the mailbox's messages, newest first
 *   folders           the server's mailboxes
 *   read N [plain]    the N-th listed (1: the newest): headers, parts, text
 *   save N K          part K of it, to stdout
 *   reply N | replyall N | forward N | new
 *                     the draft a front end would hand its editor
 *   send [N]          the draft on stdin, sent (N: marked as answered)
 *
 * Only a server on this machine, without TLS: it is for tests.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "manxmail.h"

static void progress(void *ctx, const char *what)
{
	(void)ctx;
	fprintf(stderr, "... %s\n", what);
}

static int fail(struct mail *s, const char *what)
{
	fprintf(stderr, "mailcli: %s: %s\n", what, s ? mail_error(s) : "bad arguments");
	if (s)
		mail_free(s);
	return 1;
}

/* everything on stdin, NUL after it */
static char *slurp(void)
{
	size_t len = 0, cap = 4096, n;
	char *b = malloc(cap);

	while (b && (n = fread(b + len, 1, cap - len - 1, stdin)) > 0) {
		len += n;
		if (len + 1 == cap)
			b = realloc(b, cap *= 2);
	}
	if (b)
		b[len] = '\0';
	return b;
}

/* the N-th listed, read: its index, or -1 */
static int open_nth(struct mail *s, const char *arg, int html)
{
	int i = arg ? atoi(arg) - 1 : -1;

	if (i < 0 || i >= mail_count(s)) {
		fprintf(stderr, "mailcli: no message %s\n", arg ? arg : "(none given)");
		return -1;
	}
	if (mail_read(s, i, html) < 0)
		fprintf(stderr, "mailcli: %s\n", mail_error(s));
	return i;
}

int main(int argc, char **argv)
{
	const char *smtp = NULL, *from = NULL, *sent = NULL, *box = NULL, *c, *arg, *arg2;
	struct mail_account acct;
	struct mail *s;
	int a = 4, i, n;

	if (argc < 5)
		return fail(NULL, "usage");
	while (a + 1 < argc && argv[a][0] == '-') {
		if (strcmp(argv[a], "-smtp") == 0)
			smtp = argv[a + 1];
		else if (strcmp(argv[a], "-from") == 0)
			from = argv[a + 1];
		else if (strcmp(argv[a], "-sent") == 0)
			sent = argv[a + 1];
		else if (strcmp(argv[a], "-box") == 0)
			box = argv[a + 1];
		else
			return fail(NULL, "usage");
		a += 2;
	}
	if (a >= argc)
		return fail(NULL, "usage");
	c = argv[a];
	arg = a + 1 < argc ? argv[a + 1] : NULL;
	arg2 = a + 2 < argc ? argv[a + 2] : NULL;

	mail_startup(NULL, NULL, NULL, NULL);
	mail_account_set(&acct, argv[1], argv[2], from, smtp, sent, 0);
	snprintf(acct.pass, sizeof acct.pass, "%s", argv[3]);
	if ((s = mail_new(&acct, progress, NULL)) == NULL)
		return fail(NULL, "no memory");
	if (mail_connect(s) < 0)
		return fail(s, "connect");

	if (strcmp(c, "folders") == 0) {
		if ((n = mail_folders(s)) < 0)
			return fail(s, "folders");
		for (i = 0; i < n; i++) {
			char u[300];

			mime_mutf7(mail_folder(s, i), u, sizeof u);
			printf("%s\n", u);
		}
		mail_free(s);
		return 0;
	}
	if (strcmp(c, "send") == 0 && arg == NULL) {
		/* (nothing to mark as answered: no mailbox needed) */
	} else if (mail_open_box(s, box) < 0)
		return fail(s, "open");

	if (strcmp(c, "list") == 0) {
		printf("%s: %lu message(s), %d listed\n", mail_box(s), mail_exists(s), mail_count(s));
		for (i = 0; i < mail_count(s); i++) {
			const struct mail_msg *m = mail_at(s, i);

			printf("%d %c%c%c uid=%lu when=%ld | %s | %s\n", i + 1, m->seen ? 's' : '-',
				m->flagged ? 'f' : '-', m->answered ? 'a' : '-', m->uid, m->when,
				m->from, m->subject);
		}
	} else if (strcmp(c, "read") == 0) {
		const struct mail_open *o = mail_opened(s);
		static const char *const state[] = { "lost", "no-text", "text-lost", "text" };
		char line[1600];

		if (open_nth(s, arg, !(arg2 && strcmp(arg2, "plain") == 0)) < 0)
			return fail(s, "read");
		mail_addrs_text(o->from, o->nfrom, line, sizeof line);
		printf("From: %s\n", line);
		mail_addrs_text(o->to, o->nto, line, sizeof line);
		printf("To: %s\n", line);
		mail_addrs_text(o->cc, o->ncc, line, sizeof line);
		printf("Cc: %s\nDate: %s\nSubject: %s\nMessage-ID: %s\n", line, o->date, o->subject,
			o->msgid);
		for (i = 0; i < o->nparts; i++)
			printf("Part %d: [%s] %s/%s %s%s%s\n", i, o->parts[i].section, o->parts[i].type,
				o->parts[i].subtype, o->parts[i].attachment ? "attachment " : "",
				o->parts[i].name, i == o->shown ? " (shown)" : "");
		printf("State: %s%s\n\n", state[o->state], o->state == MAIL_TEXT && o->html ? " html" : "");
		if (o->text)
			fputs(o->text, stdout);
	} else if (strcmp(c, "save") == 0) {
		unsigned char *d;
		size_t len;

		if (open_nth(s, arg, 1) < 0 || arg2 == NULL
			|| (d = mail_part(s, atoi(arg2), &len)) == NULL)
			return fail(s, "save");
		fwrite(d, 1, len, stdout);
		mail_release(d);
	} else if (strcmp(c, "new") == 0 || strcmp(c, "reply") == 0 || strcmp(c, "replyall") == 0
		|| strcmp(c, "forward") == 0) {
		int kind = c[0] == 'n' ? MAIL_NEW : c[0] == 'f' ? MAIL_FORWARD
			: strcmp(c, "reply") == 0 ? MAIL_REPLY : MAIL_REPLY_ALL;
		const char *quoted = NULL;
		char *t;

		if (kind != MAIL_NEW) {
			/* (the plain part: this front end has no HTML engine) */
			if (open_nth(s, arg, 0) < 0)
				return fail(s, "read");
			quoted = mail_opened(s)->text;
		}
		if ((t = mail_template(s, kind, quoted, "The test\n", 9)) == NULL)
			return fail(s, "template");
		fputs(t, stdout);
		mail_release(t);
	} else if (strcmp(c, "send") == 0) {
		static struct mail_draft d;
		static struct addr to[MAIL_RCPT_MAX];
		char err[300] = "", *text = slurp();
		unsigned long uid = 0;

		if (arg != NULL) {
			const struct mail_msg *m = mail_at(s, atoi(arg) - 1);

			if (m == NULL)
				return fail(s, "no such message");
			uid = m->uid;
		}
		if (text == NULL || mail_draft_parse(text, &d, err, sizeof err) < 0
			|| (n = mail_recipients(&d, to, MAIL_RCPT_MAX, err, sizeof err)) <= 0
			|| mail_send(s, &d, err, sizeof err) < 0) {
			fprintf(stderr, "mailcli: not sent: %s\n", err);
			mail_free(s);
			return 1;
		}
		if (uid && mail_answered(s, uid) < 0)
			return fail(s, "answered");
		printf("sent to %d%s%s\n", n, err[0] ? ": " : "", err);
		free(text);
	} else
		return fail(NULL, "usage");
	mail_free(s);
	mail_shutdown();
	return 0;
}
