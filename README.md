# Manx

A web browser for 68030 System V Unix: **Atari System V** on the TT030 and
**Amiga UNIX** (AMIX). In a terminal (`manx`) or an X11 window with
pictures (`xmanx`). It does HTTPS itself, and decodes its images, on the
68030, in a few megabytes. It also runs on **IRIX 6.5**, SGI's System V,
on its MIPS workstations, and `xmanx` runs on **Windows** 10 and 11.

Named after Lynx's tailless cousin, and after Manx Software Systems, whose
Aztec C built a good share of the Amiga's and the Atari ST's software.

![xmanx on the Atari TT030's own 24-bit display, showing Wikipedia's article about the TT030](docs/screenshots/11-xmanx-on-the-tt030.png)

![xmanx on the TT030 reading AtariAge's Atari ST/TT/Falcon forum, through the forum's RSS feed](docs/screenshots/12-atariage-on-the-tt030.png)

![Hacker News in Manx on the TT030](docs/screenshots/03-hackernews.png)

![A Wikipedia article](docs/screenshots/05-wikipedia-article.png)

![Manx in colour in XFree86's xterm on the TT's own display](docs/screenshots/10-manx-in-colour-xterm.png)

(Captured from the real TT030: its X display, on an ATW800/2 card at
1024x768 in 24-bit colour, and over telnet. More in
[docs/screenshots](docs/screenshots).)

## What it does

- HTTP/1.1 and HTTPS: TLS 1.3 and 1.2 with [BearSSL](https://bearssl.org)'s
  cryptography, ChaCha20-Poly1305 and X25519 first. Keep-alive and session resumption.
  Certificate checks and X25519 in 68030 assembly
  ([crypt68k](https://github.com/slaapliedje/crypt68k)), shared with an
  ATW800/2 card's T425 transputer when there is one. What the T425 worked
  on is zeroed afterwards: a reset doesn't clear its memory, and anyone who
  can open its link can read it back. `t425wipe` zeroes all of it, and
  Atari System V's boot runs it (`/etc/rc2.d/S04t425wipe`, installed with
  the rest), for what a Helios session left.
  Its own DNS resolver, because a static SVR4 program can't use the system's.
  It asks again after a second when no answer comes, and keeps answers for
  their time to live (at least 10 minutes) in `~/.manx/dns` for the next run.
- gzip/deflate content, decoded as it arrives. Pages come 4-6x smaller,
  which matters at the TT's 35 KB/s.
- HTML parsed as it streams, into a compact document (16-byte nodes, a
  1.2 MB cap). Lists, `<pre>`, tables as grids, spans and tables in
  tables included; tables framing a page (a column of links beside the
  news) side by side from 96 columns wide (xmanx: a wide window, or
  `Z`), one after another when narrower. Form fields, anchors. UTF-8
  pages, and every single-byte character set of the web (windows-1250 to
  1258, ISO-8859-2 to 16, KOI8-R and KOI8-U, Mac Roman and Cyrillic, DOS
  Cyrillic, Thai), by the header, the meta tag or the `default_charset`
  setting; forms go back in the page's set. Not the East Asian sets, and
  no right-to-left text. A screen with Latin-1 fonts (a terminal, X11's
  bitmap fonts) gets Cyrillic, Greek and Vietnamese transliterated;
  `xmanx` with Xft (below) shows them.
- What style sheets hide (`display:none`, `visibility:hidden`,
  `list-style:none`), and how they want text to look: colours (names,
  `#hex`, `rgb()`, `hsl()`, `var()` from `:root`), bold, italics,
  underline, centred and right-aligned text. From `<style>`, linked
  sheets and `style=""`, with `@media` widths, `@container` (met by the
  page's width), `@scope`, `@layer` and the cascade; never page
  layout. `xmanx` shows the colours (darkened if too pale to read on
  white); a terminal shows the clear ones in its own eight and keeps its
  own colour for greys, so text reads on any background.
- Forms (GET and POST, every field type, `$EDITOR` for text areas), a
  cookie jar, a disk cache (Back without the network), bookmarks, gopher,
  `file:` (a directory as a list of its files).
- The known advertising and tracking hosts are never asked for
  (`~/.manx/block` adds more), cookie-consent bars and ad boxes are not
  shown (`~/.manx/hide`, EasyList's syntax), and only the page's own
  site gets and sets cookies with its pictures and sheets. `Sec-GPC: 1`
  goes with every request.
- Pages that send you on (a `Refresh` header, `<meta
  http-equiv=refresh>`) after the wait they ask for; `z` or Esc stays.
  That passes [Anubis](https://anubis.techaro.lol)'s check for browsers
  without JavaScript, in front of forums such as the English Amiga Board.
  A page that only refreshes itself (news pages, every few minutes) is
  left alone: on a 68030 each load costs seconds and your place.
- RSS and Atom feeds as pages: each item's title as a link, its date,
  author, picture, text and enclosures. `F` goes to the page's feed, or,
  where a site's pages are walled off (Cloudflare) or need JavaScript, to
  where it keeps one that isn't: a Stack Exchange question with its
  answers, a subreddit or thread, an Invision forum's newest topics
  (AtariAge), Medium; Mastodon, Bluesky, YouTube channels and GitHub name
  theirs. Such a page says so: "F: its feed".
- Any terminal: its own screen layer on terminfo, not SVR4 curses, which
  can't do UTF-8. UTF-8, Latin-1 or plain ASCII (it asks the terminal which);
  colour where the terminal has it.
- Lynx's keys: Up/Down between links, Right follows, Left goes back.
- `xmanx`: the page in proportional fonts in an X11 window with OPEN LOOK
  controls. GIF, PNG, JPEG (baseline and progressive) and WebP (lossy,
  lossless, with alpha; of an animation the first frame) decoded on the
  68030, scaled and dithered to the display (24-bit, 8-bit colour cube,
  black and white). On the ATW800 card, scrolling moves
  the window's pixels with the card's 2D engine. CSS boxes are drawn:
  margins, borders, backgrounds (colours, and pictures repeated or placed,
  `<body background=>` too), floats, positioned elements, `::before` and
  `::after`, selectors by place among siblings (`:first-child`,
  `:nth-child()` and their kin), `:checked`, and with a pointer `:hover`
  for what it shows or hides (xmanx, Windows, TOS/x86); `text-overflow:
  ellipsis` on a line kept to one with its overflow hidden. Flex containers lay their items out in rows (wrapping,
  growing and shrinking, justified and aligned as the sheet says) or
  columns; grids put theirs in the cells of their template (lengths,
  `fr` shares, `auto`, `repeat()`, `auto-fill`, `minmax()`, named areas,
  spans). A container too narrow for its items' narrowest side by side
  wraps them, or lays them out one below the other.

- JavaScript, in the Windows and TOS/x86 programs, off unless
  `javascript = on` is in the settings: [QuickJS-ng](https://github.com/quickjs-ng/quickjs)
  runs a page's scripts and modules, which see and change the page, answer
  clicks and forms, fetch more, keep a WebSocket open (`ws:` and `wss:`,
  looked at between keys), and draw (`<canvas>`, 2D). Custom elements
  with shadow roots, declared in the HTML or made by a script, show as
  meant: their own styles, their slots, their events. GitHub's file and
  issue lists, DuckDuckGo's full page, Mastodon's and Reddit's fronts and
  component libraries' pages work; many other sites don't yet.
  The same programs show SVG pictures (drawn by
  [NanoSVG](https://github.com/memononen/nanosvg)), and draw the fonts a
  page brings (`@font-face`: TrueType, OpenType and WOFF, not WOFF2), which
  icon fonts need.

- Frames. A page of frames (`<frameset>`) is shown as one page, its frames
  side by side or one below the other, their links aimed at their own
  frames. An `<iframe>` has its document fetched after the page's style
  sheets (unless they hide it, or its host is on the block list) and
  shown in its box: as wide as it says, as high as what's in it, with
  its own style sheets and none of the page's; links, pictures and forms
  in it are the page's from then on. An `<iframe>` on another site is
  fetched without cookies, as a picture would be. Its scripts are not
  run. `frames = off` leaves the sources as links instead.

What it doesn't do: some of CSS layout (CSS tables of more than one row,
overflow other than hidden, background sizes and gradients), sound and
video (their files are offered as links); and on the 68030 and IRIX,
JavaScript and SVG pictures.

## On the TT030 (68030, 32 MHz)

| | |
|---|---|
| Hacker News fetched over a new TLS session (handshake and certificate check included) | 10 s |
| Wikipedia article fetched (131 KB, 26 KB gzipped), new TLS session | 13 s |
| Hacker News, resumed session: first screen / whole page | 6.5 s / 13.6 s |
| Back to a page in the cache | 1.2 s |
| The browser binary (static, with TLS): manx / xmanx | 400 KB / 530 KB |

Checking a certificate chain takes the 68030 5-10 s, and many servers
give up on an idle client well before that. So a request with nothing
private in it (no cookies, no form data) is sent right after the handshake,
and the chain is checked before any of the answer is used. A request with
cookies or form data always waits for the check. `early_requests = off` in
the settings makes every request wait.

## Building

Everything also builds and runs on Linux, for development and tests:

```sh
make                 # build/host/manx, xmanx, manxtrust, ufetch, uparse, benchmarks
make test            # unit tests, TLS known-answer tests
make fuzz            # the HTML engine and layout under ASan/UBSan
make check           # before a push: the tests, then both fuzzers (~40 s)
```

For the 68030: one static AMIX program, which also runs on Atari System V
through the `amx` module of [atari-sysv-sp1](https://github.com/slaapliedje/atari-sysv-sp1):

```sh
make TARGET=sysv4    # build/sysv4/manx, xmanx, manxtrust
```

`X11=0` leaves `xmanx` out (it needs Xlib: AMIX's static X11R5 `libX11.a`
for the 68030, `libX11` on Linux).

This needs:
- a modern m68k GCC (the mint cross compiler, `m68k-atari-mint-gcc` 15);
- the SVR4 assembler and linker of gcc-cross-amix (`~/opt/asv-cross`);
- an AMIX sysroot, which sp1's `amix/mksysroot.sh` makes from Commodore's
  AMIX 2.1 packages (not included here).

`toolchain/sysv4-cc` explains how the three fit together.

For IRIX 6.5, on the SGI itself, with the gcc 9 and GNU make of
[SGUG RSE](https://github.com/sgidevnet/sgug-rse) (which needs IRIX
6.5.30):

```sh
gmake TARGET=irix    # build/irix/manx, xmanx, manxtrust, ufetch
```

That takes about 25 minutes on a 195 MHz R10000. TLS uses BearSSL's own
portable code in place of crypt68k. `xmanx` needs only IRIX's own `libX11`
and `libc`; `manx` also needs SGUG's `libtinfo` and `libgcc_s`, found
through `LD_LIBRARYN32_PATH` with `/usr/sgug/lib32` in it.

`xmanx` also builds with Helios 1.31's C compiler and runs on the
ATW800/2's T425 itself, under Helios's X server, HTTPS included. Helios C
has no 64-bit integers, so BearSSL is built with `BR_NO_U64`
(`third_party/patches/bearssl-helios.patch`); `make TARGET=no64
test-no64` tests that build on the host. `tools/helios/bundle.py DIR`
lays the sources out in 8.3 names with a `build.csh`; copy DIR to
`/helios/local/src/manx` and `source build.csh` there (about an hour in
Hatari). It builds and installs `xmanx` in `/helios/bin/x11`, beside
Helios's other X clients, and `manx` (the text browser, for Helios's
console or a telnet login), `ufetch`, `manxtrus` and `test_sig` in
`/helios/bin` (Helios's shell runs nothing named longer than 8 letters:
those two are manxtrust and test_sigkat). `test_sig` checks the hashes
and signature arithmetic on the T425. Helios reaches the network
through its own TCP/IP; on the TT, through a DaynaPORT.

For Windows 10 and 11 (x86-64), cross-built from Linux with mingw-w64
(`mingw-w64-gcc` on Arch, `gcc-mingw-w64-x86-64` on Debian):

```sh
make TARGET=win32    # build/win32/xmanx.exe, ufetch.exe
```

`xmanx.exe` is the same browser in a window of Windows' own
(`frontend/win32/wscreen.c`: Win32 and GDI, no toolkit): the page in
Segoe UI and Consolas, the window's scrollbar, Windows' buttons, its
clipboard (Ctrl+V pastes into the address field, Ctrl+C copies what a
double click selected there), per-monitor DPI, and Windows' own root
certificates in place of a PEM bundle. The network is Winsock behind
`os/sock.h`, the random seed is Windows' own. The text browser `manx`
and `manxmail` need a terminal and aren't built for Windows yet.

For TOS/x86, Atari's TOS on a PC, with its
[SDK](https://github.com/slaapliedje/tosx86-sdk):

```sh
make TARGET=tosx86   # build/tosx86/xmanx.app, ufetch
```

`xmanx.app` is the browser in a GEM window (`frontend/gem/gscreen.c`), with
TrueType fonts from a `FONTS` folder beside it. (TOS/x86 itself isn't
public yet.)

## Running

Copy `manx`, `xmanx`, `manxmail`, `xmanxmail`, `manxtrust` and `ufetch` to the
machine with `tools/install.sh`, and run `sh install.sh` there as root:
`manx`, `manxmail`, `manxtrust` and `ufetch` go to `/usr/bin`, `xmanx` and
`xmanxmail` to `/usr/x11r6/bin`
on Atari System V (`/usr/X/bin` on AMIX). From the build machine,
`tools/tt/ttinstall` does all that for the TT. Then run `manx` (or
`manx https://news.ycombinator.com/`). The first https page asks to set
HTTPS up, once per user: the certificate store, built from the `cafile`
setting or from a bundle where the system keeps one
(`/usr/local/share/manx/cacert.pem` on sp1's card image,
`/etc/ssl/certs/ca-certificates.crt` and the like elsewhere), and on SVR4,
which has no `/dev/random`, a random seed from the timing of keys you
type. `manxtrust` does the same by hand:

```sh
manxtrust roots cacert.pem   # trusted roots, from any PEM bundle (e.g. curl's cacert.pem)
manxtrust seed               # SVR4 has no /dev/random: type for a while to seed
```

On IRIX, put the programs anywhere on `PATH` (`/usr/local/bin`, or
`~/bin`). SGUG's bundle is found for the roots
(`/usr/sgug/etc/pki/tls/certs/ca-bundle.crt`), and there is no need to
seed: IRIX has `/dev/urandom`.

On Windows, unpack `manx-VERSION-windows-x86_64.zip` from the release
anywhere and run `xmanx.exe`. Its settings, cookies, cache and
certificate store live in `%APPDATA%\Manx` (so `~/.manx/config` below is
`%APPDATA%\Manx\config` there). The first HTTPS page builds the
certificate store from Windows' own root certificates, without asking,
and no seeding is needed. Windows has only some of them at hand; when a
site's isn't there, Manx asks Windows, which fetches it if it trusts it. The program isn't signed, so SmartScreen stops
it once: "More info", then "Run anyway". From a console (cmd or
PowerShell) `xmanx.exe --version` and `xmanx.exe --update` print there;
`xmanx.exe C:\path\page.html` opens a file, as does `file:///C:/path/page.html`.

`xmanx` is the same browser in an X11 window, with controls in the OPEN
LOOK manner of both systems' desktops (Back, Forward, Reload, Stop and
Home buttons, a URL field, a scrollbar with an elevator) and the mouse: a click
follows a link, the wheel scrolls, the keys are the same. The pointer
over a link shows where it goes and becomes a hand; the middle button
(or Shift and a click) opens the link in a new window, and a mouse's
back and forward buttons go back and forward. A desktop browser's keys
work beside Lynx's: F5 or Ctrl-R reloads, Ctrl-L or F6 edits the URL,
Ctrl-F finds and F3 finds again, Alt-Left and Alt-Right go back and
forward, Alt-Home goes to the home page, Ctrl-D bookmarks, Ctrl-H shows the history, Ctrl-U the source,
Ctrl-S saves the page, Ctrl-plus and Ctrl-minus change the text's size
(Ctrl-0 puts it back), Ctrl-Q quits. Ctrl-T opens a tab, Ctrl-W closes
it, Ctrl-Tab and Ctrl-Shift-Tab (or Ctrl-PgDn and Ctrl-PgUp) move among
the tabs, Alt-1 to Alt-9 pick one, and Ctrl and a click opens the link
in a new tab; with two or more tabs the title row names them, a click
there shows one and the middle button closes it. Dragging over text selects it
(under X the middle button pastes it elsewhere), Ctrl-C copies it, or
with nothing selected the link's URL or the page's, Ctrl-A selects the
whole page and Esc lets a selection go. The right button opens a menu
of what can be done with the link under it, the selection and the
page. The page is set
in TrueType through Xft and fontconfig where `xmanx` was built with them
and the server has the RENDER extension (Linux and the BSDs): anti-aliased,
in the system's sans-serif and monospace fonts, with the other installed
fonts standing in for the characters those lack (Greek, Cyrillic, CJK,
symbols), and the fonts pages bring (`@font-face`) as Windows and TOS/x86
draw them. Elsewhere, and with `xft = off`, it is set in the server's
Helvetica and Courier (the 75 dpi fonts of X11R5 and R6.3), in Latin-1,
headings bigger, italics italic.

A link to something that isn't a page (a PDF, an archive, a program)
saves it in your Downloads directory when followed, as does `d` on any
link and `s` on the page itself; a picture asked for by itself gets a
page of its own. `\` shows a page's source, `H` the pages of this tab.

Tabs, in the terminal too: `t` opens the selected link in a new tab (or
the home page), `x` closes the tab, `{` and `}` go to the one before and
after, `T` lists them. Each tab keeps its own history; only the tab shown
holds a page, the others sleep and get theirs back from the cache when
switched to, so a small machine pays for one page at a time. With
`restore = on` a run started without a URL opens the last run's tabs
again.

On Atari System V
it opens `$DISPLAY` over TCP (`:0` becomes `thishost:0`), because AMIX's
X11R5 library and ASV's X11R6.3 server have no local transport in common.

Settings go in `~/.manx/config`, one `key = value` a line, or as
`MANX_KEY` in the environment:

| key | |
|---|---|
| `home` | the home page: `~`, `xmanx`'s Home button and Alt-Home (`about:start`); in the environment it is `MANX_HOMEPAGE`, since `MANX_HOME` names the directory |
| `start` | the page a run starts on (the home page) |
| `restore` | `on`: a run started without a URL opens the last run's tabs again (off) |
| `search` | where words typed at `g` go (DuckDuckGo Lite) |
| `charset` | the terminal's: `utf-8`, `latin1`, `ascii` (otherwise the terminal is asked) |
| `default_charset` | what a page that says nothing and isn't UTF-8 is read as (`windows-1252`; `koi8-r`, `windows-1251`, `iso-8859-7`, ...) |
| `color`, `link_color` | `off` for none; the links' colour (cyan on a terminal, blue in a window) |
| `font` | `xmanx`'s font for its title and status lines: with Xft a fontconfig pattern (`DejaVu Sans Mono:pixelsize=14`; `monospace:pixelsize=13`), else a fixed-width X font (`fixed`) |
| `xft` | `off`: `xmanx` draws with the server's bitmap fonts, in Latin-1, where it was built with Xft |
| `proportional` | `off`: `xmanx` shows the page in that font too, as on a terminal |
| `geometry` | `xmanx`'s window in columns and rows, `120x40` or `120x40+0+0` (also `xmanx -geometry 120x40 URL`); `Z` makes it fill the screen, and back |
| `cookies` | `off` for none; `all` for other sites' pictures and sheets too (`on`: only the page's own site gets and sets them) |
| `block` | `off`: ask the known advertising and tracking hosts too (see below) |
| `agent` | the User-Agent sent (`Manx/VERSION (PLATFORM)`); the sites file's per-site one comes first |
| `gpc` | `off`: don't send `Sec-GPC: 1`, Global Privacy Control's do-not-sell-or-share signal |
| `strip` | `off`: keep `utm_*`, `fbclid`, `gclid` and the other tracking parameters in the URLs followed, copied and redirected to |
| `hide` | `off`: show the cookie-consent bars and advertising boxes the hide list takes out (see below) |
| `webfonts` | `off`: don't fetch the fonts pages bring (`@font-face`); Windows, TOS/x86 and `xmanx` with Xft draw them |
| `frames` | `off`: don't fetch what an `<iframe>` shows; its source as a link instead |
| `image_kb` | how much of a page's pictures `xmanx` keeps decoded in the X server at once (8192; 0 for all of them): past it, those farthest from the lines shown are dropped and decoded again when scrolled back to |
| `cache_kb` | the disk cache's size (2048, on Windows and TOS/x86 65536; 0 for none) |
| `javascript` | `on`: run pages' scripts (Windows and TOS/x86; new, so many pages, not all) |
| `javascript_max_kb` | no script larger than this (16384; a page's scripts together, ten times it) |
| `javascript_ms` | no script runs longer than this at once, in milliseconds (15000); a page that stops short on a fast machine may want more |
| `javascript_log` | a file for what scripts say and what goes wrong in them |
| `downloads` | where `d`, `s` and followed files go (`~/Downloads` where there is one, else `~/.manx/downloads`; `%USERPROFILE%\Downloads` on Windows) |
| `cafile` | a PEM bundle to build the roots from |
| `early_requests` | `off`: send nothing before the certificate is checked |
| `proxy` | an HTTP proxy, `host:port`, for every request (`CONNECT` tunnels for https, WebSockets and gopher); unset, `http_proxy` in the environment counts, and `off` ignores that |
| `no_proxy` | names and addresses reached directly, comma-separated (`localhost,127.0.0.1`; a name covers the hosts under it) |
| `reader` | a reader service `R` sends the page through, its URL going on the end (`http://frogfind.com/read.php?a=`, or the gateway's); `%s` in it marks the place instead |
| `print` | the command the page's text goes to with `p` (`lpr`); empty, or on Windows and TOS/x86, a text file in Downloads instead |
| `transputer` | `off`: certificate checks on the 68030 alone, not shared with the ATW800/2's T425 (whose program runs in the T425's own memory, above the card's that a 32-bit desktop shows) |

`?` in the browser lists the keys.

A page behind HTTP Basic authentication asks for the name and
password in the status line, then sends them with every page under
that directory for the rest of the run (and with its pictures and
style sheets). `~/.manx/sites` holds settings for particular sites, one
`HOST SETTING VALUE` a line (`.example.com` for the domain and all
under it): `agent`, the User-Agent sent there in place of Manx's own;
`cookie`, a `NAME=VALUE` put in the cookie jar for it (a session copied
from another browser, say); and `auth`, a `USER:PASSWORD` for its Basic
authentication, so that it isn't asked for:

```
.example.com  agent   Mozilla/5.0 (X11; Linux x86_64; rv:128.0) Gecko/20100101 Firefox/128.0
.example.com  cookie  session=...
intranet.example.com  auth  me:secret
```

A cookie is as good as a password, and `auth` is one: keep the file to
yourself (`chmod 600`). It won't carry another browser's pass through Cloudflare's "Just a
moment...": that is tied to the browser's TLS handshake too (tried with
AtariAge's forums), which nothing here can match. `F` often gets past
such a wall to the site's feed.

The known advertising and tracking hosts are never asked for: a few
dozen are built in, and `~/.manx/block` lists more, one host a line
(hosts-file lines, `0.0.0.0 host`, paste in as they are; a host covers
its subdomains). A picture from one shows nothing, not even its alt
text; a sheet from one is skipped; a page on one shows `about:blocked`
with a link that goes there anyway. The status line counts what a page
had refused. Without scripts the trackers get only requests, but each
host a page names costs a 68030 a TLS session of 5-10 s, so this is the
TT's biggest saving on a cluttered page. `tools/mkblock.py` makes a
list from a published one (StevenBlack's hosts, say), leaving out the
hosts whose parent is listed, so that it stays small: four bytes an
entry in memory, and at most 50,000. The page's own site is the only
one whose cookies are sent or kept with its pictures and sheets, unless
`cookies = all`.

Cookie-consent bars and advertising boxes are not shown: without
scripts a consent bar's buttons do nothing and an ad slot is an empty
box with a height. A built-in list names the common ones, and
`~/.manx/hide` adds more, a line each, in EasyList's element-hiding
syntax: `##.cookie-bar` everywhere, `example.com##.promo` on that site
and those under it (`~sub.example.com` in the list: not there),
`example.com#@#.ad` an exception that stops a rule there (`#@#.ad`
alone stops one everywhere, a built-in too); a bare selector counts as
`##`. Selectors use what the engine matches (tags, ids, classes,
`[attr]`, `[attr=v]`, `[attr~=v]`, descendants, `>`, `+`, `~`); a rule
with a pseudo-class or `^=` `*=` `$=` is dropped. `tools/mkhide.py`
makes a file from EasyList Cookie or EasyList, keeping what applies.
The rules reach the page as one more sheet, last in the cascade.

### Mail

`manxmail` reads and sends mail on a terminal (IMAP and SMTP), a program
of its own so that the browser stays small. Each message is shown through
the browser's page engine, HTML or plain text, with nothing it links to
fetched (no pictures, no style sheets: they tell the sender it was
read); a link opens in `manx`, and an attachment can be saved. Messages
are written in `$EDITOR` (when it isn't set, `vim` if there is one, else
`vi`), as plain text, a reply quoting what it answers; vim is told the
draft is mail, so lines wrap at 72 and quotes are coloured. Its settings
are in the same `~/.manx/config`:

| key | |
|---|---|
| `mail_imap` | the server to read from, `imap.gmail.com` (port 993, TLS; `host:port` for another) |
| `mail_user` | the login, `name@gmail.com` |
| `mail_from` | who messages are from, `Ann Lee <ann@gmail.com>` (`mail_user` if not set) |
| `mail_smtp` | the server to send through (`mail_imap` with `smtp.` for `imap.`; port 465, TLS) |
| `mail_sent` | a folder each sent message is copied into (none: Gmail files them itself) |
| `mail_html` | `off`: a message's plain text first, where it has both |

The password, for both, is the first line of `~/.manx/mailpass`, which
only its owner may read (`chmod 600`), or else asked for. Gmail takes an
*app password* (Google Account, Security, 2-Step Verification, App
passwords), as do Yahoo and Fastmail; Outlook and Microsoft 365 take only
OAuth2 logins now, which `manxmail` can't do. A `~/.manx/signature` goes
under each new message.

With no `mail_imap` or `mail_user` set, the first run asks for the
server, the login and a name for the From line, then the password. Once
the server has let the account in, the answers are added to
`~/.manx/config` (nothing is written before that), and the password is
kept in `~/.manx/mailpass` if you say so.

In the list, Enter reads a message, `c` changes folder and `g` gets new
mail; in a message, Space and `b` page, Tab moves between links and Enter
opens one, `n` and `p` go to the next and previous message, `s` saves an
attachment and `u` goes back to the list. In both, `m` writes a new
message, `r` replies, `a` replies to all and `f` forwards. Before it goes
a message is shown to be sent, edited again, or kept: what isn't sent
stays in `~/.manx/draft` and is offered next time.

`xmanxmail` is the same program in an X11 window, as `xmanx` is `manx`:
the same screens in the window's fixed font, with buttons for the list,
getting mail, writing, replying, forwarding and the folders, a scrollbar
and the wheel. A click chooses a message and a click on the chosen one
opens it; a click on a link opens it in `xmanx`. A message is written in
`$EDITOR` in an `xterm` of its own, the mail window staying live
meanwhile. Messages are shown in cells, not yet in the proportional fonts
`xmanx` draws pages with.

| key | |
|---|---|
| `mail_geometry` | the window, in characters, `84x30` (and `+X+Y`) |
| `mail_xterm` | the terminal the editor runs in, `xterm` (it is given `-title` and `-e`) |
| `mail_xedit` | an editor with a window of its own instead, `nedit` |

#### The mail library

`manxmail` and `xmanxmail` are a screen of cells in front of a library, so
that other front ends can be: GEM's AES, MUI, Qt, GTK. The library is C, with one header
to include, `mail/manxmail.h` (it brings `compose.h` and `mime.h`; all
three need only `<stddef.h>`, and C++ can include them), and one archive
to link, `build/TARGET/libmanxmail.a`, which has the network, TLS and
BearSSL in it. It keeps the account, the mailbox open and its list, the
message read (its envelope, its parts, the text of the one to show,
decoded to UTF-8) and builds, checks and sends a draft. It has no screen,
no keys and no page engine: the front end shows HTML with what it has
(the terminal with Manx's engine, Qt or GTK with their own).

Its calls wait for the server. Before each wait it tells the front end
what it is about to do, which is where a front end draws a status line
and can run its own events; a toolkit with threads can keep a session on
a worker thread instead (one thread at a time for all sessions, since
they share the network layer).

`tests/mailcli.c` is the smallest front end there is, with no screen: it
links the archive alone, and `make test` runs it against
`tests/mailserver.py`.

## Updating

Manx asks once a day, in the background, whether there is a newer
release (`update_check = off` in `~/.manx/config` stops it), and says
so on the status line and the start page. `about:update` shows what's
new and installs it; `manx --update` does the same from a shell, and
`manx --version` says which this is.

Each release on GitHub carries a list of its programs for each platform
with their SHA-256 sums, `manx-update.txt`, signed with the release key
(ECDSA P-256), whose public half is built into Manx (`net/update_key.h`).
The signature, not the connection, is what's trusted: Manx installs only
programs that list names, checked against their sums, so an old
certificate store or a check that comes after the request doesn't
matter. It replaces the programs beside the one running (manx, xmanx,
...), keeping each old one as `NAME.old`. A copy installed by a package
system (the IRIX inst package, mogrix's) is left to that system.

Releases are made with `tools/release.sh`, which builds each platform,
signs the list with the key kept in `~/.config/manx-release` (never on
GitHub), and makes the IRIX inst package (`tools/mkinst.sh`).

## Status

The phases of [PLAN.md](PLAN.md) are done: toolchain, network core, HTML
engine, text browser, forms, cookies, cache and gzip, then `xmanx` (the
same browser in proportional fonts, with OPEN LOOK controls and the
mouse), its pictures, and what style sheets hide. Each has a write-up in
[docs](docs), with measurements from the TT. Since then the certificate
checks went into 68030 assembly (RSA 4x, ECDSA 3-8x faster) and onto the
ATW800/2's T425 (up to 2x more on a first visit).

Tested on an Atari TT030 with Atari System V, and on AMIX 2.1 in an
emulated Amiga 3000 (`tools/amix/`), where it loads Hacker News over HTTPS.
It also runs on [Ash Nazag](https://github.com/kdedon/ashnazag)'s AMIX for
the Quadra 800, in QEMU. It hasn't been tried on a real Amiga yet.

On IRIX it is built and run on an SGI Octane (R10000, 195 MHz) with IRIX
6.5.30, where Hacker News loads over HTTPS in about a second.

The Windows `xmanx.exe` is tested under Wine 11 on Linux and on Windows 11.

## Licence

GPL-2.0 (see [LICENSE](LICENSE)). BearSSL, in `third_party/bearssl`, is MIT
licensed; `third_party/patches` has the changes made to it. crypt68k,
in `third_party/crypt68k`, and QuickJS-ng, in `third_party/quickjs-ng`, are
MIT licensed; NanoSVG, in `third_party/nanosvg`, has the zlib licence, and
stb_truetype, in `third_party/stb`, is in the public domain.
