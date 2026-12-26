#!/usr/bin/env python3
"""test_tls13.py UFETCH - TLS 1.3 against OpenSSL's s_server (none of it leaves
this machine): each cipher, curve and kind of key; another curve asked for, a
client certificate asked for, small records, new keys on the way; servers with
1.2 or 1.3 alone; and what must be refused: other hosts' certificates, unknown
authorities, and any byte changed on the way, one after another."""
import os, re, shutil, socket, subprocess, sys, tempfile, threading, time

U = os.path.abspath(sys.argv[1])
D = tempfile.mkdtemp(prefix='tls13.')
fails = runs = 0

def sh(*a):
    subprocess.run(a, cwd=D, check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

def check(name, ok, more=''):
    global fails, runs
    runs += 1
    if not ok:
        fails += 1
        print('FAIL', name, more, flush=True)

def certs():
    keys = {'rsa': ['-algorithm', 'RSA', '-pkeyopt', 'rsa_keygen_bits:2048'],
            'rsa3': ['-algorithm', 'RSA', '-pkeyopt', 'rsa_keygen_bits:3072'],
            'p256': ['-algorithm', 'EC', '-pkeyopt', 'ec_paramgen_curve:P-256'],
            'p384': ['-algorithm', 'EC', '-pkeyopt', 'ec_paramgen_curve:P-384']}
    for ca in ('ca', 'other'):
        sh('openssl', 'req', '-x509', '-newkey', 'rsa:2048', '-nodes', '-keyout', ca + '.key',
           '-out', ca + '.pem', '-days', '30', '-subj', '/CN=' + ca)
    for k, a in keys.items():
        sh('openssl', 'genpkey', *a, '-out', k + '.key')
        for ca, host, out in (('ca', 'localhost', k), ('other', 'localhost', k + '-other'),
                              ('ca', 'elsewhere.test', k + '-host')):
            open(D + '/ext', 'w').write('subjectAltName=DNS:%s\n' % host)
            sh('openssl', 'req', '-new', '-key', k + '.key', '-out', 'r.csr', '-subj', '/CN=' + host)
            sh('openssl', 'x509', '-req', '-in', 'r.csr', '-CA', ca + '.pem', '-CAkey', ca + '.key',
               '-CAcreateserial', '-days', '20', '-extfile', 'ext', '-out', out + '.pem')

def port():
    s = socket.socket(); s.bind(('127.0.0.1', 0)); p = s.getsockname()[1]; s.close(); return p

class Server:
    def __init__(self, cert, key, *more):
        self.p = port()
        self.s = subprocess.Popen(['openssl', 's_server', '-accept', '127.0.0.1:%d' % self.p,
            '-cert', cert + '.pem', '-key', key + '.key', '-WWW', *more], cwd=D,
            stdin=subprocess.PIPE, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        for _ in range(100):
            try: socket.create_connection(('127.0.0.1', self.p)).close(); break
            except OSError: time.sleep(.02)
    def __enter__(self): return self
    def __exit__(self, *a): self.s.kill(); self.s.wait()

def fetch(p, *more, home='home', path='page.html'):
    env = dict(os.environ, MANX_HOME=D + '/' + home)
    os.makedirs(env['MANX_HOME'], exist_ok=True)
    out = D + '/got'
    if os.path.exists(out): os.remove(out)
    r = subprocess.run([U, '-n', '-k', D + '/ca.pem', '-o', out, *more, 'https://localhost:%d/%s' % (p, path)],
                       env=env, capture_output=True, timeout=60)
    got = open(out, 'rb').read() if os.path.exists(out) else b''
    return r.returncode, got, (r.stdout + r.stderr).decode('utf-8', 'replace')

class Proxy:
    """passes both ways, changing byte number `at' of what the server sends"""
    def __init__(self, to, at, cut=False):
        self.l = socket.create_server(('127.0.0.1', 0)); self.p = self.l.getsockname()[1]
        self.to, self.at, self.cut, self.sent, self.first = to, at, cut, 0, True
        threading.Thread(target=self.run, daemon=True).start()
    def run(self):
        while True:
            try: a, _ = self.l.accept()
            except OSError: return
            if not self.first:            # (only the first connection gets through)
                a.close(); continue
            self.first = False
            b = socket.create_connection(('127.0.0.1', self.to))
            threading.Thread(target=self.pump, args=(a, b, False), daemon=True).start()
            threading.Thread(target=self.pump, args=(b, a, True), daemon=True).start()
    def pump(self, x, y, down):
        try:
            while (d := x.recv(65536)):
                if down:
                    k = self.at - self.sent
                    if 0 <= k < len(d):
                        if self.cut: y.sendall(d[:k]); break
                        d = d[:k] + bytes([d[k] ^ 0x41]) + d[k + 1:]
                    self.sent += len(d)
                y.sendall(d)
                if down and self.sent > self.at: x.settimeout(.25)   # (a length changed: both would wait)
        except OSError: pass
        for s in (x, y):
            try: s.shutdown(socket.SHUT_RDWR)
            except OSError: pass

try:
    certs()
    page = b'<title>t</title>' + bytes(b'abcdefghijklmnopqrstuvwxyz\n' * 4000)
    open(D + '/page.html', 'wb').write(page)
    small = b'<title>s</title><p>small'
    open(D + '/small.html', 'wb').write(small)

    # everything that should work
    good = []
    for suite in ('TLS_AES_128_GCM_SHA256', 'TLS_AES_256_GCM_SHA384', 'TLS_CHACHA20_POLY1305_SHA256'):
        for cert in ('rsa', 'p256'): good.append((cert, ['-tls1_3', '-ciphersuites', suite]))
    for cert in ('rsa3', 'p384'): good.append((cert, ['-tls1_3']))
    for g in ('X25519', 'P-256', 'P-384'): good.append(('p256', ['-tls1_3', '-groups', g]))
    good.append(('rsa', ['-tls1_3', '-groups', 'P-256', '-ciphersuites', 'TLS_AES_256_GCM_SHA384']))
    good.append(('rsa', ['-tls1_3', '-verify', '1']))
    good.append(('rsa', ['-tls1_3', '-max_send_frag', '512']))
    good.append(('rsa', ['-tls1_3', '-no_middlebox']))
    good.append(('rsa', ['-tls1_3', '-num_tickets', '8']))
    good.append(('rsa', ['-tls1_3', '-record_padding', '1000']))
    for s in ('rsa_pss_rsae_sha256', 'rsa_pss_rsae_sha384', 'rsa_pss_rsae_sha512'):
        good.append(('rsa', ['-tls1_3', '-sigalgs', s]))
    for i, (cert, o) in enumerate(good):
        with Server(cert, cert, *o) as s:
            for early in ((), ('-E',)):
                rc, got, log = fetch(s.p, *early, home='g%d' % i)
                check('%s %s %s' % (cert, ' '.join(o), early), rc == 0 and got == page and 'tls13' in log, log[-300:])
    # what has one version only: either way, and remembered
    for o, want in ((['-tls1_2'], 'TLS f'), (['-tls1_3'], 'tls13')):
        with Server('rsa', 'rsa', *o) as s:
            for i in range(2):
                rc, got, log = fetch(s.p, home='v' + o[0])
                check('%s visit %d' % (o[0], i), rc == 0 and got == page and want in log, log[-300:])

    # what must not
    for cert in ('rsa', 'p256', 'p384'):
        for bad in ('-other', '-host'):
            with Server(cert + bad, cert, '-tls1_3') as s:
                for early in ((), ('-E',)):
                    rc, got, log = fetch(s.p, *early, home='b')
                    check('refused: %s%s %s' % (cert, bad, early), rc != 0 and not got, log[-200:])

    # a byte changed: anywhere in the handshake and a little after. Nothing is
    # ever taken but the page as it is (a change may be in what isn't read)
    with Server('p256', 'p256', '-tls1_3', '-ciphersuites', 'TLS_CHACHA20_POLY1305_SHA256') as s:
        n = 0
        while True:
            pr = Proxy(s.p, n)
            rc, got, log = fetch(pr.p, home='m', path='small.html')
            pr.l.close()
            reached = pr.sent > n
            if not reached: break
            # (2 and 129: old version numbers, to be ignored; what came whole
            # before the change is known to be good)
            check('byte %d changed' % n, n in (2, 129) or (rc != 0 and small.startswith(got)),
                  'rc %d %r %s' % (rc, got[:40], log[-150:]))
            n += 1 if n < 200 else 7
        check('bytes changed: enough of them', n > 900, str(n))
        for n in range(0, 1200, 37):
            pr = Proxy(s.p, n, cut=True)
            rc, got, log = fetch(pr.p, home='m', path='small.html')
            pr.l.close()
            check('cut at %d' % n, small.startswith(got) and (rc != 0 or got == small), log[-150:])
finally:
    shutil.rmtree(D, ignore_errors=True)
print('tls13: %d/%d passed' % (runs - fails, runs))
sys.exit(fails != 0)
