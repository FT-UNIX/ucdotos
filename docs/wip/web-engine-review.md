# Work in progress: review fixes for the web engine (PR #74)

State on 2026-12-16: paused on 2026-12-04, not finished. This branch holds the fixes
from four review rounds of PR #74 (`feat/web-engine`, the browser with its own HTML, CSS
and JavaScript engines). It is not ready to merge: the last round is only partly verified,
and one native webtest check fails.

Base: `feat/web-engine` at dcdbac5 (the PR head when the work started).

## What the changes do

Rounds 1 to 3 (verified, see "Verified"):
- libweb, web: `insertBefore(x, x)` and `prepend(firstChild)` no longer hang; redirects to
  anything but http(s) are refused; nodes are held across event handlers and argument
  conversion, so a handler that drops its target is safe; `var()` expansion is bounded; JPEG
  scan and header checks; duplicate attributes keep the first; directory listings escaped;
  request paths encoded; a 60 s limit per resource, redirects included; about:blank.
- The rest of UC.OS keeps running during long page work: `web_yield` and `web_poll` in the
  script interrupt hook, image decoding, style, layout, dump and free loops; timers stop after
  50 ms of work per pass; a busy page closes on the first request.
- Local files (owner's decision of 2026-12-04, browser parity, bounded by the starting user's
  permissions): no page script reads a local file by fetch or XMLHttpRequest; local
  `<script src>` stays; errors thrown from code of a local script file are muted
  (`js_exception_file`).
- libjs: the findings of three review rounds (promise internals, slice and splice with a
  stale length, rooting across callbacks, inline cache past 65,535 sites, recursion limits in
  parser, compiler, regexp and JSON, interrupt polling in every long native loop, Map and Set
  iteration, Date.parse, deletes, sparse arrays, bound chains, iterator closing, strict-mode
  names, direct eval, and more).

Round 4 (after the third review and the owner's "fix all things do not let bugs or problems
into main no matter the severity"):
- libweb, web: `var()` expansions remembered per pass; held nodes in a hash set; image URL
  hash seeded; insert methods in the standard's order (a throwing argument leaves the tree as
  it was); tables without the 1,024-row and 64-column limits (one cap of 4 Mi grid slots),
  grid `repeat()` tracks stored as runs; unknown local file types shown as text; page atoms
  freed with the last document; a load or busy script stops at once on a close request
  (`web_stop_hook`, other input kept in order); `../../x` goes up two folders; a
  use-after-free found by domfuzz seed 195 fixed (removed subtrees are not freed while the
  pending list may point into them).
- Parser: scripting off per document (`HTML_NOSCRIPT`), XML coercion mode (`HTML_XML`), both
  through `html_parse_with`; html5lib tree construction 1,967 of 1,973 (was 1,719 of 1,945);
  tokenizer 7,046 of 7,046, the XML-violation tests included.
- Parser limits (not yet verified, see below): insertion depth capped at 512 as Blink and
  Gecko do; the active formatting list capped at 512 entries after its last marker, with a
  hash table for membership; a budget of 2^20 nodes per parse; `web_poll_stop` lets a close
  request end a parse, cascade or layout; unchecked allocations in style.c and layout.c now
  abort like the rest of libweb.
- libjs round 4 (not yet verified, see below): bound chains flattened at bind time;
  `indexOf` uses KMP past 64 characters; `concat` length overflow; direct eval `var` over
  `let`/`const`/`class` is a SyntaxError and eval vars live in the calling function;
  `for await` over a sync iterable gets `return()` and `throw()`; `apply` with holes reads
  the prototype; a class in sloppy code is strict; open-coded malloc plus abort replaced by
  the `jm_x*` helpers; a pointer-overflow in the bump allocator of mem.c.
- web: a scripts toggle (the owner's pick through the UX session): a global default in
  `~/.config/web/web.uconf`, site exceptions in `~/.config/web/sites`, Ctrl+Shift+S and a
  toolbar icon for the current site, a "scripts off" badge, `web --no-scripts`; `<noscript>`
  shown when scripting is off. Address bar: select-all on Ctrl+L, F6 and first click, Ctrl+A,
  Ctrl+U, Ctrl+Shift+V paste into the address bar and text fields.
- Makefile: `USE_WEB` alone links libjs.
- The start page icon `rootfs/usr/share/web/img/icon.png` is deleted (owner: "delete it").

New files: `rootfs/usr/share/tests/js/21-review.js` to `24-review4.js`,
`tools/tests/web-stall.mjs` (31 hostile pages, measures host stalls),
`tools/tests/web/tokenizer.c` and `tokenizer.py` (html5lib tokenizer runner),
`rootfs/home/user/.config/web/web.uconf`.

## Verified (round 4 snapshot, before the last libjs and parser edits)

- `make dist`: 0 warnings. `make test`: all 12 suites pass (jstest 1,656, webtest 96 in
  UC.OS, 97 natively).
- `tools/tests/web-stall.mjs`: all 31 hostile pages end; worst host stall 366 ms (was
  2,418 ms); windowed close in about 50 ms.
- Desktop and browser walk-throughs fine; ASan and UBSan webtest; domfuzz 400 seeds clean.
- The same snapshot merged onto main (28d5f5c): all suites, term, desktop, browser-desktop,
  image fuzz 36,000 inputs, make-tests, sh-posix, forktest, kfuzz pass.

## Not verified, in order of what to run next

1. Parser limits: tokenizer through `tools/tests/web/tokenizer.py` (expect 7,046), parse
   speed old against new (3 alternating runs), webtest under ASan (expect 107 checks), fuzz
   for 200 s and `domfuzz 185 20`. The last native webtest run showed 109 checks, 1 failed;
   which check failed is not known yet. It ran while the parser work was in progress.
   Measured so far, natively at -O2: the 94 KB page that took 7.9 s and 4.0 GB now parses in
   about 0.9 s; ac40000 15.2 s to 113 ms; a new quadratic case (many `<object>` markers)
   581 ms to 116 ms; 60,000 random documents give the same trees old and new.
2. libjs round 4: full suite at -O2, with ASan and UBSan, and with -m32; GC stress at 16 KiB
   and at every safe point; the fuzz scripts under ASan; interrupt probes; callgrind; check
   that each new check in `24-review4.js` fails on the sources before the round. Earlier
   builds passed everything except 6 new checks: 3 were fixed, 3 removed (yield* in async
   generators is unsupported by design). `24-review4.js` passes 84 of 84 under Node.
3. Then rebuild, `make test`, `web-stall.mjs`, the desktop and browser walk-throughs.

## Known and not fixed

- web: after Escape during a load, `navigate()` should relayout once `loading = 0` when
  `style_dirty` is set (today the relayout waits for the next event).
- libweb/dom.c: the `classes` and `attrs` reallocs and the dump malloc are unchecked.
- libweb/web.h: the comment above `WEB_MAX_DEPTH` misstates the style limit by one.
- libjs: the `arguments` object is never mapped to the parameters
  (`function f(a){ a = 9; return arguments[0] }` gives 1, Node gives 9); `super()` inside a
  direct eval or an arrow in a derived constructor throws; when a `for await` loop is left by
  an exception, `return()` is not awaited.
- html5lib: 6 tree tests need scripts during parsing.
- `docs/JS.md` section 5 still says direct eval runs in the global scope. The documents for
  all four rounds are not written (the documents session was offline).
- When PR #78 (test image) lands, jstest, webtest and the js and web test files move to
  TEST_PROGS and `rootfs-test/`.

## Open choices for the owners

- How a page yields to the rest of the system: the current 1 ns sleep costs 24 to 27 % on
  large pages in Chromium. Four variants were measured in 4 of 8 Chromium rounds (each about
  20 % faster than the current fix, not yet distinguishable from each other); stall, boot and
  terminal runs not done.
- Parser speed-ups that do not change any result (parse cost went up 8 to 21 % with the
  conformance work).
