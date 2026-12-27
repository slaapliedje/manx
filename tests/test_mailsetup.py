#!/usr/bin/env python3
"""
test_mailsetup.py - manxmail's first run, on a pseudo-terminal, against
tests/mailserver.py: with no account in the settings it asks for one.

    python3 tests/test_mailsetup.py MANXMAIL

A wrong password: nothing is written. The right one: the account is added
to the settings file (what was there is kept), the password kept in
mailpass (mode 600) when the user says so, and the next run asks nothing.
"""
import os
import pty
import select
import signal
import socket
import stat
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
    sys.exit('test_mailsetup: no two free ports')


class Term:
    """manxmail on a pty: what it wrote so far, and keys for it."""

    def __init__(self, prog, home):
        env = dict(os.environ, MANX_HOME=home, TERM='vt100', MANX_CHARSET='utf-8',
                   LINES='24', COLUMNS='80')
        for k in [k for k in env if k.startswith('MANX_MAIL')]:
            del env[k]
        self.pid, self.fd = pty.fork()
        if self.pid == 0:
            os.execve(prog, [prog], env)
        self.out = b''
        self.rc = None

    def pump(self, t):
        end = time.time() + t
        while time.time() < end:
            r, _, _ = select.select([self.fd], [], [], 0.05)
            if not r:
                continue
            try:
                d = os.read(self.fd, 4096)
            except OSError:
                d = b''
            if not d:
                return False
            self.out += d
        return True

    def wait_for(self, text, t=20):
        """Until text has been written (after what was there at the last call)."""
        end = time.time() + t
        while text.encode() not in self.out:
            if time.time() > end or not self.pump(0.1):
                return text.encode() in self.out
        self.out = self.out.split(text.encode(), 1)[1]
        return True

    def settle(self, t=20):
        """Until nothing has been written for a while (the screen sends
        only the cells that changed: a later prompt's text can't be
        looked for whole)."""
        end = time.time() + t
        n = -1
        while time.time() < end and n != len(self.out):
            n = len(self.out)
            if not self.pump(0.4):
                break

    def send(self, s):
        os.write(self.fd, s.encode())

    def leave(self, t=10):
        end = time.time() + t
        while time.time() < end:
            self.pump(0.1)
            p, st = os.waitpid(self.pid, os.WNOHANG)
            if p:
                self.rc = os.waitstatus_to_exitcode(st)
                break
        else:
            os.kill(self.pid, signal.SIGKILL)
            os.waitpid(self.pid, 0)
        os.close(self.fd)
        return self.rc


def answers(t, port, password):
    seen = t.wait_for('IMAP server:')
    for a in ('localhost:%d' % port, 'test', ' test@example.com ', 'Test User', password):
        t.settle()
        t.send(a + '\r')
    t.settle()
    return seen


def main():
    prog = os.path.abspath(sys.argv[1])
    port = free_pair()
    home = tempfile.mkdtemp(prefix='mailsetup-')
    conf = os.path.join(home, 'config')
    passf = os.path.join(home, 'mailpass')
    before = '# mine\nmail_tls = off\nmail_smtp = localhost:%d' % (port + 1)   # (no newline)
    with open(conf, 'w') as f:
        f.write(before)
    srv = subprocess.Popen([sys.executable, os.path.join(HERE, 'mailserver.py'), str(port)],
                           stdout=subprocess.DEVNULL)
    try:
        for _ in range(100):            # until it listens
            try:
                socket.create_connection(('127.0.0.1', port), 0.2).close()
                break
            except OSError:
                time.sleep(0.05)

        # Esc at the first question: left, nothing written
        t = Term(prog, home)
        ok('asks for the server', t.wait_for('IMAP server:'), repr(t.out))
        t.send('\x1b')
        ok('Esc leaves', t.leave() == 1, 'rc %r' % t.rc)
        ok('Esc: nothing written', open(conf).read() == before)

        # a wrong password: said, and nothing written
        t = Term(prog, home)
        ok('wrong password: the questions', answers(t, port, 'wrong'), repr(t.out))
        t.send('x')
        ok('wrong password: leaves', t.leave() == 1, 'rc %r' % t.rc)
        ok('wrong password: nothing written',
           open(conf).read() == before and not os.path.exists(passf))

        # the right one: the list, the account and the password kept
        t = Term(prog, home)
        ok('the questions', answers(t, port, 'secret'), repr(t.out))
        t.send('y\r')
        t.settle()
        t.send('q')
        ok('leaves', t.leave() == 0, 'rc %r' % t.rc)
        now = open(conf).read()
        ok('what was there is kept', now.startswith(before + '\n'), now)
        ok('the account is written',
           'mail_imap = localhost:%d\n' % port in now and 'mail_user = test\n' in now
           and 'mail_from = Test User <test@example.com>\n' in now, now)
        ok('the password is kept, for its owner only',
           os.path.exists(passf) and open(passf).read() == 'secret\n'
           and stat.S_IMODE(os.stat(passf).st_mode) == 0o600)

        # and the next run asks nothing
        t = Term(prog, home)
        ok('the next run: the list', t.wait_for('Lunch?'), repr(t.out))
        ok('the next run: no questions', b'IMAP server' not in t.out and b'Password' not in t.out)
        t.send('\r')
        ok('a message opens', t.wait_for('From:'), repr(t.out))
        t.send('u')
        t.settle()
        t.send('q')
        ok('the next run leaves', t.leave() == 0, 'rc %r' % t.rc)
    finally:
        srv.kill()
        srv.wait()
    print('test_mailsetup: %d checks, %d failed' % (runs, fails))
    sys.exit(1 if fails else 0)


if __name__ == '__main__':
    main()
