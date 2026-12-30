# Manx — the browser as a library, native front ends (Phase 8 plan)

Status: plan, not started (written 2026-11-22 against `main` a21cf0d, from
a reading of the code, target order set the same day; the user asked for this work after asking how tied
xmanx is to OPEN LOOK).

## 0. What the user wants

One light browser engine that runs on old machines, with a front end that
feels native wherever it goes: a terminal, an X11 desktop, GTK and Qt
desktops, Windows, the Mac, an Atari ST/TT/Falcon under GEM, an Amiga, and
terminals that can show pictures. The point of the retro targets is to put
rescued 68k and PowerPC machines (e-waste finds) back on the web. The
browser stays what PLAN.md §1 made it: C89, single-threaded, no signals,
a few MB, statically linked where the system needs it.

The user again, 2026-11-28, as 0.9.0 went out: "Eventually we want a modern
build with different toolkits too." So the GTK, Qt, Windows and Mac front
ends stay in this plan beside the retro targets; Step 4 (GTK first) stands.

## 1. Where the code stands

**The engine is already screen-free.** `net/`, `tls/`, `html/`, `style/`,
`layout/`, `image/`, `text/` and `os/` (about 25,000 lines) never name a
screen. Nothing outside `frontend/` includes an X header or names an X type.

**The front-end contract is `frontend/screen.h`.** It is a screen of
character cells with two implementations and one extension:

| Part | Calls | Who implements it |
|---|---|---|
| cells | `scr_put`, `scr_fill`, `scr_cursor`, `scr_flush`, `scr_getkey`, `scr_rows`/`scr_cols`, `scr_palette`, `scr_erase` | `frontend/screen.c` (terminfo, 981 lines) and `frontend/x11/xscreen.c` |
| pane (proportional fonts, pixels) | `scr_metrics` → `struct lmetrics` (layout.h: `width`, `height`, `image` callbacks, `em`, `view_h`), `scr_text`, `scr_rect`, `scr_side`, `scr_tile`, `scr_pixels`, `scr_image_new/row/draw/free/alpha/bytes/size`, `scr_pane_w/h` | `xscreen.c` only; a terminal returns NULL from `scr_metrics` |
| window controls | `scr_url`, `scr_scroll`, `scr_state`, `scr_url_edit`, `scr_url_sel`, `scr_title`, `scr_zoom` | `xscreen.c`; no-ops on a terminal |

The layout engine measures text only through `struct lmetrics`, so any
toolkit's fonts work: the layout asks for widths, heights and image sizes
and never sees a font. The pane primitives (text at x, y with an ascent;
filled rectangles; border sides; tiled pictures; images delivered a row at
a time in the pixel format the screen asks for) are what every drawing API
has. The text arrives in the character set the screen declares
(`enum term_cs`: ASCII, Latin-1, UTF-8); X core fonts are 8-bit, so xmanx
is Latin-1, and a GTK or Qt front end would declare UTF-8.

**xmanx and OPEN LOOK.** `xscreen.c` (3,356 lines) is raw Xlib held to
X11R5, with no toolkit (OLIT is AMIX's only, XView too big), and draws the
Back, Forward, Reload and Stop buttons, the URL field and the elevator
scrollbar itself in the OPEN LOOK manner, because ASV's olvwm and AMIX's
olwm are what those desktops look like. That is native there and stays.

**What is not a back end yet: `src/manx.c` (3,527 lines).** It is the
browser's state machine and its user interface in one file. The main loop
pulls keys with `scr_getkey` and dispatches 43 key cases. It draws its own
chrome in cells: the title row, the status row (`draw_status`), a popup
list (`menu`), line prompts (`prompt`, `prompt_mask`), form-field editing
(`edit_text`, `edit_area`), `find`, bookmarks (`add_bookmark`,
`show_bookmarks`) and `show_info`. The X controls work by pretending to be
keys: Back sends `u`, Forward `f`, Reload `r`, Stop `z`, the URL field `G`,
the scrollbar `K_SCROLL`, a click in the field `K_FIELD`, a paste
`K_PASTE`. A GTK menu or an AES dialog has no cells to draw in, so this is
the part a native front end cannot reuse.

**Waiting.** The front end owns the loop. A fetch is synchronous
(`net/fetch.h`: `fetch_ex` with `struct fetch_cb` — `status`, `head`,
`body`, `header`, `reset`), and the UI runs inside those callbacks
(`stop_asked`, `img_poll`, `next_key` in manx.c). Every wait is a `poll`
with a timeout: `frontend/screen.c`, `xscreen.c`, `net/tcp.c`, `net/dns.c`,
`net/conn.c`, `tls/tls.c`.

**The precedent: the mail library** (5309b1e, 2026-11-13). `mail/manxmail.h`
has no screen, no keys and no page engine; its calls block and call
`mail_progress` before each wait, where a front end draws progress and may
run its own events; the headers need only `<stddef.h>` and are C++-safe;
the terminal program is 1,090 lines over it and `tests/mailcli.c` is a
screenless front end. The browser gets the same treatment.

## 2. The shape to reach

```
 engine     net/ tls/ html/ style/ layout/ image/ text/ os/   (as now)
 browser/   the browser as a library: session, history, the page, forms,
            bookmarks, find, the cache — commands in, events out, no drawing
 frontend/  paint.c (cells) and paintpx.c (pane): the page painted over the
            primitives, shared by every front end
            screen.c (terminal) | x11/ | gtk/ | qt/ | win32/ | mac/ | gem/ |
            amiga/ | a picture-capable terminal
```

Two rendering contracts, as now: cells, which every target can do, and the
pane, for targets with fonts. A front end implements the primitives of one
or both and its own chrome; the library never draws. The library hands the
front end the laid-out page (`struct page`, layout.h) and the shared
painters put it on the screen the way `draw_line` and `draw_line_px` do
today, so a new front end writes primitives and chrome only.

## 3. Steps, in order

**Step 1 — the browser library** (`src/manx.c` → `browser/*.c`,
`browser/manx.h`; the terminal program becomes `src/manx.c` over it, as
`src/manxmail.c` is over the mail library).

Done (2026-12-30). As built: `browser/manx.h` is the face; `browser/load.c`
(fetching, the cache, files saved, the pages Manx makes), `nav.c` (history,
tabs, the session, links, refreshes, bookmarks), `view.c` (the layout for
the screen's shape, the lines in view, links under the pointer, selection,
finds, the status text), `forms.c`, `work.c` (pictures, sheets, fonts,
frames and scripts between keys) and `state.c` (the state, the callbacks,
the public functions) over `internal.h`. One browser a process, so there is
no handle: the page helpers (pictures, sheets, fonts, frames, scripts) are
process-wide singletons. The front end reads what to show through
`browser_state()` (page, title, URL, message, top line, selected and
hovered link, selection, find, loading, tabs, back/forward) and a few
helpers (`browser_status`, `browser_tab_label`, `browser_link_under`,
`browser_run_w`...), gives the screen's shape with `browser_view`, and
issues commands as `browser_*` functions. Its duties are the
`struct browser_cb`: `redraw`, `poll` (its turn while the library works,
told what is going on: a page loading, a picture, a script; -1 stops),
`prompt`, `confirm`, `menu`, `status`, `seed`, `edit` (a textarea in an
editor), `run` (print), `copy`, `pointer`, `bell`, and its help page's
HTML. Checked: the terminal program's screens over the 54-page corpus plus
two test pages were identical before and after (`tools/uidrive.py`, 56
captures of 6 screens each), as were xmanx's 32 screenshots of 8 pages on
Xvfb; `make check` passes; peak RSS on six pages unchanged within noise;
the sysv4 binaries grew 8.1 KB each (manx 807,104, xmanx 999,977 bytes:
the wrappers and the state snapshot). Windows, IRIX and TOS/x86 build.

- Commands: open a URL, back, forward, reload, stop, follow link *n* or
  the link at a line and column (cells) or x and y (pane), scroll to a
  line, find forward and back, add and list bookmarks, begin and commit a
  field edit (a textarea's text handed over whole), submit a form, list
  history, the info page, zoom.
- Events, as a callback struct in the manner of `fetch_cb`: page changed
  (a new `struct page`), status text, progress (bytes, images n of m),
  title, navigation state (can go back, can go forward, loading), the URL
  to show.
- Prompts become front-end duties. A command that needs text takes the text
  as an argument; the front end collects it its own way (a cell prompt, a
  GtkEntry, an AES form). Where the engine needs an answer in the middle of
  an operation (an HTTP authentication challenge, the first-https offer of
  4c84dcb, a certificate question), the library asks through a blocking
  callback that returns the answer, as the mail library's progress callback
  does. Policy stays in the library, presentation in the front end.
- Checks: the terminal `manx` must behave screen for screen as before. The
  mail split was verified with `tools/uidrive.py` (needs the `pyte` module)
  against a fake server; do the same here against the test corpus, and run
  `make check`. Measure `mem_peak` and the sysv4 binary size on the corpus
  before and after: the 4 MB budget holds.

**Step 2 — the loop.** Keep blocking calls with a progress callback as the
first form, since that is how manx.c already runs its UI inside fetches.
Name it (`browser_progress(ctx)` before each wait; the front end pumps its
own events and may return "stop"). Then, for toolkits that own their main
loop (GTK, Qt, Windows, Cocoa), add a non-blocking form: the library gives
the descriptors to watch and a timeout, the loop calls a step function on
readiness. GEM (`evnt_multi` with a timer) and Intuition (`Wait` on signals
with a timer) can live with the pump. No threads: the network layer is
process-global and the 68030 targets have none.

**Step 3 — the painters.** Move `draw_line`, `draw_line_px`, `draw_layers`,
`draw_images` and `draw_bg_pic` out of manx.c into `frontend/paint.c`
(cells) and `frontend/paintpx.c` (pane) over the `scr_` primitives. The X11
front end becomes primitives plus controls with no change in behaviour;
compare screenshots on the corpus before and after.

**Step 4 — the first new front end: GTK**, in C, which fits the C89 engine
and is the user's GNOME target. A `GtkDrawingArea` with cairo implements
the pane, Pango metrics fill `struct lmetrics`, UTF-8 to the layout; a
toolbar, a `GtkEntry` for the URL, a scrollbar, native dialogs for the
prompts. This is the front end that proves the command and event API on a
push-model toolkit. Qt follows as a C++ shim over the same header, which is
why the header must stay C++-safe like `manxmail.h`.

**Step 5 — the retro targets.** Each needs an `os/<target>/` (the `os.h`
contract is small: time, files, memory, plus `os/sock.h` and a poll) and a
front end. Order: the PowerPC Macs first. The user (2026-11-22): the ST and
the Amiga have had browser releases this year and the PowerPC Macs are the
worst off; what each machine has today is in §6.

- *PowerPC Mac OS X* (10.4 Tiger and 10.5 Leopard on G3, G4 and G5): a
  Unix, so the terminal `manx` and `xmanx` (Apple's X11 is raw Xlib) should
  build over the existing POSIX `os/` nearly as they are, with the gcc 4.0
  of Xcode 2.5 (Tiger) or 3.1 (Leopard). Try that before any new front
  end: it puts a browser with current TLS on the machine for the cost of a
  build. Check `poll` on a tty there first (Tiger's was known not to work
  on devices; Python's configure has a test for it) and fall back to
  `select` in the terminal screen if so. The native front end is then
  Cocoa or Carbon over the pane, Objective-C or C over the C header, and
  the same code serves Intel Macs.
- *Classic Mac OS* (8 and 9 on PowerPC, 7 on 68k, if a machine turns up):
  QuickDraw for the pane, the Toolbox for the chrome, Open Transport for
  the network (no `poll`; the OT notifier or polling the endpoints),
  Retro68 as the cross toolchain. The hardest `os/` of the set.
- *GEM* (Atari ST, TT, Falcon; TOS and MiNT; 68000 up): VDI text and
  rectangles and `vro_cpyfm` for images implement the pane, an AES window
  with its sliders and a menu bar are the chrome. The mint GCC that
  `toolchain/sysv4-cc` already uses builds it. Sockets through MiNTnet or
  STinG are the open question for plain TOS.
- *Amiga* (68k AmigaOS 3.x first; AmigaOS 4 and MorphOS on PowerPC later):
  Intuition and graphics.library for the pane, MUI for the chrome (the
  user named MUI for mail), bsdsocket.library for the network.
- The console on a target without terminfo follows the Helios precedent
  (`os/helios/conin.c`, ANSI).

**Step 6 — picture-capable terminals.** A variant of `frontend/screen.c`
that implements `scr_pixels` and the `scr_image_*` calls with sixel or the
kitty graphics protocol, images placed over the cell grid; the page itself
stays in cells.

## 4. Rules that hold throughout

- C89 in the engine and the library; headers C++-safe; no threads, no
  signals; every wait a `poll` with a timeout; loop on `EINTR` and
  `ERESTART` (PLAN.md §1).
- The footprint is the target: measure `mem_peak` and binary size on the
  sysv4 build after each step; the TT and the MiSTer TT030 core are the
  judges (`manx-tt030-elsewhere`).
- Terminal `manx` and `xmanx` behave identically after each step
  (`tools/uidrive.py` and screenshots on the corpus, `make check`).
- The small X11 front end stays raw Xlib at X11R5 with no toolkit and its
  OPEN LOOK look, for the 4 MB machine and any X server; the Motif front
  end (§7) is the desktop one on ASV, AMIX and IRIX.
- The IRIX build (`TARGET=irix`), the `no64` build and the Helios bits keep
  building.
- Nothing from a toolkit leaks into the engine or the library: the test is
  `grep` for toolkit headers outside `frontend/`.

## 5. Questions for the user

- GTK first or GEM first? GTK proves the API on a push-model loop; GEM is
  the first true retro port. Recommendation (revised 2026-12-06): Motif
  first (§7), then GTK, then GEM.
- Motif: replace the OPEN LOOK chrome, or keep both X front ends on one
  shared pane module? Recommendation: both (§7).
- Amiga chrome: MUI (named for mail), ReAction or GadTools. Recommendation:
  MUI, as named.
- Should the library hand out `struct page` for the front end to paint (no
  copy, least change, fits 4 MB) or a display list of drawing commands?
  Recommendation: `struct page` plus the shared painters.
- Which rescued machines are actually coming, so their targets go first?
  (So far: the PowerPC Macs lead, see Step 5.)

## 6. What those machines have today (checked 2026-11-22)

The point of this list is where a light browser is still wanted.

- *PowerPC Mac OS X*: PowerFox, a beta built on the Basilisk (Gecko)
  engine; a July 2026 update added G3 and Tiger support; no JavaScript JIT;
  crashes reported on Leopard; MachFox is a Tiger fork. Before it there was
  only TenFourFox and its InterWebPPC rebrand, and Leopard WebKit, all
  stale. A Gecko engine on a G3 with 256 MB is heavy: a small C89 browser
  with current TLS is open ground here. Sources: lowendmac.com (2026,
  "finally a properly modern browser for powerpc macs" and "PowerFox
  mid-summer update"), forums.macrumors.com (PowerFox and MachFox threads).
- *Amiga*: AWeb 3.6 beta 8 (May 2026, amigazen project; 68020, AmigaOS 3.2
  recommended, 8 MB of Fast RAM recommended for real sites), Amelinium
  0.5.1 (May 2026, a new lightweight browser with JavaScript), and iBrowse
  and NetSurf as before. Manx's 4 MB budget sits below AWeb's floor; that
  is its place on a 68k Amiga. Sources: generationamiga.com (2026-05-06,
  -09, -18), aminet comm/www/AWeb36b8.readme.
- *Atari ST*: EWeb's ST edition (EWEBST.PRG, github.com/whomper/EWeb) is
  being optimised for an 8 MHz ST (0.50: a news page 94 to 62 seconds on
  an ST, 16 to 14 on a Falcon); NetSurf's Atari port as before. Manx on
  the TT030 is the comparison to make.

## 7. Motif for the X11 chrome (the user, 2026-12-06)

The user: "We should probably change the xmanx gui to motif over openlook
for the ASV/AMIX port", and asked whether Motif is right on IRIX. Checked
2026-12-06:

**What each target has.**
- *IRIX 6.5*: Motif is the system toolkit. 4Dwm, the Toolchest, the
  Software Manager and SGI's desktop are Motif 1.2 with SGI's look (sgiMode,
  schemes); `/usr/lib32/libXm.so.1` is 1.2 and `libXm.so.2` is 2.1. Mosaic
  and Netscape on IRIX were Motif programs. Our sysroot has the libraries
  but not the headers: `/usr/include/Xm` is a link into `/usr/Motif-1.2`,
  which was not copied; copy `/usr/Motif-1.2/include` off the Octane first.
- *AMIX 2.1 stock*: X11R5 with static `libX11.a`, `libXt.a`, `libXaw.a`
  (our sysroot), OPEN LOOK (olcore) and Motif 1.1.1's mwm; no libXm in the
  sysroot.
- *pkg.amigaux.org, 1.1 tree*: `x11r6.3 6.3-15.s` and `motif 2.3.8-3.s`,
  shared libraries only (`/opt/amix/X11R6/lib/libXm.so.4`, headers in
  `/opt/amix/X11R6/include/Xm`; the one static library in x11r6.3 is
  `libXtInherit.a`); `cde 2.5.3-4.s` depends on them. The service pack took
  them up this week: builder features `cde` (2026-12-03) and `motif`
  (2026-12-05) install them through apkg's hook, and mwm and dtwm are in
  xdm's chooser. A TT on sp1 with those features already runs Motif 2.3.8
  programs through amx and amixrt.
- *ASV stock*: OSF/Motif 1.1.1's mwm; the 1.1 API is too old to target.
- *Linux host*: openmotif 2.3.8 (`/usr/include/Xm`, `libXm.so.4`): the
  front end can be written and tested here.

**What changes in xmanx.** The chrome in `xscreen.c` (buttons, the URL
field, the scrollbar with its elevator, drawn by hand in OPEN LOOK's
manner) becomes Motif widgets: an XmMainWindow with a menu bar, an
XmTextField for the URL, XmPushButtons, an XmScrollBar, an XmDrawingArea
for the page, and Motif's dialogs (file selection for Save, message boxes,
a bookmarks menu) for free, with keyboard traversal and resources
(`xmanx*fontList`). The pane painting (cells, images, fonts, the ATW800
2D scrolling) stays Xlib on the drawing area's window: factor it out of
`xscreen.c` as `frontend/x11/pane.c`, shared by both X front ends. The
main loop: Xt owns it; the engine's sockets through `XtAppAddInput`, its
timeouts through `XtAppAddTimeOut` (Step 3's form for toolkits that own
their loop), or Xt driven from manx's loop with `XtAppProcessEvent`. API
level: Motif 1.2's calls only, which IRIX's `libXm.so.1` and `.2`, Motif
2.3.8 on the 68030 and on Linux all have.

**Linking.** On IRIX, dynamic against the system libXm, as every IRIX
program is (xmanx is dynamic there already). On the 68030 there is no
static libXm: a Motif xmanx is a dynamically linked AMIX program against
`/opt/amix/X11R6`'s `libXm.so.4`, `libXt.so.6`, `libX11.so.6`, like mwm and
dtwm, installed by apkg with `motif>=2.3.8-3.s` as its dependency and run
on ASV through amx and amixrt. The sysv4 toolchain needs those packages'
libraries and headers in the AMIX sysroot (`mksysroot.sh` fetches from
the 1.1 tree already) and a dynamic link against SVR4 `.so` files, which
it has not done yet: the first thing to try. Size and speed: Motif 2.3.8
is resident on a machine running mwm or CDE, so the cost is what xmanx
adds; Xt startup on a 32 MHz 68030 is what mwm and dtwm cost there today.

**Keep or replace the OPEN LOOK chrome?** Replacing outright loses the
one static 745 KB program that runs on a 4 MB machine with X11R5
libraries alone, on an X server with no Motif, and on the PowerPC Mac's
X11 (Apple's has no Motif). Keeping both costs one chrome module each
once the pane is shared. Recommendation: keep `xscreen.c`'s chrome as the
small X11 front end; the Motif one is the desktop front end, default on
ASV cards with the motif feature, on AMIX with the 1.1 tree, and on IRIX.
The user's call (§5).

**Order.** Motif ahead of GTK as the first new front end: it proves the
library API on a toolkit-owned loop as GTK would, reuses the X11 pane
code, and serves all three shipping targets at once. GTK next, then GEM.

## 8. Windows (the user, 2026-12-16)

The user asked for a port of xmanx to Windows 11. Done from the
irix-update session on branch `win32` of `~/dev/manx` (no manx session
was running), in three commits, the first already in: 675c761 "the
engine and the network on Windows (mingw-w64)".

**The engine and the network.** The page engine, BearSSL and the image
decoders compiled unchanged. What Windows lacked went behind the OS
layer: `os/sock.h` names the socket calls (`sock_socket`, `sock_poll`,
...), macros to the real ones on Unix and wrappers over Winsock in
`os/win32/sock.c`, with WSA errors mapped to errno; `os/win32/roots.c`
writes Windows' ROOT certificate store as the PEM bundle `tls_find_bundle`
looks for; `os/win32/os_time.c` is QueryPerformanceCounter; entropy is
RtlGenRandom (SystemFunction036) in place of /dev/urandom; the name
servers come from GetNetworkParams, and getaddrinfo answers when there
are none; the daily update check is a second `xmanx.exe --update-bg`
process (CreateProcess) rather than a fork, and the installer renames
the running program aside (Windows allows that) in place of link().
`os_datadir` is `%APPDATA%/Manx`. Verified first with `ufetch.exe` under
Wine: example.com over TLS, 200.

**The window** (`frontend/win32/wscreen.c`, ~2250 lines, the second
commit). Win32 and GDI, no toolkit: the cells of screen.h in a
fixed-pitch font (Consolas, else the first of Cascadia Mono, Lucida
Console, Courier New, DejaVu Sans Mono that is there and fixed-pitch:
GDI substitutes silently, so the face that came is checked), the pane
in Segoe UI and the cells' face, sizes LF_SIZE_PX scaled to the
monitor's DPI (PerMonitorV2 in the manifest, fonts remade on
WM_DPICHANGED). Four BUTTON children (Back, Forward, Reload, Stop) and a
real window scrollbar (WS_VSCROLL: WM_VSCROLL to scr_scroll_target and
K_SCROLL); the address field is drawn by the front end with the theme's
edit border, manx.c owning the editing as under X (scr_url_edit,
K_FIELD, K_PASTE), Ctrl+V and a middle click paste CF_UNICODETEXT,
Ctrl+C copies a double click's selection. Everything is painted into a
32-bit DIB section the size of the window and BitBlt'ed where it
changed; pictures (BGRX rows, 1-bit masks, RGBA blend rows up to 16
Mpixels) are composited in C straight into its pixels after GdiFlush.
Text is UTF-8 (TCS_UTF8) to UTF-16 for ExtTextOutW, cells drawn per run
with a dx array (two cells for a wide character, combining marks on
their base). Keys through WM_KEYDOWN (the K_ set) and WM_CHAR (UTF-16
surrogates joined); the message pump is MsgWaitForMultipleObjectsEx with
a timeout, so scr_getkey's timeouts and the image work between keys
are as before. `manx.rc` carries the icon, the manifest (Common Controls
6, PerMonitorV2, UTF-8 code page) and a VERSIONINFO from VERSION.
`os/win32/console.c` attaches to the parent console, so `--version` and
`--update` print in cmd under `-mwindows`. File URLs take drive letters
(`file:///C:/...`, `C:\...` on the command line, `~\` from USERPROFILE).

**Checked under Wine 11.23 on Xvfb with xfwm4** (not Windows itself):
about:start, gnu.org over HTTPS with pictures, backgrounds and borders,
the help page's cells over the pane, a form page (DuckDuckGo lite),
PgDn, wheel, the scrollbar's arrow and thumb, a click on a link, the
Back button, window resizing with re-layout, Z (maximise), typing a URL,
Ctrl+V and middle-click paste, double-click selection and Ctrl+C, Esc,
a file: URL, `--version` from the shell, and the updater's manifest name
`xmanx.exe` (tools/mkrelease.py lists it, tools/release.sh builds it
and zips it when mingw-w64 is there). Measured widths from the font's
advance table matched GetTextExtentPoint32W exactly.

**What it showed about the plan.** The screen.h contract held: Windows
is one front-end file and an OS layer, no engine change. The pane
painter (runs, rects, mitred sides, tiles, masked and blended images,
checkbox and radio toggles) was ported from xscreen.c by hand for the
third time: the shared pane module of step 3.4 is overdue.

**Not done, for later:** `manx` and `manxmail` on Windows (a console
front end on the Console API or ConPTY); a signed program (SmartScreen
warns once until then); dark mode and high contrast (the page is white
as everywhere); IME composition windows (WM_IME_*: text arrives through
WM_CHAR, untested with an IME); printing; a file dropped on the window;
ARM64 (llvm-mingw's aarch64-w64-mingw32 with `MINGW=` should do);
and a run on Windows 11 itself, which the user can do from the zip.

## 9. JavaScript (the user, 2026-12-16)

The user's direction, after v0.9.1: QuickJS-ng in the Linux, Mac and
Windows builds; the retro machines get *off-load options* instead of an
engine of their own, the transputers on the TT030 and the IRIX machines
named as candidates.

**What the document needs first, engine or not.** html/doc.h is a
compact, write-once tree: 16-byte nodes, 16-bit ids, text and attributes
in pools, freed with the page. Scripts need a mutable tree with node
identity, attribute and text changes, insertion and removal, events,
timers, fetch, JSON, cookies, location and history, and a relayout after
a batch of changes. That DOM layer, not the interpreter, is the bulk of
the work (a few hundred properties and methods for the useful subset:
querySelector on the selector engine that exists, classList, dataset,
style, innerHTML through the parser, value on fields, addEventListener,
setTimeout, XMLHttpRequest and fetch with Promise, JSON, console,
location, history.pushState, document.cookie, localStorage, URL,
TextEncoder, atob). Scripts run after the parse, in document order, as
`defer` would; no document.write.

**Engine.** QuickJS-ng (MIT, C, maintained fork of QuickJS): complete
modern syntax, which decides it, since nearly all site code is ES2015+
and Duktape and mujs parse ES5 only. A build option (`JS=1`), on for
the host, Mac and win32 targets, off for sysv4, no64 and helios. To
check before anything else: QuickJS-ng on big-endian 32-bit (IRIX n32
and the 68030 are both big-endian; its NaN-boxing on 32-bit has
historically assumed little-endian).

**Off-load, not an engine, on the retro machines.** Two kinds:

- *The transputer* (tls/tpoff.c): the ATW800/2's T425 at 40 MHz, 1 MB of
  the card's memory for the program, INMOS C without 64-bit integers, a
  byte link through sp1's driver-tlk. It is about the 68030's own speed;
  what it buys is parallelism, which is why it pays for the certificate
  arithmetic. It cannot hold QuickJS (64-bit integers, memory) and would
  not make scripts fast if it could. Not the JavaScript offload.
- *A machine on the network* (an IRIX box, a Linux box, a Mac): the
  Opera Mini shape. The server runs manx's own engine with QuickJS-ng,
  fetches the page, runs its scripts, and sends the retro client the
  document *after* the scripts, in the compact doc.h form it already
  lays out and paints in its own fonts; a click or a form goes back and
  the server runs the handler and sends the changed document. The
  client keeps its layout, fonts, pictures and keys, so pages look as
  they do today, and a 68030 does no script work. This reuses the
  library split of §2 and §3 (the engine behind a fetch/document
  interface, the front end behind screen.h): the network sits at that
  seam. Privacy is the user's own machine, not a company's proxy. An
  Octane's R10000 at 195 MHz runs QuickJS perhaps 20-40x slower than a
  modern core: ample for a page's handlers, slow for a megabyte bundle.
  First the engine on the hosts; the remote-document protocol after
  the library split, when the engine's interface is a fact. The user
  already runs an internet proxy for the retro machines on a Raspberry
  Pi gateway (set up for RetroWP): always on, on the retro LAN, and a
  Pi 4 or 5 runs QuickJS far faster than the Octane, so that gateway is
  the natural home for the remote-document service, beside the proxy.
  The proxy there is probably FrogFind (ActionRetro's, self-hosted):
  it fetches a page server-side, strips it to plain HTML over plain
  HTTP for 1990s browsers, and fronts a search. It runs no scripts, so
  it is not the off-load; manx needs neither its TLS relief nor its
  stripping. What it can give manx cheaply is a *reader route* for
  pages too big for a 4 MB machine (doc.h truncates past its limits):
  a `reader = URL` setting and a key that sends the current page
  through it, like F for feeds. The remote-document service is the
  step up from FrogFind: the same server-side fetch, plus the scripts,
  plus manx's own document form instead of stripped HTML.

- *The cartridge* (the user, 2026-12-16: a cartridge-port device on the
  TT with an ESP32; if it is the SidecarTridge, a Pico W's RP2040). The
  ST cartridge port is a 128 KB read-only ROM window on the 68000 bus:
  the machine reads data the device places there, and "writes" by
  reading addresses that encode the bytes, so the device must answer
  bus cycles in real time and throughput is some hundreds of KB/s at
  best, about a DaynaPORT's. Two roles, in order of value: (1) a
  *network coprocessor*: WiFi, DNS, TLS with the ESP32's AES and SHA
  hardware (a handshake in tens of milliseconds against seconds on the
  68030 even with crypt68k), gzip, plain HTTP handed to the TT; it
  plugs in at os/sock.h, the seam the Windows port made, as a transport
  whose sockets live on the cartridge, with tpoff.c's framed protocol
  (sequence numbers, CRC-16) as the model; the TT then trusts the
  cartridge's roots instead of running BearSSL. (2) a *script
  coprocessor*: Moddable's XS runs complete ES2023 on an ESP32 in its
  520 KB of SRAM plus PSRAM, some 50-100x the 68030 at integer work, so
  small and medium scripts fit there and the TT stays self-contained
  without the LAN; modern bundles still do not fit in 4-8 MB of PSRAM.
  An RP2040 (264 KB, no crypto hardware) does role (1) slowly and role
  (2) not usefully. Settled 2026-12-16: the user's cartridge is a
  SidecarTridge Multi-device, so a Pico W (RP2040); no ESP32 version of
  it exists. What exists (web search that day): neilrackett's MD/Net
  (GPL-3) makes that same cartridge a STinG WiFi port, a frame bridge
  with a documented mailbox protocol (writes as ROM3 read addresses,
  reads from ROM4, an 8-slot ring of 2 KB frames, about 4 us a byte, so
  some 250 KB/s at the ceiling, paced by the ST); and RetroLoft's
  TheHulk (GPL-3, ESP32-S3 + iCE40UP5K, pre-orders in batches) is the
  ESP32 cartridge for ST through Falcon, also a frame bridge today, with
  the FPGA holding the 128 KB window and 99 KB/s measured on a Falcon
  over HTTP. Neither does TCP or TLS on the device; the Atari runs
  STinG. So for the TT under Atari System V the cheap, real win is a
  kernel driver for MD/Net's mailbox protocol (sp1's domain, beside
  driver-tlk): WiFi without the DaynaPORT, manx unchanged. The TLS and
  script coprocessor needs TheHulk-class hardware and new firmware on
  it (a socket-and-TLS service over the same mailbox), with manx's side
  behind os/sock.h either way. The ASV session's assessment (2026-12-16,
  asked at the user's request): feasible, no Unix driver for MD/Net
  exists anywhere findable, and sp1's driver-nu (the NetUSBee module)
  already reaches the same two cartridge windows from the kernel, polls
  from the clock tick and has the DLPI/STREAMS Ethernet front end, so
  an MD/Net driver is that skeleton with the mailbox in place of the
  NE2000 layer, a few hundred lines, written from the protocol document
  to keep GPL-3 code out of a GPL-2 tree. Open: the TT's bus timing on
  ROM3 reads (unmeasured by anyone; a probe on the real TT first), one
  cartridge at a time with the NetUSBee, the Atari taking its IP from
  the Pico's config block rather than DHCP. Noted on that side as a
  later project, not started.

- *The TT's serial port to the Pi* (the user, 2026-12-16). The gateway
  is RetroWP's: a Raspberry Pi 5 with an RS-232 HAT, serving real serial
  lines today at 19200 to 115200 with a framed request/response protocol
  (`docs/formats/offload-protocol.md` in `~/dev/retrowp`, GPL-2.0-or-later,
  so usable in manx): magic, version, 12-byte header, CRC-16, resync on
  noise, HELLO/CAPS, requests and responses in 32 KB parts; ops today
  are spell, grammar, thesaurus, document conversion, chat and images.
  manx would add one op, FETCH (URL, method, headers, body in; status,
  headers, body in parts out): the Pi does DNS, TLS and gzip, the TT
  keeps cookies, HTML, CSS, layout and pictures, so pages look as they
  do now; later the Pi can send pictures pre-scaled to the TT's screen
  and depth, and later still the document after the scripts (the
  remote-document step). On the manx side it is a fetch-level transport
  (net/fetch.c's seam, above sockets) chosen by a `gateway =
  serial:/dev/ttyX:BAUD` setting, with RetroWP's wire.c as the frame
  code. Rates: Atari System V's termios stops at B38400 (EXTB), so about
  3.5 KB/s net today; the TT's SCC ports (SCCIO, 0xFFFF8C80, in the
  stock kernel's device table) run 115200 and more on TOS with
  HSMODEM-class drivers, so a service-pack change to the SCC driver for
  115200 with RTS/CTS gives about 11 KB/s: a text page in 2-10 s, a
  picture in a few seconds once the Pi scales it. Ten to fifty times
  slower than the DaynaPORT or an MD/Net cartridge, but no new device,
  no new kernel protocol beyond the baud rate, and the Pi's TLS and
  scripts come with it. The transport is the choice (serial now, MD/Net
  WiFi later); the Pi service is the same either way.

**Order.** (1) QuickJS-ng building in the host build with the
big-endian check; (2) the mutable document and the DOM subset, measured
on a dozen progressively-enhanced sites; (3) the remote-document mode
for the retro clients once §3's library split exists. The DuckDuckGo
lite and html endpoints, and the feed route (F), remain the no-script
path and stay the defaults on the retro builds.

## 10. Blocking ads and trackers; the K6-2 (the user, 2026-12-25)

The user wants ad blocking for certain, something about trackers, and
liked the idea of feeding trackers made-up data. Later the browser
should also run on their AMD K6 PC that runs TOS/x86.

**What the code does today (checked 2026-12-25, main at v0.9.2).**
`fetch_ex()` in net/fetch.c is the one place every request goes through:
pages (src/manx.c), pictures (src/pageimg.c) and sheets (src/pagecss.c).
Pictures and sheets are fetched from any host the page names. With
`cookies = on`, Set-Cookie from any response is stored and the jar is
sent to any host, third parties included (net/fetch.c:90 and :290); the
Referer already goes only to the same origin (fetch_opts.referer). No
Accept-Language is sent. The User-Agent is the constant
`Manx/0.4 (68030; System V)` from net/http.c on every platform, unless
the sites file gives a per-host `agent`; a global one and the real
version are missing. There is no blocklist, no element hiding beyond
what pages' own sheets do, no HTTP proxy support, nothing strips
tracking parameters from URLs. The CSS engine matches tag, id, class,
`[attr]`, `[attr=v]`, `[attr~=v]`, descendants and `::before/::after`
(style/css.h); not `^=`, `*=`, `$=` or `:not()`. PLAN.md §3 holds the
TT to 4 MB.

Why it matters more here than in a desktop browser: without JavaScript
the trackers get only requests, but every third-party host a page names
costs the TT a new TLS session, and a certificate check is 5-10 s of
68030 time (README). A page with pixels on five hosts spends most of a
minute on them before the user sees the pictures that matter. Blocking
is a speed feature on the retro machines first and a privacy feature
second.

**The shape.**
- *Host blocklist.* `~/.manx/block`: one host a line; hosts-file lines
  (`0.0.0.0 host`) are accepted so public lists paste in. A short list
  is built in. Loaded as sorted 32-bit hashes of each host, matched on
  the request host and each parent domain, so a few thousand entries
  cost a few tens of KB and a lookup is a handful of binary searches.
  `fetch_ex()` refuses a blocked host before DNS with its own error; a
  blocked picture shows nothing, not its alt text (that is often
  "Advertisement"); a blocked sheet is skipped; a blocked page shows an
  about: page with the host and a link that goes anyway. `tools/
  mkblock.py` makes a list from a published hosts list (StevenBlack's is
  MIT; EasyList is GPL-3/CC BY-SA, not for the repo) trimmed to the
  ad and tracker sections. Status line counts what was blocked.
- *Third-party cookies.* fetch_opts gains the page's host; for a
  request to another registrable domain the jar is neither sent nor
  updated. `cookies = first-party` (the new default when cookies are on
  at all; `all` keeps today's behaviour).
- *Element hiding.* `~/.manx/hide` with EasyList's element-hiding
  syntax in the subset the engine matches: `##.class`, `###id`,
  `##tag[attr=v]`, `example.com##sel`. Compiled to a user sheet of
  `display: none` rules applied after the page's sheets (a user sheet
  is itself new: src/pagecss.c has only the page's). The win is not ads,
  which are mostly empty boxes without scripts, but cookie-consent
  overlays, whose dismiss buttons do nothing without JavaScript; the
  built-in list starts with the common consent containers.
- *Small things that ride along.* Compose the User-Agent from VERSION
  and the platform, and add a global `agent =` setting (a lone retro
  user agent is the most identifying thing the browser sends; the
  per-site one already lets a site get a mainstream one). Send
  `Sec-GPC: 1` (`gpc = off` to drop it). Strip `utm_*`, `fbclid`,
  `gclid`, `mc_cid`, `mc_eid`, `igshid` and the like from URLs on
  navigation and on ^C.
- *Made-up data for trackers.* What a no-script browser can lie about
  is the User-Agent, the Accept-Language it does not send, and the
  cookies it returns. Returning random cookie values to known tracker
  hosts, or sending decoy hits, costs a request (and on the TT a TLS
  session) each, so on the slow machines refusing is strictly better.
  Where chaff is free is the Pi gateway (§9): a proxy there can answer
  the blocked requests locally with 204 and, if the user likes, send
  its own decoy hits with rotating agents and identities. So: block in
  manx; chaff in the gateway service, as an option.
- *HTTP proxy support* (`proxy =` for http, CONNECT for https) is a
  gap of its own and the simplest way to put the gateway in front of
  the TT and the IRIX box before §9's remote-document mode exists.

**Order.** (1) blocklist, first-party cookies, the User-Agent fix and
GPC on one branch, measured on the TT by the page times before and
after; (2) `~/.manx/hide` and the consent list; (3) tracking parameters;
(4) the proxy setting, with the gateway work.

Step (1) was done the same day on branch `block` (net/block.c, the
`block`, `cookies = all`, `agent` and `gpc` settings, about:blocked and
about:unblock, tools/mkblock.py, tests/test_block.c). Checked on the
host against two local sites: a picture from the other site neither
sends nor keeps its cookie unless `cookies = all`; pictures on blocked
hosts take no room and show no alt text; the status line counts them;
the blocked page comes before the HTTPS setup prompt. The TT timing is
still to be measured there.

Step (2) followed on the same branch: style/hide.c reads ~/.manx/hide
in EasyList's element-hiding syntax (##, domains##, #@# exceptions,
~domain) plus a built-in list of server-rendered consent bars and ad
containers, and src/manx.c feeds the matching rules to the page as a
last sheet of display:none!important; `hide = off`; tools/mkhide.py
filters a published list to the selectors the engine matches (no
pseudo-classes, no ^= *= $=; attribute names the engine keeps only).

**The K6 PC.** TOS/x86 runs on the user's ASUS P5A-B (K6-III+, 3Com
3C905C) since 2026-12-24. Its kernel has a small IP of its own
(arch/pc/net: DHCP, ARP, ping, UDP for the remote link) and no TCP or
socket API for programs; RetroWP's Atari backend builds there with
`RP_ATARI_NO_STING`. So manx there needs one of: a TCP and sockets in
that kernel (mintlib's headers already have them), manx's own TCP over
a raw-frame device, or §9's `gateway =` byte pipe to the Pi over UDP or
a serial port, which also brings TLS and scripts. The GEM front end is
§3's; the SDK (~/dev/tosx86-sdk, i386-tos-gcc on clang) builds clean C
and gemlib programs as they are. Settle the transport with the TOS/x86
session before any front-end work; the off-load path makes the K6 the
same case as the TT over serial.

## 11. Gaps against a modern browser (the user, 2026-12-28)

Surveyed on main at bff2fd3 (0.10.0 plus two commits), by reading the
tree, not by running sites. What is there: HTTP/1.1 with pooled
connections, gzip and deflate, TLS 1.2 and 1.3, Basic authentication,
cookies (RFC 6265), a disk cache, same-origin Referer; a streaming HTML
parser into a 1.2 MB document; CSS with 435 property names, floats,
flex, grid, positioned boxes including sticky and fixed, z-index,
@media and @supports, var(), calc(), clamp(), object-fit, :where, :is,
:not, :focus, :target, ::before and ::after; GIF, PNG, JPEG, WebP, and
on the fast targets SVG and canvas; forms with multipart uploads;
QuickJS-ng with a DOM of some 4,600 lines (selectors, events, timers,
fetch and XMLHttpRequest, storage, history, the three observers, custom
elements, a simplified open shadow DOM, Intl, canvas 2D) on the host,
Windows and TOS/x86 builds; the block and hide lists; bookmarks,
history, find, save, downloads, feeds, text zoom.

**What keeps sites from working.**

- *Scripts.* A script larger than `javascript_max_kb` (1 MB) is not
  run, and a modern bundle is 1-5 MB. No WebSocket, Worker,
  WebAssembly, IndexedDB or service worker. The shadow DOM is a stand-in
  (an element is its own shadow), so component libraries (Lit,
  Shoelace, Polymer sites such as YouTube) misrender. The DOM's
  maturity is the standing item of §9: two sites known to work, many
  not; measure on a dozen more.
- *Frames.* `<iframe>` is skipped whole: embedded players, comment
  systems, payment and consent frames are invisible. The cheap step is
  the frame's URL as a link; loading the frame as a document inside the
  page is the real one, for the fast targets.
- *At-rules the sheet parser drops.* Unknown at-rule blocks are skipped
  with their contents (@font-face, @keyframes, @page); if `@layer {}`
  and `@container {}` go the same way, a Tailwind v4 or modern-framework
  site loses its whole sheet. Check first; @layer is a few lines (the
  block's rules in order, layered before unlayered).
- *Character sets.* UTF-8, Latin-1 and windows-1252 only. The other
  8-bit sets (ISO-8859-x, KOI8-R) are 128-entry tables; Shift_JIS,
  EUC-KR and GBK are large and for the fast targets.
- *Media.* `<video>` and `<audio>` show nothing; a link to the file
  would let the user save or hand it to a player.
- *Network.* No proxy setting (§10 (4)), no IPv6, no Brotli, no
  Digest authentication, no HTTP/2 or 3, no Range requests, no HSTS or
  OCSP. Of these only the proxy and, for the JavaScript WebSocket, a
  socket upgrade change what works; the rest change speed or margins.

**What makes pages look wrong.**

- *CSS.* No `:hover`, `:checked`, `:nth-child`, `:has`: CSS-only menus
  (the hamburger as a hidden checkbox) stay stuck. No `@font-face`:
  icon fonts (Font Awesome, Material Icons) are blank where a TrueType
  front end could draw them (TOS/x86, Windows). No transforms,
  transitions, animations, border-radius, box-shadow, opacity,
  gradients (the colour is approximated), background-size,
  text-overflow, multi-column; overflow other than hidden; CSS tables
  of more than one row; no `direction`, `writing-mode` or bidi, so
  Arabic and Hebrew pages are wrong.
- *Text on X11.* Core bitmap fonts: no TrueType, no anti-aliasing, no
  emoji, Unicode as far as the installed fonts go. Windows (GDI) and
  TOS/x86 (stb_truetype) draw TrueType. Xft or FreeType on Linux and
  IRIX is part of the Motif and GTK chrome work (§7). *Done 2026-12-29
  for Linux (gaps plan 5.1, 5.2): Xft in xscreen.c, behind MANX_XFT.*
- *Pictures.* Animated GIF and WebP show their first frame; no AVIF
  (not advertised, so servers send JPEG or WebP; fine). SVG and canvas
  only on the fast targets, by design.
- *Size.* The 1.2 MB document cap truncates very long pages; the
  reader route (§9, FrogFind) is the answer on the small machines.

**What the chrome lacks.** One page at a time: no tabs or second
window. No print, no password manager or form autofill, no reader
mode, no session restore, no settings dialog (the config file), no
certificate viewer, no inspector (there is `javascript_log` and the
source view). Accessibility is the terminal program.

**Platforms.** No native Mac front end (XQuartz runs xmanx); Motif and
GTK chrome per §7 and §3. Not worth doing on any target: WebGL, WebRTC,
DRM, extensions, sync, push notifications, HTTP/3.

**Order suggested.** (1) @layer and @container, after checking what the
parser does with them; (2) the script size cap off on the fast targets
and the DOM measured on a dozen sites (§9's item 2); (3) iframes as
links, then as documents; (4) `:checked`, `:hover` (as "never" or as
the focused element), `:nth-child`, `text-overflow`, and `@font-face`
on the TrueType front ends; (5) the 8-bit character sets; (6) Xft on
X11 with the chrome work; (7) tabs or windows in xmanx, the proxy
setting and the parameter stripping of §10; (8) bidi and WebSocket when
a wanted site needs them.

Worked into a plan with rounds and status marks: docs/gaps-plan.md
(2026-12-28); the Macs, 68k to Apple Silicon, are its last section.

