#!/usr/bin/env python3
"""mkblock.py - a ~/.manx/block list from published hosts lists.

    tools/mkblock.py [--max N] FILE-OR-URL ... > ~/.manx/block

Reads hosts-file lines ("0.0.0.0 host") or bare hosts, drops the local
names and addresses, and leaves out every host whose parent domain is
listed too (manx blocks a listed host's subdomains by itself), so a list
of 100,000 lines comes out far shorter. --max N keeps the N shortest
names (manx reads at most 50,000 entries; the TT has 4 MB).

A good source is StevenBlack's hosts (MIT):
    https://raw.githubusercontent.com/StevenBlack/hosts/master/hosts
"""
import sys
import urllib.request

LOCAL = {"localhost", "localhost.localdomain", "local", "broadcasthost",
         "ip6-localhost", "ip6-loopback", "ip6-localnet", "ip6-mcastprefix",
         "ip6-allnodes", "ip6-allrouters", "ip6-allhosts", "0.0.0.0"}


def usable(name):
    if "." not in name or ":" in name or "/" in name or len(name) > 253:
        return False
    if all(c.isdigit() or c == "." for c in name):
        return False
    return name not in LOCAL


def read(src):
    if src.startswith("http://") or src.startswith("https://"):
        with urllib.request.urlopen(src, timeout=60) as r:
            return r.read().decode("utf-8", "replace").splitlines()
    with open(src, encoding="utf-8", errors="replace") as f:
        return f.read().splitlines()


def hosts(lines):
    for line in lines:
        line = line.split("#", 1)[0].strip()
        if not line or line.startswith("!"):
            continue
        words = line.split()
        name = words[0]
        if not usable(name) and len(words) > 1:
            name = words[1]
        name = name.lower().rstrip(".")
        if usable(name):
            yield name


def parent_listed(name, names):
    labels = name.split(".")
    for i in range(1, len(labels) - 1):
        if ".".join(labels[i:]) in names:
            return True
    return False


def main(argv):
    limit = None
    srcs = []
    i = 1
    while i < len(argv):
        if argv[i] == "--max" and i + 1 < len(argv):
            limit = int(argv[i + 1])
            i += 2
        else:
            srcs.append(argv[i])
            i += 1
    if not srcs:
        sys.stderr.write(__doc__)
        return 2
    names = set()
    for src in srcs:
        names.update(hosts(read(src)))
    kept = sorted(n for n in names if not parent_listed(n, names))
    if limit is not None and len(kept) > limit:
        kept = sorted(sorted(kept, key=len)[:limit])
    sys.stdout.write("# made by tools/mkblock.py from %s\n" % ", ".join(srcs))
    for n in kept:
        sys.stdout.write(n + "\n")
    sys.stderr.write("%d names in, %d out\n" % (len(names), len(kept)))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
