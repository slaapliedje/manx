#!/usr/bin/env python3
"""
test_maillib.py - the mail library (mail/manxmail.h) from end to end:
build/host/mailcli, a front end with no screen that links libmanxmail.a
alone, against tests/mailserver.py.

    python3 tests/test_maillib.py MAILCLI

Listing, folders, reading (HTML and plain, encoded headers, Latin-1), an
attachment's bytes, the drafts of a reply, a reply to all and a forward,
sending with a copy filed and the answered flag set, and what a bad draft
is told.
"""
import os
import socket
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
fails = runs = 0


def ok(what, cond, shown=''):
    global fails, runs
    runs += 1
    if not cond:
        fails += 1
        print('FAIL %s%s' % (what, ('\n' + shown) if shown else ''))


def free_pair():
    """A port with the one after it free too (IMAP, SMTP)."""
    for _ in range(50):
        with socket.socket() as a:
            a.bind(('127.0.0.1', 0))
            p = a.getsockname()[1]
        try:
            with socket.socket() as a, socket.socket() as b:
                a.bind(('127.0.0.1', p))
                b.bind(('127.0.0.1', p + 1))
            return p
        except OSError:
            continue
    sys.exit('test_maillib: no two free ports')


def main():
    cli = sys.argv[1]
    port = free_pair()
    spool = tempfile.mkdtemp(prefix='maillib-')
    srv = subprocess.Popen([sys.executable, os.path.join(HERE, 'mailserver.py'), str(port),
                            '--spool=' + spool], stdout=subprocess.PIPE, text=True)
    try:
        for _ in range(100):            # until both listen
            try:
                socket.create_connection(('127.0.0.1', port + 1), 0.2).close()
                socket.create_connection(('127.0.0.1', port), 0.2).close()
                break
            except OSError:
                time.sleep(0.05)

        def run(*cmd, stdin=None, binary=False):
            r = subprocess.run([cli, '127.0.0.1:%d' % port, 'test', 'secret',
                                '-smtp', '127.0.0.1:%d' % (port + 1),
                                '-from', 'Test User <test@example.com>', '-sent', 'Sent', *cmd],
                               input=stdin, capture_output=True, timeout=60,
                               text=not binary)
            return r.returncode, r.stdout, r.stderr

        rc, out, err = run('list')
        lines = out.splitlines()
        ok('list', rc == 0 and lines[0] == 'INBOX: 5 message(s), 5 listed', out + err)
        ok('list: newest first', 'Weekly news' in lines[1] and 'Lunch?' in lines[5], out)
        ok('list: flags', lines[2].startswith('2 -f-') and lines[5].startswith('5 s--'), out)
        ok('list: encoded words', 'Renée | Grüße from Zürich' in lines[4], out)
        ok('list: a time', 'when=-1' not in out, out)
        ok('progress told', 'Connecting to 127.0.0.1...' in err and 'Logging in...' in err, err)

        rc, out, err = run('folders')
        ok('folders', rc == 0 and out.split() == ['INBOX', 'Sent'], out + err)

        rc, out, err = run('read', '4')
        ok('read html', rc == 0 and 'State: text html' in out and '<b>Zürich</b>' in out, out + err)
        ok('read: envelope', 'From: Renée <renee@example.org>' in out
           and 'Cc: Test User <test@example.com>, Max <max@example.de>' in out
           and 'Message-ID: <gruesse.2@example.org>' in out, out)
        rc, out, err = run('read', '4', 'plain')
        ok('read plain', rc == 0 and out.endswith('Gruesse! The plain version.\n')
           and 'State: text\n' in out, out + err)
        rc, out, err = run('read', '3')
        ok('read latin-1 qp', rc == 0 and 'Café au lait, crème brûlée.' in out, out + err)
        rc, out, err = run('list')
        ok('read marks seen', out.splitlines()[3].startswith('3 s--')
           and out.splitlines()[4].startswith('4 s--'), out)
        rc, out, err = run('read', '9')
        ok('read: none there', rc != 0, out + err)

        rc, out, err = run('read', '2')
        ok('parts', 'attachment report.pdf' in out and '(shown)' in out, out)
        part = [l for l in out.splitlines() if 'report.pdf' in l][0].split()[1].rstrip(':')
        rc, data, err = run('save', '2', part, binary=True)
        ok('attachment', rc == 0 and data == b'%PDF-1.4 fake report\n' * 20, repr(data[:60]))

        rc, out, err = run('reply', '4')
        ok('reply draft', rc == 0 and out.startswith(
            'To: Renée <renee@example.org>\nCc: \nBcc: \nSubject: Re: Grüße from Zürich\n'
            'In-Reply-To: <gruesse.2@example.org>\n'
            'References: <earlier.0@example.org> <gruesse.2@example.org>\n\n'), out + err)
        ok('reply quotes', '\nOn Tue, 13 Oct 2026 09:15:00 +0200, Renée wrote:\n'
           '> Gruesse! The plain version.\n\n-- \nThe test\n' in out, out)
        rc, out, err = run('replyall', '4')
        ok('reply to all: not to me', rc == 0 and '\nCc: Max <max@example.de>\n' in out, out + err)
        rc, out, err = run('forward', '3')
        ok('forward draft', rc == 0 and '\nSubject: Fwd: Le menu\n' in out
           and '---------- Forwarded message ----------\nFrom: Bob <bob@example.net>\n' in out
           and '\n\nCafé au lait, crème brûlée.\n' in out and 'In-Reply-To' not in out, out + err)
        rc, out, err = run('new')
        ok('new draft', out == 'To: \nCc: \nBcc: \nSubject: \n\n\n\n-- \nThe test\n', repr(out))

        rc, draft, err = run('reply', '4')
        draft = draft.replace('\n\n', '\n\nDanke, Renée!\n', 1)
        rc, out, err = run('send', '4', stdin=draft)
        ok('send', rc == 0 and out == 'sent to 1\n', out + err)
        mails = sorted(os.listdir(spool))
        ok('one mail went', mails == ['1.eml'], str(mails))
        if mails:
            m = open(os.path.join(spool, mails[0]), encoding='utf-8').read()
            ok('sent mail', 'To: =?UTF-8?' in m and 'In-Reply-To: <gruesse.2@example.org>' in m
               and 'From: Test User <test@example.com>' in m and 'Danke, Ren=C3=A9e!' in m, m)
        rc, out, err = run('list')
        ok('answered', out.splitlines()[4].startswith('4 s-a'), out)
        rc, out, err = run('-box', 'Sent', 'list')
        ok('copy filed', rc == 0 and out.startswith('Sent: 1 message(s)')
           and 'Re: Grüße from Zürich' in out, out + err)

        rc, out, err = run('send', stdin='To: nobody\nSubject: x\n\nhi\n')
        ok('bad address', rc != 0 and '"nobody" isn\'t an address' in err, out + err)
        rc, out, err = run('send', stdin='To: a@b.example\nX-Odd: 1\n\nhi\n')
        ok('odd header', rc != 0 and 'x-odd' in err, out + err)
        rc, out, err = run('send', stdin='Subject: x\n\nhi\n')
        ok('to no one', rc != 0 and "isn't to anyone" in err, out + err)
        ok('nothing more went', sorted(os.listdir(spool)) == mails, str(os.listdir(spool)))

        r = subprocess.run([cli, '127.0.0.1:%d' % port, 'test', 'wrong', 'list'],
                           capture_output=True, text=True, timeout=60)
        ok('wrong password', r.returncode != 0 and 'connect' in r.stderr, r.stderr)
    finally:
        srv.kill()
        srv.wait()
        for f in os.listdir(spool):
            os.unlink(os.path.join(spool, f))
        os.rmdir(spool)
    print('test_maillib: %d checks, %d failed' % (runs, fails))
    sys.exit(1 if fails else 0)


if __name__ == '__main__':
    main()
