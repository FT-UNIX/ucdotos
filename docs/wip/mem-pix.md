# Prototype: fewer copies of the screen's pixels

Measurement only. Nothing was committed, pushed or proposed, and no other session was told.
Written 2026-12-01, 10:26 to 13:21 WET. No recommendation is made.

Tree: worktree `$UC_ROOT/.worktrees/mem-pix`, detached at origin/main `8ec4882`,
changes uncommitted, build directory `build-pix`. All switches are in one build; with no
switch set the code runs the unchanged path. The diff is `prototype_pixels.diff` (19 files, 673 lines added, 38 removed).

Base. This is plain main, not the combined prototype of `memory_account.md`: fonts are whole
files and the image is whole in the kernel, so the page renderer is about 108 MB here, not
66 MB. The pixel buffers are the same in both.

Machine. Chromium 158.0.8127.36 headless (`--headless=new --disable-gpu`), Node 26.13.1,
Linux 7.3.5, 8 cores, 32 GB, transparent huge pages `always`. Every build and run waited for
`.track/bench.lock` to be absent and then for the load gate, was niced, and ran alone.
Units: MB is 1,000,000 bytes.

## 0. Short answer

1. The trace of `memory_account.md` holds. A pixel is kept in four places (client surface,
   wm's copy, kernel framebuffer, canvas) and copied 7 or 8 times on the way.
2. Three of the four kept places can be switched off, each on its own, with the same pixels
   on screen: wm's copy (`ucos.wm=nocopy`, 4.85 MB of wasm memory), the client surfaces of
   the terminal and the keybinding sheet (`ucos.term=band` 3.74 MB, `ucos.keys=band` 1.64 MB),
   the kernel framebuffer (`ucos.fb=host`, 3.74 MB). All four together: 13.96 MB of wasm
   memory, and the page renderer's Pss goes from 108.8 MB (107.4 to 109.2) to 94.5 MB
   (94.1 to 95.2), 5 runs each.
3. The price is in `ucos.wm=nocopy`: a full repaint takes 4.1 ms instead of 1.1 ms (best;
   4.7 against 1.7 median), dragging a window costs 2.3 to 2.7 times the CPU, 5 times when the
   clients have no surface either, and the workspace slide is gone (not built). One typed
   character costs the same in every variant.
4. On the page side nothing measured holds less than today's 2D canvas in headless
   Chromium. `desynchronized`, `willReadFrequently` and `alpha` change no memory figure
   outside the spread. `bitmaprenderer` holds the same and costs 1.6 to 2.5 times the CPU per
   frame. WebGL holds 68 MB more (software renderer in the GPU process) and costs 7 to 11
   times the CPU. The page already presents from a view on kernel memory with a damage box.
5. With a real GPU none of the page figures are known (section 9).

## 1. The path of a pixel today (plain main, default desktop, 1280x720, scale 1)

Default desktop: bar (1256x28), one terminal (1252x652 content), the keybinding sheet
(700x574 content, floating, top right, over the terminal) and its hint (266x38, floating,
bottom, over the terminal). Sizes below are bytes of pixels (4 per pixel).

| # | Buffer | Owner (memory) | Where in the code | Size | Kept or passing through |
|---|---|---|---|---|---|
| 1 | the window's surface `win->px` | the client program | `libui/ui.c` `resize_buffer` (calloc) | term 3,265,216; sheet 1,607,200; hint 40,432; bar 140,672: 5,053,520 | kept for the life of the window |
| 2 | staging buffer `win->tx` for rectangles narrower than the window | the client program | `libui/ui.c` `ui_present` | up to 262,144 per window (term 262,096, bar 60,384 at the idle desktop) | passing through; the block stays allocated |
| 3 | receive buffer of the UNIX socket, wm's side | the kernel | `kernel/sock.c:168`, 512 KiB per connection, 4 connections | 2,097,152 (1.24 MB of it touched) | passing through; allocated for the life of the connection |
| 4 | wm's read buffer | wm (static) | `bin/wm/main.c` `client_readable` | 65,536 | passing through |
| 5 | wm's copy of the window, `c->buf` | wm (heap) | `bin/wm/main.c` `begin_present` (calloc) | the same four sizes: 5,053,520 | kept for the life of the window |
| 6 | the strip: the rows being composed | wm (static) | `bin/wm/compose.c` `strip` | 262,144 (51 rows at 1280) | passing through |
| 7 | the framebuffer | the kernel (heap) | `kernel/fb.c` `fb_resize` (kzalloc) | 3,686,400 | kept |
| 8 | the 2D canvas's surface | the page renderer, malloc (Skia) | `boot/page.mjs`, `ctx.putImageData` | 3,686,400 | kept |
| 9 | 2 to 4 buffers of the canvas shared with the GPU process (1 to 3 in the memory account) | page renderer and GPU process, shared memory | made by Chromium's compositor | 3,686,400 each; half of each counts in each process's Pss | kept; the count varies by run |

Copies of one pixel, in order:

1. The program draws into its surface (1). `ui_present(x, y, w, h)` sends a 32-byte header and
   the rectangle's rows over the socket: straight from (1) when the rectangle has the window's
   width, otherwise gathered into (2) first (one copy more).
2. `sendto`: the kernel copies from the program's memory into the socket buffer (3), with the
   per-process wasm copy shim. A rectangle larger than 512 KiB goes in pieces; the client blocks
   until wm has read.
3. wm's `read`: the kernel copies from (3) into (4).
4. wm's `feed` copies from (4) into its copy of the window (5). When the whole rectangle is in,
   that part of the screen is marked damaged.
5. `compose`, at most every 15 ms: for each damaged rectangle, a band of rows at a time, the
   wallpaper, then every window from (5), then the cursor are painted into the strip (6).
6. `pwrite` to `/dev/fb0`: the kernel copies the band from (6) into the framebuffer (7) and
   notes the damage box.
7. The page, once per animation frame: `ctx.putImageData(img, 0, 0, x, y, w, h)` with the damage
   box. `img` is an `ImageData` whose array is a view on the kernel's memory, so there is no
   JavaScript copy; the browser copies the box from (7) into the canvas's surface (8).
8. Chromium's compositor copies (8) into a shared buffer (9) that the GPU process shows.

So a pixel is copied 7 times (8 for a narrow rectangle) and is stored in 4 kept places: the
client's surface, wm's copy, the kernel's framebuffer, the canvas (surface and shared buffers).

The canvas today: context `2d` with `{ alpha: false, desynchronized: true }`; no
`willReadFrequently`; `putImageData` from a view on kernel memory, damage box only; canvas
size = CSS size x `scale`, where `scale` is `?scale=` or `min(devicePixelRatio, 2)`; CSS
`width: 100vw; height: 100vh; image-rendering: pixelated`. In these runs canvas and CSS size are
both 1280x720. On a display with a pixel ratio of 2 every buffer in the table is 4 times larger.

Against the list of `memory_account.md` section 6:

| item | memory account | here |
|---|---|---|
| wm: copies of every window | 5.05 MB | confirmed: 5,053,520 bytes of pixels in 4 blocks |
| canvas buffers shared with the GPU process | 4.5 to 8.8 MB, 1 to 3 buffers | the buffers are there, but the count seen here is 2 to 4 (60 runs with a 2D context and the kernel framebuffer: 4 in 37, 3 in 21, 2 in 2; the 12 base runs: 4 in 9, 3 in 2, 2 in 1). Each is 3,686,400 bytes; in the renderer's Pss they are 4.6 to 10.9 MB, and the GPU process holds the other half (4.3 to 7.0 MB of shared memory there) |
| the kernel's framebuffer | 3.69 MB | confirmed |
| the canvas surface in malloc | 3.69 MB | confirmed (memory-infra `canvas/ResourceProvider`) |
| term: its window surface | 3.27 MB | confirmed |
| keys: two window surfaces | 1.65 MB | confirmed: sheet 1,607,200 and hint 40,432 |
| bar | 0.14 MB | confirmed |
| not in that list | | pixels also pass through the socket buffers (2.10 MB allocated on wm's side, 1.24 MB touched), the client's staging buffer (term 0.26 MB), wm's strip (0.26 MB) and read buffer (0.07 MB). These are allocated and resident but hold no picture |

## 2. What was built: the switches

| Switch | Where it is set | Candidate | What it changes |
|---|---|---|---|
| `?present=2dsync` | page query | a | the 2D context without `desynchronized` |
| `?present=2dwrf` | page query | a | the 2D context with `willReadFrequently: true` |
| `?present=2dalpha` | page query | a | the 2D context with an alpha channel |
| `?present=2dfull` | page query | a | `putImageData` of the whole frame every time (the damage box ignored): the control that shows what the damage box saves |
| `?present=bitmap` | page query | a | a `bitmaprenderer` context: `createImageBitmap(ImageData)` of the whole frame, then `transferFromImageBitmap` |
| `?present=webgl` | page query | a | a WebGL2 context: the damage box goes into a texture with `texSubImage2D` straight from the view on kernel memory (`UNPACK_ROW_LENGTH`), one quad is drawn |
| `ucos.fb=host` | kernel command line (`?cmdline=`) | d | the kernel allocates no framebuffer. `write` to `/dev/fb0` calls a new host import `fb_put(pid, address, offset, length)`; the page does `putImageData` (or `texSubImage2D`) from a view on the writing process's memory. `read` of `/dev/fb0` returns EIO |
| `ucos.wm=nocopy` | kernel command line | b | wm keeps no copy of any window (section 4) |
| `ucos.term=band` | kernel command line | c | the terminal keeps no surface: it draws one text row at a time into a band of width x cell height and sends rectangles (section 5) |
| `ucos.keys=band` | kernel command line | c | the keybinding sheet and its hint keep no surface: the picture is drawn once per band of 64 KiB (section 5) |

Programs read the switch from `/proc/cmdline`. Under Node the tools take the words from the
environment variable `UCOS_CMDLINE` (a private addition to `tools/shot.mjs`).

Protocol additions (`libui/uiproto.h`), used only by the switches above:

- manager to client `UIP_EXPOSE` (x, y, w, h in window pixels): send these pixels again.
- client to manager `UIP_EXPOSED` (no payload): the answer to one EXPOSE, sent after the pixels.
- A client with a surface answers inside libui, with no code in the program: `ui_present` of
  that rectangle from its own surface (skipped while the surface is new and nothing was drawn).
- A client without a surface (`ui_no_surface(1)` before `ui_open`) gets the event
  `UI_EV_EXPOSE`, draws the rectangle, sends it with `ui_present_buf(win, px, stride, x, y, w, h)`
  and calls `ui_exposed(win)`.

Also added, for measuring only: kernel exports `proc_cpu_ms(pid)` and `proc_name(pid)`; the wm
command `xbench N` (N full repaints, each timed until every window asked has answered) with a
fixed key (Ctrl+Alt+Shift+F11); `window.ucosPix` in the page (a forced rectangle per animation
frame); `--chrome-arg=`, `t.profile`, `t.browser` in `tools/browser.mjs`; a screen kept by
`tools/shot.mjs` when the kernel has none.

## 3. Results in one table

Wasm memory is the sum of the kernel and the 9 processes at the default desktop under Node
(sizes are the same in Chromium). Pss is the page renderer in headless Chromium, median (min
to max) of 5 runs, alternating rounds; base in the same series: 108.8 (107.4 to 109.2). Speed
is under Node, 7 alternating rounds, best / median, with the ratios of bests and of medians
against base.

| variant | wasm memory, bytes | against base | page renderer Pss, MB | full repaint end to end, ms | one typed character, CPU ms | drag, CPU ms per step |
|---|---|---|---|---|---|---|
| base | 51,576,832 | | 108.8 (107.4 to 109.2) | 1.07 / 1.67 | 0.436 / 0.484 | 1.52 / 1.96 |
| `ucos.wm=nocopy` | 46,727,168 | -4,849,664 | 101.1 (98.8 to 102.9) | 4.09 / 4.69 (3.84x, 2.80x) | 0.417 / 0.435 (does not count) | 3.49 / 5.29 (2.29x, 2.70x) |
| `ucos.term=band` | 47,841,280 | -3,735,552 | 100.4 (99.4 to 102.2) | 1.10 / 1.69 (does not count) | 0.440 / 0.515 (does not count) | 1.79 / 2.11 (1.17x, 1.08x, see noise) |
| `ucos.keys=band` | 49,938,432 | -1,638,400 | 104.4 (102.2 to 108.7), inside the spread | 0.99 / 1.84 (does not count) | 0.480 / 0.488 (does not count) | 1.81 / 2.31 (1.19x, 1.18x, see noise) |
| term and keys bands | 46,202,880 | -5,373,952 | not run | 0.94 / 1.23 (0.89x, 0.73x, see noise) | 0.438 / 0.486 (does not count) | 1.97 / 2.41 (1.29x, 1.23x, see noise) |
| nocopy and both bands | 41,353,216 | -10,223,616 | 96.5 (94.9 to 98.2) | 5.34 / 6.50 (5.02x, 3.88x) | 0.400 / 0.447 (0.92x, 0.92x) | 7.96 / 9.88 (5.22x, 5.04x) |
| `ucos.fb=host` | 47,841,280 | -3,735,552 | 104.1 (103.5 to 105.5) | 0.95 / 1.32 (0.89x, 0.79x, see noise) | 0.466 / 0.515 (1.07x, 1.06x) | 1.88 / 2.36 (1.23x, 1.20x, see noise) |
| all four switches | 37,617,664 | -13,959,168 | 94.5 (94.1 to 95.2) | 5.79 / 7.04 (5.44x, 4.21x) | 0.437 / 0.461 (does not count) | 8.21 / 8.82 (5.39x, 4.50x) |

Noise. The 5% rule lets noise through on some rows of this machine. `ucos.keys=band` changes
nothing on the drag path (the terminal is dragged, wm has its copies) and still shows 1.19x and
1.18x. The seven base rounds of the full repaint are 1.06, 1.10, 1.37, 1.67, 1.96, 2.23, 2.25
ms; of the drag 1.52 to 2.62 ms. So a ratio between about 0.7 and 1.3 on the repaint and drag
rows is not shown to be a real difference. The rows with nocopy (2.3x to 5.4x) are outside that.
Other rows (all in `prototype_pixels_tables.md`): the time from a key event to the first
framebuffer write is 3.1 to 3.2 ms in every variant (no ratio counts); `seq 1 20000` in the
terminal costs 39.5 / 46.0 ms of CPU on base and 21.3 to 37.2 best, 33.9 to 49.3 median in
the variants, with the same noise problem (kband, which changes nothing there, has 24.0 best).

Pss notes. In the second Chromium series (7 runs, with the page modes) base is 108.2 (101.6
to 109.8) and `ucos.fb=host` 105.6 (102.4 to 108.1): inside the spread there. The spread is
the count of shared canvas buffers (steps of 1.84 MB). The wasm rows do not have that spread:
resident wasm memory is 37.35 (37.02 to 37.96) base, 32.54 nocopy, 33.73 tband, 35.69 kband,
27.21 nocopy and bands, 33.60 fbhost, 23.43 (23.37 to 23.58) all. The GPU process and malloc
do not move in any of these variants (inside the spread).

What is left of the pixels with all four switches: the bar's surface (0.14 MB), the canvas
surface in malloc (3.69 MB), the shared canvas buffers (2 to 4 of 3.69 MB, half in the
renderer). Against 22 to 26 MB before, that is 7.5 to 11.2 MB in the renderer, plus the bands:
wm's landing buffers (64 KiB per window that has presented) and mask (64 KiB), the terminal's
band (one text row, about 95 KB), the keys band (64 KiB).

## 4. Page side: how the framebuffer is presented (candidates a and d)

Today's path is in section 1. Every mode showed the same pixels as base below the bar in the
screenshot Chromium took (1 screenshot per mode, compared pixel by pixel).

Memory, headless Chromium, 7 alternating rounds, MB, median (min to max):

| item | base | 2dsync | 2dwrf | 2dalpha | 2dfull | bitmap | webgl | fb=host |
|---|---|---|---|---|---|---|---|---|
| page renderer Pss | 108.2 (101.6 to 109.8) | 107.1 (102.7 to 107.7) | 107.6 (102.6 to 109.9) | 107.8 (105.2 to 108.6) | 106.3 (104.8 to 107.6) | 104.4 (102.7 to 105.5) | 114.8 (113.9 to 116.8) | 105.6 (102.4 to 108.1) |
| GPU process Pss | 28.7 (27.6 to 30.1) | 29.5 | 29.8 | 30.3 | 30.2 | 29.4 | 90.8 (86.8 to 92.0) | 29.3 |
| renderer + GPU process | 136.8 (129.2 to 138.5) | 136.6 | 137.8 | 138.3 | 137.0 | 134.0 (132.1 to 135.0) | 205.4 (201.6 to 206.3) | 134.5 |
| renderer: shared memory | 9.24 (4.56 to 10.89) | 10.13 (6.56 to 10.28) | 9.25 (4.51 to 10.90) | 9.25 (6.56 to 10.88) | 8.61 (6.56 to 10.29) | 6.58 (6.56 to 6.60) | 16.55 (16.52 to 16.57) | 10.14 (9.25 to 11.77) |
| renderer: malloc and Blink buffers | 22.99 | 23.02 | 22.97 | 23.00 | 22.97 | 22.96 | 23.04 | 22.97 |
| memory-infra: canvas surface in malloc | 3.69 | 3.69 | 3.69 | 3.69 | 3.69 | no such entry | 3.69 | 3.69 |
| memory-infra: malloc allocated | 17.40 | 17.45 | 17.42 | 17.45 | 17.43 | 17.44 | 17.53 | 17.57 |
| shared buffers of one frame in the renderer, per run | 2 4 3 4 4 3 4 | 3 3 4 4 4 4 3 | 4 4 4 2 4 3 4 | 4 4 4 4 3 4 4 | 4 3 4 4 4 4 3 | 3 3 3 3 3 3 3 | 4 4 4 4 4 4 4 | 4 4 4 4 4 4 4 |

Only webgl is outside base's spread on the Pss rows (+6.7 MB renderer, +62 MB GPU process).
The rest is inside it.

- `desynchronized`, `willReadFrequently`, `alpha`: no memory figure outside the spread. The
  count of shared buffers is 2 to 4 in each of them, as in base.
- `bitmaprenderer`: the canvas entry of memory-infra is gone, but malloc is the same to 0.05 MB
  (the ImageBitmap the canvas holds is as large as the surface it replaces). Shared buffers:
  3 in all 7 runs (6.58 MB, range 0.04). Against base's 2 to 4 that is inside the spread, with
  a narrower spread of its own.
- WebGL: the 3.69 MB canvas surface is still listed, the renderer maps a transfer buffer of
  16,777,216 bytes, and the GPU process grows by 62 MB (48 MB of it malloc). The renderer is
  SwiftShader, a software GL. This says nothing about a machine with a GPU.
- `ucos.fb=host` (candidate d): the kernel's memory is 3,735,552 bytes smaller and 3.69 MB less
  of it is resident. Nothing else moves. Shared buffers: 4 in 12 of 12 runs (two series).
- Presenting only damaged rectangles is what main does. `2dfull` shows what it saves: below.

Frame cost. A forced rectangle is presented on every animation frame for 5 s (about 300
frames), one batch per run, 7 runs. CPU is from `/proc/PID/stat` (10 ms ticks, so 0.03 ms per
frame of resolution). Cells: best / median; ratios of bests and medians against base;
"n.c." = does not count (the two ratios do not both pass 5%).

| rectangle | measure | base | 2dsync | 2dwrf | 2dalpha | 2dfull | bitmap | webgl | fb=host |
|---|---|---|---|---|---|---|---|---|---|
| full frame | time in `present()`, ms | 1.01 / 1.12 | 1.37 / 1.40 (1.35x, 1.25x) | 0.98 / 1.08 n.c. | 1.39 / 1.60 (1.38x, 1.44x) | 1.07 / 1.09 n.c. | 5.75 / 5.97 (5.68x, 5.35x) | 0.32 / 0.35 (0.32x, 0.32x) | 0.79 / 0.82 (0.78x, 0.74x) |
| full frame | renderer + GPU process CPU, ms | 5.46 / 5.85 | 6.21 / 6.39 (1.14x, 1.09x) | 5.20 / 5.71 n.c. | 5.86 / 6.66 (1.07x, 1.14x) | 5.53 / 5.78 n.c. | 8.91 / 9.04 (1.63x, 1.55x) | 41.09 / 42.46 (7.52x, 7.26x) | 5.15 / 5.51 (0.94x, 0.94x) |
| 10x20 (one character) | time in `present()`, ms | 0.046 / 0.051 | 0.053 / 0.059 (1.15x, 1.16x) | 0.047 / 0.055 n.c. | 0.045 / 0.054 n.c. | 0.98 / 1.09 (21x, 21x) | 5.76 / 6.15 (125x, 121x) | 0.028 / 0.031 (0.61x, 0.61x) | 0.164 / 0.219 (3.57x, 4.32x) |
| 10x20 | renderer + GPU process CPU, ms | 3.74 / 3.97 | 3.77 / 4.07 n.c. | 3.91 / 4.15 n.c. | 3.68 / 4.01 n.c. | 5.23 / 5.70 (1.40x, 1.43x) | 9.01 / 9.97 (2.41x, 2.51x) | 40.60 / 42.46 (10.9x, 10.7x) | 3.58 / 4.27 n.c. |
| 1280x480 (a drag) | time in `present()`, ms | 0.70 / 0.76 | 0.83 / 0.92 (1.19x, 1.21x) | 0.71 / 0.77 n.c. | 1.06 / 1.13 (1.51x, 1.49x) | 0.97 / 1.06 (1.39x, 1.40x) | 5.87 / 6.14 (8.40x, 8.11x) | 0.31 / 0.33 (0.44x, 0.43x) | 0.56 / 0.60 (0.80x, 0.79x) |
| 1280x480 | renderer + GPU process CPU, ms | 4.87 / 5.32 | 5.20 / 5.76 (1.07x, 1.08x) | 4.92 / 5.32 n.c. | 5.79 / 6.03 (1.19x, 1.13x) | 5.20 / 5.58 n.c. | 9.27 / 9.57 (1.90x, 1.80x) | 42.25 / 43.64 (8.68x, 8.21x) | 4.95 / 5.35 n.c. |

- All modes kept 60 animation frames per second in every batch (59.3 to 60.2).
- Most of the cost of a frame is outside `present()`: 3.7 ms of CPU per frame for a 10x20
  rectangle of which 0.05 ms is the page's call. That part is the browser's own work per
  frame with a canvas that changed.
- The damage box saves 1.0 ms of `present()` and 1.5 to 1.7 ms of CPU per frame for a small
  rectangle (`2dfull` against base).
- `ucos.fb=host`, forced rectangles are the writes wm would make (bands of 51 rows; row by
  row when narrower than half the screen): a small rectangle costs 0.16 ms in the page instead
  of 0.05 (20 calls of `putImageData`, each with a new `ImageData`), the wide ones 20% less
  than base. Total CPU: no counted difference, except the full frame (0.94x).
- One run with `--disable-gpu` left out (still headless): WebGL was again SwiftShader, figures
  as above. Headless Chromium on this machine does not use the GPU.

Risks and limits of `ucos.fb=host`: nothing can read the screen back (`read` on `/dev/fb0`
fails; `ktest` has a check that reads it and was not run with the switch; screenshots under
Node need the copy that `tools/shot.mjs` now keeps); one JavaScript call per `write` to
`/dev/fb0` (the data path has none today); a write reaches the canvas at once and not at the
next animation frame; after a canvas resize the screen is empty until wm repaints. Programs
that write `/dev/fb0` themselves work unchanged (the terminal as pid 1 passed its 3 suites).

## 5. wm keeps no copy: `ucos.wm=nocopy` (candidate b)

What changed (`bin/wm/compose.c` +222, `bin/wm/main.c` +78, `libui` +38):

- A PRESENT's rows land in a 64 KiB buffer per client, a band at a time. Each band is composed
  at once with the normal painting code (wallpaper, frames, rounded corners, windows above,
  cursor) and written to `/dev/fb0`. The band is the only window content at hand.
- Every pixel painted into the strip has a flag: known, or "depends on window pixels that are
  not here". Only runs of known pixels are written; the rest of the screen keeps what it shows.
- When something else damages the screen (a window moved, closed, a workspace switch, the
  cursor left a place, a border changed colour), wm paints what it knows and sends EXPOSE to
  every window whose content shows in the damaged rectangle, minus the parts fully covered by
  windows above (up to 16 rectangles per window). libui answers from the client's surface.
- wm's memory: 2,097,152 bytes instead of 6,946,816; resident 0.95 MB instead of 5.69.

Correctness:

| check | result |
|---|---|
| cases script (19 screenshots: cursor sweep, two terminals, float, drag over the sheet and the bar, typing in a covered window, workspaces, fullscreen, resize to 1024x640 and back, sheet off and on, theme, close) | 0 pixels differ from base below the bar in all 19 |
| desktop script (6 screenshots) | 0 pixels differ in 4; 05 and 06 differ in one box (764,630 to 1203,661), the htop rows; two base runs differ in the same box in 06 |
| window manager suite (11 scripts) | 8 checks fail that pass on base: 6 on the workspace slide (it does not exist in this mode), "animation 0: two switches cost only a few frames" (84: the frame counter counts bands here), "idle with bar: at most 2 frames per second" (3 to 6: same counter) |
| terminal suites, keys, themes, desktop flood | as base |

Speed: section 3. A full repaint means every window sends everything again: 5.05 MB through
the sockets. A drag step sends the dragged window and the uncovered parts of what is under
it. The wm suite's own figure "ui_present(600x400) to framebuffer" is 1.4 ms median here, 0.6 on
base and 2.3 to 2.9 on the other variants (5 samples each; not a counted row). At idle with the bar the
manager makes 28 to 56 writes of one row per second instead of 1 (it does not widen a
rectangle to whole rows in this mode).

Risks and what it asks of clients:

- A client must answer EXPOSE. Programs that use libui with a surface do so without a change,
  but only when they read their events. A program that does not read events for a while leaves
  stale pixels where something moved over it, and a ghost of the cursor.
- Between an EXPOSE and its answer the old pixels stay on screen (a moved window leaves its
  old picture for the time of one round trip). Not measured in frames.
- libui answers from the surface as it is at that moment. A program that draws part of a frame
  and then reads events shows the half-drawn frame. Not seen; not provoked.
- No workspace slide: both workspaces would have to resend every frame.
- A window with no border and round corners over another window would keep stale corner
  pixels (section 9).
- Partial frames can reach the screen band by band. Main writes a damaged rectangle in bands
  too, but only after the whole PRESENT has arrived.

## 6. The client keeps no surface: `ucos.term=band`, `ucos.keys=band` (candidate c)

Which of the two copies can go: either one, by these switches; both, when the client can
draw any rectangle again on request.

- Terminal (`bin/term/render.c` +90): it already keeps a shadow of the cells on screen. In
  this mode each text row with changes is drawn into a band of width x cell height (about 95 KB) and only the span from the first to the last changed cell is sent. On EXPOSE the
  rectangle is drawn again from the shadow. Memory 4,915,200 bytes instead of 8,650,752;
  resident 3.75 MB instead of 7.44.
- Keys (`bin/keys/keys.c` +55): the drawing code is unchanged; it is run once per band of
  64 KiB with a surface that starts above the buffer and is clipped to the band (23 rows of
  the 700-pixel sheet, so 25 passes for the sheet). On EXPOSE the bands of the rectangle are
  drawn again. Memory 1,900,544 instead of 3,538,944; resident 0.77 MB instead of 2.36.
- Correctness: cases 0 of 19 screenshots differ, desktop 0 of 6 (tband, kband) or the htop
  box only; all suites as base (296 pass, the same 2 fail as on base).
- Speed: no row outside the noise (section 3). The full-repaint row does not reach these
  clients while wm has its copies.
- With `ucos.wm=nocopy` as well: neither side holds the window. The pixels exist only on
  the screen. Cases and desktop screenshots as nocopy; a drag costs 5 times base because the
  terminal draws its text again for every step.

What it asks of client programs: no `ui_pixels()`. A program must draw in bands and must be
able to draw any rectangle again (only when wm has no copy). For a terminal that is its cell
grid. For a program with static content it is running its drawing code again per band; the
trick used for keys relies on libgfx clipping every call and on a pointer that starts before
the buffer (outside what C allows; it works in wasm). A program whose picture cannot be drawn
again from data (Doom's frame, a paint program) needs a surface somewhere.

## 7. The kernel framebuffer (candidate d)

Is it needed apart from what the page presents? The page already presents from it directly: the
`ImageData` is a view on kernel memory and no JavaScript copy exists. What is held beyond it
(canvas surface, shared buffers) belongs to the browser's canvas and exists for any 2D canvas
of that size. The buffer that can go is the kernel's own, with `ucos.fb=host`: figures in
sections 3 and 4, limits at the end of section 4.


## 8. Designed on paper only

### 8.1 Window surfaces in a memory object (memfd in a separate wasm memory)

Not carried over: the arena prototype is `prototype_arena.diff`, 84 KB, about 2,000 changed
lines in the kernel's file layer, on a different base. Design and estimate:

- The client makes a memfd of w x h x 4 bytes and passes it to wm (descriptor passing over the
  UNIX socket does not exist today: SCM_RIGHTS would have to be added, or the memfd gets a name
  wm can open). `ui_present(x, y, w, h)` becomes `pwrite` of the rectangle into the memfd plus a
  24-byte message. wm composes with `pread` of the rows it needs into its strip.
- A wasm program can address only its own memory, so the client cannot draw into the memfd.
  It still needs its surface, or it draws in bands as `ucos.term=band` does.
- Copies kept: client surface + memfd. That is the same count as today (client surface + wm's
  copy); the 5.05 MB move from wm's heap to arena memory. What changes: the memfd's memory is
  released when the window closes or shrinks (wm's heap never shrinks), and the pixels no longer
  pass through the socket buffers (3 copies per pixel fewer: socket in, socket out, wm's copy;
  `pwrite` and `pread` are one copy each).
- With a banded client: one kept copy (the memfd), no client surface. Same count as
  `ucos.term=band` with wm's copy, but releasable.
- Cost from the arena notes: a `pwrite` or `pread` is 125 to 150 ns plus the copy. A full
  repaint is 15 `pread` calls of 256 KiB (one per band and window crossing it); a typed
  character is 19 `pread` calls of 40 bytes, about 3 us.
- Not estimated: the arena cap (64 MiB per arena) against many large windows; two processes
  using one memfd was listed as untested in the arena notes.

### 8.2 wm keeps copies only for windows that are partly covered

- On the default desktop the terminal is under the sheet and the hint, so all three are "partly
  covered" or covering. Only the bar stands alone: 140,672 bytes saved of 5,053,520.
- With the sheet toggled off the terminal stands alone: 4.9 MB would not be needed. But wasm
  memory never shrinks: the copies made at boot (the sheet is on at boot) stay in wm's memory
  as free heap. The saving exists only for a session that never overlaps windows.
- It needs the EXPOSE path of `ucos.wm=nocopy` anyway (a window that becomes covered must send
  its pixels once so the copy can be made). No simpler than nocopy; not built.

### 8.3 The cursor without asking clients

With `ucos.wm=nocopy` the pixels under the old cursor position come back from the client
(an EXPOSE of 12x19 pixels per mouse move). Alternative on paper: wm keeps the 12x19 pixels
under the cursor (912 bytes), reads them from `/dev/fb0` before drawing the cursor and writes
them back when it moves. No client is involved. It needs `read` on `/dev/fb0`, which
`ucos.fb=host` does not have (the page would have to answer with `getImageData`).

### 8.4 The bar, and every other libui program

The bar keeps a 140,672-byte surface in every variant. The launcher, the theme picker,
the clipboard window, `uidemo`, `blueprint` and Doom were not changed either: under
`ucos.wm=nocopy` they answer EXPOSE from their surfaces through libui, under the band switches
they are as on main.

### 8.5 Not designed: compositing in the page

One canvas or one GPU layer per window, positioned by the page, would remove the framebuffer
and the strip. It moves composing out of the C window manager into the browser (`boot/page.mjs` says
"Everything you see is drawn in C"). That is a design question for the owners; not looked at.

## 9. Not tested

- Firefox, Safari, any browser other than Chromium 158.
- Headed Chromium and a real GPU. Every Chromium figure is `--headless=new --disable-gpu`
  (software compositing; WebGL runs on SwiftShader, a software renderer, in the GPU process).
  The memory account measured headed runs of the unchanged path: shared memory 2.6 MB and
  malloc about 4 MB lower than headless, GPU process 34 MB larger. How the page modes
  compare with a GPU is unknown; the WebGL figures here say nothing about it.
- A display pixel ratio other than 1, and screen sizes other than 1280x720 (the cases script
  resizes to 1024x640 and back once).
- The combined prototype (fonts per glyph, lazy image) under these switches.
- OffscreenCanvas in a worker, WebGPU, `ImageBitmapRenderingContext` fed from anything but
  `createImageBitmap(ImageData)`.
- Doom, `blueprint`, the launcher beyond the screenshots, the clipboard window and the theme
  picker under `ucos.wm=nocopy` beyond what the suites cover (the theme picker and keys suites
  ran; Doom did not).
- A client that does not read its events for a long time under `ucos.wm=nocopy` (it would
  leave stale pixels where something moved over it). Not provoked.
- A window with no border and rounded corners (the bar) lying over another window under
  `ucos.wm=nocopy`: a corner pixel there needs both windows' pixels at once and would stay
  stale. The layout never produces it; not provoked.
- Long sessions, memory after many windows opened and closed.
- The speed rows under Chromium for the wm and client switches (they were timed under Node).

## 10. Against `prototype_combo.diff`

`git apply --check prototype_combo.diff` on this tree fails in 3 files, all by neighbouring
lines and not by design: `bin/term/render.h` (both add fields to `render`), `boot/host.mjs`
(both add a parameter to `boot()`), `tools/shot.mjs` (both add boot options). The check names no other file. Two things would need thought when merging: `bin/term/render.c` and
`bin/keys/keys.c` are changed by both (fonts per glyph there, bands here), and the combo's
memory figures (66 MB renderer) are a different base from the 108 MB here. The savings in
bytes should carry over one to one; that was not measured.

## 11. Slips, and things to know about the runs

- Builds ran with `make -j2` (two compile jobs), niced, behind the gate. If "one job at a
  time" means one compile job, that was not kept.
- The gate script I copied gave up after 30 minutes of high load; a run would then have been
  skipped without a clear message. Seen at 11:50 while a suite waited (load 7.8); I replaced
  the script with one that never gives up before the old one timed out. No run was skipped:
  the counts are 16 memory boots, 56 speed boots, 56 + 35 Chromium runs, 7 suite logs.
- The first comparison of screenshots and the first two suite runs used a build made before
  the keys switch existed. They were all run again on the final build; only those are quoted.
- I ran one wait loop in the foreground that the tool moved to the background; nothing was
  started twice.
- The lock was held by other sessions three times during the work (10:41, 10:57, 11:02 for
  several minutes each); every job of mine waited.
- Load during the Chromium series was 2.5 to 4.7 (in the files).
- The suite check "theme" of the terminal fails 2 of 3 on the unchanged path of this build
  ("deck background", "brand background after reload"). I did not look into why.

## 12. Files

Beside this file, prefix `prototype_pixels`:

| File | What |
|---|---|
| `.diff` | mem-pix against origin/main `8ec4882` |
| `_tables.md`, `_tables.py` | every generated table, and the script (`python3 prototype_pixels_tables.py .`) |
| `_node_mem.jsonl`, `_node_speed.jsonl` | Node raw data |
| `_chr_page.jsonl`, `_chr_os.jsonl`, `_chr_gpu.jsonl` | Chromium raw data (per run: processes, the page renderer by kind of mapping, wasm memories, shared mappings, memory-infra entries, frame batches) |
| `_browser.mjs`, `_mem.mjs`, `_speed.mjs`, `_cases.mjs`, `_cmp.mjs` | the Chromium script, the Node memory and speed scripts, the cases script, the screenshot comparison |
| `_run.sh`, `_chain.sh`, `_suites.sh`, `_shots.sh`, `_gate.sh` | runners and the lock and load gate |
| `_suites.log`, `_shots_cmp.txt`, `_make_test.log`, `_runs.log` | suite output per variant, screenshot comparisons, `make test` on the build with no switch (all suites passed), start time and load of every measured run |

Left behind, nothing deleted: the worktree `.worktrees/mem-pix` (detached at `8ec4882`,
changes uncommitted, scripts and raw data in `pix/`), `build-pix/` with the build, `dist/`,
screenshot folders `shots-*` and Chromium profiles under `tmp/chr/`.


## Chromium rows from the optimization stream, interim at 10 of 16 rounds (added 2026-12-01 20:05)

Load never stayed below 3 since 13:39; the loop continues. Best / median ms for base, then ratio to base (best, median); control in brackets.

| Row | base | control | term=band | fb=host |
|---|---|---|---|---|
| xbench per full repaint | 1.165 / 1.750 | 0.99, 1.16 | 0.97, 0.89 | 1.18, 0.96 |
| main thread per full repaint | 1.191 / 1.892 | 0.92, 1.00 | 1.02, 0.93 | 1.20, 0.89 |
| main thread per typed character | 1.521 / 2.055 | 0.87, 0.93 | 0.77, 0.88 | 1.09, 0.96 |
| CPU of all processes per character | 0.455 / 0.512 | 0.86, 1.00 | 0.84, 0.98 | 1.29, 1.26 |
| idle main thread ms per s | 23.4 / 29.8 | | 1.03 to 1.04 (medians) | 1.03 to 1.04 (medians) |

Only one row passes the rule and the control so far: fb=host, process CPU per typed character, about a quarter more. term=band shows no cost. The main-thread rows are too noisy to call. The earlier single-boot trial is not borne out.

## Final Chromium table from the optimization stream, 16 rounds under the quiet lock (added 2026-12-02 01:44)

Replaces the 10-round interim above. Load 2.69 to 4.42. Each pair is ratio of bests / median of per-round ratios against base; * is past the rule and the control. Also in .track/OPT.md under 2026-12-02 01:43.

| Row | base best | control | term=band | fb=host |
|---|---|---|---|---|
| xbench ms per full repaint | 1.17 | 0.987 / 1.088 | 0.953 / 0.937 | 1.094 / 0.958 |
| main thread ms per full repaint | 1.19 | 0.919 / 1.043 | 1.009 / 0.995 | 1.001 / 0.947 |
| main thread ms per typed character | 1.10 | 1.070 / 0.997 | 0.876 / 0.851 * | 1.191 / 1.102 * |
| UC.OS CPU ms per character | 0.29 | 1.026 / 0.992 | 1.060 / 0.973 | 1.605 / 1.312 * |
| idle main thread ms per s | 16.8 | 0.951 / 0.989 | 0.962 / 1.036 | 1.160 / 1.072 * |

term=band: better on main-thread time per typed character, worse on nothing. fb=host: worse on three rows, better on none. The bests moved since the interim (base CPU per character 0.455 to 0.29), so the ratios carry more weight than the absolute figures.
