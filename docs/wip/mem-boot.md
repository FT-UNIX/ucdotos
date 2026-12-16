# Prototype: fewer round trips at boot, and where the image bytes live (BOOT)

Measurement only. Not for main: nothing was committed, pushed or proposed, and no other
session was told. Written 2026-12-01, 13:22 to 20:05 WET. Tree:
`$UC_ROOT/.worktrees/mem-boot`, detached at `8ec4882` (origin/main at 13:22; it
moved to `c1df8c6` at 14:02) with `prototype_combo.diff` applied, which applied cleanly.
Build directory `build-boot`, one build of the kernel for every figure below (13:35;
`kernel.wasm` 159,451 bytes, 268 more than the combined prototype). Diff:
`prototype_boot.diff` (against `8ec4882`: 27 files changed, plus seven new files; on top of
the combined prototype: `boot/host.mjs` 142 lines differ, `boot/image.mjs` 147,
`tools/browser.mjs` 79, `boot/page.mjs` 38, `kernel/image.c` 10, `boot/settings.mjs` 5, new
`boot/imagestore.mjs` 118 lines and `tools/mkprofile.mjs` 64).

Where it ran: Node 26.13.1 and headless Chromium 158 through `tools/browser.mjs`, served
from 127.0.0.1. The laptop was shared and busy all afternoon: 1-minute load 3.2 to 4.0
during the Node rounds, 4 to 20 during the Chromium rounds, up to 26 in between. Every run
waited for the benchmark lock to be free and for the load gate and ran niced. The quiet
lock was NOT taken for any timing. Sizes and counts are exact. Times are best and median
and should be read as ratios. No recommendation is made.

## 0. Short answer

**Task A.** r16 is `ucos.image=ranged` with 16 KiB blocks and none of the new switches.
"prof" adds the boot profile recorded for that boot, "all" adds every switch, "stale" uses
a profile of another boot. ms, best / median. Rounds: Node 8 per mode; Chromium 7 or 8 for
these five modes. The single switches are in sections 3 and 4.

| | old | r16 | prof | all | stale |
|---|---|---|---|---|---|
| requests to the source, default desktop to idle | 0 | 41 | 1 | 2 | 14 |
| bytes of them | 0 (12.9 MB in the kernel) | 1,143,268 | 1,143,268 | 1,363,709 | 1,143,268 |
| requests, terminal as pid 1 | 0 | 28 | 1 | 2 | 28 |
| kernel wasm memory: shell, desktop, session | 16,121,856; 23,003,136; 25,100,288 | 3,145,728; 10,027,008; 13,172,736 | as r16 | as r16 | as r16 |
| kernel + processes: shell, desktop, session | 17,301,504; 51,511,296; 66,977,792 | 4,325,376; 34,340,864; 47,251,456 | 4,325,376; 34,078,720; 46,989,312 | 4,325,376; 34,078,720; 46,989,312 | 4,325,376; 34,406,400; 47,316,992 |
| Node: terminal as pid 1, first frame after main | 6.74 / 8.06 | 8.78 / 10.25 | 7.55 / 9.60 | 8.24 / 9.24 | 8.99 / 9.60 |
| Node: shell's first command | 23.07 / 26.58 | 17.89 / 20.98 | 17.98 / 19.91 | 19.86 / 22.02 | 21.55 / 24.89 |
| Node: desktop's first frame | 31.96 / 39.77 | 27.88 / 32.33 | 31.51 / 35.27 | 33.23 / 39.08 | 32.22 / 36.95 |
| Node: `sort`, first start | 2.64 / 3.14 | 3.10 / 3.89 | 3.82 / 5.55 | 3.54 / 4.64 | 3.96 / 5.82 |
| Node: first `cat` of the 2.57 MB font | 0.54 / 0.68 | 5.54 / 6.75 | 6.25 / 8.00 | 6.95 / 7.81 | 6.63 / 7.23 |
| Chromium, Blob: terminal as pid 1, first frame after main | 8.96 / 13.01 | 17.09 / 24.34 | 9.89 / 15.93 | 9.44 / 15.59 | 16.84 / 21.65 |
| Chromium, Blob: the same, from "image in hand" to the first-frame line | 85.8 / 139.4 | 117.1 / 141.4 | 129.1 / 149.1 | 111.9 / 165.8 | 122.7 / 144.1 |
| Chromium, Blob: desktop's first frame, from "image in hand" | 96.6 / 157.3 | 118.8 / 158.7 | 135.0 / 177.1 | 141.2 / 201.2 | 141.0 / 173.6 |
| Chromium, Blob: shell's first command, from "image in hand" | 89.2 / 133.2 | 84.1 / 113.4 | 104.3 / 138.4 | 92.3 / 121.6 | 108.5 / 129.6 |
| Chromium, Blob: `sort`, first start | 3.77 / 7.11 | 7.13 / 13.62 | 9.66 / 12.15 | 5.66 / 8.12 | 5.54 / 7.30 |
| Chromium, Blob: first `cat` of the font | 1.63 / 3.24 | 30.9 / 47.3 | 34.7 / 50.6 | 34.5 / 51.8 | 34.8 / 44.1 |
| Chromium, Range: terminal as pid 1, first frame after main | 8.96 / 13.01 | 42.3 / 65.2 | 9.95 / 14.83 | 9.03 / 10.39 | 44.8 / 70.0 |
| Chromium, Range: the same, from "index in hand" to the first-frame line | 85.8 / 139.4 | 131.0 / 187.2 | 111.9 / 155.3 | 115.5 / 126.2 | 147.0 / 231.0 |
| Chromium, Range: desktop's first frame, from "index in hand" | 96.6 / 157.3 | 138.6 / 192.5 | 135.9 / 206.5 | 150.6 / 199.2 | 149.1 / 200.6 |
| Chromium, Range: shell's first command, from "index in hand" | 89.2 / 133.2 | 111.3 / 145.1 | 112.8 / 139.8 | 94.9 / 117.8 | 114.6 / 190.7 |
| Chromium, Range: `sort`, first start | 3.77 / 7.11 | 12.67 / 23.70 | 15.48 / 17.43 | 7.32 / 12.62 | 8.69 / 8.90 |
| Chromium, Range: first `cat` of the font | 1.63 / 3.24 | 138 / 218 | 147 / 219 | 165 / 197 | 133 / 173 |

- The cause was checked first (section 2): the terminal as pid 1 makes 10 fetches before
  its first frame, 0.4 to 1.6 ms each from a Blob and 3 to 7 ms each over Range. That is
  the gap. 31 to 51 is the count for the whole desktop boot, of which 3 or 4 fall before
  its first frame.
- A profile removes the round trips after `main` (41 requests become 1) and brings the
  terminal's first frame after main to within 10 to 22% of old in Chromium. It costs 17 to
  22 ms (best) before the kernel starts in Chromium, 3 to 5 ms under Node. From "image in
  hand" the Blob page is no earlier with a profile, and later for the shell and the
  desktop. Over Range the terminal is 15 to 17% earlier from "index in hand" with its
  profile; the desktop is level.
- Coalescing alone: 41 requests become 35 (by microtask) or 27 (by task) at the desktop,
  nothing for a single program. A wider first read: 38 (4 blocks) or 22 (16 blocks), with
  32,768 or 344,064 more bytes held in the kernel. Their timing has Node figures only (no
  difference beyond the noise of these rounds).
- Compiling programs in idle time did not show in the first start of `sort`: no change
  under Node, and in Chromium the mode without it moved as much as the mode with it.
- First `cat` of the font: no switch changes it (40 reads of 64 KiB, each a round trip).
  In Chromium it is 31 ms from a Blob and 138 ms over Range against 1.6 ms old.
- A stale profile never broke a boot or a suite. It cost up to 1.0 MB of bytes nobody used
  (held 3 s) and 8 programs compiled for nothing.
- Kernel memory is unchanged by every switch except `ucos.first=16` (+1 MiB at the desktop).

**Task B.** Default desktop, ranged fill, headless Chromium, 5 runs per source. Pss without
file pages (Pss_Anon + Pss_Shmem), MB, median (min to max); the totals are in section 5.

| source | page renderer | browser process | all processes | first frame, ms since navigation | bytes from the server per visit | origin storage used |
|---|---|---|---|---|---|---|
| Blob from the unpacked .tar.gz | 52.4 (50.4 to 53.6) | 56.4 (56.4 to 58.0) | 243.2 (242.9 to 248.0) | 823 (741 to 910) | 5,594,132 every visit | 0 |
| HTTP Range, first visit | 52.8 (51.8 to 54.3) | 51.0 (50.9 to 52.1) | 241.1 (238.0 to 245.7) | 605 (551 to 834) | 1,441,764 | 0 |
| HTTP Range, second visit | 54.6 (54.5 to 55.0) | 49.3 (49.2 to 49.7) | 221.7 (219.6 to 226.5) | 250 (198 to 266) | 0 (a 304 for the index) | 0 |
| Cache API, first visit | 52.0 (51.9 to 54.4) | 51.2 (51.1 to 52.0) | 242.4 (239.2 to 244.1) | 814 (691 to 955) | 5,594,132 | 13,242,880 |
| Cache API, later visit | 54.3 (50.8 to 54.3) | 51.1 (49.4 to 51.8) | 222.7 (214.1 to 226.9) | 257 (213 to 561) | 0 (a 304) | 13,242,880 |
| OPFS, first visit | 53.0 (52.0 to 54.4) | 52.5 (52.2 to 53.0) | 241.4 (238.9 to 246.8) | 1176 (826 to 1366) | 5,594,132 | 13,242,196 |
| OPFS, later visit | 52.9 (52.6 to 54.1) | 49.5 (49.2 to 51.2) | 219.4 (217.3 to 223.0) | 231 (205 to 246) | 0 (a 304) | 13,242,196 |
| IndexedDB 64 KiB blocks, first visit | 52.9 (52.4 to 55.3) | 55.8 (55.8 to 56.1) | 245.1 (243.2 to 249.1) | 936 (860 to 1258) | 5,594,132 | 7,730,354 |
| IndexedDB, later visit | 53.2 (51.2 to 55.2) | 53.6 (53.4 to 55.5) | 224.8 (221.8 to 229.5) | 246 (205 to 339) | 0 (a 304) | 7,730,799 |
| old mode (`8ec4882`) | 84.9 (83.4 to 86.2) | 51.9 (50.8 to 52.7) | 272.5 (270.8 to 278.7) | 801 (565 to 889) | 5,295,636 | 0 |
| old mode, image streamed into kernel memory, hashed at boot, nothing kept | 69.7 (68.2 to 72.0) | 51.1 (50.9 to 52.7) | 258.0 (255.3 to 258.9) | 721 (610 to 912) | 5,295,636 | 0 |

- The page renderer does not tell the ranged sources apart (52.0 to 54.6, first visits all
  inside the spread).
- The Blob costs the browser process 4.5 MB against old and about 5.3 against Range and the
  Cache API (outside the spread). The 11.7 MB of `memory_account.md` was measured with the
  DevTools Network domain on; with it on I get 9.9, without it 4.5. IndexedDB costs the
  browser process 2 to 5 MB. Range, the Cache API and OPFS do not differ from old there.
- The 7.06 MB Blink buffer is the DevTools Network domain keeping the download, not
  `arrayBuffer()`: it is in 10 of 10 runs with the domain on (array or stream) and in 0 of 55
  visits with it off.
- Streaming the image into kernel memory removes the JavaScript array (ArrayBuffer partition
  13,107,632 to 464 bytes) and 15.2 MB of the page renderer. The SHA-256 at boot took 43.9 ms.
- A later visit boots in 231 to 257 ms with any stored source and with Range from the HTTP
  cache, against 605 to 1176 ms for a first visit (localhost).
- Offline and a changed image: section 5, B5. One finding to carry: Chromium's HTTP cache
  handed the page a short body when it held ranges of an older archive, and without a check
  against the index a changed archive gives wrong bytes with no error.

## 1. What was built

Everything is a switch. With none of them set the build behaves as the combined prototype.

**Fetch log (`ucos.imagelog=1`, `boot/host.mjs`).** Every request for image bytes is
recorded: who asked (the kernel through `image_fetch`, or the host for a program through
`spawn_img`), the file, the offset in the file, the length, when, how long until the bytes
were in place, and whether the boot profile answered it. `sys.imageLog()` returns the list.

**Boot profile (`ucos.profile=NAME`).** `tools/mkprofile.mjs` boots once in ranged mode with
the log on and writes `initrd.tar.prof.NAME` beside the image. A text file:

```
ucos-profile 1 term block=16384
b 0 1 etc/passwd                                  blocks FIRST COUNT of a file, for the kernel
b 2 3 usr/share/fonts/FiraCode-Regular.ttf
p bin/term                                        a program the host compiled before the boot point
i bin/sort                                        a program first started later in the recorded session
```

Files are named by path, blocks are counted from the start of the file, so a profile does
not depend on where a file sits in the archive. A path the image does not have is skipped.
The six profiles recorded are 100 to 861 bytes long (`prototype_boot_profiles.txt`).
Boot points: shell, the shell on the console ran its first command; terminal as pid 1 and
desktop, no frame for 400 ms (the first idle, later than the first frame).

At boot the host reads the profile's text, turns it into byte ranges of the archive (merged
when they touch), and asks the source for all ranges and all programs in ONE request while
the kernel module is being instantiated. It waits for the answer before `kmain`. The
programs are handed to `WebAssembly.compile` at once and put in the module cache. The
ranges are kept by the host. When the kernel then asks for a block run that lies inside a
kept range, `image_fetch` copies it into kernel memory and returns 1 ("filled already"), so
nobody parks. A request that a kept range does not cover completely is fetched as before.
A kept range is dropped when all of it was taken; whatever is left is dropped
`ucos.profkeep=MS` after boot (default 3000).

How "one request" is made per source: a Blob, one Blob built from the slices and read with
one `arrayBuffer()`; HTTP Range, one request with a list of ranges, answered as
`multipart/byteranges` (parser in `boot/image.mjs`, 15 lines; the test server in
`tools/browser.mjs` answers it); the Node file, the ranges are read one after the other and
handed over after one turn of the event loop; IndexedDB, one transaction.

**Coalescing (`ucos.coalesce=1|2`).** Requests to the source are collected and sent as one
(`readMany`). 1: until the next microtask, which in practice is "what one program asked
for before it parked" (several spawns in a row). 2: until the next task (a MessageChannel
message in the page, `setImmediate` under Node), which also catches programs that the same
task woke up.

**A larger first read (`ucos.first=N`, `kernel/image.c`, 8 lines).** When nothing of a
file is in memory yet, the run of blocks that a read fetches is extended to N blocks (or
the end of the file). Later reads fetch what they touch, as before.

**Programs in idle time (`ucos.idle=MS`, needs `ucos.profile=NAME`).** MS after boot the
profile's `i` programs that are not compiled yet are read in one request and compiled one
per idle period (`requestIdleCallback` in the page, a 1 ms timer under Node).
`ucos.prefetch=0` turns the boot part of the profile off, so that this switch can be
measured alone.

**Sources for Task B (`boot/imagestore.mjs`, 118 lines; `?image=cache|opfs|idb`).** The
archive is kept by the browser between visits: in the Cache API as one Response, in the
origin private file system as one file, in IndexedDB as blocks of 64 KiB (a database of
its own, `ucos-image`). First visit: `initrd.tar.gz` is fetched, unpacked as it arrives
(`DecompressionStream`) and written without ever being whole in page memory. Reads: the
Cache API and OPFS give a Blob (`response.blob()`, `getFile()`), sliced like the Blob
source; IndexedDB reads blocks with one `getAll` per range.

**The index's tag, and the checks built on it.** `tools/mkindex.mjs` now writes the
archive's length and SHA-256 into the empty header that ends the index (the kernel stops at
its first byte, which stays 0). Three checks use it:
- `?image=range&check=etag`: every Range answer must say the tag's length in its
  `Content-Range` and carry an `ETag` that contains the first 32 digits of the tag's hash
  (`check=length`: the length only). An answer that fails is asked for once more with
  `cache: 'reload'`; if it fails again the read fails (`EIO`, or the program is killed).
  This needs a server whose ETag is made from the content. The test server does that with
  `--validators`.
- The stored sources keep the index they were filled for. Each visit asks the server for
  the index past the HTTP cache. Same hash in the tag: the stored bytes are used. Another
  hash: the archive is downloaded again, its length must be the tag's, and the new index
  is stored last. No answer: the stored index and bytes are used.
- `?image=range&httpcache` lets the browser's HTTP cache keep the Range answers (the test
  server sends `Cache-Control: max-age=3600` and the ETag for `initrd.tar`).

**Reference case (`?image=stream`).** The old mode, but the page never holds the archive:
a HEAD request gives the length, the unpacked stream goes chunk by chunk into kernel memory
(`boot_alloc`), the kernel's bytes and the archive are hashed with SHA-256 before `kmain`
(the archive as a view of kernel memory), the 64 bytes are given to the settings dialog
(`settingsDialog(..., buildIdGiven)`), and the page drops both. The 64 bytes were compared
with `sha256sum` of the two files in one run: equal.

**Tools.** `tools/browser.mjs`: `--validators`, `--coi` (cross-origin isolation, for a
5 microsecond clock in the page), `--preload=FILE` (a script before the page's own),
`--profile-dir=DIR` and `--port=N` (a second Chromium on the same profile and origin is a
later visit), `--no-network` (does not enable the DevTools Network domain), lists of
ranges, HEAD, a request log, and switches to make the server unreachable or serve another
image. `boot/page.mjs`: `window.ucosHook` (boot and log callbacks for the measuring script).

Assumptions made, all reversible: every name; the profile's format and that it sits in a
file of its own; that the host keeps the profile's bytes (they are not pushed into the
kernel before it asks); waiting for the profile before `kmain`; the 3 s keep time; that a
partly covered request is fetched whole; `setImmediate` under Node; one multipart request
for HTTP; the tag's place in the index; `max-age=3600`.

## 2. Is it the round trips? A count and a per-fetch time first

Three boots per kind and source in Chromium with ranged fill, no new switch, and the fetch
log on (`prototype_boot_chr_log.jsonl`; 14:51 to 15:10, load 4.2 to 5.9, so the first-frame
times are higher than in the rounds). "Time" of a fetch is from the kernel's request to the
moment the bytes are in kernel memory and `image_filled` is about to run.

| boot, up to | source | fetches into the kernel | bytes | time per fetch, ms, median of each run | sum of the fetch times, ms | programs read by the host | 
|---|---|---|---|---|---|---|
| terminal as pid 1, first frame | Blob | 10 | 166,001 | 0.57, 0.82, 0.62 | 5.9, 9.3, 7.8 | 2 (term, sh) |
| terminal as pid 1, first frame | Range | 10 | 166,001 | 5.17, 3.61, 4.52 | 53.1, 36.6, 44.4 | 2 |
| default desktop, first frame | Blob | 3 or 4 | 2,276 or 18,660 | 1.29, 1.12, 1.02 | 18.2, 3.4, 2.9 | 7 |
| default desktop, first frame | Range | 3 | 2,276 | 8.2, 12.3, 3.7 | 26.4, 33.9, 15.8 | 7 |
| shell on the console, first command | either | 0 | 0 | | | 1 (sh) |
| terminal as pid 1, whole boot (1.2 s after the first frame) | Blob | 25 | 429,451 | 0.53, 0.76, 0.69 | 14.9, 22.5, 19.8 | 3 |
| default desktop, whole boot | Blob | 31 | 480,227 | 1.03, 2.12, 1.75 | 92, 142, 150 (fetches of several programs overlap) | 10 |
| shell session with `cat` of the font | Blob | 41 | 2,573,377 | 0.68, 1.09, 1.42 | 29.3, 49.2, 62.2 | 3 |
| shell session with `cat` of the font | Range | 41 | 2,573,377 | 3.47, 3.36, 4.05 | 170, 146, 202 | 3 |

- The terminal as pid 1 makes 10 fetches before its first frame, one after the other (it
  is the only process), each a park and a wake. With a Blob they take 0.4 to 1.6 ms each
  and 5.9 to 9.3 ms together. The first frame was 15.7 to 25.6 ms after main in these runs;
  the terminal's own "fonts" figure, which holds most of the fetches, was 5.3 to 8.2 ms
  against about 0.7 ms in old mode. So the count and the per-fetch time do account for the
  gap that `prototype_combo.md` reports (7.3 to 12.6 ms): it is about ten round trips of
  half a millisecond and more, not 31 to 51.
- 31 is the count for the whole desktop boot up to idle (51 with 4 KiB blocks). Up to the
  desktop's FIRST frame only 3 or 4 fetches go into the kernel; 7 programs are read and
  compiled by then.
- Over HTTP Range on localhost one fetch takes 3 to 12 ms, so the same ten fetches cost
  37 to 53 ms and the first frame of the terminal came 51 to 65 ms after main.
- `cat` of the 2.57 MB font is 40 fetches because `cat` reads 64 KiB at a time. A wider
  first read does not change that; nothing in this prototype does.

## 3. Task A under Node (file source)

`prototype_boot_rounds_node.mjs`: 8 rounds, each mode once per round, order reversed every
other round, three boots per mode (`prototype_boot_boot_node.mjs` shell and desktop,
`prototype_boot_term_node.mjs` under `tools/shot.mjs --init=/bin/term`). 13:53 to 13:57,
load 3.23 to 3.97, no quiet lock, one gate per boot. Times in ms, best / median; in
brackets the ratio of bests and of medians to old and to r16; a star when both pass 5% the
same way. The shell boot now rests 800 ms after the first command in every mode (room for
the idle compile), otherwise the scripts are those of `prototype_combo.md`.

Modes (all with `ucos.image=ranged ucos.block=16384`, fonts per glyph, except old):

| Name | Switches |
|---|---|
| old | `ucos.font=whole`, image whole |
| r16 | nothing more |
| prof | `ucos.profile=K`, K the profile recorded for that boot (shell, term, desktop) |
| coal1, coal2 | `ucos.coalesce=1`, `=2` |
| first4, first16 | `ucos.first=4`, `=16` |
| idle | `ucos.profile=K ucos.prefetch=0 ucos.idle=300` |
| all | `ucos.profile=K-f4 ucos.coalesce=2 ucos.first=4 ucos.idle=300` (K-f4: recorded with `ucos.first=4`) |
| stale | a profile of another boot: the desktop's for the shell boot, the shell's for the terminal, the terminal's for the desktop |

**A1. Node, file source: times**

Rounds per mode: 8 to 8. Load 3.23 to 3.97.

| ms, best / median (ratio of bests, of medians to old; to r16; * = both beyond 5%) | old | r16 | prof | coal1 | coal2 | first4 | first16 | idle | all | stale |
|---|---|---|---|---|---|---|---|---|---|---|
| shell on the console: ran its first command, from before the kernel is read | 23.07 / 26.58 (r16 1.29, 1.27*) | 17.89 / 20.98 (old 0.78, 0.79*) | 17.98 / 19.91 (old 0.78, 0.75*) (r16 1.01, 0.95) | 17.42 / 24.01 (old 0.75, 0.90*) (r16 0.97, 1.14) | 20.42 / 23.26 (old 0.88, 0.88*) (r16 1.14, 1.11*) | 19.38 / 22.52 (old 0.84, 0.85*) (r16 1.08, 1.07*) | 20.00 / 23.70 (old 0.87, 0.89*) (r16 1.12, 1.13*) | 20.63 / 23.23 (old 0.89, 0.87*) (r16 1.15, 1.11*) | 19.86 / 22.02 (old 0.86, 0.83*) (r16 1.11, 1.05) | 21.55 / 24.89 (old 0.93, 0.94*) (r16 1.20, 1.19*) |
| default desktop: first frame, from before the kernel is read | 31.96 / 39.77 (r16 1.15, 1.23*) | 27.88 / 32.33 (old 0.87, 0.81*) | 31.51 / 35.27 (old 0.99, 0.89) (r16 1.13, 1.09*) | 26.96 / 34.00 (old 0.84, 0.85*) (r16 0.97, 1.05) | 27.69 / 32.56 (old 0.87, 0.82*) (r16 0.99, 1.01) | 24.56 / 33.53 (old 0.77, 0.84*) (r16 0.88, 1.04) | 33.27 / 35.92 (old 1.04, 0.90) (r16 1.19, 1.11*) | 33.05 / 37.07 (old 1.03, 0.93) (r16 1.19, 1.15*) | 33.23 / 39.08 (old 1.04, 0.98) (r16 1.19, 1.21*) | 32.22 / 36.95 (old 1.01, 0.93) (r16 1.16, 1.14*) |
| default desktop: the terminal drew its first screen | 202.99 / 218.39 (r16 1.07, 1.03) | 189.43 / 211.40 (old 0.93, 0.97) | 164.64 / 192.46 (old 0.81, 0.88*) (r16 0.87, 0.91*) | 186.69 / 207.00 (old 0.92, 0.95*) (r16 0.99, 0.98) | 186.62 / 202.18 (old 0.92, 0.93*) (r16 0.99, 0.96) | 176.74 / 200.91 (old 0.87, 0.92*) (r16 0.93, 0.95) | 196.51 / 215.72 (old 0.97, 0.99) (r16 1.04, 1.02) | 188.14 / 214.38 (old 0.93, 0.98) (r16 0.99, 1.01) | 187.11 / 206.35 (old 0.92, 0.94*) (r16 0.99, 0.98) | 193.96 / 199.64 (old 0.96, 0.91) (r16 1.02, 0.94) |
| terminal as pid 1: first frame, ms after main | 6.74 / 8.06 (r16 0.77, 0.79*) | 8.78 / 10.25 (old 1.30, 1.27*) | 7.55 / 9.60 (old 1.12, 1.19*) (r16 0.86, 0.94*) | 9.60 / 10.94 (old 1.42, 1.36*) (r16 1.09, 1.07*) | 10.28 / 11.64 (old 1.52, 1.44*) (r16 1.17, 1.14*) | 9.05 / 10.35 (old 1.34, 1.28*) (r16 1.03, 1.01) | 9.55 / 11.08 (old 1.42, 1.37*) (r16 1.09, 1.08*) | 9.46 / 10.81 (old 1.40, 1.34*) (r16 1.08, 1.06*) | 8.24 / 9.24 (old 1.22, 1.15*) (r16 0.94, 0.90*) | 8.99 / 9.60 (old 1.33, 1.19*) (r16 1.02, 0.94) |
| sort: first start | 2.64 / 3.14 (r16 0.85, 0.81*) | 3.10 / 3.89 (old 1.17, 1.24*) | 3.82 / 5.55 (old 1.45, 1.77*) (r16 1.23, 1.43*) | 3.26 / 4.30 (old 1.24, 1.37*) (r16 1.05, 1.11*) | 3.29 / 4.17 (old 1.25, 1.33*) (r16 1.06, 1.07*) | 3.16 / 3.37 (old 1.20, 1.07*) (r16 1.02, 0.87) | 3.29 / 4.50 (old 1.24, 1.44*) (r16 1.06, 1.16*) | 3.03 / 3.81 (old 1.15, 1.21*) (r16 0.98, 0.98) | 3.54 / 4.64 (old 1.34, 1.48*) (r16 1.14, 1.19*) | 3.96 / 5.82 (old 1.50, 1.86*) (r16 1.28, 1.50*) |
| sort: repeated start (best of 3 in the boot) | 0.37 / 0.44 (r16 1.11, 0.96) | 0.33 / 0.46 (old 0.90, 1.04) | 0.35 / 0.54 (old 0.93, 1.25) (r16 1.04, 1.19) | 0.34 / 0.41 (old 0.91, 0.94*) (r16 1.01, 0.90) | 0.34 / 0.38 (old 0.92, 0.87*) (r16 1.02, 0.83) | 0.32 / 0.36 (old 0.87, 0.83*) (r16 0.96, 0.80) | 0.33 / 0.46 (old 0.89, 1.06) (r16 0.99, 1.01) | 0.35 / 0.44 (old 0.95, 1.01) (r16 1.06, 0.97) | 0.33 / 0.37 (old 0.88, 0.85*) (r16 0.98, 0.81) | 0.35 / 0.48 (old 0.94, 1.11) (r16 1.04, 1.06) |
| cat of the 2,573,248-byte font: first | 0.54 / 0.68 (r16 0.10, 0.10*) | 5.54 / 6.75 (old 10.20, 9.99*) | 6.25 / 8.00 (old 11.51, 11.84*) (r16 1.13, 1.19*) | 6.16 / 7.23 (old 11.35, 10.71*) (r16 1.11, 1.07*) | 7.17 / 7.86 (old 13.21, 11.63*) (r16 1.29, 1.16*) | 5.77 / 6.57 (old 10.63, 9.73*) (r16 1.04, 0.97) | 6.01 / 7.39 (old 11.07, 10.95*) (r16 1.09, 1.10*) | 6.41 / 8.01 (old 11.81, 11.85*) (r16 1.16, 1.19*) | 6.95 / 7.81 (old 12.81, 11.56*) (r16 1.25, 1.16*) | 6.63 / 7.23 (old 12.22, 10.71*) (r16 1.20, 1.07*) |
| cat of the font: repeated (best of 3) | 0.46 / 0.56 (r16 1.02, 1.14) | 0.45 / 0.49 (old 0.98, 0.88) | 0.50 / 0.64 (old 1.08, 1.14*) (r16 1.10, 1.29*) | 0.44 / 0.55 (old 0.95, 0.98) (r16 0.96, 1.12) | 0.47 / 0.56 (old 1.01, 1.01) (r16 1.03, 1.15) | 0.46 / 0.55 (old 1.00, 0.99) (r16 1.01, 1.12) | 0.44 / 0.56 (old 0.96, 1.00) (r16 0.97, 1.14) | 0.54 / 0.65 (old 1.17, 1.17*) (r16 1.18, 1.33*) | 0.49 / 0.56 (old 1.07, 1.00) (r16 1.09, 1.14*) | 0.45 / 0.65 (old 0.97, 1.17) (r16 0.99, 1.33) |
| time the boot profile took before the kernel started (shell boot) | 0.00 / 0.00 | 0.00 / 0.00 | 3.17 / 3.58 | 0.00 / 0.00 | 0.00 / 0.00 | 0.00 / 0.00 | 0.00 / 0.00 | 0.99 / 1.15 | 3.46 / 3.63 | 4.83 / 5.38 |
| the same, desktop boot | 0.00 / 0.00 | 0.00 / 0.00 | 5.10 / 6.40 | 0.00 / 0.00 | 0.00 / 0.00 | 0.00 / 0.00 | 0.00 / 0.00 | 1.31 / 1.45 | 5.95 / 6.88 | 4.72 / 6.01 |
| the same, terminal as pid 1 | 0.00 / 0.00 | 0.00 / 0.00 | 4.53 / 5.52 | 0.00 / 0.00 | 0.00 / 0.00 | 0.00 / 0.00 | 0.00 / 0.00 | 1.13 / 1.32 | 4.70 / 5.77 | 3.73 / 4.37 |


**The noise floor of these rounds.** `first4` and `first16` cannot change the shell boot:
no fetch goes into the kernel before the first command, and the counts below are equal.
They read 1.07 to 1.13 against r16 in that row, with stars. So at this load the 5% rule lets
through differences of up to about 13% that are not there. I count a single-switch row
under Node only when it is beyond that.

Read with that:
- Terminal as pid 1, first frame: r16 is 27 to 30% later than old (8.78 / 10.25 against
  6.74 / 8.06), as before. With its profile 12 to 19% later than old (7.55 / 9.60), with all
  switches 15 to 22% (8.24 / 9.24). Against r16 that is 0.86, 0.94 and 0.94, 0.90: the right
  way, inside the noise floor. The stale profile, coalescing and the wider first read are
  inside it too. The profile's bytes took 4.5 / 5.5 ms to arrive before the kernel started,
  which this row (measured from the terminal's `main`) does not contain.
- Shell's first command and the desktop's first frame are measured from before the kernel
  is read, so they contain the profile's wait. Desktop first frame: prof 1.13, 1.09 against
  r16 (at the floor), all 1.19, 1.21, idle 1.19, 1.15, stale 1.16, 1.14, first16 1.19, 1.11.
  All on the slow side: nothing here made the desktop's first frame earlier under Node. The desktop
  makes only 3 or 4 fetches into the kernel before its first frame (section 2), and the
  profile holds the kernel back for 5.1 / 6.4 ms to bring 1.14 MB.
- First start of `sort`: 17 to 24% slower in r16 than old, as before. The idle compile does
  not change it (0.98, 0.98 against r16) although `sort` was compiled before it was started
  (6 programs compiled ahead in idle time, `sort` among them). With the boot part of a
  profile on, the same row read 23 to 50% slower than r16 (prof 1.23, 1.43; stale 1.28,
  1.50; all 1.14, 1.19). The profile is finished long before `sort` starts and I have no
  mechanism for that; it is left as measured. What is left of a first start is not the
  read and not `WebAssembly.compile`: V8 compiles a function when it is first called, and
  `sort` still reads `/etc/passwd` through one fetch.
- First `cat` of the font: 10 times old in every ranged mode (5.5 to 7.2 ms against 0.54).
  No switch changes it: 42 fetches become 39 with `ucos.first=16`.
- Repeated starts and repeated reads: no difference beyond the floor.

Requests and bytes (identical in all 8 rounds unless a range is given):

**A2. Node, file source: requests to the source and bytes**

|  | old | r16 | prof | coal1 | coal2 | first4 | first16 | idle | all | stale |
|---|---|---|---|---|---|---|---|---|---|---|
| shell booted: requests to the source | 0 | 1 | 1 | 1 | 1 | 1 | 1 | 1 | 1 | 1 |
| shell booted: bytes | 0 | 140,131 | 140,131 | 140,131 | 140,131 | 140,131 | 140,131 | 140,131 | 140,131 | 1,143,268 |
| shell booted: fetches the kernel asked for (block runs) | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| shell booted: programs compiled | 0 | 1 | 0 | 1 | 1 | 1 | 1 | 1 | 0 | 0 |
| shell, 800 ms later: requests; bytes | 0; 0 | 1; 140131 | 1; 140131 | 1; 140131 | 1; 140131 | 1; 140131 | 1; 140131 | 2; 464597 | 2; 464597 | 1; 1143268 |
| shell, 800 ms later: programs compiled ahead in idle time; bytes | 0; 0 | 0; 0 | 0; 0 | 0; 0 | 0; 0 | 0; 0 | 0; 0 | 6; 324466 | 6; 324466 | 0; 0 |
| end of the shell session (sort, cc, cat, the font, cp, cmp, ls): requests | 0 | 48 | 48 | 48 | 48 | 48 | 45 | 44 | 44 | 45 |
| end of the shell session: bytes | 0 | 3,037,974 | 3,037,974 | 3,037,974 | 3,037,974 | 3,037,974 | 3,037,974 | 3,065,046 | 3,065,046 | 3,959,759 |
| end of the shell session: fetches the kernel asked for | 0 | 42 | 42 | 42 | 42 | 42 | 39 | 42 | 42 | 42 |
| end of the shell session: requests saved by coalescing | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| end of the shell session: compiled ahead and never started | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 1 | 1 | 8 |
| end of the shell session: profile bytes for the kernel brought; still held by the host, not taken | 0; 0 | 0; 0 | 0; 0 | 0; 0 | 0; 0 | 0; 0 | 0; 0 | 0; 0 | 0; 0 | 480227; 414562 |

**A2. Node: the same for the default desktop (at the end of the first burst of frames)**

|  | old | r16 | prof | coal1 | coal2 | first4 | first16 | idle | all | stale |
|---|---|---|---|---|---|---|---|---|---|---|
| requests to the source | 0 | 41 | 1 | 35 (35 to 36) | 27 (26 to 28) | 38 | 22 | 42 | 2 | 14 |
| bytes | 0 | 1,143,268 | 1,143,268 | 1,143,268 | 1,143,268 | 1,176,036 | 1,487,332 | 1,330,941 | 1,363,709 | 1,143,268 |
| fetches the kernel asked for (block runs) | 0 | 31 | 31 | 31 | 31 | 28 | 12 | 31 | 28 | 31 |
| bytes of them | 0 | 480,227 | 480,227 | 480,227 | 480,227 | 512,995 | 824,291 | 480,227 | 512,995 | 480,227 |
| of those answered from the profile, without parking | 0 | 0 | 31 | 0 | 0 | 0 | 0 | 0 | 28 | 25 |
| requests saved by coalescing | 0 | 0 | 0 | 5 (5 to 6) | 14 (13 to 15) | 0 | 0 | 0 | 0 | 0 |
| programs compiled | 0 | 10 | 10 | 10 | 10 | 10 | 10 | 10 | 10 | 10 |
| profile: bytes brought for the kernel; not taken so far | 0; 0 | 0; 0 | 480227; 0 | 0; 0 | 0; 0 | 0; 0 | 0; 0 | 0; 0 | 512995; 0 | 429451; 0 |
| profile: programs compiled ahead; started | 0; 0 | 0; 0 | 10; 10 | 0; 0 | 0; 0 | 0; 0 | 0; 0 | 0; 0 | 10; 10 | 3; 3 |
| kernel wasm memory | 23,003,136 | 10,027,008 | 10,027,008 | 10,027,008 | 10,027,008 | 10,027,008 | 11,075,584 | 10,027,008 | 10,027,008 | 10,027,008 |
| image bytes held in blocks | 0 | 480,227 | 480,227 | 480,227 | 480,227 | 512,995 | 824,291 | 480,227 | 512,995 | 480,227 |

**A2. Node: the same for the terminal as pid 1 (600 ms after its first frame)**

|  | old | r16 | prof | coal1 | coal2 | first4 | first16 | idle | all | stale |
|---|---|---|---|---|---|---|---|---|---|---|
| requests to the source | 0 | 28 | 1 | 28 | 28 | 25 | 12 | 29 | 2 | 28 |
| bytes | 0 | 712,584 | 712,584 | 712,584 | 712,584 | 745,352 | 1,105,800 | 777,618 | 810,386 | 712,584 |
| fetches the kernel asked for (block runs) | 0 | 25 | 25 | 25 | 25 | 22 | 9 | 25 | 22 | 25 |
| bytes of them | 0 | 429,451 | 429,451 | 429,451 | 429,451 | 462,219 | 822,667 | 429,451 | 462,219 | 429,451 |
| of those answered from the profile | 0 | 0 | 25 | 0 | 0 | 0 | 0 | 0 | 22 | 0 |
| profile: bytes brought for the kernel; not taken so far | 0; 0 | 0; 0 | 429451; 0 | 0; 0 | 0; 0 | 0; 0 | 0; 0 | 0; 0 | 462219; 0 | 0; 0 |
| profile: programs compiled ahead; started | 0; 0 | 0; 0 | 3; 3 | 0; 0 | 0; 0 | 0; 0 | 0; 0 | 0; 0 | 3; 3 | 1; 1 |
| kernel wasm memory | 18,808,832 | 5,832,704 | 5,832,704 | 5,832,704 | 5,832,704 | 5,832,704 | 6,881,280 | 5,832,704 | 5,832,704 | 5,832,704 |
| image bytes held in blocks | 0 | 429,451 | 429,451 | 429,451 | 429,451 | 462,219 | 822,667 | 429,451 | 462,219 | 429,451 |
| terminal memory | 9,568,256 | 9,043,968 | 9,043,968 | 9,043,968 | 9,043,968 | 9,043,968 | 9,043,968 | 9,043,968 | 9,043,968 | 9,043,968 |


- The profile turns 41 requests into 1 for the desktop and 28 into 1 for the terminal, for
  the same bytes. With all switches the desktop boot is 2 requests (the profile, and the
  idle programs) and 220,441 bytes more (8 programs compiled ahead, 32,768 more font bytes).
- Coalescing alone: 41 to 35 (by microtask) or 27 (by task) at the desktop, nothing for
  the terminal as pid 1 and nothing in the shell session (one program at a time).
- `ucos.first=4`: 41 to 38 requests and 32,768 bytes more. `ucos.first=16`: 41 to 22 and
  344,064 bytes more, held in the kernel.
- Stale profiles. Shell boot with the desktop's profile: 1,143,268 bytes read for a boot
  that needs 140,131, 9 programs compiled that the shell session never starts (8 at its
  end), 414,562 bytes for the kernel held by the host until they are dropped after 3 s.
  Terminal with the shell's profile: nothing gained, nothing lost (28 requests as r16).
  Desktop with the terminal's profile: 41 requests become 14. No run failed with a stale
  profile, in any round or suite.

Memory at the three stages. Shell: the 8 rounds. Desktop and session:
`prototype_boot_mem_node.mjs` (the stages of `prototype_combo_mem.mjs`), 3 runs per mode
(stale 2), load 3.6 to 9.5.

**A3. Node: memory at the shell stage (after one echo)**

|  | old | r16 | prof | coal1 | coal2 | first4 | first16 | idle | all | stale |
|---|---|---|---|---|---|---|---|---|---|---|
| kernel wasm memory | 16,121,856 | 3,145,728 | 3,145,728 | 3,145,728 | 3,145,728 | 3,145,728 | 3,145,728 | 3,145,728 | 3,145,728 | 3,145,728 |
| kernel heap in use | 14,074,176 | 1,272,768 | 1,272,800 | 1,272,800 | 1,272,800 | 1,272,800 | 1,272,800 | 1,272,864 | 1,272,896 | 1,272,800 |
| sum of all process memories | 1,179,648 | 1,179,648 | 1,179,648 | 1,179,648 | 1,179,648 | 1,179,648 | 1,179,648 | 1,179,648 | 1,179,648 | 1,179,648 |
| kernel + processes | 17,301,504 | 4,325,376 | 4,325,376 | 4,325,376 | 4,325,376 | 4,325,376 | 4,325,376 | 4,325,376 | 4,325,376 | 4,325,376 |
| Node resident memory after gc() | 91,320,320 (90,816,512 to 91,619,328) | 66,156,544 (66,002,944 to 66,473,984) | 66,316,288 (64,499,712 to 66,633,728) | 66,430,976 (64,798,720 to 66,646,016) | 66,269,184 (65,974,272 to 66,756,608) | 66,070,528 (64,798,720 to 66,539,520) | 66,013,184 (64,708,608 to 66,379,776) | 66,041,856 (64,327,680 to 66,551,808) | 66,074,624 (64,991,232 to 66,347,008) | 67,874,816 (66,629,632 to 68,358,144) |

**A3. Node: memory at the stage "default desktop" (2 runs per mode)**

|  | old | r16 | prof | coal1 | coal2 | first4 | first16 | idle | all | stale |
|---|---|---|---|---|---|---|---|---|---|---|
| kernel wasm memory | 23,003,136 | 10,027,008 | 10,027,008 | 10,027,008 | 10,027,008 | 10,027,008 | 11,075,584 | 10,027,008 | 10,027,008 | 10,027,008 |
| kernel heap in use | 21,133,024 | 8,813,584 | 8,813,616 | 8,813,616 | 8,813,616 | 8,846,336 | 9,157,376 | 8,813,680 | 8,846,432 | 8,813,616 |
| sum of all process memories | 28,508,160 | 24,313,856 | 24,051,712 | 24,313,856 | 24,313,856 | 24,313,856 | 24,313,856 | 24,313,856 | 24,051,712 | 24,379,392 |
| kernel + processes | 51,511,296 | 34,340,864 | 34,078,720 | 34,340,864 | 34,340,864 | 34,340,864 | 35,389,440 | 34,340,864 | 34,078,720 | 34,406,400 |
| image bytes held in kernel blocks | 0 | 480,227 | 480,227 | 480,227 | 480,227 | 512,995 | 824,291 | 480,227 | 512,995 | 480,227 |
| fetches the kernel asked for; bytes | 0; 0 | 31; 480227 | 31; 480227 | 31; 480227 | 31; 480227 | 28; 512995 | 12; 824291 | 31; 480227 | 28; 512995 | 31; 480227 |
| requests to the source; bytes | 0; 0 | 41; 1143268 | 1; 1143268 | 35; 1143268 | 27; 1143268 (2 runs) / 28; 1143268 (1 runs) | 38; 1176036 | 22; 1487332 | 42; 1330941 | 2; 1363709 | 14; 1143268 |
| requests saved by coalescing | 0 | 0 | 0 | 6 | 14 (13 to 14) | 0 | 0 | 0 | 0 | 0 |
| profile bytes still held by the host (dropped 3 s after boot); dropped unused | 0; -1 | 0; -1 | 0; 0 | 0; -1 | 0; -1 | 0; -1 | 0; -1 | 0; 0 | 0; 0 | 0; 0 |
| programs compiled (modules in the cache) | 10 | 10 | 10 | 10 | 10 | 10 | 10 | 18 | 18 | 10 |
| compiled ahead and not started | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 8 | 8 | 0 |
| Node resident memory after gc() | 122,130,432 (120,713,216 to 123,240,448) | 105,906,176 (105,832,448 to 106,311,680) | 105,447,424 (105,132,032 to 105,967,616) | 105,791,488 (105,734,144 to 106,160,128) | 106,037,248 (104,493,056 to 106,610,688) | 106,016,768 (105,824,256 to 106,373,120) | 106,045,440 (105,848,832 to 106,618,880) | 104,906,752 (103,079,936 to 105,762,816) | 105,099,264 (104,878,080 to 106,405,888) | 105,564,160 (105,279,488 to 105,848,832) |

**A3. Node: memory at the stage "session (three terminals, ls bc seq sort head grep wc, man sh)" (2 runs per mode)**

|  | old | r16 | prof | coal1 | coal2 | first4 | first16 | idle | all | stale |
|---|---|---|---|---|---|---|---|---|---|---|
| kernel wasm memory | 25,100,288 | 13,172,736 | 13,172,736 | 13,172,736 | 13,172,736 | 13,172,736 | 13,172,736 | 13,172,736 | 13,172,736 | 13,172,736 |
| kernel heap in use | 23,363,808 | 11,070,176 | 11,070,208 (11,070,192 to 11,070,208) | 11,070,208 | 11,070,208 | 11,102,928 | 11,397,568 | 11,070,272 (11,070,256 to 11,070,272) | 11,103,024 (11,103,008 to 11,103,024) | 11,070,208 |
| sum of all process memories | 41,877,504 | 34,078,720 | 33,816,576 | 34,078,720 | 34,078,720 | 34,078,720 | 34,078,720 (32,571,392 to 34,078,720) | 34,078,720 | 33,816,576 | 34,144,256 |
| kernel + processes | 66,977,792 | 47,251,456 | 46,989,312 | 47,251,456 | 47,251,456 | 47,251,456 | 47,251,456 (45,744,128 to 47,251,456) | 47,251,456 | 46,989,312 | 47,316,992 |
| image bytes held in kernel blocks | 0 | 505,805 | 505,805 | 505,805 | 505,805 | 538,573 | 833,485 | 505,805 | 538,573 | 505,805 |
| fetches the kernel asked for; bytes | 0; 0 | 33; 505805 | 33; 505805 | 33; 505805 | 33; 505805 | 30; 538573 | 13; 833485 | 33; 505805 | 30; 538573 | 33; 505805 |
| requests to the source; bytes | 0; 0 | 51; 1356519 | 11; 1356519 | 43; 1356519 | 35; 1356519 (2 runs) / 36; 1356519 (1 runs) | 48; 1389287 | 31; 1684199 | 44; 1356519 | 4; 1389287 | 24; 1356519 |
| requests saved by coalescing | 0 | 0 | 0 | 8 | 16 (15 to 16) | 0 | 0 | 0 | 0 | 0 |
| profile bytes still held by the host (dropped 3 s after boot); dropped unused | 0; -1 | 0; -1 | 0; 0 | 0; -1 | 0; -1 | 0; -1 | 0; -1 | 0; 0 | 0; 0 | 0; 0 |
| programs compiled (modules in the cache) | 18 | 18 | 18 | 18 | 18 | 18 | 18 | 18 | 18 | 18 |
| compiled ahead and not started | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| Node resident memory after gc() | 141,914,112 (140,255,232 to 143,765,504) | 122,667,008 (122,347,520 to 123,420,672) | 121,974,784 (121,499,648 to 122,220,544) | 123,355,136 (121,057,280 to 124,485,632) | 121,884,672 (121,851,904 to 122,118,144) | 122,535,936 (122,101,760 to 122,781,696) | 124,633,088 (116,948,992 to 124,952,576) | 121,847,808 (121,008,128 to 121,925,632) | 122,929,152 (121,851,904 to 126,599,168) | 123,174,912 (122,331,136 to 124,018,688) |


- Kernel memory and total wasm memory are those of r16 in every mode, with two exceptions.
  `ucos.first=16`: kernel memory 11,075,584 against 10,027,008 at the desktop (344,064 more
  bytes held; the memory grew one step of 1 MiB). With a profile the sum of process
  memories is 262,144 lower at the desktop and the session (24,051,712 against 24,313,856)
  in every run: one program grew one step less. Which program was not looked up.
- Nothing of a matched profile is left with the host at the desktop stage (0 bytes held,
  0 dropped unused).
- Resident memory of Node does not separate the ranged modes (104.9 to 106.0 MB medians at
  the desktop, ranges overlap).

## 4. Task A in Chromium (Blob and Range sources)

Headless Chromium 158, `tools/browser.mjs --coi --preload=proto/chr_preload.js`, 127.0.0.1.
One boot per fresh Chromium and fresh profile. The page times itself through
`window.ucosHook` (the page's boot marks, and for the shell boot the console), on the
5 microsecond clock of a cross-origin isolated page. `old` is the page as on `8ec4882`
with `ucos.font=whole`.

**What was run, and what was cut.** The plan was 7 rounds of all ten modes with both
sources (399 boots). It started at 16:45. At 17:47 it stood at 87 boots: the machine was at
load 5 to 19 and the gate passed about once in three minutes. I cut it to five modes (old,
r16, prof, all, stale) and ran those to 7 or 8 rounds each (19:40). The single switches
(coal1, coal2, first4, first16, idle) have 1 or 2 rounds in Chromium, which is not enough
for the rule; their rows are in `prototype_boot_tables.md` and are not read here. Load
during the boots that count: 4.08 to 20.23. No quiet lock. Medians moved a lot; the bests
are steadier.

**A4. Chromium headless, Blob source: times**

old is the page as on 8ec4882 with ucos.font=whole (image unpacked into an array). Rounds per mode: old 8, r16 8, prof 8, coal1 2, coal2 2, first4 2, first16 1, idle 1, all 7, stale 7. Load 4.08 to 10.94. The clock of a cross-origin isolated page (5 microseconds).

| ms, best / median (ratio of bests, of medians to old; to r16; * = both beyond 5%) | old | r16 | prof | all | stale |
|---|---|---|---|---|---|
| shell on the console: ran its first command, ms since navigation | 515.06 / 678.19 (r16 0.94, 0.92*) | 549.37 / 739.12 (old 1.07, 1.09*) | 608.33 / 731.61 (old 1.18, 1.08*) (r16 1.11, 0.99) | 580.98 / 731.41 (old 1.13, 1.08*) (r16 1.06, 0.99) | 588.38 / 785.94 (old 1.14, 1.16*) (r16 1.07, 1.06*) |
| the same, from the "fetched" mark (kernel and image or index in hand) | 89.17 / 133.17 (r16 1.06, 1.17*) | 84.05 / 113.39 (old 0.94, 0.85*) | 104.25 / 138.38 (old 1.17, 1.04) (r16 1.24, 1.22*) | 92.27 / 121.62 (old 1.03, 0.91) (r16 1.10, 1.07*) | 108.48 / 129.59 (old 1.22, 0.97) (r16 1.29, 1.14*) |
| default desktop: first frame, ms since navigation | 531.30 / 744.03 (r16 0.85, 0.94*) | 628.55 / 788.39 (old 1.18, 1.06*) | 617.50 / 778.46 (old 1.16, 1.05) (r16 0.98, 0.99) | 625.55 / 830.73 (old 1.18, 1.12*) (r16 1.00, 1.05) | 740.23 / 793.54 (old 1.39, 1.07*) (r16 1.18, 1.01) |
| the same, from the "fetched" mark | 96.56 / 157.31 (r16 0.81, 0.99) | 118.80 / 158.65 (old 1.23, 1.01) | 134.97 / 177.10 (old 1.40, 1.13*) (r16 1.14, 1.12*) | 141.16 / 201.15 (old 1.46, 1.28*) (r16 1.19, 1.27*) | 140.95 / 173.61 (old 1.46, 1.10*) (r16 1.19, 1.09*) |
| the same, from the "kernelUp" mark | 26.64 / 39.75 (r16 0.79, 0.85*) | 33.77 / 46.50 (old 1.27, 1.17*) | 38.33 / 53.71 (old 1.44, 1.35*) (r16 1.14, 1.16*) | 40.09 / 54.09 (old 1.51, 1.36*) (r16 1.19, 1.16*) | 37.24 / 51.21 (old 1.40, 1.29*) (r16 1.10, 1.10*) |
| terminal as pid 1: first frame, ms after main (its own clock) | 8.96 / 13.01 (r16 0.52, 0.53*) | 17.09 / 24.34 (old 1.91, 1.87*) | 9.89 / 15.93 (old 1.10, 1.22*) (r16 0.58, 0.65*) | 9.44 / 15.59 (old 1.05, 1.20*) (r16 0.55, 0.64*) | 16.84 / 21.65 (old 1.88, 1.66*) (r16 0.99, 0.89) |
| terminal as pid 1: its first-frame line reached the page, from the "fetched" mark | 85.84 / 139.41 (r16 0.73, 0.99) | 117.05 / 141.43 (old 1.36, 1.01) | 129.11 / 149.14 (old 1.50, 1.07*) (r16 1.10, 1.05*) | 111.85 / 165.78 (old 1.30, 1.19*) (r16 0.96, 1.17) | 122.70 / 144.08 (old 1.43, 1.03) (r16 1.05, 1.02) |
| sort: first start | 3.77 / 7.11 (r16 0.53, 0.52*) | 7.13 / 13.62 (old 1.89, 1.91*) | 9.66 / 12.15 (old 2.56, 1.71*) (r16 1.35, 0.89) | 5.66 / 8.12 (old 1.50, 1.14*) (r16 0.79, 0.60*) | 5.54 / 7.30 (old 1.47, 1.03) (r16 0.78, 0.54*) |
| sort: repeated start (best of 3) | 1.22 / 1.82 (r16 0.94, 1.10) | 1.30 / 1.66 (old 1.06, 0.91) | 1.41 / 1.76 (old 1.16, 0.97) (r16 1.09, 1.06*) | 1.04 / 1.47 (old 0.86, 0.81*) (r16 0.81, 0.89*) | 1.09 / 1.41 (old 0.90, 0.78*) (r16 0.85, 0.85*) |
| cat of the 2,573,248-byte font: first | 1.63 / 3.24 (r16 0.05, 0.07*) | 30.88 / 47.31 (old 18.94, 14.61*) | 34.67 / 50.62 (old 21.27, 15.64*) (r16 1.12, 1.07*) | 34.45 / 51.75 (old 21.13, 15.98*) (r16 1.12, 1.09*) | 34.78 / 44.09 (old 21.33, 13.62*) (r16 1.13, 0.93) |
| cat of the font: repeated (best of 3) | 1.45 / 2.13 (r16 1.05, 1.33) | 1.39 / 1.60 (old 0.96, 0.75) | 1.73 / 2.01 (old 1.19, 0.94) (r16 1.24, 1.26*) | 1.26 / 1.95 (old 0.86, 0.91*) (r16 0.90, 1.22) | 1.56 / 1.86 (old 1.07, 0.87) (r16 1.12, 1.16*) |
| "fetched" mark, ms since navigation (desktop boot) | 428.36 / 568.10 (r16 0.87, 0.92*) | 494.42 / 615.62 (old 1.15, 1.08*) | 482.53 / 609.68 (old 1.13, 1.07*) (r16 0.98, 0.99) | 484.39 / 624.78 (old 1.13, 1.10*) (r16 0.98, 1.01) | 538.83 / 612.49 (old 1.26, 1.08*) (r16 1.09, 0.99) |
| time the boot profile took before the kernel started (desktop boot) | 0.00 / 0.00 | 0.00 / 0.00 | 22.06 / 30.43 | 21.71 / 33.47 | 16.99 / 26.37 |
| of which the request for the profile's text (desktop boot) | 0.00 / 0.00 | 0.00 / 0.00 | 7.52 / 9.93 | 6.81 / 10.62 | 7.94 / 11.10 |
| time the boot profile took before the kernel started (terminal as pid 1) | 0.00 / 0.00 | 0.00 / 0.00 | 20.05 / 28.92 | 16.78 / 29.99 | 11.58 / 13.96 |
| of which the request for the profile's text (terminal as pid 1) | 0.00 / 0.00 | 0.00 / 0.00 | 8.85 / 11.65 | 6.94 / 14.80 | 7.94 / 10.03 |
| "kernelUp" mark minus "fetched" mark (terminal as pid 1) | 70.15 / 115.28 (r16 0.78, 1.10) | 90.15 / 104.84 (old 1.29, 0.91) | 110.10 / 128.68 (old 1.57, 1.12*) (r16 1.22, 1.23*) | 92.57 / 139.18 (old 1.32, 1.21*) (r16 1.03, 1.33) | 92.51 / 104.73 (old 1.32, 0.91) (r16 1.03, 1.00) |
| terminal as pid 1: its first-frame line reached the page, from the "kernelUp" mark | 15.70 / 22.52 (r16 0.59, 0.63*) | 26.58 / 35.98 (old 1.69, 1.60*) | 15.49 / 24.34 (old 0.99, 1.08) (r16 0.58, 0.68*) | 15.05 / 23.67 (old 0.96, 1.05) (r16 0.57, 0.66*) | 26.61 / 33.62 (old 1.70, 1.49*) (r16 1.00, 0.93) |


**A4. Chromium headless, HTTP Range source: times**

old is the page as on 8ec4882 with ucos.font=whole (image unpacked into an array). Rounds per mode: old 8, r16 8, prof 8, coal1 2, coal2 2, first4 1, first16 1, idle 1, all 7, stale 7. Load 4.15 to 20.23. The clock of a cross-origin isolated page (5 microseconds).

| ms, best / median (ratio of bests, of medians to old; to r16; * = both beyond 5%) | old | r16 | prof | all | stale |
|---|---|---|---|---|---|
| shell on the console: ran its first command, ms since navigation | 515.06 / 678.19 (r16 1.30, 1.39*) | 395.28 / 488.61 (old 0.77, 0.72*) | 412.68 / 474.98 (old 0.80, 0.70*) (r16 1.04, 0.97) | 396.59 / 499.07 (old 0.77, 0.74*) (r16 1.00, 1.02) | 409.65 / 548.75 (old 0.80, 0.81*) (r16 1.04, 1.12) |
| the same, from the "fetched" mark (kernel and image or index in hand) | 89.17 / 133.17 (r16 0.80, 0.92*) | 111.26 / 145.06 (old 1.25, 1.09*) | 112.76 / 139.77 (old 1.26, 1.05) (r16 1.01, 0.96) | 94.88 / 117.81 (old 1.06, 0.88) (r16 0.85, 0.81*) | 114.59 / 190.65 (old 1.29, 1.43*) (r16 1.03, 1.31) |
| default desktop: first frame, ms since navigation | 531.30 / 744.03 (r16 1.29, 1.46*) | 411.44 / 509.02 (old 0.77, 0.68*) | 409.86 / 565.78 (old 0.77, 0.76*) (r16 1.00, 1.11) | 486.88 / 549.87 (old 0.92, 0.74*) (r16 1.18, 1.08*) | 486.20 / 548.21 (old 0.92, 0.74*) (r16 1.18, 1.08*) |
| the same, from the "fetched" mark | 96.56 / 157.31 (r16 0.70, 0.82*) | 138.62 / 192.48 (old 1.44, 1.22*) | 135.89 / 206.54 (old 1.41, 1.31*) (r16 0.98, 1.07) | 150.59 / 199.23 (old 1.56, 1.27*) (r16 1.09, 1.04) | 149.05 / 200.62 (old 1.54, 1.28*) (r16 1.08, 1.04) |
| the same, from the "kernelUp" mark | 26.64 / 39.75 (r16 0.48, 0.55*) | 55.15 / 72.79 (old 2.07, 1.83*) | 41.39 / 55.79 (old 1.55, 1.40*) (r16 0.75, 0.77*) | 47.07 / 50.22 (old 1.77, 1.26*) (r16 0.85, 0.69*) | 47.73 / 63.23 (old 1.79, 1.59*) (r16 0.87, 0.87*) |
| terminal as pid 1: first frame, ms after main (its own clock) | 8.96 / 13.01 (r16 0.21, 0.20*) | 42.34 / 65.19 (old 4.73, 5.01*) | 9.95 / 14.83 (old 1.11, 1.14*) (r16 0.24, 0.23*) | 9.03 / 10.39 (old 1.01, 0.80) (r16 0.21, 0.16*) | 44.80 / 69.98 (old 5.00, 5.38*) (r16 1.06, 1.07*) |
| terminal as pid 1: its first-frame line reached the page, from the "fetched" mark | 85.84 / 139.41 (r16 0.66, 0.74*) | 131.02 / 187.21 (old 1.53, 1.34*) | 111.91 / 155.34 (old 1.30, 1.11*) (r16 0.85, 0.83*) | 115.49 / 126.17 (old 1.35, 0.91) (r16 0.88, 0.67*) | 146.95 / 230.95 (old 1.71, 1.66*) (r16 1.12, 1.23*) |
| sort: first start | 3.77 / 7.11 (r16 0.30, 0.30*) | 12.67 / 23.70 (old 3.37, 3.33*) | 15.48 / 17.43 (old 4.11, 2.45*) (r16 1.22, 0.74) | 7.32 / 12.62 (old 1.95, 1.77*) (r16 0.58, 0.53*) | 8.69 / 8.90 (old 2.31, 1.25*) (r16 0.69, 0.38*) |
| sort: repeated start (best of 3) | 1.22 / 1.82 (r16 1.00, 1.14) | 1.22 / 1.59 (old 1.00, 0.88) | 1.23 / 1.59 (old 1.01, 0.88) (r16 1.01, 1.00) | 0.96 / 1.35 (old 0.79, 0.74*) (r16 0.79, 0.85*) | 0.91 / 1.08 (old 0.75, 0.59*) (r16 0.75, 0.68*) |
| cat of the 2,573,248-byte font: first | 1.63 / 3.24 (r16 0.01, 0.01*) | 138.38 / 217.86 (old 84.89, 67.29*) | 147.24 / 219.41 (old 90.33, 67.77*) (r16 1.06, 1.01) | 165.13 / 196.75 (old 101.31, 60.77*) (r16 1.19, 0.90) | 133.35 / 172.52 (old 81.81, 53.29*) (r16 0.96, 0.79) |
| cat of the font: repeated (best of 3) | 1.45 / 2.13 (r16 1.01, 1.05) | 1.43 / 2.02 (old 0.99, 0.95) | 1.63 / 1.94 (old 1.12, 0.91) (r16 1.14, 0.96) | 1.56 / 1.79 (old 1.07, 0.84) (r16 1.09, 0.88) | 1.39 / 2.23 (old 0.96, 1.04) (r16 0.97, 1.10) |
| "fetched" mark, ms since navigation (desktop boot) | 428.36 / 568.10 (r16 1.57, 1.79*) | 272.82 / 316.88 (old 0.64, 0.56*) | 266.34 / 357.73 (old 0.62, 0.63*) (r16 0.98, 1.13) | 311.62 / 353.36 (old 0.73, 0.62*) (r16 1.14, 1.12*) | 307.89 / 347.59 (old 0.72, 0.61*) (r16 1.13, 1.10*) |
| time the boot profile took before the kernel started (desktop boot) | 0.00 / 0.00 | 0.00 / 0.00 | 22.78 / 34.82 | 23.48 / 35.34 | 22.99 / 24.73 |
| of which the request for the profile's text (desktop boot) | 0.00 / 0.00 | 0.00 / 0.00 | 7.53 / 13.93 | 6.98 / 11.29 | 9.24 / 11.27 |
| time the boot profile took before the kernel started (terminal as pid 1) | 0.00 / 0.00 | 0.00 / 0.00 | 20.99 / 29.35 | 21.14 / 26.38 | 14.49 / 29.17 |
| of which the request for the profile's text (terminal as pid 1) | 0.00 / 0.00 | 0.00 / 0.00 | 7.48 / 11.69 | 7.38 / 9.57 | 7.54 / 17.90 |
| "kernelUp" mark minus "fetched" mark (terminal as pid 1) | 70.15 / 115.28 (r16 0.89, 1.08) | 78.75 / 107.19 (old 1.12, 0.93) | 96.29 / 132.83 (old 1.37, 1.15*) (r16 1.22, 1.24*) | 99.63 / 111.09 (old 1.42, 0.96) (r16 1.27, 1.04) | 89.20 / 144.57 (old 1.27, 1.25*) (r16 1.13, 1.35*) |
| terminal as pid 1: its first-frame line reached the page, from the "kernelUp" mark | 15.70 / 22.52 (r16 0.30, 0.28*) | 52.27 / 79.26 (old 3.33, 3.52*) | 15.62 / 22.00 (old 1.00, 0.98) (r16 0.30, 0.28*) | 14.96 / 15.86 (old 0.95, 0.70) (r16 0.29, 0.20*) | 55.79 / 86.38 (old 3.55, 3.84*) (r16 1.07, 1.09*) |


Two marks need a word. "fetched": the kernel's bytes and the image (Blob: downloaded and
unpacked; Range: the index only) are in hand. "kernelUp": `boot()` returned, which is after
the profile's wait and `kmain`.

By the rule (both ratios beyond 5%), Blob source, against r16:
- Terminal as pid 1, first frame after main: r16 is 91% and 87% later than old
  (17.09 / 24.34 against 8.96 / 13.01; the follow-up of `prototype_combo.md` had 71 to 75%).
  With its profile 9.89 / 15.93 (0.58, 0.65 of r16; 1.10, 1.22 of old). With all switches
  9.44 / 15.59. With a stale profile as r16.
- That gain is paid before the kernel starts. The profile took 20.1 / 28.9 ms there (16.8
  to 22.1 best over the modes and boots), of which 7 to 9 ms best were the request for the
  profile's text (a file of 596 to 861 bytes) and the rest the one read of the Blob. From
  the "fetched" mark to the terminal's first-frame line the page took 117.1 / 141.4 ms in
  r16 and 129.1 / 149.1 with the profile (1.10, 1.05: later). So on a Blob the profile moves
  the wait from after `main` to before `kmain` and adds to it.
- Desktop, first frame from "fetched": prof 1.14, 1.12 of r16, all 1.19, 1.27, stale 1.19,
  1.09. Later in each case, by 16 to 22 ms on the bests. From "kernelUp" also later (1.14,
  1.16). The desktop has few fetches before its first frame to save.
- Shell's first command from "fetched": prof 1.24, 1.22 of r16; all 1.10, 1.07; stale
  1.29, 1.14. Later: the shell boot has no fetch into the kernel to save at all.
- First start of `sort`: r16 7.13 / 13.62 against old 3.77 / 7.11. With all switches (which
  compile `sort` in idle time) 5.66 / 8.12, that is 0.79, 0.60 of r16. But the stale
  profile, which has no idle compile, reads 0.78, 0.54. So this row does not show an effect
  of the idle compile beyond a control.
- First `cat` of the font: 30.9 / 47.3 ms against 1.63 / 3.24 old (19 and 15 times). The
  figure of 5.8 ms in `prototype_combo.md` is Node's. No switch changes it.

Range source, against r16:
- Terminal as pid 1, first frame after main: r16 42.34 / 65.19, which is 4.7 and 5.0 times
  old. With its profile 9.95 / 14.83 (0.24, 0.23 of r16), with all switches 9.03 / 10.39.
  A stale profile: as r16 (1.06, 1.07).
- Here the profile also wins from the "fetched" mark: first-frame line at 111.9 / 155.3
  against 131.0 / 187.2 (0.85, 0.83); all switches 0.88, 0.67; stale 1.12, 1.23 (later).
  One multipart request of 714,520 bytes replaces 28 requests.
- Desktop: from "kernelUp" the first frame is earlier with the profile (0.75, 0.77), with
  all switches (0.85, 0.69) and with the stale profile (0.87, 0.87, 25 of 31 fetches
  answered). From "fetched" the three are level with r16 (0.98 to 1.09 on the bests,
  1.04 to 1.07 on the medians, no star).
- Shell's first command from "fetched": all switches 0.85, 0.81; prof and stale no star.
- First start of `sort`: r16 12.67 / 23.70; all 0.58, 0.53; stale 0.69, 0.38. The same
  remark as for the Blob: the control moved as much.
- First `cat` of the font: 138 / 218 ms (85 and 67 times old): 40 requests of 3 to 4 ms.
- Against old, since navigation: with Range the desktop's first frame comes at 411 / 509 ms
  against 531 / 744 (0.77, 0.68), because 5.3 MB are not downloaded before boot. With the
  Blob 629 / 788 (1.18, 1.06). Localhost: a real network changes these rows most.

Requests and memory in Chromium (identical in all rounds unless a range is given; the same
kernel and process sizes as under Node):

**A5. Chromium, Blob source, shell boot: requests and memory (end of the shell session)**

|  | old | r16 | prof | all | stale |
|---|---|---|---|---|---|
| requests to the source | 0 | 44 | 44 | 43 | 41 |
| bytes | 0 | 2,751,473 | 2,751,473 | 3,037,974 | 3,673,258 |
| fetches the kernel asked for (block runs) | 0 | 41 | 41 | 41 | 41 |
| answered from the profile | 0 | 0 | 0 | 0 | 2 |
| requests saved by coalescing | 0 | 0 | 0 | 0 | 0 |
| compiled ahead: at boot; in idle time; never started | 0; 0; 0 | 0; 0; 0 | 1; 0; 0 | 1; 6; 4 | 10; 0; 8 |
| profile bytes not taken so far | 0 | 0 | 0 | 0 | 414,562 |
| requests for initrd.tar the server saw; bytes | 0 | 0 | 0 | 0 | 0 |
| kernel wasm memory | 18,808,832 | 7,929,856 | 7,929,856 | 7,929,856 | 7,929,856 |
| sum of process memories | 1,179,648 | 1,179,648 | 1,179,648 | 1,179,648 | 1,179,648 |
| image bytes held in blocks | 0 | 2,573,377 | 2,573,377 | 2,573,377 | 2,573,377 |

**A5. Chromium, Blob source, term boot: requests and memory (1.2 s after the first frame)**

|  | old | r16 | prof | all | stale |
|---|---|---|---|---|---|
| requests to the source | 0 | 28 | 1 | 2 | 28 |
| bytes | 0 | 712,584 | 712,584 | 810,386 | 712,584 |
| fetches the kernel asked for (block runs) | 0 | 25 | 25 | 22 | 25 |
| answered from the profile | 0 | 0 | 25 | 22 | 0 |
| requests saved by coalescing | 0 | 0 | 0 | 0 | 0 |
| compiled ahead: at boot; in idle time; never started | 0; 0; 0 | 0; 0; 0 | 3; 0; 0 | 3; 3; 3 | 1; 0; 0 |
| profile bytes not taken so far | 0 | 0 | 0 | 0 | 0 |
| requests for initrd.tar the server saw; bytes | 0 | 0 | 0 | 0 | 0 |
| kernel wasm memory | 18,808,832 | 5,832,704 | 5,832,704 | 5,832,704 | 5,832,704 |
| sum of process memories | 10,747,904 | 10,223,616 | 10,223,616 | 10,223,616 | 10,223,616 |
| image bytes held in blocks | 0 | 429,451 | 429,451 | 462,219 | 429,451 |

**A5. Chromium, Blob source, desktop boot: requests and memory (1.5 s after the first frame)**

|  | old | r16 | prof | all | stale |
|---|---|---|---|---|---|
| requests to the source | 0 | 41 | 1 | 2 | 14 |
| bytes | 0 | 1,143,268 | 1,143,268 | 1,363,709 | 1,143,268 |
| fetches the kernel asked for (block runs) | 0 | 31 | 31 | 28 | 31 |
| answered from the profile | 0 | 0 | 31 | 28 | 25 |
| requests saved by coalescing | 0 | 0 | 0 | 0 | 0 |
| compiled ahead: at boot; in idle time; never started | 0; 0; 0 | 0; 0; 0 | 10; 0; 0 | 10; 8; 8 | 3; 0; 0 |
| profile bytes not taken so far | 0 | 0 | 0 | 0 | 0 |
| requests for initrd.tar the server saw; bytes | 0 | 0 | 0 | 0 | 0 |
| kernel wasm memory | 23,003,136 | 10,027,008 | 10,027,008 | 10,027,008 | 10,027,008 |
| sum of process memories | 28,508,160 (28,508,160 to 28,573,696) | 24,313,856 | 24,313,856 | 24,313,856 (24,051,712 to 24,313,856) | 24,182,784 |
| image bytes held in blocks | 0 | 480,227 | 480,227 | 512,995 | 480,227 |

**A5. Chromium, HTTP Range source, shell boot: requests and memory (end of the shell session)**

|  | old | r16 | prof | all | stale |
|---|---|---|---|---|---|
| requests to the source | 0 | 44 | 44 | 43 | 41 |
| bytes | 0 | 2,751,473 | 2,751,473 | 3,037,974 | 3,673,258 |
| fetches the kernel asked for (block runs) | 0 | 41 | 41 | 41 | 41 |
| answered from the profile | 0 | 0 | 0 | 0 | 2 |
| requests saved by coalescing | 0 | 0 | 0 | 0 | 0 |
| compiled ahead: at boot; in idle time; never started | 0; 0; 0 | 0; 0; 0 | 1; 0; 0 | 1; 6; 4 | 10; 0; 8 |
| profile bytes not taken so far | 0 | 0 | 0 | 0 | 414,562 (0 to 414,562) |
| requests for initrd.tar the server saw; bytes | 0 | 44 206: 2751473 | 44 206: 2751473 | 42 206: 2713508; 1 206 multi: 325130 | 40 206: 2529990; 1 206 multi: 1146281 |
| kernel wasm memory | 18,808,832 | 7,929,856 | 7,929,856 | 7,929,856 | 7,929,856 |
| sum of process memories | 1,179,648 | 1,179,648 | 1,179,648 | 1,179,648 | 1,179,648 |
| image bytes held in blocks | 0 | 2,573,377 | 2,573,377 | 2,573,377 | 2,573,377 |

**A5. Chromium, HTTP Range source, term boot: requests and memory (1.2 s after the first frame)**

|  | old | r16 | prof | all | stale |
|---|---|---|---|---|---|
| requests to the source | 0 | 28 | 1 | 2 | 28 |
| bytes | 0 | 712,584 | 712,584 | 810,386 | 712,584 |
| fetches the kernel asked for (block runs) | 0 | 25 | 25 | 22 | 25 |
| answered from the profile | 0 | 0 | 25 | 22 | 0 |
| requests saved by coalescing | 0 | 0 | 0 | 0 | 0 |
| compiled ahead: at boot; in idle time; never started | 0; 0; 0 | 0; 0; 0 | 3; 0; 0 | 3; 3; 3 | 1; 0; 0 |
| profile bytes not taken so far | 0 | 0 | 0 | 0 | 0 |
| requests for initrd.tar the server saw; bytes | 0 | 28 206: 712584 | 1 206 multi: 714520 | 2 206 multi: 812453 | 28 206: 712584 |
| kernel wasm memory | 18,808,832 | 5,832,704 | 5,832,704 | 5,832,704 | 5,832,704 |
| sum of process memories | 10,747,904 | 10,223,616 | 10,223,616 | 10,223,616 | 10,223,616 |
| image bytes held in blocks | 0 | 429,451 | 429,451 | 462,219 | 429,451 |

**A5. Chromium, HTTP Range source, desktop boot: requests and memory (1.5 s after the first frame)**

|  | old | r16 | prof | all | stale |
|---|---|---|---|---|---|
| requests to the source | 0 | 41 | 1 | 2 | 14 (12 to 14) |
| bytes | 0 | 1,143,268 | 1,143,268 | 1,363,709 | 1,143,268 (1,125,563 to 1,143,268) |
| fetches the kernel asked for (block runs) | 0 | 31 | 31 | 28 | 31 (20 to 31) |
| answered from the profile | 0 | 0 | 31 | 28 | 25 (16 to 25) |
| requests saved by coalescing | 0 | 0 | 0 | 0 | 0 |
| compiled ahead: at boot; in idle time; never started | 0; 0; 0 | 0; 0; 0 | 10; 0; 0 | 10; 8; 8 | 3; 0; 0 (6 runs) / 3; 0; 1 (1 runs) |
| profile bytes not taken so far | 0 | 0 | 0 | 0 | 0 |
| requests for initrd.tar the server saw; bytes | 0 | 41 206: 1143268 | 1 206 multi: 1146281 | 2 206 multi: 1367390 | 13 206: 430684; 1 206 multi: 714520 (6 runs) / 11 206: 412979; 1 206 multi: 714520 (1 runs) |
| kernel wasm memory | 23,003,136 | 10,027,008 | 10,027,008 | 10,027,008 | 10,027,008 |
| sum of process memories | 28,508,160 (28,508,160 to 28,573,696) | 24,313,856 | 24,313,856 (24,051,712 to 24,313,856) | 24,313,856 (24,051,712 to 24,313,856) | 24,182,784 (22,675,456 to 24,182,784) |
| image bytes held in blocks | 0 | 480,227 | 480,227 | 512,995 | 480,227 (280,992 to 480,227) |


- The server's own log agrees with the host's count: 41 Range requests become 1 multipart
  request of 1,146,281 bytes (3,013 bytes of part headers) for the desktop, 28 become 1 for
  the terminal.
- One stale desktop run on the Range source ended with 20 of 31 fetches at the measuring
  point (the boot was slower than the script's wait). It booted.

## 5. Task B: where the image bytes live in a browser

Headless Chromium 158 through `tools/browser.mjs`, 127.0.0.1, default desktop, 1280x720,
`?scale=1&nostore`, ranged fill with 16 KiB blocks, no new switch of Task A. 5 runs per
source, sources in turn (order reversed every other run), 15:11 to 15:47, load 3.30 to 6.54,
no quiet lock. One measurement: wait for the first frame, 5 s of rest, a marker (an unused
wasm memory of 7 pages), `HeapProfiler.collectGarbage`, 1.5 s, then `/proc/PID/smaps_rollup` of
every process of that Chromium (found by its profile folder). The page's renderer is the
one renderer that maps the marker; it was found in all 70 visits. A source with two visits
uses one kept profile and one port: the first Chromium is closed through `Browser.close`,
a second one opens the same origin. The server sends ETags, `Cache-Control: no-cache` for
the page's files and `max-age=3600` for `initrd.tar` (`--validators`) in every run, so a
later visit gets the page's own files with 304 answers. MB is 1,000,000 bytes.

Two things about the method changed the picture and are stated first.

**The DevTools Network domain.** `tools/browser.mjs` enables it (`Network.enable`), and so
did every earlier note. With it on, the renderer keeps response bodies for the inspector.
The 7,061,504-byte mapping in the page renderer is there in 10 of 10 runs with the domain on
in which the page fetched `initrd.tar.gz` as an array or as a stream (and in the one trial
run each of the first visits of the Cache API, OPFS and IndexedDB with the domain on). It is
in 0 of 55 visits with the domain off (`--no-network`, new), and in 0 of 5 Blob runs with
the domain on. It is not a cost of `arrayBuffer()`. It is the
inspector's copy of the 5,295,636-byte download. With the domain on, the Blob page's browser
process is also 5.4 MB larger (anonymous memory 61.8 against 56.4 MB). All figures below
are with the domain off unless the row says otherwise.

**File pages.** Other Chromium instances ran on the laptop during part of the series. Pss
divides shared pages, so the browser process's file pages read 34 to 37 MB in some runs
and 50 to 53 MB in the others, for every source alike. The total Pss columns carry that
15 to 20 MB step as spread. Table B1b leaves file pages out (Pss_Anon + Pss_Shmem): it is
the one to compare sources with.

### B1. Pss, MB: median of 5 runs (min to max), and time to first frame

| source | page renderer | browser process | all processes | first frame, ms since navigation | "fetched" mark, ms | kernel + processes, bytes |
|---|---|---|---|---|---|---|
| Blob from unpacking the .tar.gz (the prototype as it is) | 63.8 (62.0 to 66.1) | 108.9 (91.9 to 109.0) | 352.0 (318.9 to 354.0) | 823 (741 to 910) | 674 (602 to 703) | 34,340,864 |
| HTTP Range on the plain tar, first visit | 65.4 (64.0 to 68.3) | 102.4 (88.4 to 104.0) | 347.7 (320.9 to 357.5) | 605 (551 to 834) | 394 (320 to 493) | 34,340,864 |
| HTTP Range, second visit (ranges from the HTTP cache) | 67.7 (64.3 to 70.2) | 99.7 (85.1 to 102.0) | 321.6 (297.1 to 332.0) | 250 (198 to 266) | 100 (82 to 137) | 34,340,864 |
| Cache API, first visit (download, unpack, store) | 65.9 (62.1 to 69.2) | 103.6 (86.5 to 103.9) | 353.7 (316.0 to 358.0) | 814 (691 to 955) | 646 (566 to 746) | 34,340,864 |
| Cache API, later visit | 67.6 (64.2 to 70.0) | 101.0 (85.3 to 104.6) | 320.3 (295.4 to 333.1) | 257 (213 to 561) | 113 (95 to 335) | 34,340,864 |
| OPFS, first visit | 66.7 (61.5 to 68.1) | 104.8 (87.4 to 105.6) | 349.6 (314.0 to 356.5) | 1176 (826 to 1366) | 1064 (714 to 1201) | 34,340,864 |
| OPFS, later visit | 67.2 (62.5 to 69.5) | 101.5 (83.8 to 101.9) | 323.6 (289.1 to 330.4) | 231 (205 to 246) | 102 (94 to 126) | 34,340,864 |
| IndexedDB blocks of 64 KiB, first visit | 67.7 (61.8 to 69.4) | 107.2 (92.3 to 108.3) | 354.8 (321.5 to 359.7) | 936 (860 to 1258) | 782 (736 to 1140) | 34,340,864 |
| IndexedDB, later visit | 67.1 (61.6 to 69.5) | 104.0 (88.4 to 107.6) | 326.8 (294.6 to 332.1) | 246 (205 to 339) | 112 (101 to 181) | 34,340,864 |
| old mode (8ec4882: image whole in the kernel and held by the page, fonts whole) | 97.2 (94.3 to 100.1) | 103.0 (85.0 to 104.5) | 376.9 (343.1 to 384.9) | 801 (565 to 889) | 691 (444 to 779) | 51,511,296 |
| old mode, image streamed into kernel memory, hashed at boot, nothing kept | 81.1 (79.7 to 84.5) | 101.4 (85.4 to 103.4) | 361.5 (330.3 to 366.9) | 721 (610 to 912) | 440 (339 to 550) | 51,511,296 (51,576,832 in some runs) |
| old mode, Network domain on (as the earlier notes measured) | 103.3 (101.8 to 109.4) | 102.3 (85.5 to 104.3) | 387.8 (355.0 to 393.5) | 688 (619 to 814) | 583 (505 to 705) | 51,511,296 |
| streamed, Network domain on | 92.8 (89.5 to 96.4) | 102.3 (85.8 to 104.7) | 378.7 (343.4 to 384.1) | 706 (592 to 772) | 413 (359 to 456) | 51,511,296 |
| Blob, Network domain on | 67.7 (61.6 to 68.1) | 113.9 (98.7 to 114.5) | 362.9 (327.2 to 363.3) | 809 (724 to 919) | 673 (604 to 791) | 34,340,864 |

### B1b. The same runs without file pages (Pss_Anon + Pss_Shmem), MB

| source | page renderer | browser process | all processes |
|---|---|---|---|
| Blob | 52.4 (50.4 to 53.6) | 56.4 (56.4 to 58.0) | 243.2 (242.9 to 248.0) |
| HTTP Range, first visit | 52.8 (51.8 to 54.3) | 51.0 (50.9 to 52.1) | 241.1 (238.0 to 245.7) |
| HTTP Range, second visit | 54.6 (54.5 to 55.0) | 49.3 (49.2 to 49.7) | 221.7 (219.6 to 226.5) |
| Cache API, first visit | 52.0 (51.9 to 54.4) | 51.2 (51.1 to 52.0) | 242.4 (239.2 to 244.1) |
| Cache API, later visit | 54.3 (50.8 to 54.3) | 51.1 (49.4 to 51.8) | 222.7 (214.1 to 226.9) |
| OPFS, first visit | 53.0 (52.0 to 54.4) | 52.5 (52.2 to 53.0) | 241.4 (238.9 to 246.8) |
| OPFS, later visit | 52.9 (52.6 to 54.1) | 49.5 (49.2 to 51.2) | 219.4 (217.3 to 223.0) |
| IndexedDB, first visit | 52.9 (52.4 to 55.3) | 55.8 (55.8 to 56.1) | 245.1 (243.2 to 249.1) |
| IndexedDB, later visit | 53.2 (51.2 to 55.2) | 53.6 (53.4 to 55.5) | 224.8 (221.8 to 229.5) |
| old mode | 84.9 (83.4 to 86.2) | 51.9 (50.8 to 52.7) | 272.5 (270.8 to 278.7) |
| old mode, streamed and hashed at boot | 69.7 (68.2 to 72.0) | 51.1 (50.9 to 52.7) | 258.0 (255.3 to 258.9) |
| old mode, Network domain on | 92.6 (89.1 to 95.2) | 50.9 (50.8 to 52.9) | 277.9 (276.5 to 282.8) |
| streamed, Network domain on | 80.3 (78.4 to 82.1) | 52.1 (51.1 to 52.8) | 270.3 (266.2 to 271.7) |
| Blob, Network domain on | 54.3 (52.6 to 54.5) | 61.8 (61.6 to 62.0) | 252.9 (251.1 to 254.5) |

What is inside the spread and what is not (B1b; "outside" means the min to max ranges of
the two sets of 5 runs do not overlap; the full list is tables B2 and B2b of
`prototype_boot_tables.md`):

- Page renderer: the five ranged sources are within 2.6 MB of each other (52.0 to 54.6) and
  every pair among the first visits is inside the spread. The second Range visit is
  2.2 MB above the Blob page, outside the spread; the later visits of the stored sources are
  0.5 to 1.9 MB above it, inside the full ranges.
- Browser process: the Blob page is 4.5 MB above old and 5.2 to 5.4 MB above Range and the
  Cache API, outside the spread. With the Network domain on the Blob page is 9.9 MB above
  old with it on: that is the "11.7 MB" of `memory_account.md`, about half of which the
  inspector causes. IndexedDB is 4.8 MB above Range on the first visit and 2.5 to 4.3 MB
  above the other later visits, outside the spread. Range, the Cache API and OPFS do not
  differ from old (49.2 to 53.0 against 50.8 to 52.7), except OPFS's first visit at +1.5
  against Range.
- All processes: a second visit is 18 to 24 MB below a first visit for every source that
  has one. That is a property of a second start of Chromium on an existing profile and of
  the page's files coming from the HTTP cache, not of the image source; compare within one
  visit number. Within the first visits the ranged sources span 241.1 to 245.1, inside the
  spread; within the later visits 219.4 to 224.8, inside the spread.
- Time to first frame: a later visit of any source (231 to 257 ms) is outside the spread of
  every first visit (605 to 1176 ms). Among the later visits the four sources are inside the
  spread. Among first visits Range is the earliest (605) and OPFS the latest (1176); the
  ranges of Range and Blob overlap (551 to 834 against 741 to 910).

### B3. What a visit asks of the server, and what it writes

| source | requests for the image the server saw | page-side figures (median) | browser profile folder after the visits, bytes |
|---|---|---|---|
| Blob | `initrd.tar.gz` 5,295,636 and the index 298,496, every visit | | 9,908,580 to 9,910,024 |
| HTTP Range, first visit | the index, and 41 Range requests for 1,143,268 bytes | 41 answers checked against the tag in 0.4 ms together | |
| HTTP Range, second visit | one conditional request for the index (304). No Range request: Chromium's HTTP cache answered all 41 | 41 answers checked, 0.3 ms | 5,697,452 to 5,697,477 |
| Cache API, first visit | `.gz` and index | download, unpack and store 263 ms | |
| Cache API, later visit | one conditional request for the index (304) | index asked and compared 8.3 ms, open 1.3 ms | 23,090,410 to 23,090,431; `navigator.storage.estimate()` usage 13,242,880 |
| OPFS, first visit | `.gz` and index | download, unpack and store 439 ms | |
| OPFS, later visit | one conditional request for the index (304) | 6.2 ms, open 1.4 ms | 23,092,659 to 23,092,693; usage 13,242,196 |
| IndexedDB, first visit | `.gz` and index | download, unpack and store 303 ms | |
| IndexedDB, later visit | one conditional request for the index (304) | 5.8 ms, open 0.2 ms | 17,579,312 to 17,579,337; usage 7,730,354 to 7,730,799 |
| old mode | `.gz`, every visit | | 9,609,169 to 9,609,420 |
| old mode, streamed | a HEAD for the length, and the `.gz` | SHA-256 of the image in kernel memory 43.9 ms, of the kernel 0.9 ms | 9,609,443 to 9,609,569 |

A profile folder with nothing stored is 9.6 MB. So the Cache API and OPFS hold the archive
at full size on disk (13.5 MB more), IndexedDB holds it in 8.0 MB (why it is smaller was not looked
into), and the HTTP cache with the ranges of one desktop boot makes the folder
smaller than a fresh one by 3.9 MB (not looked into; the folder of a first run holds files
that a clean shutdown trims).

### B4. The reference case: does the array go, does the 7.06 MB buffer go

Memory-infra dump of the page renderer, allocated bytes, median of 5 runs:

| | Blink buffer partition | ArrayBuffer partition | `performance.memory.usedJSHeapSize` | a 12,943,360-byte mapping | a 7,061,504-byte mapping |
|---|---|---|---|---|---|
| old mode | 1,000,215 | 13,107,632 | 14,271,129 | 5 of 5 runs | 0 of 5 |
| old mode, streamed and hashed at boot | 967,883 | 464 | 1,207,717 | 0 of 5 | 0 of 5 |
| old mode, Network domain on | 8,285,411 | 13,107,632 | 14,271,457 | 5 of 5 | 5 of 5 |
| streamed, Network domain on | 8,283,427 | 464 | 1,206,437 | 0 of 5 | 5 of 5 |

- The JavaScript array does not exist in the streamed case: the ArrayBuffer partition holds
  464 bytes, the 12,943,360-byte mapping is gone, the used JavaScript heap is 13.06 MB lower.
- The 7,061,504-byte buffer does not depend on `arrayBuffer()` against a stream. It depends
  on the Network domain of DevTools. A page nobody inspects does not have it.
- Page renderer: 84.9 MB old, 69.7 MB streamed (anonymous and shared memory; 15.2 MB less,
  outside the spread). The total Pss says 97.2 against 81.1.
- Cost: the SHA-256 of the 12,943,360 bytes took 43.9 ms (median of 5; 39.4 with the Network
  domain on), the kernel's 0.9 ms, both before `kmain`. The first frame came at 721 ms
  (610 to 912) against 801 (565 to 889) for old: inside the spread. The "fetched" mark is
  not comparable (the stream is read after it).
- Since `c1df8c6` (14:02 today, after this tree was made) main hashes the image in a worker
  one second after the start and lets go of it. That is another way to the same end; it was
  not measured here. This reference case differs in that the page never has the array.
- The build identity made at boot equals `sha256sum` of `kernel.wasm` followed by that of
  `initrd.tar` (compared in one run). The dialog itself was not opened.

### Per source: visits, offline, a changed image, quota, other browsers

Sources of the quota and availability statements: `prototype_boot_citations.md` (MDN, web.dev,
webkit.org, Chromium's own documents; gathered 2026-12-01 through a page-to-text tool, so
wording should be re-checked before it is quoted). Firefox and Safari were not run.

**Blob from unpacking the .tar.gz (the prototype as it is).**
- Visits: every visit downloads `initrd.tar.gz` (5,295,636 bytes here) and unpacks it; nothing is
  kept between visits unless the HTTP cache keeps the `.gz`.
- Offline: after boot the whole image is in the browser, a running system does not notice
  (run: section B5). A new visit offline has no image.
- Changed image: each visit takes the server's archive and index at that moment. They are two
  requests; nothing ties them unless the tag check is added to the Blob source (length of the
  Blob against the tag: not built for this source).
- Quota: not origin storage. Chromium documents that Blob data lives in the browser process,
  up to 2 GB in memory on 64-bit desktop, then on disk up to a tenth of the disk
  (storage/browser/blob/README.md). Firefox and Safari: no vendor statement found.
- Firefox, Safari: `Blob.slice` since Firefox 13, Safari 7; `DecompressionStream` since
  Firefox 113, Safari 16.4.

**HTTP Range on the plain tar, with the browser's HTTP cache.**
- First visit: the index (298,496 bytes) and one request per fetch (41 for the default desktop,
  1,143,268 bytes). Later visit in Chromium: no Range request reached the server, all 41 came
  from the HTTP cache (measured, section B3). The files that were never used are not there.
- Offline: a running system can read what it read before in this session (kernel blocks) and,
  in Chromium, what an earlier visit left in the HTTP cache while it is fresh; a file never
  fetched fails with `EIO`, a program never fetched is killed (run: B5). A new visit offline
  did not boot in the run: the index is asked for past the cache and that request fails.
- Changed image: without a check, wrong bytes with no error (run: B5, programs fail to compile,
  data files would be read wrong silently). With `check=etag` every answer is held against the
  index's tag: a cached answer of the old archive is asked for again past the cache, an answer
  of a new archive under an old index is an error.
- Quota: the HTTP cache is not origin storage and is not under the storage policy (WebKit says
  so in words). It is best effort: the browser may drop any entry at any time. Chromium keeps
  Range answers as sparse entries and needs a strong validator; its limit for one entry is the
  larger of an eighth of the cache and 5 MiB (how that applies to sparse entries: not confirmed).
- Firefox, Safari: `fetch` with a Range header works. Caching of the answers is not documented
  by either vendor. A Mozilla bug (1894109, open) says Firefox caches only ranges that start at
  byte 0; WebKit's source says only the same exact Range header is served from its cache. So the
  "second visit costs nothing" row is a Chromium figure.

**Cache API (the tar stored as a Response, slices of `response.blob()`).**
- First visit: download and unpack as the Blob source, plus the write. Later visits: one
  conditional request for the index (answered 304 here), no image bytes.
- Offline: a running system does not notice. A new visit offline uses the stored index and
  bytes if the page itself can load (it cannot from this test server: no service worker was built).
- Changed image: the next visit sees another hash in the index's tag and downloads again
  (run: B5). A running system keeps the image it booted with.
- Quota: origin storage, shared with OPFS and IndexedDB. Chrome: an origin may use up to 60%
  of the disk, about 5% in incognito; least recently used origins are cleared whole when the
  browser's total passes its limit. Firefox: 10% of the disk or 10 GiB per site group in best
  effort mode. Safari 17 and later: 60% of the disk for a browser, 15% for other apps; and
  script-written storage is deleted after seven days of Safari use without interaction with
  the site (the 2020 WebKit post names "Service Worker registrations and cache"; the Cache API
  used from a window is not named). Over quota: the write fails with `QuotaExceededError`.
  `navigator.storage.persist()` asks for exemption from clearing.
- Firefox, Safari: `caches` in a window since Firefox 41 and Safari 11.1. MDN says it "may be
  unavailable in private mode in Firefox".

**Origin private file system (the tar written once, `getFile().slice()`).**
- Visits, offline, changed image: as the Cache API.
- Quota: the same origin quota. Whether Safari's seven-day rule covers it is not stated by name.
- Firefox, Safari: `getDirectory` and `getFile` since Firefox 111 and Safari 15.2.
  `createWritable` (used here, on the main thread) since Firefox 111 and Safari 26. Before
  Safari 26 a file could be written only through `createSyncAccessHandle`, and synchronous
  access handles exist only in dedicated Workers (MDN: "only usable inside dedicated Web
  Workers"). Reading through `getFile()` needs no Worker. Firefox private mode: bug reports
  say OPFS is off there; not confirmed.

**IndexedDB, blocks of 64 KiB.** The persistent store of the system uses the same block size
in the database `ucos-store` (docs/PERSISTENCE.md); this prototype uses a database of its own.
- Visits, offline, changed image: as the Cache API.
- Quota: the same origin quota; named in Safari's seven-day list.
- Firefox, Safari: everywhere (Firefox 10, Safari 8; MDN notes that the first `open()` hangs in
  some releases of Safari 14).


### B5. Offline, and a changed image (one run each; `prototype_boot_chr_act.jsonl`)

"Unread file" below is `sha256sum /usr/share/man/man1/awk.1; seq 1 3` typed into the
terminal: a file and two programs that the session had not used.

| source | server unreachable while the system runs | a new visit with the image's files unreachable | the server has another image at the next visit | the server changes the image while the system runs |
|---|---|---|---|---|
| Blob | unread file read correctly (right checksum, `rc=0`), no request | not run (it needs the download) | not run (each visit downloads what is there) | not run (nothing is asked of the server after boot) |
| HTTP Range with the HTTP cache | `Failed to fetch`: the file gives `EIO`, both programs are killed by signal 4, `rc=132` | did not boot: the index is asked for past the cache and 7 attempts failed, although the ranges were in the HTTP cache | see below | with `check=etag`: 6 answers refused, the read fails with "the archive on the server is not the one the index describes", programs killed, nothing wrong is read. Without the check: the programs' bytes are something else ("expected magic word 00 61 73 6d, found 00 21 17 0c") and are killed; a data file would be read wrong with no error |
| Cache API | read correctly, no request | booted (`visit offline`), first frame at 265 ms | downloaded again (`visit refill`, 230 ms for 13,992,448 bytes), booted, first frame at 482 ms | not run (bytes are local; expected as Blob) |
| OPFS | read correctly, no request | booted, first frame at 290 ms | downloaded again (414 ms), booted, 683 ms | not run |
| IndexedDB | read correctly, no request | booted, first frame at 267 ms | downloaded again (609 ms), booted, 860 ms | not run |

The other image is the same archive with a 1 MiB file in front, so every offset moves
(13,992,448 bytes, `build-boot/alt/`). "A new visit with the image's files unreachable" means
only `initrd.tar*` fail; the page's own files were served. With the whole server gone no
visit loads at all: there is no service worker, and the page's files are revalidated.

**HTTP Range with the HTTP cache, another image at the next visit.** First run (between 15:47 and 15:57,
`prototype_boot_chr_act.jsonl`): the second visit did not boot, with or without the check.
The first request, for the 23,442 bytes of `init`, came back with status 206 and a body of
14,116 bytes, and the server saw a request for 9,326 bytes only. Chromium's HTTP cache held
ranges of the older archive under the same URL and answered from them. The prototype tested
the length of the body before the tag and gave up there. After a change of four lines in
`boot/image.mjs` (with a check on, a short body is a failed check and is asked for again
with `cache: 'reload'`), run from a copy of `dist` in `build-boot/fix/`
(`prototype_boot_chr_act2.jsonl`, between 19:41 and 19:59): with `check=etag` the second visit booted, first
frame at 445 ms, 1 answer refused, and 42 Range requests reached the server for 1,152,594
bytes, so the cache did not serve the old ranges again. Without the check the second visit
still does not boot (`init` killed by signal 4). One run each.

**The checks, measured.**
- Holding 41 Range answers against the tag (length in `Content-Range`, ETag): 0.3 to 0.7 ms
  per boot in all, about 10 microseconds per answer.
- Making the tag: SHA-256 of the archive in `tools/mkindex.mjs` 34.4 ms (Node, 12.9 MB), once
  per build. The test server hashes the file once more for its ETag.
- Later visit of a stored source: asking the server for the index and comparing the tags
  5.8 to 8.3 ms (median, localhost, a 304 answer).
- What the check on Range needs from a server: an ETag made from the content. A file server
  that makes ETags from size and time (the usual default) would need the length-only check,
  which does not see a change that keeps the length. An archive name that carries the hash
  would tie the two without any check; not built.

## 6. Correctness

`tools/test.sh build-boot` (what `make test` runs), 15:57 to 16:25, each mode behind the gate:

| Mode | kernel 344 | kernel admin 62 | C library 335 | uconf 66 | shell 250 | sound 37 | network 89 | router 24 | platform 27 |
|---|---|---|---|---|---|---|---|---|---|
| old (`UCOS_FONT=whole UCOS_IMAGE=whole`) | ok | ok | ok | ok | ok | ok | ok | ok | ok |
| ranged (`UCOS_IMAGE=ranged UCOS_BLOCK=16384`) | ok | ok | ok | ok | ok | ok | ok | ok | ok |
| ranged with all switches (`ucos.profile=desktop-f4 ucos.coalesce=2 ucos.first=4 ucos.idle=300`) | ok | ok | ok | ok | ok | ok | ok | ok | ok |
| ranged, another combination (`ucos.profile=shell-f4 ucos.coalesce=1 ucos.first=16 ucos.idle=300`) | ok | ok | ok | ok | ok | ok | ok | ok | ok |

36 suite runs, 0 failed. Nothing failed, so nothing had to be compared with the old mode.
After the last change (four lines in `boot/image.mjs`, the Range source only) and with `dist`
remade from the final tree, the same four modes were run again, 19:59 to 20:01: 36 suite
runs, 0 failed. Both logs are in `prototype_boot_runs.log`.
`bin/term/tests/os/theme.mjs` (known to fail on unchanged main) is not part of `tools/test.sh`
and was not run. No component suite was run.

Other evidence that the switches do not change what programs see:
- In every mode the same blocks end up in the kernel when the same reads are made: at the
  default desktop 480,227 bytes in 31 block runs with or without the profile and coalescing
  (512,995 in 28 with `ucos.first=4`, 824,291 in 12 with 16).
- The unread-file runs of section B5 print the right SHA-256 of a man page through the Cache
  API, OPFS, IndexedDB and Blob sources.
- No screenshot comparison between modes was made in this prototype. Screenshots of the
  offline and changed-image runs are in `build-boot/shots-chr/` and were not looked at one by one.

## 7. Risks and costs seen

- A profile is paid before the kernel starts. The host waits for its bytes before `kmain`.
  Section 3 has what that wait was.
- A profile compiles its programs all at once. A stale profile compiles programs nobody
  starts and they stay in the module cache for the life of the page, as every module does
  (`memory_account.md`: about 38 KB of code each, never freed).
- The bytes of a profile that the kernel does not take are held by the host for 3 s
  (default), then dropped. In between they are ordinary JavaScript memory.
- The idle compile holds the bytes of all listed programs at once and compiles them one per
  idle period. V8 compiles a function when it is first called, so a program compiled ahead
  still pays that on its first run.
- One multipart request is not cacheable by the HTTP cache as ranges. A profile fetched
  that way and single Range requests for the same blocks do not share cache entries.
  Whether a given server or CDN answers a list of ranges with `multipart/byteranges` was not
  checked beyond the test server. The deployment was not tried.
- Coalescing by task adds one turn of the event loop before each request leaves.
- `ucos.first=N` holds more of each file in kernel memory (kernel memory grew by 1 MiB at
  the desktop with N=16) and brings bytes nobody asked for.
- The HTTP cache can hand a script a short body when it holds ranges of an older archive
  (section B5). Any design that leans on the HTTP cache needs the tag check or a name that
  changes with the content.
- The stored sources keep one more copy of the archive on disk (13.5 MB for the Cache API
  and OPFS, 8.0 MB for IndexedDB) under the origin quota, where the persistent store of the
  system also lives.
- The Range check needs a server whose ETag comes from the content.
- All risks of `prototype_combo.md` section 7 still apply.

## 8. Not done, not tested

- Firefox and Safari: not run. Chromium: headless only, 127.0.0.1 only, no real network, no
  throttling. On a real network a Range request costs a round trip of tens of milliseconds;
  the profile's one request would change that row most. Not measured.
- Chromium timing of the single switches (coalescing, the wider first read, the idle compile
  alone): 1 or 2 rounds each, below the 7 asked for, after the matrix was cut at 17:47. Eight
  more Node rounds that were planned (9 to 16) were not run either.
- The quiet lock was not taken for any timing. Every run only waited for the lock to be free
  and for the load gate (1-minute load below 5). Other sessions kept the laptop at load 3 to
  26 all afternoon. Timing rows are therefore noisier than those of the earlier notes.
- The deployment (Caddy, the Cloudflare Tunnel): multipart ranges, ETags and Range requests
  through it were not tried.
- A service worker, which a real offline visit needs for the page's own files: not built.
- The profile's bytes pushed into the kernel before it asks (instead of kept by the host):
  not built. Read ahead for a file read front to back (`cat` of the font is 40 requests of
  64 KiB): not built; `ucos.first` only widens the first.
- A profile that updates itself from what a session used: not built. Profiles were recorded
  under Node with the file source and used unchanged in Chromium.
- The tag check for the Blob source; a fallback for a server without multipart ranges beyond
  an error; `cache: 'force-cache'` for the index when the server cannot be reached; a hash
  in the archive's name: not built.
- Eviction of a stored copy, and what the page does when the quota is exceeded during the
  first fill (the code throws and the boot fails): not exercised.
- The persistent store (`ucos-store`) together with a stored image in the same origin: every
  run used `?nostore`.
- The settings dialog was not opened in any mode. In the lazy page modes it still has no
  build identity, as in the combined prototype.
- Memory of the stored sources with the Task A switches on; Task A timing with the stored
  sources: not run.
- Headed Chromium: not run (no window was opened on the desktop).
- Component suites, `kfuzz`, `vfs-tar.mjs`, `persist.mjs`, screenshot comparisons: not run.
- No file under `docs/` was changed. Nothing was committed.

## 9. Slips

- The first chain was started with a bug of mine: under Node `ucos.coalesce=2` used a
  MessageChannel message, whose first delivery took about 80 ms there. Three rounds were
  thrown away (kept in `proto/raw/aborted1/`), the host now uses `setImmediate` under Node,
  and all rounds in the tables were taken after the fix.
- `pkill -f` with a pattern that matched my own shell ended that shell once (exit 144). No
  process of another session was touched. After that I ended my own runners by pid only.
- The chain was stopped once more at 14:28, with the machine at load 6 to 26, to reorder
  what was left. From 15:36 on the runners take one gate per mode (three boots, about 10 s)
  or per config (one or two visits) instead of one per boot. Node rounds 1 to 8 and the 70
  measured visits of Task B had one gate per boot.
- `origin/main` moved from `8ec4882` to `c1df8c6` while I worked (three commits, 14:02).
  The worktree stays at `8ec4882`, where it was made, and the diff is against that commit.
- The Chromium profiles of the timing runs were emptied of their files after each run
  (`find -type f -delete`); the empty folders remain.

## 10. Files

All beside this file, prefix `prototype_boot`:

| File | What |
|---|---|
| `.diff` | `git diff 8ec4882` of the worktree plus the new files (it contains the combined prototype and what was added here) |
| `_tables.md` | every generated table (A0 to A5, B1 to B5) |
| `_tables.py`, `_tables_b.py` | make them from the raw files |
| `_profiles.txt` | the six recorded profiles |
| `_modes.mjs` | the modes and their boot parameters |
| `_boot_node.mjs`, `_term_node.mjs`, `_mem_node.mjs` | one boot under Node: shell or desktop, the terminal as pid 1, the memory stages |
| `_rounds_node.mjs`, `_mem_runs.mjs` | the Node runners |
| `_chr_preload.js`, `_chr_bench.mjs`, `_rounds_chr.mjs` | Chromium timing: the page-side timer, the tool script, the runner |
| `_chr_mem.mjs`, `_rounds_mem.mjs` | Task B: one measured visit, the runner |
| `_runners.sh.txt` | gate, snapshot, build, chain and test scripts |
| `_node_shell.jsonl`, `_node_desktop.jsonl`, `_node_term.jsonl`, `_node_mem.jsonl` | Node raw lines |
| `_chr_rounds.jsonl`, `_chr_log.jsonl` | Chromium timing rounds; the logged boots of section 2 |
| `_chr_mem.jsonl`, `_chr_act.jsonl`, `_chr_act2.jsonl` | Task B: the 70 measured visits; offline and changed image; the same after the fix |
| `_runs.log` | chain, round, error and test logs |
| `_citations.md` | the vendor and MDN statements used in section 5 |

Left behind, nothing deleted: the worktree `.worktrees/mem-boot` (detached at `8ec4882`,
changes uncommitted), in it `build-boot/` (the build, `dist/`, `fix/dist/`, `alt/` with the
second image, `snapA/` the frozen copy the runs used, `tmp/` with emptied Chromium profile
folders, screenshots) and `proto/` (scripts, `raw/`). `.worktrees/mem-combo` was not touched.
