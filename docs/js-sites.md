# Scripts on a dozen sites

The measurement §2.2 of [the gaps plan](gaps-plan.md) asks for: fourteen
sites loaded in xmanx with `javascript = on`, each failure made a fix or a
named gap. First cycle 2026-12-28, on the host build (Linux, Xvfb, 1280 by
1024, Helvetica from Liberation Sans), each site loaded once after the
fixes below, with the default 15 s script budget unless the row says more.
"Loads" is the page arriving and its scripts running; "renders" is what the
window shows against what a modern browser shows; "works" is what a reader
can do there.

| Site | Loads | Renders | Works | What fails |
| --- | --- | --- | --- | --- |
| Hacker News, the front page | yes | as in a modern browser | reading, every link, the vote links as links | nothing seen; voting and commenting need an account and weren't tried |
| old Reddit | Reddit sends a logged-out Manx, and a logged-out Firefox alike, to its login page (`/login?reason=lor2`) | the login page's header; its form is behind a reCAPTCHA frame | nothing without an account | Reddit's own redirect; a `blob:` worker script fails (§2.6) |
| new Reddit | yes | the header with its menus, the sort options and the country list, drawn open down the page | the header's links | the feed's modules come by `concat?chunks=…` URLs longer than the 2 KB a URL may be (net/url.h): "Error loading async bundle" |
| Stack Overflow, `/questions` | a Cloudflare challenge page, HTTP 403 | the challenge page | nothing | the challenge's script wants a browser fingerprint manx hasn't; a named gap, not an engine one |
| Wikipedia, an article | yes | as in a modern browser | reading, the links, the search box | the menus' hidden checkboxes show as boxes: `opacity: 0` keeps text readable by design (style/css.c) |
| GitHub, a repository | yes | as in a modern browser | the file list, commit links, tabs | nothing seen |
| MDN, a reference page | yes | as in a modern browser, its menus too | reading, the sidebar, the links | Lit's hydration looks for comment markers, which the parser doesn't keep: it logs an error and renders afresh |
| DuckDuckGo, a search | yes | as in a modern browser | the results, the related searches, the box | nothing seen |
| Mastodon, mastodon.social `/explore` | yes | the Explore timeline, twenty posts with pictures, the sidebar | reading, every link, the search box | the emoji picker's cache wants IndexedDB (logged, no visible harm) |
| Bluesky, bsky.app | yes, slowly | the landing page, then the Discover feed's loading placeholders | the landing page's links | its 10 MB bundle: a run of it takes the whole budget; with the default 15 s the page gets to the feed's placeholders in a minute and no further, with 120 s it is still in its first run after two and a half minutes |
| Discourse, meta.discourse.org | a Cloudflare challenge page, HTTP 403 | the challenge page | nothing | as Stack Overflow |
| YouTube | yes | one giant menu icon | nothing | Polymer's element definitions never run, with a 90 s budget as with 15 s, so no element gets its shadow root and the first icon fills the page; a worker script |
| Tailwind CSS, the home page | yes | the page, mostly | reading, the navigation | some decorative text the site hides shows; a few boxes misplaced (CSS) |
| Shoelace, shoelace.style | yes | the sidebar and its components with their shadow styles; the Web Awesome dialog, a modal, laid out as a panel at the top, its crown at the size its rule says | the links | the page's main column is empty (open) |

## What the cycle fixed

Each of these was found on a site above and is in main, under test where
the harness can reach it (tests/dom):

- custom elements are constructed when a script first touches them, and
  elements cloned from a `<template>` construct too (MDN, Shoelace);
- `<template>` contents are kept, inert, when scripts are on;
- `<script src="data:...">` loads, classic and module; the parser takes
  attributes to 64 KB on the fast targets, since old Reddit's inline modules
  run to 30 KB;
- unhandled rejections are reported once, at the end of a run, only if
  nothing caught them by then;
- `MessageChannel`, `Range`, the IndexedDB classes (always failing, so a
  page falls back), nineteen Event subclasses, `ReadableStream`,
  `WritableStream`, `TransformStream`, a `Response`'s `body`;
  `clearImmediate`; `new Audio()`;
- `<link rel=stylesheet>` fires `load` and `error`; `modulepreload`,
  `preload` and `prefetch` links fire `load`;
- a timer planned by a microtask that a run leaves (a React render after a
  state change is one) is seen: before, the nearest timer was asked for
  before those microtasks ran, and the browser slept past it (Mastodon
  rendered nothing);
- the Fetch standard's preflight: a request to another site that a form
  couldn't make (its method, a header of the script's own, a JSON body)
  asks that site with OPTIONS first and goes when it allows; what it said
  is kept as long as it allowed (Bluesky's feed);
- `javascript_ms` sets the per-run budget; `MANX_JSDUMP=file` in the
  environment writes the document as the scripts left it, for looking at
  what a site made.

The second pass, the same day, after the shadow DOM (§2.3):

- a shadow root is a tree of its own under its host (`attachShadow`, and
  `<template shadowrootmode>` in the HTML), shown in place of the host's
  children, which its `<slot>`s show by name; a sheet in it holds in it
  alone, with `:host`, `:host()` and `::slotted()`, and the page's sheets
  don't reach in; events cross out of it only when composed, and the
  target seen outside is the host; `slotchange`, `assignedNodes`,
  `assignedSlot`, `getRootNode({composed})`, `composedPath`;
- a shadow root is never among the host's children to a script, nor in
  `querySelectorAll`'s answer (Shoelace's autoloader mapped `tagName`
  over one and stopped);
- a flex container or grid whose children are in a shadow tree takes its
  items from there (Reddit's header crashed the layout);
- the logical sizes: `inline-size`, `block-size` and their `min-` and
  `max-` forms;
- `HTMLDataElement`, `HTMLTimeElement`, `HTMLOutputElement`,
  `HTMLProgressElement`, `HTMLMeterElement`;
- a timer already due when the page's timers are first planned after a
  run, or after the load, ran then but what it changed was never shown
  until something else moved the page: a class a script set 1.5 s after
  the load, say, and all that followed from it (Shoelace's crown kept the
  size it had before the sheet's rule for it arrived);
- a picture that is a flex or grid item keeps its own width and height
  rules, the other side in proportion: before, an item's box came from
  the flex code alone and the picture inside was laid out at the item's
  width (a column centring a logo of 4rem drew it at full width).

After §2.4 (frames as documents), MDN's `<iframe>` page once more: its
five `<iframe>`s have no `src` or `srcdoc` in the HTML; the interactive
examples' documents are built by scripts and posted into the frames
(`postMessage`), which a frame without a realm of its own can't take.
The page is as it was. Nothing else measured has an `<iframe>` with a
source: the frames that do are embeds (players, maps, comment systems)
and advertising, and those are blocked or not worth the fetch on a slow
link. The frame code is checked on the local rig instead: a same-site
frame with its own sheets, links, picture and form, a nested one three
deep, an inline one (`srcdoc`), a hidden one (not fetched), another
site's (no cookies), plain text, a picture, and one on a blocked host
(its link stays).

After §2.5 (WebSocket), one site that lives on one: lichess.org, loaded
once, 25 s. Its scripts opened the lobby socket (`wss://socket4.lichess.org/
lobby/socket/v5`) through the page's TLS, and the header's player count
changed from the server's 51,939 to the socket's 52,030 within the run,
which is the socket's first message reaching the page. The page itself is
far from right: the menus come out as one column of links, and the lobby,
the pools and the TV board aren't drawn (its layout, not its scripts; a
`TypeError` from lib.js and an `AudioContext` rejection are logged and
harmless). Not fixed here: it is a layout measurement for round 1's kind of
work, not a script one.

## Named gaps

- **Comment nodes** aren't kept by the parser. Lit's server-side
  hydration (MDN) looks for its `<!--lit-part-->` markers, logs an error
  for each component and renders it afresh; the page is right in the end.
- **Long URLs**: a URL is 2 KB at most (net/url.h). Reddit's module
  bundles are named by a `chunks=` list that runs past it, so its feed
  never arrives. Raising it is a question of buffers on the small
  machines.
- **`::part()` and `:host-context()`** are dropped: a page's rule into a
  component's parts has no effect.
- **YouTube** gets no further with shadow roots: its element definitions
  never run. Why is a question for a later cycle.
- **Workers** (§2.6): old Reddit and YouTube start one from a `blob:` URL.
- **Cloudflare's challenge** (Stack Overflow, Discourse, and any site behind
  it in that mode). Not an engine gap: the challenge checks a browser's
  fingerprint. The gateway (frontends-plan §9) is the place to meet it.
- **Logged-out walls**: Reddit sends a logged-out reader of old.reddit.com
  to its login page whatever the browser.
- **Time**: Bluesky's bundle is 10 MB of JavaScript, and one run of it
  outlasts any budget tried (interrupted at 15 s the page goes on, which a
  longer budget only delays). What it spends the time on is the next
  question; on the small machines such a site is for the gateway's remote
  document either way.
- **IndexedDB** is absent and says so; the sites fall back.
- **`opacity: 0`** keeps its text readable, by design, so a control a site
  hides that way shows (Wikipedia's menu checkboxes).
