# The gaps plan: feature work first, the Macs after

The user, 2026-12-28: write the gaps of §11 (docs/frontends-plan.md) out
as a plan to work through, feature lists first; the native Mac version
comes later, since once the library split exists a front end is a
rebuild, and iterating by building on the Mac is unpleasant; the Mac
work should reach from 68k Macs to Apple Silicon, because the older
Macs have no modern browser either.

How to use this file: items are grouped in rounds so that a release can
be cut after any of them. Each item says what, where in the tree, which
targets, how big (S: a day, M: days, L: a week or more), and when it is
done. The box is ticked when the work is on main with its test and its
README line. Facts checked are dated; the rest is judgement.

Rules that hold: an item names its targets (retro: sysv4, no64, irix;
fast: host, win32, tosx86; MANX_BIG marks the fast ones in the
Makefile). The 68030's 4 MB budget is untouched by fast-only items. A
new third_party library is named here before it is added. Blocking and
hiding stay on by default. Every item gets a test under tests/.

## Round 1: sheets and selectors (all targets)

Checked 2026-12-28 with a throwaway test on main: rules inside
`@layer {}` blocks apply, also nested in `@media`; `@layer name;` is
harmless; `@container {}` and `@scope {}` blocks are dropped whole;
`@font-face` and `@keyframes` are skipped without harm to what follows.

- [x] **1.1 @container.** style/css.c: parse it like `@media`. First
  version evaluates the size query against the viewport, as if the
  container were the page: right for page-level containers, wrong for
  narrow sidebars, and better than dropping the rules. A later version
  evaluates against the nearest `container-type` ancestor's width at
  layout time. S for the first. Done when test_css has checks for both
  branches and a container-query demo page renders.
- [x] **1.2 @scope.** Rewrite `@scope (root) { sel {...} }` as
  `root sel {...}` on the way in (the upper limit ignored). S.
- [x] **1.3 @layer precedence.** Verify that unlayered rules beat
  layered ones and that layers rank by first appearance; if not, give a
  rule a layer index that sorts before position. S.
  (Done 2026-12-28, all three in one commit: layers rank by first
  mention, nested and dotted names agree, unlayered wins, reversed
  for !important; 24 checks in test_css.)
- [x] **1.4 Structural pseudo-classes.** `:first-child`, `:last-child`,
  `:only-child`, `:nth-child(an+b)`, `:nth-of-type`, `:nth-last-child`
  in style/css.c's compiler; the tree has sibling order. S. `:has()` is
  not planned until a wanted site needs it (it walks subtrees per
  match). (Done 2026-12-28: the six -child/-of-type ones and the four
  nth- forms with an+b; 18 checks.)
- [x] **1.5 :checked and :hover.** `:checked` from the field state the
  forms layer holds, with a relayout when a box is toggled: the hidden
  checkbox hamburger menu then opens and closes. `:hover` is real on the
  front ends with a pointer (xmanx, Windows, GEM): the element under the
  pointer, matched on motion, relayout only when the match changes; it
  never matches in the terminal. M. Done when a CSS-only menu test page
  opens by keyboard and by mouse.
- [x] **1.6 text-overflow: ellipsis.** layout/layout.c, with `overflow:
  hidden` and `white-space: nowrap`. S.
- [x] **1.7 Frames as links.** `<iframe>` becomes a box with its `src`
  as a link labelled with the host and path, so an embedded player or
  comment system can at least be followed. html/tags.c, layout. S.
- [x] **1.8 Media as links.** `<video>` and `<audio>` show their
  sources as links, so the file can be saved or handed to a player. S.
- [x] **1.9 @font-face on the TrueType front ends** (TOS/x86, Windows;
  X11 after round 5). Parse the rule (family, src with format), fetch
  TTF, OTF and WOFF (WOFF is zlib, net/inflate.c has it), register the
  face with the front end, fall back to the local family. Icon fonts
  (Font Awesome, Material Icons) are the point. WOFF2 needs Brotli,
  which is also `Accept-Encoding: br`; a Brotli decoder is the one
  third_party candidate of this plan, decided when 1.9 is reached. M.
  Done 2026-12-28: WOFF2 is left out (its Brotli would be the only
  third-party code the engine brings in); a page's WOFF2-only face falls
  back to the local family, which the common icon fonts never are, since
  they ship a TTF or WOFF source too.

## Round 2: scripts (fast targets)

- [x] **2.1 The script size cap.** src/pagejs.c: `javascript_max_kb`
  is 1024 and a page's scripts together may be ten times that. Modern
  bundles are 1-5 MB. Default to 8192 on the fast targets (the setting
  still lowers it), keep the page total at ten times. S. Done when a
  known 2-3 MB bundle loads and runs.
  Done 2026-12-28: mermaid 11's 3.5 MB bundle loads and runs on the
  host build (its inline successor ran 202 ms after navigation).
- [x] **2.2 The DOM measured on a dozen sites.** (first cycle 2026-12-28:
  docs/js-sites.md) §9's item (2). A table
  in docs/js-sites.md: site, loads, renders, works, what fails. The
  dozen: Hacker News (vote and comment), old and new Reddit, Stack
  Overflow, Wikipedia (its menus), GitHub (known good), MDN, DuckDuckGo
  full (known good), a Mastodon instance, Bluesky, a Discourse forum,
  YouTube (Polymer, shadow DOM), a Tailwind v4 site, a Lit or Shoelace
  demo. Each failure becomes a fix or a named gap. Ongoing; M per
  cycle.
- [x] **2.3 A real shadow DOM.** (2026-12-28: a shadow root is a
  `TAG_SHADOW` child of its host, doc.h's flat tree gives the layout
  what shows; a sheet in one is scoped to it, with `:host` and
  `::slotted()`; dom.js's `ShadowRoot`, `<slot>`, retargeted events,
  `slotchange`; declared `<template shadowrootmode>` too.
  docs/js-sites.md's second pass.) Separate subtrees per shadow root,
  slots, scoped styles, composed events. L. After 2.2 shows which sites
  need it (YouTube will).
- [x] **2.4 Frames as documents.** (2026-12-28: an `<iframe>` the layout
  shows has its document fetched after the sheets and grafted as a
  shadow root under it, html/frame.h and src/pageframe.c: laid out in
  its box, as wide as it says and as high as its content; its sheets
  scoped to it and the page's kept out; its links, pictures and forms
  made absolute; its title not the page's; `srcdoc` too; plain text
  and pictures as documents; another site's fetched without cookies;
  the block list and `display: none` respected; frames in frames two
  deep, three on the fast targets; `frames = off` for the links as
  before. Framesets were already composed into one page, html/frames.c.
  Not done: a frame's scripts don't run. That needs a realm per frame,
  a second QuickJS context with its own `document`, `window.parent`
  and `postMessage`, and nothing measured wants it yet.) An `<iframe>`
  loads as a nested document with its own origin, scripts and sheets,
  laid out in its box. L. After 2.2.
- [x] **2.5 WebSocket.** net/: the upgrade on a pooled connection,
  frames, masking, ping; js/: the class and its events. M. When a wanted
  site needs it (chat, live feeds). (Done 2026-12-28: net/ws.c does the
  handshake on a conn.h connection, so `wss:` has the page's TLS and
  validation; frames go out masked, pings are answered, the close is
  exchanged, and nothing waits for the server but the handshake: the
  browser looks at open sockets between keys, every 100 ms. The class
  in dom.js has the events, `binaryType`, subprotocols and the close
  codes; a `ws:` socket from an `https:` page, and a blocked host, are
  refused. Cookies go as for a request to the host, first-party by
  default. No extensions, so nothing is compressed; eight sockets a
  page, a message 1 MB at most (128 KB on the small builds). Checked on
  a local echo server and on echo.websocket.org over TLS.)
- [ ] **2.6 Workers.** A second QuickJS runtime; a thread on Windows
  and the host, cooperative on TOS/x86. M. Later. (Measured 2026-12-28:
  none of the fifteen sites of js-sites.md asked for one; a `new Worker`
  would have been a ReferenceError in the logs, and there is none. So
  `Worker` stays undefined, which is what sites test for, and this waits
  for a site that needs it.)
- WebAssembly is not planned. If it ever is, wasm3 (MIT) is the only
  route small enough to name.

## Round 3: text and content (all targets unless said)

- [x] **3.1 The 8-bit character sets.** ISO-8859-2 to 16, KOI8-R and
  KOI8-U, windows-1250 to 1258, Mac Roman: 128-entry tables beside the
  windows-1252 one in text/utf8.c, chosen by the header, the meta tag
  or the `charset` setting. S. Done when each table round-trips in a
  test. (Done 2026-12-28: all 28 single-byte sets of the WHATWG Encoding
  Standard and its labels, generated into text/cstab.c by
  tools/mkcstab.py from Python's codecs with the Standard's differences
  put in; a new `default_charset` setting for the page that says
  nothing, since the terminal's `charset` is another thing; forms go
  back in the page's set with `&#N;` for what it lacks; the Latin-1
  screens get Cyrillic, Greek, Vietnamese and Latin Extended-B
  transliterated. tests/test_charset.c reads every table back.)
- [ ] **3.2 CJK.** Shift_JIS, EUC-JP, EUC-KR, GBK, Big5: tables of
  hundreds of KB, fast targets only, plus a CJK font per TrueType front
  end. M. Later.
- [ ] **3.3 Bidi.** UAX #9 reordering per line in layout and Arabic
  joining forms. L. When wanted.
- [ ] **3.4 The document cap.** doc.h's 16-bit node ids (65,535 nodes)
  and the 1.2 MB pools are the limits; measure how often real pages hit
  them, then consider 32-bit ids under MANX_BIG. L. Later. (Measured
  2026-12-28 with uparse, one load each: of twelve pages, nine fit with
  room (YouTube 29 KB, Reddit 71 KB, Hacker News 88 KB, lichess 60 KB,
  MDN 192 KB, Ars Technica 192 KB, GitHub 368 KB, BBC News 368 KB,
  opennet.ru 160 KB; none over 3,600 nodes); three hit the cap. With the
  cap lifted: Wikipedia's World War II article is whole at 3,072 KB and
  29,863 nodes; its List of Unicode characters and the single-page HTML
  Standard run out of node ids at 65,535, at 3.8 and 3.5 MB. So the pool
  was the limit for long articles and the ids only for the longest
  pages. Done the same day: the big builds' default cap is 4 MB, which
  holds the long articles; the 32-bit ids stay later, for the two pages
  in twelve that need them.)

## Round 4: the chrome and the network

- [x] **4.1 The proxy setting** (§10 (4)). `proxy = host:port`: an HTTP
  proxy, CONNECT for https, at net/fetch.c's seam; the Pi gateway in
  front of the TT and the IRIX box. S/M. Done: `proxy = host:port` (or
  `http_proxy` in the environment; `off` ignores it) and `no_proxy`, in
  net/conn.c: plain http goes through it as a forward proxy (the request
  names the whole URL), https, WebSockets and gopher as CONNECT tunnels,
  the TLS handshake and validation the browser's own inside the tunnel;
  the proxy resolves the names, so the machine needs no DNS. ufetch -x.
  tests/test_proxy.c (the setting) and tests/test_proxy.py (a proxy of
  its own: forward, tunnel to s_server, a tunnel refused, no proxy
  there).
- [x] **4.2 Tracking parameters stripped** (§10 (3)): `utm_*`, `fbclid`,
  `gclid`, `mc_cid`, `mc_eid`, `igshid` on navigation and copy. S. Done:
  those and gclsrc, dclid, gbraid, wbraid, msclkid, igsh, mibextid,
  yclid, twclid, ttclid, _hsenc, _hsmi, mkt_tok, _openstat, oly_*,
  vero_*, wickedid, srsltid, _ga, _gl, rb_clickid, s_cid (net/url.c)
  taken out of every URL visited (the command line's too), redirected
  to and copied; `strip = off`. tests/test_url.c.
- [x] **4.3 Tabs, or windows.** The page state in src/manx.c is global;
  more than one page means the browser as a library with a session
  object, which is Step 1 of docs/frontends-plan.md §3. Do Step 1 here:
  it is also what every new front end, the Macs included, builds on. L.
  Done when xmanx opens a link in a second window with its own history.
  Done as tabs that sleep, in manx and xmanx alike: a tab is a history
  of its own; only the tab shown holds a page, and a tab switched to
  gets its back as going back does (from the cache when it is there),
  so a small machine pays for one page at a time. t, x, { }, T, the
  title row names the tabs; xmanx: ^T, ^W, ^Tab, ^PgUp/^PgDn, Alt-1..9,
  Ctrl and a click, clicks on the title row. Step 1 is *not* done: it
  was not what tabs needed. The page's helpers (pictures, sheets, fonts,
  frames, scripts) are singletons bound to the one page shown, so a
  library with a session object would still leave the other tabs
  asleep; live tabs want those made per page as well. The split belongs
  with the Mac front ends (§Macs), the first work that needs it.
- [x] **4.4 The reader route** (§9): `reader = URL` and a key that sends
  the page through FrogFind or the gateway's service. S. Done: `reader = URL` (FrogFind's `http://frogfind.com/read.php?a=`,
  or the gateway's; `%s` marks the place, else the page's URL goes on the
  end, percent-encoded); R, and "Reader view" in the menu, go there.
- [x] **4.5 Session restore.** The pages open at exit, reopened. S,
  after 4.3. Done: `restore = on` keeps the tabs' pages in
  ~/.manx/session as they change, and a run started without a URL opens
  them again, the one that was shown loaded and the others asleep.
- [x] **4.6 The certificate chain on a key.** Issuer, subject, dates,
  which root signed; the trust decision on a retro machine deserves a
  look. S. Done: tls/certinfo.c puts the chain in words (X.500 names, dates
  from BearSSL's day counts, the key) after each validation; the fetch
  result carries it; C, "The certificate" in the menu, and
  about:certificate show the server's and the intermediates, the root
  that vouched, a resumed session or a remembered leaf; ufetch -v prints
  it. tests/test_certinfo.c, and test_proxy.py checks a whole one.
- [x] **4.7 Print.** The laid-out page as text to a file or `lpr`. S,
  low. Done: p (and "Print" in the menu) sends the page's text, as laid
  out, to `print = COMMAND` (lpr) through a temporary file; with none, or
  on Windows and TOS/x86, into NAME.txt in Downloads.
- A password manager is not planned.

## Round 5: text on X11

- [x] **5.1 Xft.** frontend/x11/xscreen.c: TrueType through Xft and
  fontconfig, anti-aliased, with fallback fonts for Unicode; the core
  fonts stay for servers without the RENDER extension (IRIX gets
  FreeType from nekoware). M. With the Motif chrome of §7.
  *Done 2026-12-29, without the Motif chrome (that is a front end of
  its own in the frontends plan, not a text change): `frontend/x11/xtext.c`
  behind `MANX_XFT`, which the host build sets where pkg-config finds
  xft (`XFT=0` leaves it out); a font is a `struct pfont` of either
  kind. With Xft the screen is UTF-8: the cells hold code points (CJK
  two cells wide), typed text comes through Xlib's input method, the
  selection goes out as UTF8_STRING or as Latin-1 STRING, and a paste
  asks for UTF-8 first. Each font's fallbacks are fontconfig's sorted
  list for its look, opened as a glyph needs one (up to eight), so a
  page in Greek, Cyrillic, CJK or with symbols shows in whatever fonts
  the machine has; colour emoji fonts are passed over (one bitmap
  size). The cells' font is `monospace:pixelsize=13`, or the `font`
  setting as a fontconfig pattern. `xft = off` keeps the core fonts.
  Not done: IRIX (the sysroot has no Xft, fontconfig or FreeType, and
  Xsgi has no RENDER: nekoware's Xft would draw through the core
  protocol, slowly); the URL field still places its caret by bytes, so
  a non-ASCII URL being typed shows its cursor off by a cell per
  multibyte character.*
- [x] **5.2 @font-face on X11** once 5.1 is in. S. *Done 2026-12-29:
  a font file goes to a temporary file (`$TMPDIR`, else /tmp), opened
  through a fontconfig FC_FILE pattern at each size; the nearest style
  the family has, emboldened (FC_EMBOLDEN) or slanted (FC_MATRIX) to
  order; a file that arrives after its family was first drawn replaces
  the synthesized one. The files go with the page.*

## The Macs (after the rounds, on the library of 4.3)

Facts: no Mac cross-compiler is installed here today (checked
2026-12-28). The user's MacBook Pro 5,2 (2009, Core 2 Duo) runs TOS/x86
now and takes OS X up to 10.11. Older Macs are unspecified: the plan
covers the families.

What each family needs:

- **68k, System 7 to Mac OS 8.1** (68030, 68040): Retro68 (GCC for
  m68k-apple-macos, built on Linux) with its Toolbox interfaces; a
  Toolbox front end (QuickDraw, Window, Menu and Event Managers, a
  cooperative WaitNextEvent loop, which the screen.h design already
  fits); MacTCP or Open Transport behind os/sock.h; TLS as on the TT
  (BearSSL with crypt68k, manxtrust's roots); 8 MB and up. The retro
  build: no scripts, no SVG. Tested in Mini vMac or Basilisk II before
  hardware, so no Mac in the loop.
- **PowerPC, Mac OS 7.5 to 9.2**: the same front end and os layer,
  compiled by Retro68's powerpc-apple-macos; Open Transport. A G3 or G4
  could run scripts (QuickJS-ng on big-endian 32-bit is §9's unchecked
  point, and it applies here). Tested in SheepShaver.
- **Mac OS X 10.4 to 10.5, PowerPC**: a Unix; os/unix as is; xmanx runs
  under Apple's X11 today, which is the stopgap for every OS X. The
  Cocoa front end below, in Objective-C against the 10.4 API. The one
  family without a Linux cross-compiler (current LLVM no longer targets
  Darwin on PowerPC; a GCC darwin-ppc cross is possible but fiddly), so
  it builds on the machine or in a QEMU PowerPC guest, and comes last.
- **Mac OS X 10.6 to 10.14, Intel** (the MacBook Pro 5,2 up to 10.11):
  osxcross on Linux with the SDK from the user's own Xcode; x86_64 (and
  i386 up to 10.14). The Cocoa front end, same source.
- **macOS 10.15 to 15, Intel and Apple Silicon**: osxcross with a
  current SDK; a universal binary by lipo; unsigned apps open by
  right-click or `xattr -d`, signing and notarization need the user's
  Apple ID. The Cocoa front end, same source.

Design: two front ends. `frontend/cocoa/` (Objective-C, AppKit:
NSWindow, an NSView drawing the pane with NSAttributedString and
NSImage, NSMenu, NSTimer; availability checks for Retina scale and dark
mode) covers 10.4 PowerPC to Apple Silicon from one source.
`frontend/mac/` (Toolbox) covers 68k and PowerPC classic. Both are
primitives and chrome over the library and the shared painters of §2.
Build targets: `TARGET=cocoa MACSDK=...`, `TARGET=mac68k`,
`TARGET=macppc`.

Order, given the user's constraints: (1) the Cocoa front end,
cross-built with osxcross for x86_64 and arm64, tried on the MacBook Pro
5,2 under 10.11 and on the modern Mac at milestones only; (2) the 68k
classic build with Retro68, iterated entirely in an emulator on Linux;
(3) PowerPC classic, the same way; (4) OS X PowerPC, built in QEMU or on
the machine. Before any of them: 4.3's library split (done 2026-12-30:
`browser/`, frontends plan Step 1), and the install of osxcross and
Retro68 here.
