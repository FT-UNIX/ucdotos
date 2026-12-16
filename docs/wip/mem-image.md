# Prototype: a lazy boot image (IMAGE)

Measurement only. Not for main: nothing was committed, pushed or proposed, and no other
session was told. Written 2026-12-01, 07:40 to 08:17 WET. Tree:
`$UC_ROOT/.worktrees/mem-image`, detached at `8ec4882` (origin/main at the time).
Build directory `build-image`, one build for every figure below. Diff: `prototype_image.diff`
(12 files changed, 155 lines added, 18 removed, plus three new files: `kernel/image.c` 169
lines, `boot/image.mjs` 127 lines, `tools/mkindex.mjs` 11 lines).

Where it ran: Node 26.13.1 for the suites, the memory stages and the timing rounds; headless
Chromium (`/usr/bin/chromium` through `tools/browser.mjs`, served from 127.0.0.1) for one
boot-and-session script, 5 runs per mode. The laptop was shared (1-minute load 1.9 to 2.6
during everything). The timing rounds were taken while holding the quiet lock. Sizes are
exact. Times are best and median and should be read as ratios. No recommendation is made.

## 0. Short answer

Image: `initrd.tar`, 12,892,160 bytes, 465 regular files with 12,455,224 bytes of data
(programs 5,650,429 in 136 files, fonts 5,759,256 in 4 files, the rest 1,045,539).

| | whole (as today) | lazy | lazy, evict at last close |
|---|---|---|---|
| Kernel memory after boot to a shell | 16,056,320 | 3,145,728 | 3,145,728 |
| Kernel heap in use, same moment | 14,022,944 | 1,239,968 | 1,240,000 |
| Kernel memory, default desktop up | 22,937,600 | 13,697,024 | 12,648,448 (13,697,024 in some runs) |
| Kernel heap in use, default desktop | 21,081,824 | 11,486,320 | 8,298,896 |
| Kernel memory after the session (3 terminals, tools, a man page) | 25,034,752 | 15,794,176 | 13,697,024 |
| Kernel heap in use after the session | 23,312,576 | 13,726,320 | 10,529,680 |
| Image bytes brought into kernel memory by the session | all 12,892,160 at boot | 3,196,525 (fonts 3,182,240, rest 14,285, programs 0) | 8,849,808 fetched, 0 held at the end |
| Image bytes read by the host to compile programs | 0 (compiled from kernel memory) | 834,650 (18 programs) | 834,650 |
| Node process resident memory, default desktop (median of 8) | 131,842,048 | 109,844,480 | 110,706,688 |
| Boot to a shell that ran one command, Node | 20.84 best, 22.94 median ms | 16.23, 17.12 | 16.02, 17.70 |
| First frame of the desktop, Node | 30.35, 35.26 ms | 28.62, 31.84 | 28.07, 32.92 |
| First `cat` of the 2.57 MB font, Node | 0.47, 0.53 ms | 3.08, 3.16 | 3.13, 3.23 (and 1.99, 2.02 every later time) |
| `make test` suites | all pass | all pass | all pass |

Chromium, default desktop, median of 5 runs (min to max): renderer Pss 186.0 MB (181.2 to
190.2) whole, 154.1 MB (143.2 to 158.1) with the image in a Blob, 162.3 MB (152.8 to 164.8)
with Range requests. The browser process: 104.2, 115.1, 104.2 MB.

## 1. What was built

**The index.** In lazy mode the kernel receives the archive's index, not the archive: every
512-byte tar header in order, without the file data. `vfs_load_tar` reads it with the same
loop as before and keeps a second offset, the one in the real archive. Byte 511 of a header
(unused in ustar) carries two bits set by the index maker: bit 0, this entry's data follows
in the index; bit 1, the data starts with the WebAssembly magic. GNU long names and pax
headers always keep their data. The index of this image is 298,496 bytes (583 blocks). The
kernel frees it at the end of `kmain`: nothing points into it.

Eight small files keep their data in the index, because the kernel reads them itself with no
process to park: `etc/remote-files`, `etc/ucos/persist.conf` and the six settings files of
`settings_read` (`boot/image.mjs`, the list `WHOLE`; 7 of them exist in this image, 10,755
bytes). They become ordinary owned blocks.

**Files on first use (`kernel/image.c`).** Every other regular file of size above zero gets
an entry in a table (archive offset, wait queue, flags) and the inode a new field `iid`. The
inode is marked `S_LAZY` with `data = NULL`, the state a stored file is in before its first
use, so the existing three places bring it in: open (`open_nd`), spawn and execve
(`vfs_may_exec`), truncate. `store_need_data` got one line: an inode with `iid` goes to
`image_need_data`. That allocates `kmalloc(size)`, calls the new host import
`image_fetch(id, offset, size, dst)` and parks the caller. The host reads the bytes into
kernel memory and calls the new export `image_filled(id, ok)`. A file that is written,
truncated, replaced by `settings_write` or replaced by stored contents at boot stops being an
image file (`image_forget`): its block is then an ordinary owned one.

**Eviction.** `image_evict()` (an export, called by the measuring scripts) frees the data of
every image file that is unchanged and has `refs == 0` (no open file, no running program made
from it) and marks it lazy again. With the boot parameter `ucos.evict=close` the same is done
for one inode whenever its last reference goes (`inode_put`).

**Programs.** With `ucos.progs=host` (the default in lazy mode) spawn and execve of an
unchanged image file do not call `store_need_data`. The kernel calls the new import
`spawn_img(pid, ptr = 0, offset, size, exec)` and the host reads the file from its own
source and compiles it. The compile cache key is `'i' + archive offset`. A failed read is
removed from the cache. ENOEXEC for a file that is not WebAssembly comes from the index bit,
so shell scripts with the execute bit behave as before. `read()` of a program file goes
through open like any file (checked: `cp /bin/ls /tmp/ls-copy && cmp ... && /tmp/ls-copy /`
passed in all 64 shell rounds; the copy is an ordinary file and takes the old path with the
address key, not cached). `ucos.progs=kernel` is the comparison: the program's bytes are
fetched into kernel memory first, the cache key is still the offset. The first process
(`kmain` has nobody to park) always takes the host path.

**Sources (`boot/image.mjs`).** `fileImage` (Node: positional reads; the index is cached
beside the archive as `initrd.tar.idx`, remade when the archive is newer), `memImage` (bytes
already in memory; what `boot()` falls back to when a tool passes `initrd` and the mode is
lazy), `blobImage` (slices of a Blob; makes the index by walking the Blob, or takes a ready
one), `rangeImage` (HTTP Range requests on `initrd.tar`, index from `initrd.tar.idx`; an
answer that is not 206 is an error). All four ran.

**Switching modes, same build.**

| Where | Old behaviour | Lazy |
|---|---|---|
| Boot parameter | `ucos.image=whole` or nothing | `ucos.image=lazy`, optionally `ucos.progs=kernel`, `ucos.evict=close` |
| `tools/run.mjs`, `tools/shot.mjs` and every suite that starts them | nothing, or `UCOS_IMAGE=whole` | `UCOS_IMAGE=lazy`, optionally `UCOS_PROGS=kernel`, `UCOS_EVICT=close`, `UCOS_IMAGE_SYNC=1` (Node only: the file is read inside the kernel's request, nobody parks) |
| The page | nothing | `?image=blob` (archive fetched whole, `.tar.gz` unpacked, kept as a Blob) or `?image=range` (index now, files by Range request) |

`boot/host.mjs` reads the environment variables itself when it runs under Node. That is a
shortcut for the prototype. `make dist` now also writes `initrd.tar.idx` (it runs
`node tools/mkindex.mjs`, so the dist target needs Node, which the build did not need before).
`tools/browser.mjs` got Range support in its file server and a `--no-range` switch.

Assumptions made, all reversible: the names of the parameters; the header byte used for the
flags; the fixed list of eight whole files; eviction only at `refs == 0`; `-EIO` for a failed
fetch; the table starts at 2,048 entries of 48 bytes (98,304 bytes for 458 files; exact
sizing would be 21,984).

## 2. Correctness

`tools/test.sh build-image` (what `make test` runs), log in `prototype_image_tests.log`:

| Mode | kernel 344 | kernel admin 62 | C library 335 | uconf 66 | shell 250 | sound 37 | network 89 | router 24 | platform 27 |
|---|---|---|---|---|---|---|---|---|---|
| `UCOS_IMAGE=whole` | ok | ok | ok | ok | ok | ok | ok | ok | ok |
| `UCOS_IMAGE=lazy` | ok | ok | ok | ok | ok | ok | ok | ok | ok |
| lazy, `UCOS_EVICT=close` | ok | ok | ok | ok | ok | ok | ok | ok | ok |
| lazy, `UCOS_PROGS=kernel` | ok | ok | ok | ok | ok | ok | ok | ok | ok |
| lazy, `UCOS_PROGS=kernel UCOS_EVICT=close` | ok | ok | ok | ok | ok | ok | ok | ok | ok |
| lazy, `UCOS_IMAGE_SYNC=1` | ok | ok | ok | ok | ok | ok | ok | ok | ok |

Also run, not part of `make test`: `tools/tests/vfs-tar.mjs` (odd archives: long names, pax,
links; uses the in-memory source) 11 checks, 0 failed in whole, lazy and lazy with eviction;
`tools/tests/persist.mjs` 11 checks, 0 failed in the same three modes.

Desktop screenshots (`tools/shot.mjs --script=tools/tests/desktop.mjs`), four runs: whole,
lazy, lazy with eviction, lazy with `progs=kernel`. All six screenshots were written in each.
Compared with whole pixel by pixel, each of the 18 lazy screenshots differs only inside the
bar's row (y 19 to 34: clock, memory and rate figures), 208 to 1,641 pixels. I looked at
`04-htop.png` of the lazy run and at two Chromium screenshots: the desktop, the terminals and
the man page are drawn. Screenshots are in `build-image/shots-*`.

Nothing failed, so there was nothing to compare against unchanged sources. Whole mode in
this build is the reference; an unmodified build of `8ec4882` was not made.

## 3. Memory

Node, `prototype_image_boot.mjs` (shell: `init=/bin/sh`, 8 rounds, sizes the same in every
round) and `prototype_image_mem.mjs` under `tools/shot.mjs` (desktop stages, one run per
mode; the desktop row was also the same in 8 further rounds). "Heap in use" is the
allocator's `kmem_used()`; it includes the framebuffer and everything else the kernel holds.

| Stage | | whole | lazy | lazy evict=close | lazy progs=kernel | lazy progs=kernel evict=close |
|---|---|---|---|---|---|---|
| Shell booted, ran `echo` | kernel memory | 16,056,320 | 3,145,728 | 3,145,728 | 3,145,728 | not run |
| | heap in use | 14,022,944 | 1,239,968 | 1,240,000 | 1,240,000 | not run |
| Default desktop (bar, keybinding sheet, one terminal) | kernel memory | 22,937,600 | 13,697,024 | 13,697,024 (12,648,448 in most of the 8 rounds) | 13,697,024 | 13,697,024 |
| | heap in use | 21,081,792 | 11,486,320 | 8,298,896 | 12,110,016 | 8,838,416 |
| | image bytes in kernel memory | 12,892,160 | 3,187,331 | 0 | 3,810,866 | 539,387 |
| Session: three terminals, `ls`, `bc`, `seq`, `sort`, `head`, `grep`, `wc`, `man sh` | kernel memory | 25,034,752 | 15,794,176 | 13,697,024 | 15,794,176 | 16,318,464 |
| | heap in use | 23,312,576 | 13,726,320 | 10,529,680 | 14,537,824 | 11,069,216 |
| | image bytes in kernel memory | 12,892,160 | 3,196,525 | 0 | 4,007,733 | 539,387 |

The lazy overhead in the heap at the shell stage is 109,184 bytes (14,022,944 minus the
archive's 12,892,160 is 1,130,784; lazy has 1,239,968): the entry table (98,304) and the
copies of the whole files (10,755), plus 4 bytes per inode.

What the kernel memory figure hides: the memory grows to the peak and stays. In the lazy
desktop the peak includes the 2.57 MB terminal font while it is read. With eviction the heap
in use at the end is 3.2 MB lower than without, the memory size 1.0 to 2.1 MB lower.

Image bytes actually brought in (lazy, progs=host), by kind:

| Session | into kernel memory: programs | fonts | rest | read by the host to compile: programs | files |
|---|---|---|---|---|---|
| Boot to a shell | 0 | 0 | 0 | 140,131 | 1 (`sh`) |
| Shell session of the timing script (sort, cc, cat, a font, cp, cmp, ls) | 27,072 (`ls`, read by `cp` and `cmp`) | 2,573,248 | 129 | 437,525 (6 programs) | not counted |
| Default desktop | 0 | 3,182,240 (3 fonts) | 5,091 (7 files) | 646,977 (10 programs) | 20 |
| Desktop session above | 0 | 3,182,240 | 14,285 (8 files) | 834,650 (18 programs) | 29 |

With `progs=kernel` the desktop brings 623,535 bytes of programs into kernel memory (9
programs; `init` goes through the host) and the session 811,208. With `evict=close` the
desktop fetches 5,009,216 bytes of fonts for 3,182,240 different bytes (1,843,476 fetched a
second time during boot, because programs open the same font one after another), and the
whole session fetches 8,849,808 bytes, of which 5,653,283 are repeats.

The same in Chromium (`prototype_image_browser.mjs`, 5 runs per mode, `?nostore`): kernel
memory 22,937,600 whole and 13,697,024 in both lazy modes at the desktop; after a second
terminal, `man sh` and a pipeline 23,986,176 against 14,745,600. Identical in all 5 runs.

**Host process memory.** Node: `process.memoryUsage().rss` after two `gc()` calls
(`--expose-gc`), median of 8 rounds (min to max). It includes every program's memory, compiled
code and Node itself. In whole mode the tools also hold the archive as a Buffer.

| Stage | whole | lazy (file source) | lazy evict=close | lazy, Blob source | lazy, Range source |
|---|---|---|---|---|---|
| Shell booted | 91,078,656 (90.6 to 91.2 MB) | 66,211,840 (65.8 to 66.4) | 66,242,560 | 84,858,880 | 90,546,176 |
| End of the shell session | 94,717,952 | 72,259,584 | 72,198,144 | 95,825,920 | 96,440,320 |
| Default desktop | 131,842,048 (131.4 to 132.4) | 109,844,480 (109.5 to 110.5) | 110,706,688 | not run | not run |

Node's Blob is held in memory and the Range rows include an HTTP server in the same process,
so those two columns say nothing about a browser.

Chromium: Pss from `/proc/PID/smaps_rollup` of every process of the Chromium the tool
started, after `HeapProfiler.collectGarbage` and 1.5 s. Median of 5 runs (min to max), MB.
The first run of each mode was the lowest in the browser process by about 15 MB.

| Default desktop | whole (`.tar.gz` unpacked to an array) | `?image=blob` | `?image=range` |
|---|---|---|---|
| Renderer | 186.0 (181.2 to 190.2) | 154.1 (143.2 to 158.1) | 162.3 (152.8 to 164.8) |
| Browser process | 104.2 (89.1 to 104.8) | 115.1 (98.5 to 117.6) | 104.2 (87.7 to 106.1) |
| All processes | 390.6 (363.8 to 396.3) | 368.7 (332.2 to 371.6) | 366.6 (331.9 to 367.3) |

After the second terminal and the man page the three columns each rose by 4 to 6 MB.
Whether Chromium keeps this 12.9 MB Blob in memory or on disk was not established. The
browser process being about 11 MB larger in Blob mode suggests memory at this size.

## 4. Speed

Node, `prototype_image_boot.mjs`, 8 alternating rounds per configuration while holding the
quiet lock, load 1.92 to 2.54 (shell rounds 08:03:10 to 08:03:36, desktop rounds repeated
08:04:26 to 08:04:50 after a fault in the script: the first desktop rounds counted only one
frame and were thrown away). Milliseconds, best / median, from just before the kernel and the
image are read from disk. In brackets the ratio to whole (best, median). A star marks a row
where both ratios pass 5%. Full tables with all eight configurations:
`prototype_image_tables.md`.

| | whole | lazy | lazy evict=close | lazy progs=kernel | lazy sync |
|---|---|---|---|---|---|
| Read the kernel and the image (lazy: the index) | 2.78 / 2.92 | 0.76 / 0.81 (0.27, 0.28)* | 0.76 / 0.80 (0.27, 0.27)* | 0.78 / 0.87 (0.28, 0.30)* | 0.79 / 0.89 (0.28, 0.30)* |
| `boot()` returned | 15.26 / 17.60 | 10.66 / 11.35 (0.70, 0.64)* | 10.60 / 11.50 (0.69, 0.65)* | 11.03 / 12.56 (0.72, 0.71)* | 10.61 / 11.75 (0.69, 0.67)* |
| Shell ran its first command | 20.84 / 22.94 | 16.23 / 17.12 (0.78, 0.75)* | 16.02 / 17.70 (0.77, 0.77)* | 16.94 / 18.64 (0.81, 0.81)* | 16.12 / 17.90 (0.77, 0.78)* |
| `sort`: first start | 2.18 / 2.43 | 2.60 / 2.75 (1.19, 1.13)* | 2.65 / 2.76 (1.22, 1.14)* | 2.66 / 2.91 (1.22, 1.20)* | 2.57 / 2.81 (1.18, 1.16)* |
| `sort`: repeated start (best of 3 per round) | 0.28 / 0.31 | 0.28 / 0.30 (1.01, 0.98) | 0.37 / 0.40 (1.31, 1.30)* | 0.30 / 0.31 (1.06, 1.01) | 0.28 / 0.29 (1.01, 0.95) |
| `cc --version` (219,814 bytes): first start | 1.66 / 1.83 | 1.75 / 1.85 (1.05, 1.01) | 1.64 / 1.87 (0.99, 1.02) | 2.01 / 2.08 (1.21, 1.14)* | 1.74 / 1.83 (1.04, 1.00) |
| `cc`: repeated start | 0.28 / 0.31 | 0.27 / 0.28 (0.94, 0.91)* | 0.26 / 0.27 (0.92, 0.88)* | 0.28 / 0.29 (0.99, 0.93) | 0.27 / 0.28 (0.94, 0.92)* |
| `cat` of the 2,573,248-byte font: first | 0.47 / 0.53 | 3.08 / 3.16 (6.55, 5.99)* | 3.13 / 3.23 (6.65, 6.14)* | 3.01 / 3.16 (6.40, 6.01)* | 1.67 / 1.72 (3.54, 3.27)* |
| `cat` of the font: repeated | 0.38 / 0.41 | 0.38 / 0.40 (0.99, 0.96) | 1.99 / 2.02 (5.22, 4.89)* | 0.38 / 0.43 (1.00, 1.03) | 0.37 / 0.43 (0.98, 1.04) |
| `cp /bin/ls`, `cmp`, run the copy | 4.50 / 5.14 | 8.64 / 9.77 (1.92, 1.90)* | 9.92 / 11.39 (2.20, 2.22)* | 5.98 / 9.84 (1.33, 1.92)* | 5.16 / 5.32 (1.15, 1.04) |

Desktop (`init=/bin/init`, 1280x720; a frame is read back on the next turn of the event loop):

| | whole | lazy | lazy evict=close |
|---|---|---|---|
| `boot()` returned | 15.88 / 19.32 | 12.73 / 14.15 (0.80, 0.73)* | 12.80 / 13.85 (0.81, 0.72)* |
| First frame | 30.35 / 35.26 | 28.62 / 31.84 (0.94, 0.90)* | 28.07 / 32.92 (0.92, 0.93)* |
| Last change of 100,000 pixels or more (the terminal drew its first screen) | 201.81 / 211.35 | 188.46 / 207.84 (0.93, 0.98) | 189.65 / 206.56 (0.94, 0.98) |
| Last frame before 400 ms without change | 373.45 / 475.36 | 424.19 / 454.85 (1.14, 0.96) | 435.60 / 459.28 (1.17, 0.97) |

By the 5% rule on both ratios: boot to a shell and the first frame are faster in lazy mode
under Node (the archive is not read from disk and not copied); the time until the terminal
has drawn is not different; a program's first start is slower for `sort` (about 0.4 ms) and
not different for `cc` with the host path; a repeated start is not slower without eviction;
the first read of the large font is about 2.6 ms slower (1.2 ms with the synchronous read),
and with eviction every read of it costs about 1.6 ms more than a file held in memory. The
"repeated start of `cc` is faster" stars are 0.01 to 0.03 ms on 0.28 ms and I would not
build on them. The `cp` row includes the first start of `cp` and `cmp`.

Other sources under Node, shell rounds, same 8 rounds:

| | lazy, Blob of `initrd.tar` | lazy, `.tar.gz` unpacked into a Blob | lazy, Range requests to a server in the same process |
|---|---|---|---|
| Read kernel and image | 16.55 / 18.27 | 235.57 / 250.34 | 103.61 / 110.30 |
| Shell ran its first command | 32.34 / 35.68 | 252.83 / 268.72 | 126.87 / 134.72 |
| `sort`: first start | 2.72 / 2.86 | 2.71 / 3.06 | 7.37 / 8.07 |
| `cc`: first start | 1.75 / 1.96 | 1.58 / 1.77 | 4.62 / 5.11 |
| `cat` of the font: first | 2.93 / 3.68 | 1.67 / 1.87 | 13.59 / 19.16 |

Unpacking into a Blob took 219.1 ms best, 233.5 ms median in those rounds (once per process,
cold); walking the Blob to make the index 11.2 and 12.8 ms. Eight times in one process
(`prototype_image_gunzip.mjs`, load 2.39, no lock): into an array, as the page does today,
first 200.2, best 94.6, median 104.3 ms; into a Blob first 126.2, best 94.8, median 100.4 ms;
a 2.57 MB slice of that Blob read back in 0.5 best, 0.6 median ms. The Range session made 9 requests for 3,037,974 bytes.

Chromium, page marks in milliseconds since navigation, best / median of 5 runs, server on
127.0.0.1, no quiet lock: fetched 392 / 422 whole, 448 / 467 Blob, 255 / 277 Range; kernel up
458 / 494, 518 / 536, 331 / 360; first frame 484 / 523, 548 / 574, 389 / 413. On a real
network the Range column would change the most, in both directions (less to download before
boot, one round trip per file after it). Not measured.

## 5. Eviction

After the desktop session, lazy mode, `image_evict()` called once from the host
(`prototype_image_mem_lazy.json`):

| | before | after |
|---|---|---|
| Kernel memory | 15,794,176 | 15,794,176 (cannot shrink) |
| Heap in use | 13,726,320 | 10,529,632 |
| Image bytes in kernel memory | 3,196,525 | 0 |

It freed 3,196,525 bytes: the three fonts (3,182,240) and eight small files. Then `man sh`
and the `seq | sort | head` pipeline were run again: 9,194 bytes came back (the man page).
The fonts did not come back, because each terminal keeps its own copy of the font in its own
memory and no new program opened them. The programs came from the compile cache.

With `progs=kernel` the same call freed 3,468,346 bytes; 539,387 bytes of programs stayed,
because their processes were running. The second use brought back 83,862 bytes (the man page
and the programs of the pipeline: a spawn fetches the bytes again although the host still has
the compiled program).

With `ucos.evict=close` nothing of the image stays: heap in use 8,298,896 at the desktop and
10,529,680 after the session, 3.19 MB less than lazy without eviction. The price is in
section 3: 8,849,808 bytes fetched in the session for 3,196,525 different bytes.

Cost of the second fetch, Node, file in the page cache: `cat` of the 2.57 MB font 1.99 best,
2.02 median ms each time against 0.38 / 0.40 when it stays in memory, about 0.6 ms per MB. A
repeated `sort /etc/passwd` 0.37 / 0.40 against 0.28 / 0.30 (the 129-byte file is fetched
again each time). Over Range requests to a server in the same process a first fetch of the
font took 13.59 / 19.16 ms; a second fetch over HTTP was not timed separately.

## 6. What each design choice costs

**A fetch fails after boot (network gone).** Run: `prototype_image_boot.mjs ... shell lazy
offline`, output in `prototype_image_offline.json`. With every read of the source failing:
- Reading a file never read before: `cat: /usr/share/man/man1/sh.1: Input/output error`. The
  kernel logs `[image] contents of inode 165 could not be fetched`. The file stays lazy.
- Starting a program never started before: the process is created, then
  `[kernel] pid 2 (seq) killed by signal 4`, and the shell sees status 132. The spawn call
  itself had already succeeded. In whole mode this cannot happen.
- Programs started before and files still in memory worked (`sort /etc/passwd | cat | cmp`).
- When the source came back the same commands worked (`9194`, `1 2 3`, status 0). Nothing
  needed a restart.
Several processes waiting on the same failed fetch: the code gives each of them `EIO`; that
case was not tested.

**Offline use.** With the Blob source the whole image is in the browser after boot, so going
offline changes nothing. With the Range source only what was used is there: files still in
kernel memory and programs already compiled. Eviction and the Range source together mean a
file that was readable can become unreadable offline. No service worker or cache was looked
at.

**The store's "first change of an image file copies all of it".** Unchanged. Run with
`tools/run.mjs --store`, both modes: `chmod 600` on a 289,624-byte font wrote a batch of 165
bytes and fetched nothing; appending one byte to the 319,368-byte font wrote 319,739 bytes
of batches in whole and in lazy mode alike (in lazy mode the file is first fetched whole into
kernel memory, 319,368 bytes, then stored whole). The store file ended at 319,953 bytes in
both. On the second boot the changed font came from the store and the chmod-ed one from the
image with its stored mode. `persist.mjs` passes in both modes. One difference in lazy mode:
the image's own copy of a file the store has replaced is never loaded; in whole mode it stays
in kernel memory beside the stored copy.

**A server without Range support.** Run under Node with a server that answers 200 and the
whole file: `[host] pid 1: .../initrd.tar: HTTP 200, not a range`, then
`[kernel] pid 1 (sh) killed by signal 4`. The system does not boot. The prototype does not
cancel the body, so each attempt may download all 12.9 MB. Options, none built: probe once at
boot and fall back to downloading the archive into a Blob; or accept a 200 answer as the whole
archive and keep it. `tools/browser.mjs --no-range` exists for this but was not run in
Chromium.

**The `.tar.gz` form.** Ranges of a gzip stream cannot be unpacked on their own. Options:
1. Unpack once into a Blob at boot (`?image=blob`, built and run). Download stays 5,273,817
   bytes. Node: unpacking into a Blob costs the same as into an array (94.8 against 94.6 ms
   best, warm). Chromium: "fetched" mark 448 / 467 ms
   against 392 / 422 for today's unpack into an array (56 ms and 45 ms more, localhost).
   Renderer memory 32 MB lower than whole, browser process 11 MB higher (medians).
2. Serve the plain `initrd.tar` and use Range (`?image=range`, built and run). Chromium
   requested the 298,741-byte index and 20 ranges, 3,839,331 bytes, to reach the default
   desktop, and 25 ranges, 3,924,447 bytes, with the second terminal and the man page. That
   is less than the 5,274,746 bytes of the `.tar.gz`, uncompressed on the wire. Fonts are
   3,182,240 of those bytes.
3. Compress each file on its own and index the packed offsets (a different image format).
   Not built.
4. Let the server compress Range answers. Not examined; whether a given server or CDN does
   so for ranges is unknown here.

**Programs compiled by the host.** Program bytes never enter kernel memory (0 bytes in every
lazy run with the default). The compile cache holds every compiled program for the life of
the page, as today. A failed read surfaces as a killed process, not as an error from spawn.

**The kernel cannot wait at boot.** Any file the kernel reads by itself must be in the index
whole. Today that is a fixed list of eight paths in `boot/image.mjs`. A new such reader that
is not on the list sees a lazy file: `settings_read` returns `-EAGAIN` for one, the others
would need the same care.

## 7. Risks, and what was not done or not tested

Risks seen while building it:
- The index and the archive must match. A page that keeps running while the server gets a
  new `initrd.tar` would read ranges of the new archive with the old index and get wrong
  bytes without any error. Nothing checks this (no ETag, no `If-Range`, no version in the
  URL). Under Node the index is remade only when the archive's modification time is newer.
- One network round trip per file on first use, and no read-ahead or batching: 20 requests
  to reach the desktop. Not measured on a real network.
- Whether the deployment's server and the Cloudflare Tunnel pass Range requests through
  unchanged was not checked.
- A browser sends `Accept-Encoding` with a Range request; what a compressing server answers
  was not examined.
- A file is whole in kernel memory while it is open, so the peak still holds the largest
  open file (the 2.57 MB font during boot).
- `/proc/cmdline` now shows the extra `ucos.` parameters. Each inode is 4 bytes larger.
- `boot/host.mjs` reading `process.env` is a shortcut, not a design.

Not done:
- The settings backup dialog in the lazy page modes: its build identity hashes the whole
  archive; the page passes nothing there, so the dialog would fail when used.
- The research hook `extend` (worker prototype) was not looked at with the new imports.
- No fallback when Range is missing; no cancel of a 200 answer; no check that index and
  archive belong together; no prefetch; no limit or policy for eviction beyond the two tried.
- A spawn with `progs=kernel` fetches the bytes again after eviction even when the host has
  the compiled program.

Not tested:
- Firefox and Safari: not run at all. Chromium: headless only, 127.0.0.1 only, 5 runs per
  mode, one script; `--no-range` not run there; no Chromium timing under the quiet lock.
- Whether a browser keeps the Blob on disk.
- A real network, a real server, the deployment.
- The component suites (terminal, window manager, editor, htop, fetch, Doom), `kfuzz`,
  `integ-store.mjs`, the browser suites other than my own script.
- Doom started from the lazy image.
- Two processes waiting on one failed fetch; a file unlinked or replaced while its fetch is
  in flight (the code handles both; neither was exercised on purpose).
- A persistent store in the browser (IndexedDB) together with the lazy image; only the
  Node file store was run.
- An unmodified build of `8ec4882` as a second reference.
- Resident memory of Node for the desktop with the Blob and Range sources.

## 8. Files

All beside this file, prefix `prototype_image`:

| File | What |
|---|---|
| `prototype_image.diff` | `git diff` of the worktree plus the three new files |
| `prototype_image_boot.mjs` | one timed and measured boot under Node (shell or desktop, any source) |
| `prototype_image_rounds.jsonl`, `prototype_image_rounds_desktop.jsonl` | the 64 shell and 24 desktop rounds, one JSON line each |
| `prototype_image_tables.py`, `prototype_image_tables.md` | best, median, ratios, sizes from the rounds |
| `prototype_image_mem.mjs`, `prototype_image_mem_*.json` | desktop stages, eviction and reuse, per mode, with the list of files brought in |
| `prototype_image_browser.mjs`, `prototype_image_browser_*_N.json` | the Chromium runs (whole, blob, range; N = 1 to 5) |
| `prototype_image_offline.json` | the run with the source failing |
| `prototype_image_gunzip.mjs`, `prototype_image_gunzip.json` | unpacking the `.tar.gz` into an array and into a Blob under Node |
| `prototype_image_tests.log` | the suite, screenshot, memory, round and browser logs |
| `prototype_image_runners.sh.txt` | the shell runners used (they live in the worktree under `proto/`) |

Left behind in the worktree: `build-image/` (the build, `dist/`, screenshots in `shots-*`,
`tmp/` with the Chromium profiles and two store files, 91 MB) and `proto/` (runners and logs).

## Follow-up: Chromium under the lock, from the optimization stream (2026-12-01)

16 rounds, one window, load 1.9 to 3.3, localhost. Best / median for whole; ratios against whole (ctl is whole measured again). Memory is Pss 5 s after boot and a forced collection. Entry in `.track/OPT.md`.

| | whole | ctl | Blob | Range |
|---|---|---|---|---|
| Fetched, ms | 380 / 438 | 0.963 / 0.932 | 1.066 / 1.096 | 0.607 / 0.636 |
| Kernel up, ms | 448 / 503 | 0.968 / 0.938 | 1.060 / 1.089 | 0.687 / 0.716 |
| First frame, ms | 472 / 528 | 0.970 / 0.944 | 1.064 / 1.116 | 0.752 / 0.778 |
| Renderer Pss, MB | 175 / 181 | 1.000 / 0.999 | 0.834 / 0.823 | 0.871 / 0.862 |
| All processes Pss, MB | 369 / 375 | 0.995 / 1.000 | 0.946 / 0.944 | 0.927 / 0.928 |

- Range: first frame 22 to 25% sooner, renderer 13 to 14% smaller. On localhost the time gain is the smaller download before boot; a real network changes that row most.
- Blob: renderer 17 to 18% smaller, first frame 6 to 12% later (the control went 3 to 6% the other way).
- Whole browser 5 to 7% smaller with either source.
