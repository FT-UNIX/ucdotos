# Prototype: fonts read per glyph, not whole (FONTS)

Measurement only. Not for main: nothing was committed, pushed or proposed, and no other
session was told. Written 2026-12-01 07:37 WET. Tree: `$UC_ROOT/.worktrees/mem-font`,
detached at `8ec4882` (origin/main at the time; the notes in `experiments.md` section 6 were
taken on `b46a945`, the font code is the same). Diff: `prototype_fonts.diff` (12 files changed,
331 lines added, 81 removed, plus two new files: `libgfx/ttf_fd.c`, 93 lines, and the native
check `tools/fontcmp.c`, 261 lines).

Everything below ran under Node on a laptop that other sessions were using (1-minute load 1.9
to 4.9 at the start of the boots). Nothing ran in a browser. The quiet lock was not taken.
Sizes are exact and were the same in all 8 rounds. Times are best and median over alternating
rounds and should be read as ratios.

## 0. Short answer

| | whole file (as today) | per glyph (prototype) |
|---|---|---|
| Every pixel the same | reference | yes: 0 differences natively (175,656 glyph renders, 4 fonts, 6 sizes) and in the OS screenshots |
| A terminal that has shown the login message | 8,716,288 bytes | 5,636,096 (3,080,192 less) |
| Default desktop, all processes | 28,508,160 | 24,313,856 (4.19 MB less, 14.7%) |
| Three terminals, one showing fallback symbols | 44,498,944 | 34,275,328 (10.22 MB less, 23.0%) |
| Full repaint of a terminal, cold and warm | reference | the same within noise |
| A page of 3,300 different symbols, each repaint | 32.28 ms best | 32.78 ms best (1.5% more; 3,313 preads, 950,624 bytes) |
| Opening the 2.57 MB fallback font | 1.78 ms best | 0.08 ms best |

## 1. What was built

A second way to open a font. The outlines (the `glyf` table) stay in the file. The program
keeps the small tables in memory and reads one glyph's outline with `pread` when that glyph
is rasterized. The glyph cache above it is unchanged, so a glyph is read once per size while
it stays in the cache.

- `libgfx/ttf.c`: `ttf_open_io(f, read, close, ctx, size)` takes a read callback, so the core
  still needs no libc headers. It reads the 12-byte header and the table directory, then
  builds one block in memory: a header, a directory of seven tables with new offsets, and the
  bytes of `head hhea maxp hmtx loca cmap OS/2`. The old parser then runs on that block
  unchanged (`parse_font`, the former body of `ttf_open`). `glyf` keeps its file offset.
- `load_glyph` reads the outline through a small source struct. Whole mode points it at the
  file block with file offsets, exactly as before. File mode reads `len` bytes at the glyph's
  offset into a buffer and parses from offset 0.
- `ttf_close(f)` frees the block and the buffers and calls the close callback.
- `libgfx/ttf_fd.c` (new, needs POSIX): `ttf_open_fd(f, fd)` with `pread`, and
  `ttf_open_file(f, path)`, which every program now calls.
- `ttf_open(f, data, len)` keeps its signature and behaviour.

Switch, one build for both sides: `ttf_open_file` reads per glyph unless the machine was
booted with `ucos.font=whole` (it reads `/proc/cmdline` once per process) or the environment
has `UCOS_FONT=whole`. `tools/run.mjs` and `tools/shot.mjs` add the boot parameter when the
host environment has `UCOS_FONT=whole`. In whole mode `ttf_open_file` reads the file into one
`malloc` block of size + 1, as `ui_read_file` did, and calls `ttf_open`.

Mechanical choices made (each can be reversed in a line or two):

| Choice | What was chosen | Other ways |
|---|---|---|
| Default mode | per glyph; `ucos.font=whole` gives the old way | the reverse default |
| Tables kept | all of `head hhea maxp hmtx loca cmap OS/2`: 33,724 bytes for FiraCode, 88,468 for the Nerd font (the notes said 33,600 and 88,344; the 124 more is the header and directory of the block) | only the chosen cmap subtable; a compact `loca` (it is 50,436 of the 88,468 bytes) |
| Outline buffer | one per composite level (13 at most, made on first use), grown in 256-byte steps, kept when 4,096 bytes or less, freed after the glyph when larger | one fixed buffer and `malloc` per component; a buffer on the stack |
| Composite glyphs | one read for the glyph and one for each component, every time. Components are not remembered | a small cache of component outlines |
| Glyph with no outline | no read (`loca` says length 0) | |
| Descriptor | `open(path, O_RDONLY | O_CLOEXEC)`, kept open until `ttf_close`. Children do not inherit it | reopen per read (slower, and a removed file then fails) |
| File removed or renamed while open | nothing changes: the open descriptor keeps the file | |
| File cut short while open | a read past the new end fails, that glyph gives `TTF_ERR_GLYPH`, and the cache keeps an empty glyph with its advance (what it already does for a bad glyph). It stays empty until it leaves the cache | check size and time on every read and drop the font; retry later |
| File rewritten in place while open | not detected. The new bytes are parsed with the same bounds checks as any outline: wrong shapes or errors, no fault | the same check as above |
| Short read | counts as a failed read | |

The terminal also got three things for the measurements only: a `[term-first]` line on the
console after its first frame, a hook on Ctrl+Alt+Shift+F11 that times 9 cold and 9 warm full
repaints and prints `[term-bench]`, and a `[term-heap]` line (memory size, free bytes inside
the heap). `ttf_stats` counts outline reads, bytes and rasterizations.

Shape of the fonts (from `fontcmp cmp`):

| Font | Glyphs | Simple | Composite | No outline | Largest outline | Mean outline |
|---|---|---|---|---|---|---|
| FiraCode Regular | 2,030 | 1,103 | 884 | 43 | 2,408 bytes | 97 bytes |
| FiraCode Bold | 2,030 | 1,103 | 884 | 43 | 2,408 | 112 |
| JetBrainsMono Nerd Font Mono Regular | 12,608 | 12,025 | 570 | 13 | 7,128 | 174 |
| JetBrainsMono Nerd Font Mono Bold | 12,608 | 12,025 | 570 | 13 | 7,128 | 175 |

Rendering every glyph of FiraCode once takes 3,809 reads for 1,987 outlines (the 884
composites bring 1,822 component reads) and 384,728 bytes.

## 2. Correctness

### Native, every glyph (`tools/fontcmp.c`, log in `prototype_fonts_native.log`)

```sh
cd $UC_ROOT/.worktrees/mem-font
cc -O2 -Wall -Wextra -Ilibgfx -o build-font/native/fontcmp tools/fontcmp.c libgfx/ttf.c libgfx/ttf_fd.c -lm
build-font/native/fontcmp cmp rootfs/usr/share/fonts/FONT.ttf 9 13 16 17 24 48
```

`cmp` opens the font both ways and compares: the parsed header fields, the glyph index of
every code point from 0 to U+10FFFF, the advance of every glyph, the metrics at each size,
every glyph rendered with `ttf_render` (error code, box, advance and bitmap, byte for byte),
and the stretched cell form of the box and powerline glyphs through the cache.

| Font | Glyph renders compared (6 sizes) | Cell glyphs compared | Differences |
|---|---|---|---|
| FiraCode Regular | 12,180 | 984 | 0 |
| FiraCode Bold | 12,180 | 984 | 0 |
| JetBrainsMono Nerd Regular | 75,648 | 1,176 | 0 |
| JetBrainsMono Nerd Bold | 75,648 | 1,176 | 0 |

Against main's own `ttf.c` (the file from `git show HEAD:libgfx/ttf.c`, built apart):
`fontcmp hash` gives the same hash of all renders for the 4 fonts at the 6 sizes, so whole
mode in this tree is main's output.

Damaged fonts, built with the address and undefined behaviour sanitizers
(`fontcmp fuzz FONT SCRATCH 400 SEED`, seeds 1 and 2, two fonts): 1,600 damaged copies, 1,586
opened, both ways agreed on every open and on all 581,269 glyphs compared. No fault.

`fontcmp edge` (same sanitizers), for FiraCode and the Nerd font:

| Case | Result |
|---|---|
| file removed while the font is open | a new glyph still renders |
| file cut to 0 bytes while open | `ttf_render` gives -3 (`TTF_ERR_GLYPH`), no bitmap; through the cache an empty glyph with the cell's advance |
| file overwritten with random bytes while open | every glyph gives an error or some bitmap; no fault |
| 8-byte file, missing file | open fails (-1) |
| file cut 1,000 bytes short before opening | both ways give the same answer |

### In the OS, screenshots

Image: `make B=build-font WADS=$UC_ROOT/bin/doom/wads`. Old side:
`UCOS_FONT=whole node tools/shot.mjs ...`; new side: the same without the variable.
Comparison: `prototype_fonts_shotcmp.py DIR_A DIR_B [x0,y0,x1,y1]`, every pixel.

The bar shows a clock, memory in use, the process count and a system call rate. They change
from run to run, and memory is meant to differ. One rectangle of the bar is left out for
that reason: x 560 to 1267, y 12 to 39. Everything else is compared, the bar's left part too.

| Script | Pictures | whole against per glyph | Same mode twice |
|---|---|---|---|
| `tools/tests/desktop.mjs` | 6 | 5 equal; `06-brand-theme` differs in 1,855 pixels in one area (x 764 to 1204, y 630 to 662: the last line of htop) | the same picture differs by 1,855 (whole twice) and 1,863 (per glyph twice) pixels in that area |
| the same script with `sysbench` and `htop` replaced by `head -20 ~/.shrc` and `man sh` (`prototype_fonts_desktop_fixed.mjs`) | 6 | all equal | all equal |
| the memory script of section 3, 8 rounds a side | 6 a round | all 96 pictures equal to round 0 of whole mode | |
| terminal as pid 1: page of ASCII, 240 symbols, 3,300 symbols | 3 | all equal, nothing left out | |
| unchanged sources (built apart, see section 3) against per glyph, fixed script and memory script | 12 | all equal | |

In the OS, font file removed or cut (`prototype_fonts_edge_os.mjs`, by eye on two
screenshots): a terminal whose font file is removed keeps drawing new glyphs. A terminal
whose font file is cut to 0 bytes draws the glyphs it already had and leaves the new ones
blank at the right width (`echo QZXJWK 0123456789 ~^{}` shows `  X W  0 2 4      ~`), and
keeps working.

### Suites (log in `prototype_fonts_tests.log`)

| Suite | per glyph (default) | `UCOS_FONT=whole` |
|---|---|---|
| `make B=build-font test`: kernel 344, kernel users 62, C library 335, uconf 66, shell 250, sound 37, network 89, router 24, platform 27 | all 0 failed | all 0 failed (`sh tools/test.sh build-font`) |
| terminal in the OS: basic 23, apps 38, clipboard 28, window 4 (smoke has no checks, it ran) | 93 passed, 0 failed | the same |
| terminal in the OS: theme | 2 passed, 1 failed | 2 passed, 1 failed |
| window manager, `bin/wm/tests/*.mjs`, 11 scripts | 163 passed, 0 failed | 163 passed, 0 failed |
| keybinding sheet 15, theme picker 19, clipboard window 4, dotfiles 13, desktop flood 5 | 56 passed, 0 failed | the same |
| native: `sh bin/term/tests/run_tests.sh` | test_vt 315 checks, 0 failed; 8 MB fuzz no faults; renderer on random input no faults | (does not use the switch) |
| native: `tools/ttftest.c` info, fuzz (sanitizers, 300 mutations), blend | all glyphs of the 4 fonts render, fuzz clean, 0 blend mismatches | |

The one failure (`theme.mjs`: "brand background after reload") is the same on the unchanged
sources built apart (`build-font/pristine-src`, `make B=build-main`): 2 passed, 1 failed
there too. It is not from this change and was not looked into.

## 3. Memory

Script: `prototype_fonts_mem.mjs` (in the tree: `build-font/meas/fonts_mem.mjs`), one boot of
the default desktop at 1280x720 through `tools/shot.mjs`. It types `ps > /dev/console` in a
terminal and reads the size of each program's WebAssembly memory from the host. The two agree
on every row. `ps` itself is left out of the sums. All 8 rounds a side gave the same numbers.

```sh
FONT_OUT=x.json node tools/shot.mjs --build=build-font --script=build-font/meas/fonts_mem.mjs --out=DIR --quiet
UCOS_FONT=whole FONT_OUT=y.json node tools/shot.mjs ...the same...
```

Bytes. wm, init, audiod, routerd, sh and the kernel are the same on both sides in every stage.

| Stage | Process | whole file | per glyph | difference |
|---|---|---|---|---|
| Default desktop | bar | 2,031,616 | 1,441,792 | -589,824 |
| | term (shows the login message, so it opened the fallback) | 8,716,288 | 5,636,096 | -3,080,192 |
| | keys (the keybinding sheet) | 3,473,408 | 2,949,120 | -524,288 |
| | wm 6,881,280; audiod 2,228,224; routerd 1,572,864; init 1,245,184; sh 1,179,648 twice | 14,286,848 | 14,286,848 | 0 |
| | **all processes** | **28,508,160** | **24,313,856** | **-4,194,304 (-14.7%)** |
| Two more terminals | second term (opened the fallback) | 6,422,528 | 3,407,872 | -3,014,656 |
| | third term (60x15 cells, did not need the fallback) | 3,014,656 | 2,490,368 | -524,288 |
| | **all processes** (13) | **41,811,968** | **34,078,720** | **-7,733,248 (-18.5%)** |
| Third terminal has shown 480 different fallback symbols | third term | 5,701,632 | 2,686,976 | -3,014,656 |
| | **all processes** | **44,498,944** | **34,275,328** | **-10,223,616 (-23.0%)** |
| Launcher open | launcher | 2,621,440 | 1,966,080 | -655,360 |
| Theme picker open | themes | 2,555,904 | 1,966,080 | -589,824 |
| After one theme switch (every program opens its fonts again) | all processes | 44,564,480 | 34,275,328 | -10,289,152 (-23.1%) |
| Kernel memory, every stage | | 23.0 to 26.1 MB | the same | 0 |

What the numbers are made of. Whole: FiraCode Regular 289,624 + Bold 319,368 = 608,992
bytes in every program that draws text, plus 2,573,248 in a terminal that needs the fallback.
Per glyph: 67,448 bytes for the two FiraCode fonts and 88,468 for the fallback. Expected
saving 541,544 bytes for a program with two fonts and 3,026,324 for a terminal with three;
measured 524,288 to 655,360 and 3,014,656 to 3,080,192 (memory moves in 64 KiB pages).
Showing the fallback's symbols costs a terminal 2,687,000 bytes more in whole mode and
196,608 per glyph (the block of tables and the rasterized glyphs).

The unchanged sources, built apart and run once with the same script, give the same sizes as
whole mode here except: the first terminal 8,650,752 (65,536 less than whole mode; this
tree's terminal carries the measurement code) and the third terminal after the symbols
5,963,776 (196,608 to 262,144 more than whole mode here; not explained: that run does not have the hook, which rebuilds the caches, and that may be the reason).
The kernel is 65,536 bytes larger in this tree (larger image).

A case where the saving does not show in the size: the terminal as pid 1 on the framebuffer
(`--init=/bin/term`, used for the speed scenes). 9,568,256 bytes whole, 9,043,968 per glyph,
only 524,288 less. Its `[term-heap]` line says why: per glyph it has 3,573,528 bytes free
inside the heap, of which one block of 3,468,616 (a surface from before a resize); whole, the
free bytes are 1,074,264, because the 2.57 MB fallback went into that hole. In use: 5.47 MB
against 8.49 MB. So the gain in memory size depends on what holes the heap already has.

Not measured: resident memory of the Node process. The figures are WebAssembly memory sizes.

Program files grow by the new code: bar 73,914 to 77,467 bytes, keys 55,778 to 59,139,
launcher 57,604 to 61,173, themes 59,071 to 62,348, clipboard 55,538 to 59,081, uidemo
55,213 to 58,791, fbdemo 37,870 to 41,506, term 119,990 to 126,335 (with the measurement
code). `initrd.tar` 12,892,160 to 12,933,120 bytes.

## 4. Speed

Scripts: `prototype_fonts_speed.mjs` (the terminal as pid 1, full screen, grid 140x37) and
the memory script above (desktop terminals), driven by `prototype_fonts_rounds.mjs`: 8
rounds, each mode once per round, order swapped every round, 32 boots, load 1.91 to 4.94 at
the start of the boots. Raw data: `prototype_fonts_rounds.json`; tables made by
`prototype_fonts_tables.py` (`prototype_fonts_tables.md`).

```sh
node build-font/meas/fonts_rounds.mjs --rounds=8
python3 build-font/meas/fonts_tables.py build-font/meas/rounds
```

Each boot gives 9 cold and 9 warm repaints per scene, each one call of a `noinline`
function. Cold: every glyph cache is made new first, so each glyph on screen is rasterized
once. Warm: caches as they are. Nothing is presented. Milliseconds, best / median over the 8
rounds.

| Terminal as pid 1 | whole file | per glyph |
|---|---|---|
| first frame, ms after `main` | 7.23 / 7.92 | 6.91 / 7.66 |
| of which opening the two fonts | 0.90 / 0.95 | 0.69 / 0.77 |
| of which the first draw | 2.87 / 3.25 | 2.81 / 3.26 |
| page of ASCII: cold repaint, best of the 9 | 2.27 / 2.50 | 2.28 / 2.36 |
| page of ASCII: cold repaint, first of the 9 (code not yet optimised) | 5.78 / 11.97 | 2.62 / 10.16 |
| page of ASCII: warm repaint, best of the 9 | 1.81 / 1.82 | 1.80 / 1.82 |
| 240 different fallback symbols: cold, best of the 9 | 4.03 / 4.08 | 4.09 / 4.17 |
| 240 different fallback symbols: cold, first of the 9 | 4.55 / 18.95 | 5.46 / 18.40 |
| 240 different fallback symbols: warm, best of the 9 | 1.74 / 1.75 | 1.74 / 1.75 |
| 3,300 different fallback symbols: cold, best of the 9 | 32.28 / 32.39 | 32.78 / 32.95 |
| 3,300 different fallback symbols: cold, first of the 9 | 33.08 / 37.96 | 35.57 / 63.23 |
| 3,300 different fallback symbols: "warm", best of the 9 | 32.53 / 32.75 | 33.03 / 33.39 |

Reads in one cold repaint, per glyph mode (whole mode: none):

| Scene | Glyphs rasterized | preads | Bytes read |
|---|---|---|---|
| page of ASCII (30 rows of 110) | 106 | 106 | 15,356 |
| 240 different fallback symbols | 254 | 254 | 70,756 |
| 3,300 different fallback symbols | 3,314 | 3,313 | 950,624 |
| desktop: first terminal, login text (137x33) | 93 | 93 | 14,832 |
| desktop: third terminal, its prompt (60x15) | 61 | 61 | 9,676 |
| desktop: third terminal, 480 fallback symbols | 506 | 506 | 159,648 |

The page of 3,300 symbols has no warm state on either side: the terminal's cache for the
fallback font holds 256 glyphs, so every repaint rasterizes all of them again. Whole mode
does that from memory; per glyph it also reads 950,624 bytes in 3,313 preads every repaint.
The difference is 0.5 ms in 32 (1.5%), about 0.15 microseconds per read, at the edge of the
noise. With 240 symbols (they fit the cache) the warm repaint is the same on both sides.

| Desktop terminals | whole: first frame after `main` | whole: fonts | per glyph: first frame | per glyph: fonts |
|---|---|---|---|---|
| first (started at boot) | 17.17 / 20.42 | 0.59 / 0.62 | 16.72 / 20.97 | 0.41 / 0.43 |
| second (Alt+Enter) | 5.51 / 5.71 | 0.34 / 0.35 | 5.15 / 5.58 | 0.06 / 0.06 |
| third (Alt+Enter) | 9.22 / 21.32 | 1.37 / 1.67 | 4.22 / 15.47 | 0.06 / 0.21 |

| Desktop hook, best of 9 in the boot | whole: cold | whole: warm | per glyph: cold | per glyph: warm |
|---|---|---|---|---|
| first terminal, login text | 1.41 / 2.05 | 1.00 / 1.10 | 1.43 / 1.93 | 1.00 / 1.06 |
| third terminal, its prompt | 0.57 / 1.21 | 0.27 / 0.48 | 1.18 / 2.15 | 0.28 / 0.74 |
| third terminal, 480 fallback symbols | 5.25 / 5.44 | 5.20 / 5.41 | 5.31 / 5.50 | 5.25 / 5.30 |
| third terminal, after the theme switch | 5.22 / 5.26 | 5.17 / 5.21 | 5.33 / 5.36 | 5.21 / 5.28 |

Opening the fallback font when the first symbol arrives (third terminal): 1.78 / 6.02 ms
whole, 0.08 / 0.30 ms per glyph.

Reading of the tables: no difference that stands out of the noise, except the page of 3,300
symbols (1.5% slower per glyph, repeated in best and median) and opening fonts (faster per
glyph, since 88 KB is read where 2.57 MB was). The row "third terminal, its prompt" shows
0.57 against 1.18 ms cold in the best column; the medians are 1.21 and 2.15 and the scene is
61 glyphs under a millisecond, so it was not taken as a finding. It was not looked into
further.

## 5. What each caller needed

Every caller had the same three lines: read the file whole, `ttf_open` on the block, keep the
block to free it later. They became `ttf_open_file(&font, path)` and `ttf_close(&font)`.
The window manager, fetch and blueprint do not open fonts (checked with grep): wm draws no
text itself, the bar is its own program.

| Caller | Lines added, removed | Change |
|---|---|---|
| `bin/bar/bar.c` | 3, 7 | two fonts; `free` of two blocks became two `ttf_close`; the two block pointers are gone |
| `bin/launcher/launcher.c` | 3, 7 | the same |
| `bin/clipboard/clipboard.c` | 3, 7 | the same |
| `bin/keys/keys.c` | 3, 6 | the same |
| `bin/themes/themes.c` | 2, 6 | two fonts, opened once, never closed (as before) |
| `bin/uidemo/uidemo.c` | 2, 5 | one font |
| `bin/fbdemo/main.c` | 1, 15 | one font; its own `read_file` helper is gone. Built, not run |
| `bin/term/main.c` | 76, 10 | the font change is 6 lines in `load_font` (an "is open" flag replaces the block pointer); the other 70 are the measurement lines and hook |
| `bin/term/render.c`, `libgfx/gfx.c` | 0 | unchanged: they use the cache |
| `libgfx/ttf.c`, `ttf.h` | 203 + 33, 16 | section 1 |
| `libgfx/ttf_fd.c` | 93 new | section 1 |
| `tools/run.mjs`, `tools/shot.mjs` | 1, 1 each | the boot parameter |
| `bin/term/tests/render_test.c`, `tools/ttftest.c` | 0 | still use `ttf_open` on a block |

Risks and open points seen:

1. A draw can now fail on input and output. A failed read gives an empty glyph that stays in
   the cache until it is evicted or the cache is rebuilt (zoom, theme change). Today a glyph
   can only fail if the font is malformed.
2. A font file rewritten in place while a program has it open (an update of the file, a user
   copying over it) gives wrong or empty new glyphs in that program until it reopens the
   font. Whole mode does not have this: it has its own copy. Removing or renaming the file
   is safe.
3. Each open font holds a descriptor: 3 in a terminal with the fallback, 2 in the others.
   The table has 64 per process.
4. Every rasterization is now a system call, and a system call is where a process can be
   preempted (8 ms slice). Whole mode makes none while it rasterizes. The 3,300 symbol page
   makes 3,313 per repaint. Not measured under contention.
5. More than 256 different fallback glyphs on screen, or more than 1,024 of the main font,
   means reads on every repaint, not only on the first.
6. Composite glyphs read their components every time. FiraCode has 884 composites (accented
   letters and such): 2 to 3 reads per glyph. Not seen in the timings, since the scenes are
   mostly simple glyphs.
7. `ttf_font` now owns memory and a descriptor, so it must be closed and cannot be copied by
   value. It is passed as `const` but holds buffers that change: one render at a time per
   font (there are no threads today).
8. The cost of a pread depends on where the file lives. Image files are slices of the image
   in kernel memory. Fonts from the persistent store or from remote files were not tried,
   nor was this combined with the other prototypes of this study (files outside the kernel).
9. The kernel still holds every font once in the image (5.5 MB of it is fonts). This
   prototype changes only the copies in the programs.
10. `ttf.h` and `libgfx.a` are also shipped in the image for the C compiler in the OS; the
    new calls are visible there.

## 6. Caveats

- A loaded laptop: load 1.9 to 4.9, other sessions building and testing. No quiet lock.
  Timings are for comparison within this document only.
- Node only. No Chromium, no Firefox. Timer resolution in a browser is coarser.
- The speed scenes time the terminal's draw into its surface. Presenting to the window
  manager or the screen is not in the numbers.
- Memory is the size of each WebAssembly memory. It was the same in 8 rounds.
- Whole mode in this tree is not main byte for byte: it carries the new code and the
  terminal's measurement lines. Its output was checked against main's (hashes, screenshots)
  and its sizes against the unchanged sources (section 3).

## 7. Not done

- No run in a browser.
- No quiet-machine timing; no timing with other processes competing for the slice.
- The pyte conformance comparison (pyte is not installed), the browser suites, the editor,
  htop, fetch and Doom suites were not run. `fbdemo` was built, not run.
- No comparison against FreeType was rerun (only `ttftest` info, fuzz and blend).
- A TrueType collection (`ttcf`) through the new path: written, never run (no such font
  here).
- No cache of component outlines, no trimming of the kept tables, no check for a changed
  file, no retry of a glyph whose read failed.
- Fonts from the persistent store or from remote files: not tried.
- Resident memory of the host process: not measured.
- The failing `theme.mjs` check (also failing on the unchanged sources): not looked into.
- No file under `docs/` was changed. Nothing was committed.

## 8. Files

Beside this file, all named `prototype_fonts*`: `.diff` (the change), `_speed.mjs`,
`_mem.mjs`, `_rounds.mjs`, `_tables.py`, `_shotcmp.py`, `_desktop_fixed.mjs`,
`_edge_os.mjs`, `_gen_pages.py` (the pages of text), `_suites.sh` (the two suite runners,
one after the other), `_tables.md`, `_rounds.json`, `_tests.log`, `_native.log`. The scripts
are copies: the working set, under the names they call each other by, is in
`$UC_ROOT/.worktrees/mem-font/build-font/meas/` (`fonts_speed.mjs`, `fonts_mem.mjs`,
`fonts_rounds.mjs`, `fonts_tables.py`, `shotcmp.py`, `desktop-fixed.mjs`, `edge-os.mjs`,
`gen_pages.py`, `suites.sh`, `all-suites.sh`, `guard.sh`).

Left behind, nothing deleted: the worktree `.worktrees/mem-font` (detached at `8ec4882`, the
change uncommitted in it), and inside it `build-font/` (209 MB: the image, `native/`,
`meas/` with screenshots and rounds, `pristine-src/` with an unchanged copy of the sources
and its `build-main/`) and `build-term/` (27 MB, written by `bin/term/tests/run_tests.sh`).

## Follow-up: Chromium, from the optimization stream (2026-12-01, first row)

Setup: the build-font kernel and image, a dist assembled in the optimization stream's tree from mem-font's boot files, whole mode through `?cmdline=ucos.font=whole`.

- Three terminals, one showing the 240-symbol page, sum of every process's wasm memory, 3 alternating runs.
  - Whole file: 44,498,944 / 44,498,944 / 42,991,616 bytes.
  - Per glyph: 32,768,000 / 34,275,328 / 34,275,328 bytes.
  - Two runs of three on each side give the Node figures exactly. Symbols drawn, screenshot checked.
- 3,300-symbol repaint: single runs so far, cold 36.1 ms per glyph against 32.7 whole. A 16-round table under the lock is running; no row counts yet.
- Two faults in the prototype's measurement code, found by the optimization stream:
  - The bench key Ctrl+Alt+Shift+F11 never reaches a program in a page: `boot/page.mjs` line 263 leaves F11 to the browser.
  - In a page each console write becomes its own line, so the `[term-bench]` numbers arrive one per line.

## Follow-up 2: Chromium speed, from the optimization stream (2026-12-01)

16 rounds, one quiet window, load 2.1 to 3.7, terminal as pid 1. Best / median ms for whole; ratios against whole (ctl is whole measured again). Entry in `.track/OPT.md`.

| Scene | whole | ctl | per glyph |
|---|---|---|---|
| First frame | 7.70 / 8.10 | 1.026 / 1.012 | 0.987 / 1.000 |
| ASCII cold | 2.40 / 2.60 | | 1.042 / 1.000 |
| ASCII warm | 1.70 / 1.80 | 1.059 / 1.056 | 1.059 / 1.028 |
| 240 symbols cold | 4.10 / 4.15 | | 1.024 / 1.084 |
| 240 symbols warm | | | 1.059 / 1.000 |
| 3,300 symbols cold | 32.3 / 33.5 | 0.988 / 0.990 | 1.053 / 1.082 |
| 3,300 symbols warm | 32.9 / 37.6 | 0.997 / 1.023 | 1.058 / 1.076 |

- Only the 3,300-symbol page passes the rule (both ratios over 5%, control level): 5 to 8% slower per glyph in Chromium, against 1.5% under Node.
- Every other scene shows no difference.
- Untried ways to narrow that row: a larger fallback glyph cache, remembering composite components, reading several outlines in one pread.
