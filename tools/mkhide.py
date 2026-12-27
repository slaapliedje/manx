#!/usr/bin/env python3
"""mkhide.py - a ~/.manx/hide list from published element-hiding lists.

    tools/mkhide.py [--max N] FILE-OR-URL ... > ~/.manx/hide

Keeps the element-hiding rules (##selector, domains##selector, the
#@# exceptions) whose selectors manx's CSS engine can match: tags, ids,
classes, [attr], [attr="v"], [attr~="v"], descendant, child and sibling
combinators. Dropped: :pseudo-classes, ^= *= $= |= attribute tests,
and the procedural ones (:has, :style, +js). Network rules (||host^)
are for ~/.manx/block, via tools/mkblock.py. --max N keeps the first N.

Sources: EasyList Cookie (the consent banners) and EasyList's general
element hiding, for example
    https://secure.fanboy.co.nz/fanboy-cookiemonster.txt
    https://easylist.to/easylist/easylist.txt
(their licences, GPL-3 and CC BY-SA 3.0, cover the list you make; manx
ships none of it.)
"""
import re
import sys
import urllib.request

BAD = re.compile(r':|\^=|\*=|\$=|\|=|\\|/|\{|\}')


def read(src):
    if src.startswith("http://") or src.startswith("https://"):
        with urllib.request.urlopen(src, timeout=60) as r:
            return r.read().decode("utf-8", "replace").splitlines()
    with open(src, encoding="utf-8", errors="replace") as f:
        return f.read().splitlines()


def rules(lines):
    for line in lines:
        line = line.strip()
        if not line or line[0] == "!" or line.lower().startswith("[adblock"):
            continue
        m = re.match(r'^([a-z0-9.,~-]*)(##|#@#)(.+)$', line, re.I)
        if not m:
            continue
        domains, kind, sel = m.groups()
        sel = sel.strip()
        if not sel or BAD.search(sel) or len(sel) > 200 or sel[0] == '+':
            continue
        if domains and "*" in domains:
            continue
        yield "%s%s%s" % (domains, kind, sel)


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
    seen = set()
    out = []
    for src in srcs:
        for r in rules(read(src)):
            if r not in seen:
                seen.add(r)
                out.append(r)
    if limit is not None:
        out = out[:limit]
    sys.stdout.write("! made by tools/mkhide.py from %s\n" % ", ".join(srcs))
    for r in out:
        sys.stdout.write(r + "\n")
    sys.stderr.write("%d rules out\n" % len(out))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
