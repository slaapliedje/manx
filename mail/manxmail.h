/*
 * manxmail.h - mail as a library: an account, its mailboxes over IMAP,
 * the messages listed, one read, one written and sent over SMTP. No
 * screen, no keys, no page engine: what a mail program does between the
 * wire (imap.h, smtp.h, mime.h, compose.h) and whatever shows it, so that
 * a terminal (src/manxmail.c), X11, GEM's AES, MUI, Qt or GTK can each be
 * that.
 *
 * This header, compose.h and mime.h are all a front end includes; they
 * need only <stddef.h>, and C++ can include them.
 *
 * Every call that talks to the server waits for it (on a 68030 that can
 * be seconds). Before each wait the session's mail_progress is called
 * with what is happening, in English: a front end draws it, and may run
 * its own events there. One session is used from one thread at a time;
 * the network layer under it (connections, DNS cache, entropy) is the
 * process's, so two sessions belong on the same thread.
 *
 * Text is UTF-8 throughout. What a call returns as "to be released" is
 * given back with mail_release().
 */
#ifndef MANX_MANXMAIL_H
#define MANX_MANXMAIL_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#include "compose.h"
#include "mime.h"

#define MAIL_PAGE	50		/* messages listed at a time */
#define MAIL_MAX_PARTS	32
#define MAIL_ADDRS	32		/* a message's To or Cc kept */
#define MAIL_RCPT_MAX	192		/* whom one message can go to */

/* --- the process ------------------------------------------------------- */

/*
 * Once, before any session: the entropy pool (its seed file), the DNS
 * cache (its file), the trust anchors (a PEM bundle; NULL: the system's,
 * where one is found), SIGPIPE ignored. Any path may be NULL: nothing is
 * kept between runs then. note (may be NULL) is told what TLS has to say.
 * 0, or -1 when there are no trust anchors (only a server on this machine
 * can be used then, without TLS).
 */
int mail_startup(const char *seed_path, const char *dns_path, const char *cafile,
	void (*note)(const char *msg));

/* At the end: the entropy seed saved for the next run. */
void mail_shutdown(void);

/* --- an account -------------------------------------------------------- */

struct mail_account {
	char host[256];			/* the IMAP server */
	unsigned port;			/* 993 */
	int tls;			/* 0: only a server on this machine */
	char user[256], pass[256];	/* the login, for IMAP and SMTP */
	char from[300];			/* "Name <a@b>" or a@b */
	char from_mbox[ADDR_MAX];	/* its a@b ("": nothing can be sent) */
	char smtp[256];			/* where mail is sent ("": nowhere) */
	unsigned smtp_port;		/* 465 */
	char sent[300];			/* a mailbox for a copy of each, or "" */
};

/*
 * An account from its settings as a user writes them: imap and smtp as
 * host or host:port; from NULL: user, if it is an address; smtp NULL:
 * imap.x made smtp.x; sent NULL: no copy. The password is left empty.
 */
void mail_account_set(struct mail_account *a, const char *imap, const char *user,
	const char *from, const char *smtp, const char *sent, int tls);

/* --- a session --------------------------------------------------------- */

struct mail;

/* what is about to be waited for ("Connecting to imap.x...") */
typedef void (*mail_progress)(void *ctx, const char *what);

/* A session for the account (copied; the caller wipes its own password).
 * Nothing is connected yet. NULL: no memory. */
struct mail *mail_new(const struct mail_account *a, mail_progress say, void *ctx);

/* Logged out, everything of it released, its password wiped. */
void mail_free(struct mail *s);

/* Why the last call that failed did. */
const char *mail_error(const struct mail *s);

/* Connect and log in. 0, or -1 (mail_error). Afterwards a connection the
 * server dropped is made again by the call that finds it gone. */
int mail_connect(struct mail *s);

/* --- mailboxes --------------------------------------------------------- */

/*
 * Open a mailbox (its name as the server has it; NULL: the one open,
 * "INBOX" at first) and list its newest MAIL_PAGE messages. 0, or -1.
 */
int mail_open_box(struct mail *s, const char *box);

/* The mailbox open, as the server names it (mime_mutf7 makes it UTF-8),
 * and how many messages the server has in it. */
const char *mail_box(const struct mail *s);
unsigned long mail_exists(const struct mail *s);

/* Ask the server what is new and list the mailbox again. 0, or -1. */
int mail_refresh(struct mail *s);

/* Did a reconnection find the mailbox changed? (mail_refresh then.) */
int mail_stale(const struct mail *s);

/* A number that changes whenever the list is started afresh (a mailbox
 * opened, a refresh): indexes from before mean nothing then. */
unsigned long mail_generation(const struct mail *s);

/* The server's mailboxes: how many (0: none), or -1. Their names, as the
 * server has them, until the next call of this. */
int mail_folders(struct mail *s);
const char *mail_folder(const struct mail *s, int i);

/* --- the list ---------------------------------------------------------- */

struct mail_msg {
	unsigned long seq, uid;
	long when;			/* seconds since 1970 (UTC), -1: unknown */
	char from[96], subject[200];
	char date[16];			/* when, short: mail_short_date */
	int seen, flagged, answered;
};

/* The messages listed, newest first: how many, and the i-th (NULL: none
 * there). A pointer holds until the list next changes. */
int mail_count(const struct mail *s);
const struct mail_msg *mail_at(const struct mail *s, int i);

/* Where the message with this UID is in the list, or -1. */
int mail_index_of(const struct mail *s, unsigned long uid);

/* List MAIL_PAGE older messages after those listed. 0 (also when there
 * are none older), or -1. */
int mail_older(struct mail *s);

/* A time in local time as a list shows it: the time if today, the day if
 * this year, else the year ("" for -1). */
void mail_short_date(long when, char *out, size_t n);

/* --- a message --------------------------------------------------------- */

enum {
	MAIL_LOST,			/* it couldn't be fetched */
	MAIL_NO_TEXT,			/* it has no text part */
	MAIL_TEXT_LOST,			/* its text couldn't be fetched */
	MAIL_TEXT			/* text holds it */
};

struct mail_open {
	unsigned long uid;
	int state;			/* MAIL_* */
	int has_env;			/* the fields up to msgid are filled in */
	struct addr from[4], reply_to[4], to[MAIL_ADDRS], cc[MAIL_ADDRS];
	int nfrom, nreply_to, nto, ncc;
	char date[80], subject[300], msgid[200];
	struct mpart parts[MAIL_MAX_PARTS];
	int nparts;
	int shown;			/* the part text is, or -1 */
	int html;			/* text is HTML (else plain) */
	char *text;			/* NUL after it; NULL unless MAIL_TEXT */
};

/*
 * Read the i-th message listed: its envelope, its parts, and the text of
 * the part to show (html: an HTML part before a plain one), fetched and
 * decoded; the message marked as seen. Only that part is fetched, and
 * nothing the text links to. 0, or -1 (mail_error); either way
 * mail_opened() says how far it got.
 */
int mail_read(struct mail *s, int i, int html);

/* The message last read (until the next mail_read). */
const struct mail_open *mail_opened(const struct mail *s);

/* Part k of the message last read (an attachment, say), fetched, its
 * transfer encoding undone: *len bytes, to be released. NULL: mail_error. */
unsigned char *mail_part(struct mail *s, int k, size_t *len);

/* Plain text as HTML, for a front end that shows everything through an
 * HTML engine: escaped, its lines kept, its URLs links. To be released. */
char *mail_text_html(const char *text);

/* Addresses as a header has them: Ann <a@b>, "Doe, J" <c@d>, e@f */
void mail_addrs_text(const struct addr *a, int n, char *out, size_t on);

/* --- writing ----------------------------------------------------------- */

enum { MAIL_NEW, MAIL_REPLY, MAIL_REPLY_ALL, MAIL_FORWARD };

/*
 * A draft's first text, for the user to edit: "To:", "Cc:", "Bcc:",
 * "Subject:" lines (a reply's also In-Reply-To and References, which
 * takes a fetch), an empty line, the text. For a reply or a forward of
 * the message last read, quoted is that message as plain text (lines
 * ending in \n, as the front end shows it; NULL: none): a reply puts it
 * after "> ". sig (siglen bytes; NULL: none) goes last, after "-- ".
 * To be released; NULL: no memory.
 */
char *mail_template(struct mail *s, int kind, const char *quoted,
	const char *sig, size_t siglen);

/* A draft as the user left it. */
struct mail_draft {
	char to[2000], cc[2000], bcc[2000], subject[600], irt[300], refs[1000];
	const char *body;		/* in the text mail_draft_parse was given */
};

/* A draft's text (changed in place: CRs out, headers unfolded) into d:
 * 0, or -1 with why in err. d->body points into text. */
int mail_draft_parse(char *text, struct mail_draft *d, char *err, size_t en);

/* Everyone the draft goes to (To, Cc, Bcc; each once) into out (max, at
 * most MAIL_RCPT_MAX are sent to): how many; 0 or -1 with why in err. */
int mail_recipients(const struct mail_draft *d, struct addr *out, int max,
	char *err, size_t en);

/*
 * Send the draft through the account's SMTP server and file a copy in
 * its sent mailbox, if it has one. 0: sent (err is "" or, when only the
 * copy failed, says so); -1: not sent, with why in err.
 */
int mail_send(struct mail *s, const struct mail_draft *d, char *err, size_t en);

/* Mark the message with this UID in the open mailbox as answered. 0/-1. */
int mail_answered(struct mail *s, unsigned long uid);

/* Give back what a call returned to be released (NULL is fine). */
void mail_release(void *p);

#ifdef __cplusplus
}
#endif

#endif /* MANX_MANXMAIL_H */
