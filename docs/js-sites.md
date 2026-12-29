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
| new Reddit | yes | the header, with its menus drawn open down the page | the header's links | the feed is in Lit components with shadow roots (§2.3); "Error loading async bundle" |
| Stack Overflow, `/questions` | a Cloudflare challenge page, HTTP 403 | the challenge page | nothing | the challenge's script wants a browser fingerprint manx hasn't; a named gap, not an engine one |
| Wikipedia, an article | yes | as in a modern browser | reading, the links, the search box | the menus' hidden checkboxes show as boxes: `opacity: 0` keeps text readable by design (style/css.c) |
| GitHub, a repository | yes | as in a modern browser | the file list, commit links, tabs | nothing seen |
| MDN, a reference page | yes | as in a modern browser | reading, the sidebar, the links | the Plus banner's icon draws unsized; `_slotElements` in a menu component wants slots (§2.3) |
| DuckDuckGo, a search | yes | as in a modern browser | the results, the related searches, the box | nothing seen |
| Mastodon, mastodon.social `/explore` | yes | the Explore timeline, twenty posts with pictures, the sidebar | reading, every link, the search box | the emoji picker's cache wants IndexedDB (logged, no visible harm) |
| Bluesky, bsky.app | yes, slowly | the landing page, then the Discover feed's loading placeholders | the landing page's links | its 10 MB bundle: a run of it takes the whole budget; with the default 15 s the page gets to the feed's placeholders in a minute and no further, with 120 s it is still in its first run after two and a half minutes |
| Discourse, meta.discourse.org | a Cloudflare challenge page, HTTP 403 | the challenge page | nothing | as Stack Overflow |
| YouTube | yes | one giant menu icon | nothing | Polymer's shadow DOM (§2.3): the elements are made but their styles live in shadow roots, so the first SVG fills the page; a worker script |
| Tailwind CSS, the home page | yes | the page, mostly | reading, the navigation | some decorative text the site hides shows; a few boxes misplaced (CSS) |
| Shoelace, shoelace.style | yes | the crown icon fills the page, the text below it | the links | the components' styles live in shadow roots (§2.3) |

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

## Named gaps

- **Shadow DOM** (§2.3): YouTube, new Reddit, Shoelace, MDN's menus. The
  elements are made and their scripts run, but a shadow root's styles and
  slots aren't, so what shows is the unstyled light tree.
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
