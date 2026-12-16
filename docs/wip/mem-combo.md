# Prototype: fonts per glyph and a lazy image together, with partial fill (COMBO)

Measurement only. Not for main: nothing was committed, pushed or proposed, and no other
session was told. Written 2026-12-01, 08:18 to 09:35 WET. Tree:
`$UC_ROOT/.worktrees/mem-combo`, detached at `8ec4882` (origin/main). Build
directory `build-combo`, one build for every figure below (kernel built 08:38). Diff:
`prototype_combo.diff` (26 files changed, 575 lines added, 103 removed, plus five new files:
`kernel/image.c` 317 lines, `boot/image.mjs` 127, `libgfx/ttf_fd.c` 114, `tools/fontcmp.c`,
`tools/mkindex.mjs`). It contains both earlier prototypes and what was added here.

Where it ran: Node 26.13.1 for the suites, the memory stages and the timing rounds; headless
Chromium through `tools/browser.mjs` (127.0.0.1) for one memory script, 5 runs per mode.
The laptop was shared, 1-minute load 1.4 to 2.8 during everything. The timing rounds were
taken under the quiet lock, one round per hold (about 55 s each). Sizes are exact. Times are
best and median and should be read as ratios. No recommendation is made.

Names of the modes in every table:

| Name | Fonts in programs | Boot image | Switches |
|---|---|---|---|
| old | whole file | whole in the kernel | `ucos.font=whole` (and `ucos.image=whole` or nothing) |
| fonts | per glyph (`pread`) | whole in the kernel | nothing |
| lazy | whole file | lazy, whole files on first use | `ucos.font=whole ucos.image=lazy` |
| both | per glyph | lazy, whole files on first use | `ucos.image=lazy` |
| r4, r16, r64 | per glyph | lazy, blocks of 4, 16, 64 KiB | `ucos.image=ranged ucos.block=4096` (16384, 65536) |
| r16evict | per glyph | as r16, with `ucos.evict=close` | |
| direct | per glyph | lazy, reads copied by the host into the program, nothing kept | `ucos.image=direct` |
| dsync | per glyph | as direct, the host reads inside the kernel's request (Node only, `UCOS_IMAGE_SYNC=1`) | |

## 0. Short answer

Default desktop, bytes (Node; Chromium gave the same kernel and process figures, section 6):

| | old | fonts | lazy | both | r4 | r16 | r64 | direct |
|---|---|---|---|---|---|---|---|---|
| kernel wasm memory | 23,003,136 | 23,003,136 | 13,697,024 | 13,697,024 | 10,027,008 | 10,027,008 | 11,075,584 | 10,027,008 |
| all process memories | 28,508,160 | 24,313,856 | 28,508,160 | 24,313,856 | 24,313,856 | 24,313,856 | 24,313,856 | 24,313,856 (24,051,712 in 3 of 5 runs) |
| kernel + processes | 51,511,296 | 47,316,992 | 42,205,184 | 38,010,880 | 34,340,864 | 34,340,864 | 35,389,440 | 34,340,864 (34,078,720 in 3 of 5 runs) |
| font bytes and other image bytes held in the kernel | all 12,943,360 | all | 3,187,331 | 3,187,331 | 300,003 | 480,227 | 783,211 | 0 |

- The gap is real: `both` keeps 3,182,240 bytes of fonts in the kernel, and they cannot be
  evicted there, because per glyph mode keeps each font file open (`image_evict()` freed
  14,285 bytes in `both` against 3,196,525 in `lazy`).
- Partial fill closes it: 0.30 to 0.78 MB held with a block table, nothing with direct reads.
- All nine suites of `make test` pass in all ten modes. Screenshots match the old mode.
- Speed under Node: boot is faster in every lazy mode. The page of 3,300 symbols is 3 to 4%
  slower in every per glyph mode with a block table (below the 5% rule), 19 to 22% slower
  with synchronous direct reads, and 2.8 to 3.1 times slower with asynchronous direct reads.
  The first `cat` of the 2.57 MB font is 12 times slower in ranged mode (5.5 against 0.47 ms).
- Reading 16 KiB of `glyf` at a time brings the 3,300 page to 1% of old (3,313 reads become
  70). A fallback cache of 4,096 glyphs makes the repeated repaint 13 times faster and the
  cold one 12 to 17% slower, in the old mode as well.

## 1. What was built

**Applying the two diffs.** `prototype_fonts.diff` applied cleanly. `prototype_image.diff`
then failed in two places, both the same kind: `tools/run.mjs` and `tools/shot.mjs`, the
hunk that replaces the `initrd:` line of the `boot()` call, because the fonts diff had
changed the next line (`cmdline:`, which got `ucos.font=whole`). Resolved by hand: both
changes kept. No other conflict. `bin/term/main.c` (fonts) and the kernel files (image) do
not overlap.

**Partial fill, block table (`ucos.image=ranged`, `kernel/image.c`).** Opening an unchanged
image file read-only fetches nothing (`image_keep_lazy` in `open_nd`). `reg_read` of a file
with no data in memory calls `image_read`. Each file entry has a table of block pointers
(4 bytes per block, made on the first read). A read looks for the first missing block in its
range, fetches the whole run of missing blocks up to the end of the range with one
`image_fetch` call into one allocation (an extent), parks, and runs again from the start when
woken. When every block is there it copies and only then does the caller move the file
offset. One fetch per file at a time; other readers of that file join the wait. The block
size is `ucos.block=BYTES` (rounded down to a power of two, 512 to 16 MiB, default 16384).
The last block of a file is fetched short. No read ahead beyond the blocks a read touches.

**Whole fill stays for everything else.** Open for writing, `O_TRUNC`, `truncate`, and spawn
or execve through the kernel path (`ucos.progs=kernel`) go through `image_need_data` as
before. The whole file is fetched again in that case; blocks already held are not reused,
they are freed when the whole file arrives. There is no mapping of files in this kernel.

**Direct reads (`ucos.image=direct`).** A read of an unfilled image file calls a new host
import `image_user(pid, seq, archive offset, len, buffer)`. The host reads from its source
and copies into the reading program's memory, then calls `image_user_done`. The kernel keeps
nothing. The process carries a note (file, offset, length, buffer, sequence number, state);
the retry that finds the note answered returns the length. The host copies only if
`image_user_done` says the process is still parked in that very call (`sleeping == 2`, no
signal pending on it). A short `readv`, a preemption or any signal activity at a system call
entry drops the note, and the read is asked again. With `UCOS_IMAGE_SYNC=1` under Node the
host reads synchronously inside the request and nobody parks (`dsync`).

**Eviction.** `image_evict()` and `ucos.evict=close` work in ranged mode: the blocks of a
file with no open descriptor and no fetch in flight are freed together. There is no
eviction of single blocks. Direct mode has nothing to evict.

**Switches for section 5.** `ucos.glyfra=N`: the font code reads at least N bytes of `glyf`
from a glyph's offset and serves later glyphs inside that stretch from memory
(`libgfx/ttf.c`; composites are copied out of the window first). `ucos.fbcache=N`: glyphs
in the terminal's fallback cache (default 256). Both are read from `/proc/cmdline`.

**How the modes are chosen.** Boot parameters as in the table above. Under Node:
`UCOS_FONT=whole`, `UCOS_IMAGE=whole|lazy|ranged|direct`, `UCOS_BLOCK=N`, `UCOS_EVICT=close`,
`UCOS_PROGS=kernel`, `UCOS_IMAGE_SYNC=1`, and `UCOS_EXTRA=a,b` (new, any extra boot
parameters, commas become spaces). In the page: `?image=blob|range` as before, plus
`&fill=ranged|direct` and `&cmdline=ucos.block%3D4096`.

Added on top of the two prototypes, lines differing from their trees: `kernel/image.c` 162,
`boot/host.mjs` 42, `libgfx/ttf.c` 37, `libgfx/ttf_fd.c` 37, 14 in the tools, 13 in other
kernel files (`kernel.h`, `vfs.c`, `fs_sys.c`, `signal.c`), 10 in the terminal, 7 in `ttf.h`,
2 in `page.mjs`. `kernel.wasm` is 159,183 bytes (156,268 in the image prototype).

Assumptions made, all reversible: the parameter names; one fetch per file at a time; runs
fetched only inside the range of the read; extents freed only per file; `-EIO` for a failed
fetch; a read is all or nothing (never short); `struct proc` grew by about 24 bytes and each file
entry by about 20 (not measured).

## 2. Correctness

`tools/test.sh build-combo` (what `make test` runs) on the final build, 08:40 to 08:44:

| Mode | kernel 344 | kernel admin 62 | C library 335 | uconf 66 | shell 250 | sound 37 | network 89 | router 24 | platform 27 |
|---|---|---|---|---|---|---|---|---|---|
| old | ok | ok | ok | ok | ok | ok | ok | ok | ok |
| fonts | ok | ok | ok | ok | ok | ok | ok | ok | ok |
| lazy | ok | ok | ok | ok | ok | ok | ok | ok | ok |
| both | ok | ok | ok | ok | ok | ok | ok | ok | ok |
| r4 | ok | ok | ok | ok | ok | ok | ok | ok | ok |
| r16 | ok | ok | ok | ok | ok | ok | ok | ok | ok |
| r64 | ok | ok | ok | ok | ok | ok | ok | ok | ok |
| r16evict | ok | ok | ok | ok | ok | ok | ok | ok | ok |
| direct | ok | ok | ok | ok | ok | ok | ok | ok | ok |
| dsync | ok | ok | ok | ok | ok | ok | ok | ok | ok |

90 suite runs, 0 failed. The same 90 also passed on the build before the signal handling of
direct reads was added (`tests-build2` in the log). Nothing failed, so nothing had to be
compared against the old mode.

**File contents** (`integrity.sh` in the runners file): a shell session that checksums every
font, program, man page and file in `/etc`, 16 pieces of the 2.57 MB font at odd offsets
(`tail -c +N | head -c 70003` and `od -j N -N 4099` for 8 offsets), `cmp` of the font with
itself, copy and run of `/bin/ls`, and an append to a man page (whole fill after ranged
reads). The 26 output lines are identical in old, lazy, r4, r16, r64, r16evict, direct and
dsync.

**Screenshots.** `tools/tests/desktop.mjs` (6 pictures) and the fixed variant from the
fonts prototype (6 pictures), each mode against old, every pixel outside the bar's
rectangle (x 560 to 1267, y 12 to 39):

| | fonts | lazy | both | r4 | r16 | r64 | r16evict | direct | dsync |
|---|---|---|---|---|---|---|---|---|---|
| `desktop.mjs` | equal | 5 equal, `06-brand-theme` 2,031 pixels | equal | 5 equal, `06-brand-theme` 2,192 pixels | equal | equal | equal | equal | equal |
| fixed variant | equal | equal | equal | equal | equal | equal | equal | equal | equal |

The two differences are in x 764 to 1204, y 630 to 662, the last line of htop. The fonts
prototype found the same picture differing by 1,855 pixels in that area between two runs of
the same mode. The speed scenes (ASCII, 240 symbols, 3,300 symbols) were also shot once per
mode in the switch rounds: old, r16 and the five switch modes are equal, nothing left out.
I looked at one picture of the direct mode session by eye (three terminals, fetch, man page:
all drawn).

**A failing source** (`combo_boot.mjs ... offline`, in the tests log). Ranged: a file never
read gives `Input/output error` and the kernel's `[image]` line; a file read before is still
readable from its blocks; a program never started is killed with signal 4; all work again
when the source is back. Direct: the same, except that a file read before is not readable
either (every read needs the source): `sort /etc/passwd | cat | cmp - /etc/passwd` printed
two `[host] image: offline` lines and ended with status 0, because both sides read nothing.

## 3. Memory

Node. Shell stage: `prototype_combo_boot.mjs` (`init=/bin/sh`, after one `echo`), 8 rounds.
Desktop and session: `prototype_combo_mem.mjs` under `tools/shot.mjs`, 5 runs per mode,
modes in turn, load 1.42 to 2.07. Stages are those of `prototype_image_mem.mjs`: the default
desktop (bar, keybinding sheet, one terminal with the login text), then a session with three
terminals, `ls`, `bc`, `seq | sort | head`, `grep`, `wc`, `man sh`. Resident memory is
`process.memoryUsage().rss` after two `gc()` calls. In the old and fonts columns "image
bytes held" reads 0 because the counter exists only in lazy modes: the whole archive
(12,943,360 bytes) is in kernel memory there. lazy and r16evict were not run at the shell
stage.

| bytes (one value: the same in all 5 runs) | old | fonts | lazy | both | r4 | r16 | r64 | r16evict | direct | dsync |
|---|---|---|---|---|---|---|---|---|---|---|
| shell booted: kernel wasm memory | 16,121,856 | 16,121,856 | not run | 3,145,728 | 3,145,728 | 3,145,728 | 3,145,728 | not run | 3,145,728 | 3,145,728 |
| shell booted: kernel heap in use | 14,074,176 | 14,074,144 | not run | 1,272,736 | 1,272,768 | 1,272,768 | 1,272,768 | not run | 1,272,736 | 1,272,736 |
| shell booted: sum of all process memories | 1,179,648 | 1,179,648 | not run | 1,179,648 | 1,179,648 | 1,179,648 | 1,179,648 | not run | 1,179,648 | 1,179,648 |
| shell booted: **kernel + processes** | 17,301,504 | 17,301,504 | not run | 4,325,376 | 4,325,376 | 4,325,376 | 4,325,376 | not run | 4,325,376 | 4,325,376 |
| shell booted: image bytes held in kernel memory (whole files + blocks) | 0 | 0 | not run | 0 | 0 | 0 | 0 | not run | 0 | 0 |
| shell booted: image bytes fetched into the kernel so far | 0 | 0 | not run | 0 | 0 | 0 | 0 | not run | 0 | 0 |
| shell booted: fetches into the kernel so far (whole files + block runs) | 0 | 0 | not run | 0 | 0 | 0 | 0 | not run | 0 | 0 |
| shell booted: image bytes copied straight into programs so far (direct) | 0 | 0 | not run | 0 | 0 | 0 | 0 | not run | 0 | 0 |
| shell booted: direct reads so far | 0 | 0 | not run | 0 | 0 | 0 | 0 | not run | 0 | 0 |
| shell booted: image bytes read by the host to compile programs | 0 | 0 | not run | 140,131 | 140,131 | 140,131 | 140,131 | not run | 140,131 | 140,131 |
| shell booted: programs compiled from the host source | 0 | 0 | not run | 1 | 1 | 1 | 1 | not run | 1 | 1 |
| shell booted: Node resident memory after gc() | 91,371,520 (median of 8; 90,865,664 to 91,660,288) | 91,338,752 (median of 8; 90,767,360 to 91,447,296) | not run | 66,304,000 (median of 8; 65,769,472 to 66,756,608) | 66,295,808 (median of 8; 65,810,432 to 66,543,616) | 66,285,568 (median of 8; 65,650,688 to 66,686,976) | 66,043,904 (median of 8; 65,912,832 to 66,449,408) | not run | 66,469,888 (median of 8; 66,027,520 to 66,600,960) | 66,048,000 (median of 8; 65,908,736 to 66,142,208) |
| default desktop: kernel wasm memory | 23,003,136 | 23,003,136 | 13,697,024 | 13,697,024 | 10,027,008 | 10,027,008 | 11,075,584 | 10,027,008 | 10,027,008 | 10,027,008 |
| default desktop: kernel heap in use | 21,133,024 | 21,133,216 | 11,519,120 | 11,519,312 | 8,636,032 (median of 5; 8,636,016 to 8,636,064) | 8,813,584 | 9,115,808 | 8,808,288 | 8,331,840 | 8,331,840 |
| default desktop: sum of all process memories | 28,508,160 | 24,313,856 | 28,508,160 | 24,313,856 | 24,313,856 | 24,313,856 | 24,313,856 | 24,313,856 | 24,051,712 (median of 5; 24,051,712 to 24,313,856) | 24,313,856 |
| default desktop: **kernel + processes** | 51,511,296 | 47,316,992 | 42,205,184 | 38,010,880 | 34,340,864 | 34,340,864 | 35,389,440 | 34,340,864 | 34,078,720 (median of 5; 34,078,720 to 34,340,864) | 34,340,864 |
| default desktop: image bytes held in kernel memory (whole files + blocks) | 0 | 0 | 3,187,331 | 3,187,331 | 300,003 | 480,227 | 783,211 | 475,136 | 0 | 0 |
| default desktop: image bytes fetched into the kernel so far | 0 | 0 | 3,187,331 | 3,187,331 | 300,003 | 480,227 | 783,211 | 488,484 (median of 5; 488,484 to 490,516) | 0 | 0 |
| default desktop: fetches into the kernel so far (whole files + block runs) | 0 | 0 | 10 | 10 | 51 | 31 | 19 | 36 (median of 5; 36 to 37) | 0 | 0 |
| default desktop: image bytes copied straight into programs so far (direct) | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 417,675 (median of 5; 415,851 to 418,291) | 416,147 (median of 5; 415,879 to 416,215) |
| default desktop: direct reads so far | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 301 (median of 5; 300 to 303) | 302 (median of 5; 301 to 303) |
| default desktop: image bytes read by the host to compile programs | 0 | 0 | 663,041 | 663,041 | 663,041 | 663,041 | 663,041 | 663,041 | 663,041 | 663,041 |
| default desktop: programs compiled from the host source | 0 | 0 | 10 | 10 | 10 | 10 | 10 | 10 | 10 | 10 |
| default desktop: Node resident memory after gc() | 123,916,288 (median of 5; 123,641,856 to 124,518,400) | 119,701,504 (median of 5; 119,062,528 to 120,184,832) | 113,025,024 (median of 5; 112,660,480 to 113,504,256) | 109,113,344 (median of 5; 108,113,920 to 109,338,624) | 105,144,320 (median of 5; 104,955,904 to 106,385,408) | 105,660,416 (median of 5; 105,238,528 to 105,955,328) | 106,201,088 (median of 5; 105,582,592 to 106,721,280) | 105,390,080 (median of 5; 105,107,456 to 106,823,680) | 104,386,560 (median of 5; 103,346,176 to 105,287,680) | 105,869,312 (median of 5; 105,041,920 to 106,287,104) |
| session: kernel wasm memory | 25,100,288 | 25,100,288 | 15,794,176 | 15,794,176 | 13,172,736 | 13,172,736 | 13,172,736 | 13,172,736 | 12,124,160 | 12,124,160 |
| session: kernel heap in use | 23,363,808 | 23,364,160 | 13,759,120 | 13,759,472 | 10,884,464 (median of 5; 10,884,464 to 10,884,496) | 11,070,176 | 11,356,000 | 11,055,632 | 10,562,784 | 10,562,784 |
| session: sum of all process memories | 41,877,504 (median of 5; 41,091,072 to 41,877,504) | 34,078,720 | 41,877,504 (median of 5; 41,091,072 to 41,877,504) | 34,078,720 | 34,078,720 | 34,078,720 (median of 5; 33,292,288 to 34,078,720) | 34,078,720 | 33,292,288 (median of 5; 33,292,288 to 34,078,720) | 33,030,144 (median of 5; 32,309,248 to 33,292,288) | 34,078,720 (median of 5; 33,292,288 to 34,078,720) |
| session: **kernel + processes** | 66,977,792 (median of 5; 66,191,360 to 66,977,792) | 59,179,008 | 57,671,680 (median of 5; 56,885,248 to 57,671,680) | 49,872,896 | 47,251,456 | 47,251,456 (median of 5; 46,465,024 to 47,251,456) | 47,251,456 | 46,465,024 (median of 5; 46,465,024 to 47,251,456) | 45,154,304 (median of 5; 44,433,408 to 45,416,448) | 46,202,880 (median of 5; 45,416,448 to 46,202,880) |
| session: image bytes held in kernel memory (whole files + blocks) | 0 | 0 | 3,196,525 | 3,196,525 | 317,389 | 505,805 | 792,405 | 491,520 | 0 | 0 |
| session: image bytes fetched into the kernel so far | 0 | 0 | 3,196,525 | 3,196,525 | 317,389 | 505,805 | 792,405 | 532,637 (median of 5; 532,637 to 534,669) | 0 | 0 |
| session: fetches into the kernel so far (whole files + block runs) | 0 | 0 | 11 | 11 | 55 | 33 | 20 | 54 (median of 5; 54 to 55) | 0 | 0 |
| session: image bytes copied straight into programs so far (direct) | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 699,528 (median of 5; 697,496 to 699,768) | 697,668 (median of 5; 697,448 to 697,668) |
| session: direct reads so far | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 546 (median of 5; 545 to 547) | 545 |
| session: image bytes read by the host to compile programs | 0 | 0 | 850,714 | 850,714 | 850,714 | 850,714 | 850,714 | 850,714 | 850,714 | 850,714 |
| session: programs compiled from the host source | 0 | 0 | 18 | 18 | 18 | 18 | 18 | 18 | 18 | 18 |
| session: Node resident memory after gc() | 142,950,400 (median of 5; 142,270,464 to 144,855,040) | 135,172,096 (median of 5; 134,103,040 to 139,571,200) | 134,721,536 (median of 5; 132,788,224 to 135,053,312) | 125,915,136 (median of 5; 124,276,736 to 127,246,336) | 123,400,192 (median of 5; 121,176,064 to 124,465,152) | 122,208,256 (median of 5; 120,287,232 to 123,449,344) | 123,838,464 (median of 5; 123,338,752 to 124,747,776) | 122,220,544 (median of 5; 120,221,696 to 123,711,488) | 122,167,296 (median of 5; 120,709,120 to 123,199,488) | 121,970,688 (median of 5; 120,995,840 to 123,170,816) |
| after image_evict(): kernel heap in use | 23,363,808 | 23,364,160 | 10,562,432 | 13,745,056 | 10,869,824 | 11,055,568 | 11,341,392 | 11,055,632 | 10,562,784 | 10,562,784 |
| after image_evict(): bytes freed | 0 | 0 | 3,196,525 | 14,285 | 14,285 | 14,285 | 14,285 | 0 | 0 | 0 |
| man page and pipeline again: image bytes held in kernel memory | 0 | 0 | 9,194 | 3,191,434 | 312,298 | 500,714 | 787,314 | 491,520 | 0 | 0 |

Reading of the table:
- Kernel memory at the desktop: 23.0 MB old, 13.7 MB lazy or both, 10.0 MB r4, r16 and
  direct, 11.1 MB r64. The heap in use differs by what is held: 8.33 MB direct, 8.64 r4,
  8.81 r16, 9.12 r64, 11.52 both.
- What is held in blocks at the desktop: 300,003 bytes (r4, 51 fetches), 480,227 (r16, 31),
  783,211 (r64, 19). Direct: 301 reads for 417,675 bytes copied, none kept.
- In ranged mode the three fonts account for almost all of it. In the r16 try run: FiraCode
  Regular 212,992 bytes in 12 fetches, FiraCode Bold 163,840 in 9, the 2.57 MB fallback
  114,688 in 4.
- `both` after `image_evict()`: 14,285 bytes freed, the fonts stay (open descriptors). In
  ranged mode the same call also frees 14,285: the font blocks stay for the same reason.
- r16evict against r16 at the session: 14,285 bytes less held, 26,832 bytes more fetched.
- Resident memory of Node follows: 123.9 MB old, 119.7 fonts, 113.0 lazy, 109.1 both, 104.4
  to 106.2 for the partial modes (medians; the partial modes overlap each other).
- The process sum varies by one terminal's growth step in some runs (786,432 bytes at the
  session, 262,144 at the desktop in direct mode); the ranges are in the table.

After a full sequential read, a ranged file is whole in blocks: the terminal scenes end
with 1.31 MB (r4) to 1.76 MB (r64) held, most of it the fallback font after the 3,300
symbol page, and `cat` of the font leaves all 2,573,248 bytes in blocks until evicted.

## 4. Speed

Node, 8 rounds, each mode once per round, order reversed every other round, 09:03 to 09:13,
each round under the quiet lock, load 1.49 to 1.91. Three boots per mode and round:
`prototype_combo_boot.mjs` shell, the same for the desktop, and `prototype_combo_speed.mjs`
(the terminal as pid 1, 9 cold and 9 warm repaints per scene). Milliseconds, best / median
over the rounds; in brackets the ratio of bests and of medians to old; a star when both
pass 5% in the same direction. Full table: `prototype_combo_speed_tables.md`.

| ms, best / median (ratio of bests, ratio of medians to old; * = both beyond 5%) | old | dsync | direct | r64 | r16 | r4 | both | fonts |
|---|---|---|---|---|---|---|---|---|
| shell ran its first command (from before the kernel is read) | 19.05 / 22.01 | 16.82 / 19.59 (0.88, 0.89)* | 16.36 / 16.51 (0.86, 0.75)* | 16.17 / 17.12 (0.85, 0.78)* | 16.72 / 17.91 (0.88, 0.81)* | 16.25 / 17.20 (0.85, 0.78)* | 16.12 / 17.24 (0.85, 0.78)* | 19.28 / 23.91 (1.01, 1.09) |
| first frame of the desktop | 30.15 / 33.06 | 23.08 / 25.61 (0.77, 0.77)* | 25.10 / 28.48 (0.83, 0.86)* | 25.68 / 28.62 (0.85, 0.87)* | 25.37 / 26.20 (0.84, 0.79)* | 26.49 / 28.33 (0.88, 0.86)* | 25.18 / 26.41 (0.84, 0.80)* | 26.93 / 27.70 (0.89, 0.84)* |
| desktop: the terminal drew its first screen (last change of 100,000 pixels or more) | 174.93 / 183.30 | 171.35 / 179.99 (0.98, 0.98) | 166.48 / 175.11 (0.95, 0.96) | 172.59 / 176.87 (0.99, 0.96) | 170.01 / 179.12 (0.97, 0.98) | 165.23 / 172.69 (0.94, 0.94)* | 168.91 / 175.81 (0.97, 0.96) | 169.65 / 177.27 (0.97, 0.97) |
| terminal as pid 1: first frame, ms after main | 6.62 / 6.90 | 6.71 / 7.34 (1.01, 1.06) | 8.66 / 9.22 (1.31, 1.34)* | 7.80 / 8.20 (1.18, 1.19)* | 7.90 / 8.65 (1.19, 1.25)* | 8.39 / 8.91 (1.27, 1.29)* | 7.85 / 8.27 (1.19, 1.20)* | 6.35 / 6.90 (0.96, 1.00) |
| ASCII page: cold repaint (best of 9 in the boot) | 2.27 / 2.30 | 2.58 / 2.62 (1.14, 1.14)* | 4.63 / 5.27 (2.04, 2.29)* | 2.33 / 2.34 (1.02, 1.01) | 2.33 / 2.34 (1.03, 1.01) | 2.33 / 2.34 (1.03, 1.01) | 2.33 / 2.35 (1.03, 1.02) | 2.30 / 2.32 (1.01, 1.00) |
| ASCII page: cold repaint, first of the 9 | 2.52 / 10.96 | 5.99 / 10.98 (2.37, 1.00) | 8.87 / 37.36 (3.52, 3.41)* | 3.13 / 11.70 (1.24, 1.07)* | 6.85 / 10.91 (2.72, 1.00) | 5.74 / 8.50 (2.28, 0.78) | 6.07 / 11.15 (2.41, 1.02) | 3.17 / 11.61 (1.26, 1.06)* |
| ASCII page: warm repaint | 1.81 / 1.82 | 1.82 / 1.83 (1.00, 1.00) | 1.83 / 1.84 (1.01, 1.01) | 1.83 / 1.84 (1.01, 1.01) | 1.82 / 1.84 (1.01, 1.01) | 1.83 / 1.83 (1.01, 1.01) | 1.83 / 1.84 (1.01, 1.01) | 1.82 / 1.82 (1.00, 1.00) |
| 240 fallback symbols: cold repaint | 4.07 / 4.10 | 4.66 / 4.70 (1.14, 1.15)* | 9.51 / 10.06 (2.34, 2.46)* | 4.15 / 4.21 (1.02, 1.03) | 4.18 / 4.23 (1.03, 1.03) | 4.15 / 4.21 (1.02, 1.03) | 4.15 / 4.20 (1.02, 1.03) | 4.13 / 4.17 (1.01, 1.02) |
| 240 fallback symbols: cold, first of the 9 | 8.10 / 18.37 | 5.07 / 8.91 (0.63, 0.49)* | 10.78 / 48.49 (1.33, 2.64)* | 7.89 / 8.52 (0.97, 0.46) | 6.15 / 18.52 (0.76, 1.01) | 4.31 / 18.50 (0.53, 1.01) | 7.63 / 18.39 (0.94, 1.00) | 5.68 / 18.95 (0.70, 1.03) |
| 240 fallback symbols: warm repaint | 1.74 / 1.74 | 1.75 / 1.75 (1.00, 1.00) | 1.75 / 1.76 (1.01, 1.01) | 1.75 / 1.76 (1.01, 1.01) | 1.75 / 1.76 (1.01, 1.01) | 1.75 / 1.76 (1.01, 1.01) | 1.75 / 1.76 (1.01, 1.01) | 1.74 / 1.74 (1.00, 1.00) |
| 3,300 fallback symbols: cold repaint | 32.41 / 32.52 | 38.69 / 39.82 (1.19, 1.22)* | 91.45 / 99.48 (2.82, 3.06)* | 33.46 / 33.61 (1.03, 1.03) | 33.55 / 33.86 (1.03, 1.04) | 33.62 / 33.82 (1.04, 1.04) | 33.31 / 33.63 (1.03, 1.03) | 33.34 / 33.64 (1.03, 1.03) |
| 3,300 fallback symbols: cold, first of the 9 | 36.39 / 63.42 | 49.08 / 66.58 (1.35, 1.05) | 110.02 / 151.69 (3.02, 2.39)* | 38.88 / 69.79 (1.07, 1.10)* | 38.15 / 67.16 (1.05, 1.06) | 37.53 / 61.25 (1.03, 0.97) | 37.68 / 55.42 (1.04, 0.87) | 38.15 / 62.49 (1.05, 0.99) |
| 3,300 fallback symbols: cold, median of the 9 | 32.61 / 33.06 | 39.72 / 41.25 (1.22, 1.25)* | 93.67 / 114.45 (2.87, 3.46)* | 33.67 / 34.03 (1.03, 1.03) | 34.02 / 34.31 (1.04, 1.04) | 33.85 / 34.76 (1.04, 1.05) | 33.53 / 34.36 (1.03, 1.04) | 33.50 / 33.93 (1.03, 1.03) |
| 3,300 fallback symbols: warm repaint | 32.70 / 33.60 | 38.88 / 40.04 (1.19, 1.19)* | 91.67 / 93.77 (2.80, 2.79)* | 33.52 / 34.08 (1.03, 1.01) | 33.58 / 34.24 (1.03, 1.02) | 33.62 / 34.88 (1.03, 1.04) | 33.43 / 35.11 (1.02, 1.04) | 33.49 / 33.62 (1.02, 1.00) |
| 3,300 fallback symbols: warm, median of the 9 | 32.89 / 33.81 | 39.32 / 40.80 (1.20, 1.21)* | 96.85 / 104.42 (2.95, 3.09)* | 33.78 / 34.45 (1.03, 1.02) | 33.82 / 34.79 (1.03, 1.03) | 33.78 / 35.69 (1.03, 1.06) | 33.70 / 36.23 (1.02, 1.07) | 33.68 / 34.03 (1.02, 1.01) |
| cat of the 2,573,248-byte font: first | 0.47 / 0.50 | 0.78 / 0.80 (1.65, 1.60)* | 4.27 / 4.61 (9.06, 9.22)* | 5.50 / 5.96 (11.68, 11.92)* | 5.79 / 5.93 (12.28, 11.85)* | 5.66 / 6.00 (12.00, 11.99)* | 3.12 / 3.19 (6.61, 6.38)* | 0.48 / 0.53 (1.02, 1.05) |
| cat of the font: repeated (best of 3 in the boot) | 0.37 / 0.38 | 0.61 / 0.63 (1.66, 1.69)* | 3.53 / 4.16 (9.56, 11.09)* | 0.39 / 0.41 (1.05, 1.09)* | 0.39 / 0.41 (1.05, 1.08) | 0.39 / 0.46 (1.04, 1.22) | 0.39 / 0.42 (1.07, 1.11)* | 0.38 / 0.42 (1.03, 1.12) |
| sort: first start | 2.19 / 2.35 | 2.62 / 2.81 (1.19, 1.20)* | 2.75 / 2.94 (1.25, 1.25)* | 2.71 / 2.84 (1.23, 1.21)* | 2.76 / 2.87 (1.26, 1.22)* | 2.76 / 2.91 (1.26, 1.24)* | 2.63 / 2.88 (1.20, 1.23)* | 2.26 / 2.36 (1.03, 1.01) |
| sort: repeated start (best of 3) | 0.29 / 0.30 | 0.30 / 0.31 (1.03, 1.02) | 0.38 / 0.41 (1.33, 1.35)* | 0.29 / 0.31 (0.99, 1.01) | 0.29 / 0.32 (0.99, 1.06) | 0.29 / 0.30 (1.01, 0.99) | 0.29 / 0.30 (1.00, 1.00) | 0.28 / 0.31 (0.96, 1.01) |

| per boot of the terminal scenes (first round) | old | dsync | direct | r64 | r16 | r4 | both | fonts |
|---|---|---|---|---|---|---|---|---|
| 3,300 page: glyphs rasterized, preads, bytes in one cold repaint | 3314, 0, 0 | 3314, 3313, 950624 | 3314, 3313, 950624 | 3314, 3313, 950624 | 3314, 3313, 950624 | 3314, 3313, 950624 | 3314, 3313, 950624 | 3314, 3313, 950624 |
| terminal memory at the end | 9,568,256 | 9,043,968 | 9,043,968 | 9,043,968 | 9,043,968 | 9,043,968 | 9,043,968 | 9,043,968 |
| kernel memory at the end | 18,808,832 | 5,832,704 | 5,832,704 | 7,929,856 | 6,881,280 | 6,881,280 | 8,454,144 | 18,808,832 |
| kernel heap in use at the end | 16,823,392 | 4,022,080 | 4,022,080 | 5,787,584 | 5,518,880 | 5,339,968 | 7,207,872 | 16,823,456 |
| image bytes in kernel memory at the end (whole files + blocks) | all | 0 | 0 | 1,764,627 | 1,494,411 | 1,310,091 | 3,185,707 | all |
| fetches into the kernel: whole files, block runs; bytes | 0, 0; 0 | 0, 0; 0 | 0, 0; 0 | 0, 31; 1,764,627 | 0, 90; 1,494,411 | 0, 282; 1,310,091 | 7, 0; 3,185,707 | 0, 0; 0 |
| direct reads into the program; bytes | 0; 0 | 69743; 20,002,276 | 66480; 19,069,864 | 0; 0 | 0; 0 | 0; 0 | 0; 0 | 0; 0 |


By the rule (both ratios beyond 5%):
- Faster than old in all lazy modes: the shell's first command (0.75 to 0.89) and the first
  desktop frame (0.77 to 0.88; fonts alone also 0.89, 0.84).
- The terminal's first screen in the desktop: no difference, except r4 at 0.94, 0.94.
- Terminal as pid 1, first frame: 18 to 34% slower in both, r4, r16, r64 and direct (about
  1.2 to 2 ms: the fonts' tables arrive by fetches that park). Not in dsync, not in fonts.
- ASCII and 240 symbol pages, best cold repaint and warm repaint: no difference in fonts,
  both, r4, r16, r64. dsync 14 to 15% slower cold, direct 2.0 to 2.5 times slower cold.
- 3,300 symbols: fonts, both, r4, r16, r64 are 3 to 4% slower cold and 0 to 4% slower warm,
  in best and in median. That is under the rule's 5%, and it repeats in every such column. dsync 19 to
  22% slower. direct 2.8 to 3.1 times slower (3,313 parked reads per repaint, about 18
  microseconds each).
- First `cat` of the 2.57 MB font: 0.47 ms old, 3.12 both, 5.5 to 5.8 ranged (12 times old),
  4.27 direct, 0.78 dsync. Repeated: no starred difference for r16 and r4, stars for r64 and both at 0.39 against
  0.37 ms; direct 3.53 ms
  every time; dsync 0.61.
- `sort`, first start: 19 to 26% slower in all lazy modes (as in the image prototype).
  Repeated start: no difference, except direct at 1.33, 1.35 (0.38 against 0.29 ms).

The "first of the 9" rows mix the engine's warm-up with the fetches and scatter widely.

## 5. The 3,300 symbol page: two switches

The row did not pass 5% under Node. Chromium had it at 5 to 8% for the fonts prototype, so
both switches were built and measured anyway. 8 more rounds under the lock, 09:13 to 09:23,
load 1.4 to 2.18. Names: `oldcache` = old with `ucos.fbcache=4096`; `r16cache` = r16 with
it; `r16ra4`, `r16ra16` = r16 with `ucos.glyfra=4096`, `16384`; `r16both` = cache and 16 KiB
read ahead; `fra16` = fonts mode (whole image) with 16 KiB read ahead. Full table:
`prototype_combo_switch_tables.md`.

| ms, best / median (ratio of bests, ratio of medians to old; * = both beyond 5%) | old | fra16 | r16both | r16ra16 | r16ra4 | r16cache | r16 | oldcache |
|---|---|---|---|---|---|---|---|---|
| terminal as pid 1: first frame, ms after main | 6.45 / 6.69 | 6.33 / 6.68 (0.98, 1.00) | 7.98 / 8.67 (1.24, 1.30)* | 7.97 / 8.70 (1.24, 1.30)* | 8.29 / 8.52 (1.29, 1.27)* | 8.10 / 8.54 (1.26, 1.28)* | 8.05 / 8.46 (1.25, 1.26)* | 6.68 / 6.78 (1.04, 1.01) |
| ASCII page: cold repaint (best of 9 in the boot) | 2.27 / 2.46 | 2.35 / 2.38 (1.03, 0.97) | 2.36 / 2.38 (1.04, 0.97) | 2.36 / 2.39 (1.04, 0.97) | 2.34 / 2.35 (1.03, 0.95) | 2.33 / 2.36 (1.03, 0.96) | 2.33 / 2.35 (1.03, 0.96) | 2.29 / 2.57 (1.01, 1.05) |
| ASCII page: warm repaint | 1.82 / 1.83 | 1.82 / 1.84 (1.00, 1.00) | 1.84 / 1.84 (1.01, 1.01) | 1.83 / 1.84 (1.01, 1.01) | 1.83 / 1.83 (1.01, 1.00) | 1.83 / 1.88 (1.00, 1.03) | 1.83 / 1.84 (1.01, 1.00) | 1.82 / 1.83 (1.00, 1.00) |
| 240 fallback symbols: cold repaint | 4.04 / 4.06 | 4.14 / 4.19 (1.02, 1.03) | 4.17 / 4.23 (1.03, 1.04) | 4.17 / 4.22 (1.03, 1.04) | 4.17 / 4.20 (1.03, 1.04) | 4.17 / 4.19 (1.03, 1.03) | 4.17 / 4.20 (1.03, 1.03) | 4.06 / 4.09 (1.00, 1.01) |
| 240 fallback symbols: warm repaint | 1.74 / 1.75 | 1.75 / 1.75 (1.00, 1.00) | 1.76 / 1.77 (1.01, 1.01) | 1.75 / 1.76 (1.01, 1.01) | 1.75 / 1.76 (1.00, 1.01) | 1.76 / 1.77 (1.01, 1.01) | 1.75 / 1.76 (1.01, 1.01) | 1.75 / 1.75 (1.00, 1.00) |
| 3,300 fallback symbols: cold repaint | 32.49 / 32.64 | 32.81 / 32.94 (1.01, 1.01) | 36.88 / 37.03 (1.14, 1.13)* | 32.83 / 32.97 (1.01, 1.01) | 32.98 / 33.25 (1.01, 1.02) | 38.06 / 38.66 (1.17, 1.18)* | 33.42 / 34.02 (1.03, 1.04) | 36.45 / 36.83 (1.12, 1.13)* |
| 3,300 fallback symbols: cold, median of the 9 | 32.74 / 33.23 | 33.02 / 33.62 (1.01, 1.01) | 37.09 / 38.76 (1.13, 1.17)* | 33.10 / 33.58 (1.01, 1.01) | 33.17 / 34.67 (1.01, 1.04) | 38.45 / 41.50 (1.17, 1.25)* | 33.99 / 36.52 (1.04, 1.10) | 36.95 / 38.02 (1.13, 1.14)* |
| 3,300 fallback symbols: warm repaint | 32.87 / 34.18 | 32.98 / 34.06 (1.00, 1.00) | 2.52 / 2.64 (0.08, 0.08)* | 32.96 / 34.35 (1.00, 1.00) | 33.70 / 35.09 (1.03, 1.03) | 2.51 / 2.72 (0.08, 0.08)* | 33.63 / 36.55 (1.02, 1.07) | 2.50 / 2.57 (0.08, 0.08)* |
| 3,300 fallback symbols: warm, median of the 9 | 33.36 / 34.67 | 33.32 / 34.40 (1.00, 0.99) | 2.54 / 2.70 (0.08, 0.08)* | 33.15 / 34.88 (0.99, 1.01) | 34.09 / 35.38 (1.02, 1.02) | 2.56 / 2.78 (0.08, 0.08)* | 33.87 / 37.07 (1.02, 1.07) | 2.53 / 2.63 (0.08, 0.08)* |

| per boot of the terminal scenes (first round) | old | fra16 | r16both | r16ra16 | r16ra4 | r16cache | r16 | oldcache |
|---|---|---|---|---|---|---|---|---|
| 3,300 page: glyphs rasterized, preads, bytes in one cold repaint | 3314, 0, 0 | 3314, 70, 1146880 | 3314, 70, 1146880 | 3314, 70, 1146880 | 3314, 262, 1081496 | 3314, 3313, 950624 | 3314, 3313, 950624 | 3314, 0, 0 |
| terminal memory at the end | 9,568,256 | 9,043,968 | 9,043,968 | 9,043,968 | 9,043,968 | 9,043,968 | 9,043,968 | 9,568,256 |
| kernel memory at the end | 18,808,832 | 18,808,832 | 6,881,280 | 6,881,280 | 6,881,280 | 6,881,280 | 6,881,280 | 18,808,832 |
| kernel heap in use at the end | 16,823,392 | 16,823,488 | 5,584,368 | 5,584,336 | 5,535,280 | 5,518,912 | 5,518,880 | 16,823,424 |
| image bytes in kernel memory at the end (whole files + blocks) | all | all | 1,559,947 | 1,559,947 | 1,510,795 | 1,494,411 | 1,494,411 | all |
| fetches into the kernel: whole files, block runs; bytes | 0, 0; 0 | 0, 0; 0 | 0, 83; 1,559,947 | 0, 83; 1,559,947 | 0, 89; 1,510,795 | 0, 90; 1,494,411 | 0, 90; 1,494,411 | 0, 0; 0 |
| direct reads into the program; bytes | 0; 0 | 0; 0 | 0; 0 | 0; 0 | 0; 0 | 0; 0 | 0; 0 | 0; 0 |


- Read ahead of 16 KiB: 3,313 reads of 950,624 bytes become 70 reads of 1,146,880 bytes per
  repaint. The page is then 1% slower than old (r16 without it: 3 to 4% in the same rounds).
  4 KiB: 262 reads, 1 to 2%. Kernel heap 65,456 bytes higher with 16 KiB (more of the font
  touched), 16,400 with 4 KiB. The window itself is one buffer of N bytes per open font in
  the program.
- A fallback cache of 4,096 glyphs: the repeated repaint drops from 33 ms to 2.5 ms, in
  old mode too, since the page then fits the cache. The cold repaint is 12 to 17% slower
  with the larger cache in every mode that has it (old included). The terminal's memory size
  at the end was the same 9,043,968 (per glyph) and 9,568,256 (old) with and without it; the
  bytes in use inside the heap were not measured.
- Pictures of the three scenes are equal to old in all seven modes.

## 6. Chromium

`prototype_combo_browser.mjs` (the image prototype's script: default desktop, then a second
terminal, `man sh`, a pipeline), headless, 127.0.0.1, 5 runs per mode, modes in turn, 09:23
to 09:31, load 1.48 to 2.79, no quiet lock. Lazy modes use `?image=blob`. Pss from
`/proc/PID/smaps_rollup` after a collection, median (min to max), MB.

| | old | fonts | both | r16 | r4 | direct |
|---|---|---|---|---|---|---|
| default desktop: kernel wasm memory | 23,003,136 | 23,003,136 | 13,697,024 | 10,027,008 | 10,027,008 | 10,027,008 |
| default desktop: kernel heap in use | 21,132,992 | 21,133,184 | 11,519,280 | 8,813,552 | 8,636,000 | 8,331,808 |
| default desktop: sum of process memories | 28,508,160 | 24,313,856 | 24,313,856 | 24,313,856 | 24,313,856 | 24,313,856 |
| default desktop: kernel + processes | 51,511,296 | 47,316,992 | 38,010,880 | 34,340,864 | 34,340,864 | 34,340,864 |
| default desktop: image bytes held in the kernel | all | all | 3,187,331 | 480,227 | 300,003 | 0 |
| default desktop: fetches into the kernel; direct reads | 0; 0 | 0; 0 | 10; 0 | 31; 0 | 51; 0 | 0; 302 |
| default desktop: renderer Pss | 187.7 (185.6 to 192.9) | 184.4 (179.6 to 188.1) | 151.8 (150.1 to 154.7) | 151.5 (146.9 to 153.5) | 148.5 (146.4 to 151.4) | 151.1 (144.0 to 153.4) |
| default desktop: browser process Pss | 104.9 (102.7 to 105.5) | 104.9 (103.9 to 105.7) | 115.4 (114.3 to 117.4) | 117.6 (115.6 to 118.6) | 116.0 (115.3 to 118.8) | 116.7 (114.6 to 119.0) |
| default desktop: all processes Pss | 390.7 (388.1 to 399.9) | 388.8 (381.3 to 393.0) | 366.1 (362.2 to 373.2) | 368.6 (360.5 to 371.1) | 363.6 (362.5 to 364.6) | 366.4 (359.3 to 367.1) |
| after the session: kernel wasm memory | 24,051,712 | 24,051,712 | 14,745,600 | 12,124,160 | 11,075,584 | 11,075,584 |
| after the session: sum of process memories | 37,617,664 | 30,408,704 | 30,408,704 | 30,408,704 | 30,408,704 | 30,408,704 |
| after the session: kernel + processes | 61,669,376 | 54,460,416 | 45,154,304 | 42,532,864 | 41,484,288 | 41,484,288 |
| after the session: renderer Pss | 192.1 (189.6 to 196.8) | 184.5 (181.7 to 188.5) | 153.5 (152.5 to 156.4) | 153.6 (149.2 to 155.6) | 151.0 (148.6 to 156.1) | 153.4 (146.1 to 155.5) |

The WebAssembly sizes are the Node figures exactly. In Pss the step from old to the Blob
modes shows (renderer about 36 MB lower, browser process about 11 MB higher); the 3.2 to
3.7 MB between both and the partial modes is inside the run to run spread. No timing was
taken in Chromium.

## 7. Risks

- Ranged mode adds one fetch, with a park, per run of missing blocks. A program that reads
  a large file in small pieces makes many: `cat` of the font took 5.5 ms against 3.1 ms for
  one whole fetch under Node, with the file in the page cache. Over HTTP Range each run is a
  request (r4: 51 to reach the desktop, r16: 31, against 10 whole files). Not measured on a
  network.
- A file read to its end is whole in the kernel again, as extents, until nobody has it open
  and something evicts it. With `ucos.evict=close` that is at the last close.
- Blocks of an open file never go. A terminal keeps its fonts open for its whole life.
- The extent of a read cannot be freed block by block, and a whole fill fetches again
  what the blocks already hold.
- Direct mode: every read is a round trip through the host. Asynchronous, it costs about
  18 microseconds per read under Node and parks the process each time. A browser has no
  synchronous way to read a Blob on the main thread, so `dsync` is a Node figure only.
- Direct mode offline: nothing that was read before stays readable.
- Direct mode and signals: the rules in section 1 were written from reading the code. No
  test interrupts a direct read with a signal, makes a short `readv`, or kills a reader while
  its read is in flight. The suites pass in direct mode, and they include the signal tests of
  the kernel suite, but none of those reads an image file at that moment.
- A draw can now wait on the host. In ranged mode the first use of a glyph whose block is
  missing parks the terminal inside its repaint; in direct mode every glyph does.
- The failed-fetch bookkeeping is a bit per pid, as in the image prototype. A pid that is
  reused before it collected its error would get an `EIO` that was not its own.
- All risks listed in `prototype_fonts.md` and `prototype_image.md` still apply (index and
  archive must match, no Range fallback, fonts rewritten in place, one descriptor per font).

## 8. Not done, not tested

- No timing in Chromium, so the 3,300 symbol row and the two switches have Node figures only.
  The fonts follow-up found that row 5 to 8% slower in Chromium for per glyph alone.
- Firefox and Safari: not run. Chromium: headless, localhost, Blob source only. `?image=range`
  with `fill=ranged` or `direct` was not run, nor any real network.
- The lazy and r16evict modes at the shell stage; r64 and dsync in Chromium; lazy (fonts
  whole, image lazy) in the timing rounds. For lazy alone see `prototype_image.md`.
- The component suites (terminal, window manager, editor, htop, fetch, Doom), `kfuzz`,
  `vfs-tar.mjs`, `persist.mjs`, the persistent store with ranged or direct mode, and
  `ucos.progs=kernel` with ranged or direct mode: not run.
- The native font comparison (`tools/fontcmp.c`) was not rerun, and not with read ahead on.
  Read ahead was checked only by the pictures of the three speed scenes and the desktop.
- Signals, short `readv`, a killed reader, two readers of one file, an unlink while a block
  fetch is in flight: handled in the code, never exercised on purpose.
- Reuse of held blocks by a whole fill; eviction of single blocks; a limit on blocks held;
  read ahead in the kernel; a cache of composite components in the font code: not built.
- Bytes in use inside the terminal's heap with the larger glyph cache: not measured.
- An unmodified build of `8ec4882` as a second reference: not made. "old" is this build with
  both switches set to the old way.
- The settings backup dialog in the lazy page modes still fails, as in the image prototype.
- No file under `docs/` was changed. Nothing was committed.

## 9. Files

All beside this file, prefix `prototype_combo`:

| File | What |
|---|---|
| `.diff` | `git diff` of the worktree plus the five new files |
| `_boot.mjs` | one timed and measured boot under Node (shell or desktop) |
| `_mem.mjs`, `_mem.jsonl`, `_mem_tables.md` | desktop stages, 5 runs per mode, and the table |
| `_speed.mjs` | the terminal scenes |
| `_rounds_shell.jsonl`, `_rounds_desktop.jsonl`, `_rounds_term.jsonl`, `_speed_tables.md` | the 8 rounds of section 4 |
| `_switch_rounds_*.jsonl`, `_switch_tables.md` | the 8 rounds of section 5 |
| `_browser.mjs`, `_browser.jsonl` | the Chromium runs |
| `_tables.py` | makes the tables from the raw files |
| `_runners.sh.txt` | the shell runners (they live in the worktree under `proto/`) |
| `_tests.log` | suite, content, screenshot, memory, round, browser and offline logs |

Left behind, nothing deleted: the worktree `.worktrees/mem-combo` (detached at `8ec4882`,
the change uncommitted), in it `build-combo/` (431 MB: the build, `dist/`, screenshots in
`shots-*`, Chromium profiles under `tmp/`) and `proto/` (runners, logs, raw data, the
pages of text for the scenes).

## Follow-up: Chromium timing under the lock, from the optimization stream (2026-12-01 09:49)

16 rounds, two windows, load 2.08 to 4.64. Terminal as pid 1, a copy of build-combo. Sides: old = `ucos.font=whole`, image whole; r16 = `?image=blob&fill=ranged`; r16g = r16 plus `ucos.glyfra=16384`. Best / median ms for old; ratio of bests and of medians to old. A star: both past 5% and beyond the control. Notes in `.track/OPT.md` 09:49.

| Scene | old | ctl | r16 | r16g |
|---|---|---|---|---|
| First frame | 7.3 / 8.10 | 1.000, 0.963 | 1.712, 1.735 * | 1.740, 1.753 * |
| ASCII cold | 2.4 / 2.60 | 1.000, 0.981 | 1.000, 1.038 | 1.000, 1.058 |
| 240 symbols cold | 4.0 / 4.20 | 1.025, 1.000 | 1.050, 1.071 | 1.050, 1.071 |
| 3,300 symbols cold | 32.6 / 33.00 | 0.994, 0.991 | 1.055, 1.055 * | 1.009, 1.000 |
| 3,300 symbols warm | 33.0 / 36.90 | 0.997, 0.925 | 1.042, 1.003 | 1.009, 0.939 |

- Warm ASCII and 240 symbols: equal everywhere.
- The 16 KiB read ahead removes the 3,300-symbol cost in Chromium: 5.5% slower without it, level with it.
- First frame of a terminal as pid 1: 71 to 75% later with ranged fill from a Blob (Node file source: 19 to 25%). Read ahead does not change it.
- Not timed: `?image=range` with ranged fill, the desktop's first frame.
- Untried ways to narrow the first-frame row (my note, not measured): one batched fetch of a recorded list of the blocks a boot needs; a larger block for the first read of a file; the Blob read answered in the same task where the browser allows it.
