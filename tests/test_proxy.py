#!/usr/bin/env python3
"""test_proxy.py UFETCH - pages through an HTTP proxy (a small one here; none
of it leaves this machine): http as a forward proxy, where the request names
the whole URL; https through a CONNECT tunnel to OpenSSL's s_server; a tunnel
the proxy refuses; and a proxy that isn't there."""
import os, socket, subprocess, sys, tempfile, threading

U = os.path.abspath(sys.argv[1])
D = tempfile.mkdtemp(prefix='proxy.')
fails = runs = 0

def sh(*a):
    subprocess.run(a, cwd=D, check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

def check(name, ok, more=''):
    global fails, runs
    runs += 1
    if not ok:
        fails += 1
        print('FAIL', name, more, flush=True)

def read_head(a):
    d = b''
    while b'\r\n\r\n' not in d:
        m = a.recv(65536)
        if not m:
            return None, b''
        d += m
    head, rest = d.split(b'\r\n\r\n', 1)
    return head, rest

class Origin:
    """plain HTTP: answers with the request line and Host it saw"""
    def __init__(self):
        self.l = socket.create_server(('127.0.0.1', 0)); self.p = self.l.getsockname()[1]
        threading.Thread(target=self.run, daemon=True).start()
    def run(self):
        while True:
            try: a, _ = self.l.accept()
            except OSError: return
            threading.Thread(target=self.serve, args=(a,), daemon=True).start()
    def serve(self, a):
        try:
            head, _ = read_head(a)
            if head is None: return
            lines = head.decode().split('\r\n')
            host = [l for l in lines if l.lower().startswith('host:')]
            body = ('origin saw: %s | %s' % (lines[0], host[0] if host else '-')).encode()
            a.sendall(b'HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nContent-Length: %d\r\n'
                      b'Connection: close\r\n\r\n' % len(body) + body)
        finally: a.close()

class Proxy:
    """a forward proxy and CONNECT tunnels, logging the request lines"""
    def __init__(self, allow_connect=True):
        self.l = socket.create_server(('127.0.0.1', 0)); self.p = self.l.getsockname()[1]
        self.log, self.allow = [], allow_connect
        threading.Thread(target=self.run, daemon=True).start()
    def run(self):
        while True:
            try: a, _ = self.l.accept()
            except OSError: return
            threading.Thread(target=self.serve, args=(a,), daemon=True).start()
    def serve(self, a):
        try:
            head, rest = read_head(a)
            if head is None: return
            lines = head.decode().split('\r\n')
            self.log.append(lines[0])
            method, target, _ = lines[0].split(' ', 2)
            if method == 'CONNECT':
                if not self.allow:
                    a.sendall(b'HTTP/1.1 403 Forbidden\r\nContent-Length: 0\r\n\r\n'); return
                host, p = target.rsplit(':', 1)
                b = socket.create_connection((host, int(p)))
                a.sendall(b'HTTP/1.1 200 Connection established\r\n\r\n')
                if rest: b.sendall(rest)
                t = threading.Thread(target=self.pump, args=(b, a), daemon=True); t.start()
                self.pump(a, b); t.join()
            else:
                if not target.startswith('http://'):
                    a.sendall(b'HTTP/1.1 400 Bad Request\r\nContent-Length: 0\r\n\r\n'); return
                hp, _, path = target[7:].partition('/')
                host, _, p = hp.partition(':')
                b = socket.create_connection((host, int(p or 80)))
                b.sendall(('%s /%s HTTP/1.1\r\n' % (method, path)).encode()
                          + '\r\n'.join(lines[1:]).encode() + b'\r\n\r\n' + rest)
                while (m := b.recv(65536)): a.sendall(m)
                b.close()
        except Exception as e:
            print('proxy:', e, flush=True)
        finally: a.close()
    def pump(self, x, y):
        try:
            while (d := x.recv(65536)): y.sendall(d)
        except OSError: pass
        try: y.shutdown(socket.SHUT_WR)
        except OSError: pass

def port():
    s = socket.socket(); s.bind(('127.0.0.1', 0)); p = s.getsockname()[1]; s.close(); return p

class TlsServer:
    def __init__(self):
        self.p = port()
        self.s = subprocess.Popen(['openssl', 's_server', '-accept', '127.0.0.1:%d' % self.p,
            '-cert', 'leaf.pem', '-key', 'leaf.key', '-WWW'], cwd=D,
            stdin=subprocess.PIPE, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        for _ in range(100):
            try: socket.create_connection(('127.0.0.1', self.p)).close(); break
            except OSError: __import__('time').sleep(.02)
    def __enter__(self): return self
    def __exit__(self, *a): self.s.kill(); self.s.wait()

def fetch(url, *more):
    env = dict(os.environ, MANX_HOME=D + '/home')
    os.makedirs(env['MANX_HOME'], exist_ok=True)
    out = D + '/got'
    if os.path.exists(out): os.remove(out)
    r = subprocess.run([U, '-n', '-k', D + '/ca.pem', '-o', out, *more, url],
                       env=env, capture_output=True, timeout=60)
    got = open(out, 'rb').read() if os.path.exists(out) else b''
    return r.returncode, got, (r.stdout + r.stderr).decode('utf-8', 'replace')

# the certificates: a CA, and localhost's leaf signed by it
sh('openssl', 'req', '-x509', '-newkey', 'rsa:2048', '-nodes', '-keyout', 'ca.key',
   '-out', 'ca.pem', '-days', '30', '-subj', '/CN=proxy test CA')
sh('openssl', 'genpkey', '-algorithm', 'EC', '-pkeyopt', 'ec_paramgen_curve:P-256', '-out', 'leaf.key')
open(D + '/ext', 'w').write('subjectAltName=DNS:localhost\n')
sh('openssl', 'req', '-new', '-key', 'leaf.key', '-out', 'r.csr', '-subj', '/CN=localhost')
sh('openssl', 'x509', '-req', '-in', 'r.csr', '-CA', 'ca.pem', '-CAkey', 'ca.key',
   '-CAcreateserial', '-days', '20', '-extfile', 'ext', '-out', 'leaf.pem')
open(D + '/page.html', 'w').write('<p>through the tunnel</p>\n')

origin = Origin()
proxy = Proxy()
px = '127.0.0.1:%d' % proxy.p

# 1. plain http: the proxy sees the whole URL, the origin the path and Host
rc, got, msg = fetch('http://127.0.0.1:%d/some/page?q=1' % origin.p, '-x', px)
check('http through the proxy', rc == 0, msg[-300:])
check('absolute-form request', proxy.log and proxy.log[-1] == 'GET http://127.0.0.1:%d/some/page?q=1 HTTP/1.1' % origin.p, str(proxy.log))
check('origin-form at the origin', got == b'origin saw: GET /some/page?q=1 HTTP/1.1 | Host: 127.0.0.1:%d' % origin.p, got)

# 2. the same without a proxy: origin-form straight to the origin
n = len(proxy.log)
rc, got, msg = fetch('http://127.0.0.1:%d/direct' % origin.p)
check('direct', rc == 0 and got.startswith(b'origin saw: GET /direct HTTP/1.1'), got)
check('the proxy saw nothing', len(proxy.log) == n)

# 3. https: a CONNECT tunnel, TLS inside it to localhost
with TlsServer() as t:
    rc, got, msg = fetch('https://localhost:%d/page.html' % t.p, '-x', px, '-v')
    check('https through the tunnel', rc == 0 and got == b'<p>through the tunnel</p>\n', msg[-300:])
    check('CONNECT asked', proxy.log and proxy.log[-1] == 'CONNECT localhost:%d HTTP/1.1' % t.p, str(proxy.log[-2:]))
    check('said so', 'through 127.0.0.1:%d' % proxy.p in msg, msg[-300:])
    check('the certificate in words', 'certificate: CN=localhost, by CN=proxy test CA' in msg
          and 'EC P-256' in msg and 'root: CN=proxy test CA (1 sent)' in msg, msg[-600:])

    # 4. a proxy that refuses tunnels
    strict = Proxy(allow_connect=False)
    rc, got, msg = fetch('https://localhost:%d/page.html' % t.p, '-x', '127.0.0.1:%d' % strict.p)
    check('refused tunnel fails', rc != 0 and got == b'', msg[-300:])
    check('with the proxy\'s answer', '403' in msg and 'localhost:%d' % t.p in msg, msg[-300:])

# 5. no proxy there
rc, got, msg = fetch('http://127.0.0.1:%d/x' % origin.p, '-x', '127.0.0.1:%d' % port())
check('no proxy there fails', rc != 0, msg[-300:])
check('naming the proxy', "can't connect to 127.0.0.1:" in msg, msg[-300:])

print('test_proxy.py: %d of %d checks failed' % (fails, runs))
sys.exit(1 if fails else 0)
