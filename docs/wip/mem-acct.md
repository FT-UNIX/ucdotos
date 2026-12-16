# Memory account: where the bytes of the page are (old mode and combined mode)

Measurement only. Nothing was committed, pushed or proposed, and no other session was told.
Written 2026-12-01, 09:36 to 10:26 WET. No recommendation is made.

Builds. Every size and every Pss figure comes from the existing build
`$UC_ROOT/.worktrees/mem-combo/build-combo` (not rebuilt). The heap walks (sections 4
and 5) come from a private instrumented build: worktree `.worktrees/mem-acct`, origin/main
`8ec4882` plus `prototype_combo.diff` plus `memory_account_instrumentation.diff`, build
directory `build-acct`. The instrumented build has the same memory sizes at the desktop
(kernel 10,027,008, processes 24,313,856 in combined mode; 23,003,136 and 28,508,160 in old
mode); its boot image is 30,720 bytes larger (the tag strings).

Modes. old: `ucos.font=whole`, image whole in the kernel (page query
`scale=1&nostore&cmdline=ucos.font%3Dwhole`). comb: fonts per glyph, `ucos.image=ranged`,
default block of 16 KiB, image kept as a Blob (page query `scale=1&nostore&image=blob&fill=ranged`).
Screen 1280x720, scale 1. Default desktop: bar, keybinding sheet, one terminal. 9 live
processes: init, audiod, routerd, wm, bar, term, keys, sh, sh.

Machine. Chromium 158.0.8127.36, Node 26.13.1, Linux 7.3.5, 8 cores, 32 GB. Load 1.8 to 3.9
during the runs. Transparent huge pages are set to `always` on this laptop: that changes
resident figures (section 2.4). Every run waited for the lock and load gate, was niced, and
ran alone.

Units: MB is 1,000,000 bytes. Pss figures are medians of 5 runs with (min to max) unless
another count is given.

## 0. Short answer

1. The earlier "renderer" figure (188 MB old, 150 MB combined) was the sum of six renderer
   processes. Headless Chromium (`--headless=new`) starts five that are not the page: a
   "WebUI Top Renderer", two "Extension Renderer" and two plain ones (the first `about:blank`
   tab and one more). Together 83.0 MB (80.8 to 84.7) in old runs and 81.5 MB (79.3 to 83.4)
   in combined runs. They are there with an empty page too.
2. The page's own renderer: 108.5 MB (103.1 to 109.7) old, 66.1 MB (65.1 to 70.3) combined.
   An empty page in the same Chromium: 18.4 MB (18.3 to 19.1).
3. Of the page renderer, wasm memories are 38.1 MB resident of 51.5 MB (old) and 20.5 MB
   resident of 34.3 MB (combined). The rest of the old to combined drop is in JavaScript
   memory: the image array (12.94 MB, alive after boot) and a 7.06 MB Blink buffer that
   exists only when the image is fetched as an array.
4. Compiled wasm code is 1.64 MB resident (one mapping for all modules). It is not where
   the memory is.
5. In combined mode about 22 to 26 MB of the 66 MB are pixel buffers of one 1280x720
   desktop held in several places (section 6).

## 1. How each figure was obtained

| Tool | What it gave |
|---|---|
| `/proc/PID/smaps_rollup` | Pss of each process of the Chromium that the tool started (found by its profile folder) |
| `/proc/PID/smaps` of the page renderer | Pss and Rss per mapping. Chromium names its anonymous mappings (`[anon:v8-sandbox]`, `[anon:partition_alloc]`, `[anon:v8]`). A wasm memory is an `rw-p` mapping of `[anon:v8-sandbox]` whose size is the memory's size, followed by a guard mapping of about 8 GiB. That gives the resident bytes of every wasm memory |
| Memory-infra dump (`Tracing.start` with `disabled-by-default-memory-infra`, `Tracing.requestMemoryDump` detailed, over the tool's DevTools connection) | Chromium's own split inside the renderer: malloc, PartitionAlloc partitions, V8 heap, canvas, shared memory. It has no entry for wasm memories or wasm code |
| `performance.memory`, `performance.measureUserAgentSpecificMemory()` (page served with COOP and COEP headers) | JavaScript totals. Neither counts wasm memories |
| Heap snapshot (`HeapProfiler.takeHeapSnapshot`) | Every ArrayBuffer backing store with its retainers. In this Chromium it does list the wasm memories |
| A scan from the page (reads every wasm memory, counts 4 KiB pages holding a non-zero byte) | Touched bytes per memory and per stack. Done after the smaps reading, because the scan itself raised the renderer's Pss by 2.3 to 3.0 MB |
| Heap walk under Node on the instrumented build | Kernel and process heaps block by block. Each block in use carries the address of a `file:line` string of the place that allocated it (stored in the header word that is the free-list link while a block is free, so sizes do not change) |
| `process.memoryUsage()`, `v8.getHeapStatistics()`, `/proc/self/smaps`, `vm.measureMemory()` with `--trace-wasm-offheap-memory` | Node |

The page's renderer is identified by a marker: the script creates one unused wasm memory of
7 pages and looks for the renderer that maps it. In the first series (`chr_main`) the
largest renderer was taken instead: right for the UC.OS page, wrong for the two smallest
baseline pages (it picked the WebUI renderer). Baselines are therefore quoted from the
second series (`chr_base`).

Order inside one measurement: 5 s idle after load, `HeapProfiler.collectGarbage`, 1.5 s,
Pss and smaps, figures from the page, memory-infra dump, scan.

## 2. A. Chromium

### 2.1 Processes of headless Chromium (Pss, MB)

| process | empty page | old | combined |
|---|---|---|---|
| page renderer | 18.4 (18.3 to 19.1) | 108.5 (103.1 to 109.7) | 66.1 (65.1 to 70.3) |
| WebUI Top Renderer | 30.4 (30.4 to 31.0) | 29.0 (28.2 to 30.9) | 28.4 (27.9 to 30.4) |
| two Extension Renderers | 28.4 (28.2 to 29.0) | 29.0 (28.3 to 29.0) | 28.4 (27.7 to 29.0) |
| two other renderers | 24.3 (24.2 to 25.0) | 24.9 (24.3 to 25.0) | 24.5 (23.7 to 25.0) |
| all renderers (the earlier figure) | 101.3 (101.2 to 104.1) | 191.5 (183.9 to 194.5) | 147.8 (144.8 to 151.8) |
| browser | 103.3 (102.8 to 103.9) | 103.7 (102.8 to 105.4) | 115.4 (113.5 to 117.5) |
| GPU process (software, `--disable-gpu`) | 24.5 (24.3 to 25.8) | 28.7 (28.6 to 30.5) | 28.0 (27.4 to 32.2) |
| network service | 26.8 (26.2 to 28.8) | 27.5 (27.3 to 27.9) | 27.9 (27.3 to 29.6) |
| audio service | none | 19.3 (19.2 to 19.6) | 19.4 (19.2 to 21.1) |
| three zygotes | 16.6 (16.6 to 17.8) | 17.0 (16.5 to 17.6) | 16.6 (16.3 to 17.6) |
| storage service | 4.9 (4.9 to 5.0) | 4.9 (4.9 to 5.1) | 4.9 (4.8 to 5.2) |
| all processes | 279.3 (276.9 to 280.7) | 391.3 (387.0 to 397.2) | 361.5 (357.8 to 370.7) |

- The browser process is 11.7 MB higher in combined mode. The same step shows on the
  baseline page that only holds the Blob (115.0 against 104.0), so it is the Blob: the
  browser process keeps its 12.9 MB.
- The audio service process (19.3 MB) exists as soon as the page makes its AudioContext.
- Comparison with `prototype_combo.md` section 6 (2026-12-01, 09:23 to 09:31): renderer
  187.7 (185.6 to 192.9) old and 151.5 (146.9 to 153.5) r16; all processes 390.7 and 368.6.
  Same quantity as "all renderers" here. `.track/OPT.md` 2026-12-01 00:54 had 388.4 MiB for
  all processes on main at boot.

### 2.2 Baselines (page renderer Pss, MB, 5 runs each, series `chr_base`)

| page | Pss | what it is |
|---|---|---|
| b0 | 18.4 (18.3 to 19.1) | an empty HTML page |
| b1 | 22.5 (21.6 to 23.3) | the page's markup, the same script modules imported (host, store, image, settings, keys), a 1280x720 canvas with a 2D context, nothing fetched, nothing drawn |
| b2 | 53.9 (52.9 to 55.2) | b1 plus what the old page holds just before the kernel is instantiated: `kernel.wasm` bytes, the image unpacked into an array with the page's own calls, an AudioContext, one full frame put on the canvas |
| b3 | 34.7 (31.8 to 34.9) | as b2 with the image kept as a Blob and its index (the combined page before the kernel) |

So the kernel and the nine programs add 54.6 MB to the old page (108.5 minus 53.9) and
31.4 MB to the combined page (66.1 minus 34.7). The page stopped before the kernel is not
the real `page.mjs` (it runs `main()` on import): b2 and b3 are pages that make the same
calls.

### 2.3 Page renderer by kind of mapping (smaps Pss, MB)

| kind | empty page | old | combined |
|---|---|---|---|
| wasm memory of the kernel, resident | 0 | 18.39 (18.39 to 18.45) | 5.89 (5.85 to 5.92) |
| wasm memories of the 9 live processes, resident | 0 | 18.63 | 14.53 (14.52 to 14.53) |
| wasm memories of exited processes still mapped (1 to 3 of them, 1.25 to 3.87 MB of size) | 0 | 1.04 (0.02 to 1.56) | 0.10 (0.02 to 0.37) |
| the image as a JavaScript array, 12,943,360 bytes | 0 | 12.94 | 0 |
| ArrayBuffer partition, rest | 0 | 1.10 (0.18 to 2.06) | 1.25 (0.48 to 1.52) |
| PartitionAlloc, Blink buffer partition (size by memory-infra) | 0.59 | 9.04 (8.97 to 9.20) | 2.00 (1.95 to 2.03) |
| PartitionAlloc, the rest: malloc (smaps minus the line above) | 4.34 (4.33 to 4.35) | 13.99 (13.92 to 14.20) | 14.15 (14.10 to 14.27) |
| shared memory (memfd) | 0.42 | 10.88 (6.55 to 10.91) | 4.54 (4.51 to 8.79) |
| Chromium binary, file pages | 9.62 (9.53 to 10.35) | 15.27 (14.73 to 15.62) | 15.25 (14.68 to 15.57) |
| executable V8 memory | 0.00 | 1.66 (1.64 to 2.97) | 3.01 (1.70 to 3.27) |
| V8 other (pointer tables, zones, trusted space) | 1.14 | 2.31 (2.30 to 2.32) | 2.33 (2.31 to 2.34) |
| V8 sandbox rest (JavaScript heap pages) | 0.64 (0.64 to 0.95) | 0.74 (0.73 to 1.16) | 0.93 (0.74 to 1.71) |
| other anonymous memory and stacks | 0.87 | 1.15 (1.13 to 2.67) | 1.12 (1.10 to 1.31) |
| other files (libraries, fonts, paks) | 0.27 | 0.64 | 0.59 |
| total | 18.2 (18.1 to 19.0) | 108.3 (102.9 to 109.6) | 65.9 (64.9 to 70.1) |

Rows are medians and do not add exactly to the total. The total is the sum over smaps and
is 0.2 MB under the rollup figure of 2.1.

What memory-infra says is inside these rows (MB):

| item | old | combined | before the kernel (b2, b3) |
|---|---|---|---|
| malloc, allocated objects | 17.41 (17.37 to 17.62) | 17.60 (17.49 to 17.74) | 12.60, 12.69 |
| canvas SkSurface (inside malloc), 1280x720x4 | 3.69 | 3.69 | 3.69 |
| canvas, all buffers counted whole | 14.75 (11.06 to 14.75) | 7.37 (7.37 to 14.75) | 3.69 |
| shared memory, effective | 8.00 (6.15 to 8.00) | 4.31 (4.31 to 8.00) | 2.46 |
| array_buffer partition, allocated | 13.11 | 0.46 | 13.10, 0.46 |
| buffer partition, allocated | 8.28 | 1.63 | 8.21, 1.55 |
| one allocation of 7,061,504 bytes in the buffer partition | present | absent | present, absent |
| V8 main heap | 1.49 (1.48 to 1.60) | 1.61 (1.56 to 1.63) | 1.17, 1.19 |
| V8 heap code_space | 0.02 | 0.04 | 0.01 |
| V8 shared read-only space | 2.12 | 2.12 | 2.12 |
| V8 of the audio worklet | 0.86 | 0.86 | 0 |
| Blink garbage-collected heap | 1.87 | 1.97 | 0.79 |

- Canvas. The 2D canvas holds one 3,686,400-byte surface in malloc and one to three more
  buffers of the same size in shared memory, shared with the GPU process (each counts half
  in Pss). How many exist differs from run to run (1, 2 or 3). That is the largest part of
  the run to run spread: steps of 1.8 MB in the renderer. The medians (10.9 old, 4.5
  combined) differ by that count, and the ranges overlap (6.6 to 10.9 against 4.5 to 8.8):
  no difference between the modes is shown.
- The 7,061,504-byte allocation exists in old and b2, not in combined and b3. The only
  difference between b2 and b3 is how the image is fetched (`arrayBuffer()` and a
  DecompressionStream against `blob()`). The packed image is 5,294,915 bytes. Which object
  owns the allocation was not identified.
- malloc allocated grows by 4.8 to 4.9 MB from "before the kernel" to the desktop in both modes.
  V8's own estimate of wasm metadata under Node is 1.46 MB (section 3); the rest was not split.
- `performance.memory.usedJSHeapSize`: 14.23 MB old, 1.65 MB combined, 13.83 MB b2, 1.19 MB b3.
  `measureUserAgentSpecificMemory()` (1 run each): 17.88 MB old (JavaScript 13.78, Canvas
  3.69, Shared 0.38, DOM 0.04), 5.31 MB combined (JavaScript 1.24, Canvas 3.69). Neither
  counts wasm memories.

### 2.4 Wasm memories: size against resident, and the stacks

Resident is the Rss of the memory's mapping in the renderer (identical in headless, headed
and Node runs to within 0.1 MB). Non-zero is the scan. Bytes.

| memory | old size | old resident | old huge pages | old non-zero | comb size | comb resident | comb huge pages | comb non-zero | stack non-zero | deepest non-zero stack byte, bytes below the top |
|---|---|---|---|---|---|---|---|---|---|---|
| kernel | 23,003,136 | 18,386,944 | 12,582,912 | 18,128,896 | 10,027,008 | 5,885,952 | 2,097,152 | 5,787,648 | 24,576 of 262,144 | 20,636 |
| 1 init | 1,245,184 | 32,768 | 0 | 32,768 | 1,245,184 | 32,768 | 0 | 32,768 | 4,096 | 2,640 |
| 2 audiod | 2,228,224 | 2,109,440 | 2,097,152 | 20,480 | 2,228,224 | 2,109,440 | 2,097,152 | 20,480 | 4,096 | 2,668 |
| 3 routerd | 1,572,864 | 36,864 | 0 | 36,864 | 1,572,864 | 36,864 | 0 | 36,864 | 12,288 | 21,764 |
| 4 wm | 6,881,280 | 5,693,440 | 2,097,152 | 5,693,440 | 6,881,280 | 5,693,440 | 2,097,152 | 5,693,440 | 8,192 | 5,740 |
| 5 bar | 2,031,616 | 868,352 | 0 | 860,160 | 1,441,792 | 327,680 | 0 | 319,488 | 8,192 | 5,424 |
| 6 term | 8,716,288 | 7,434,240 | 4,194,304 | 7,380,992 | 5,636,096 | 4,411,392 | 2,097,152 | 4,358,144 | 8,192 | 6,428 |
| 7 keys | 3,473,408 | 2,359,296 | 0 | 2,342,912 | 2,949,120 | 1,818,624 | 0 | 1,802,240 | 8,192 | 5,372 |
| 8 sh | 1,179,648 | 40,960 | 0 | 40,960 | 1,179,648 | 40,960 | 0 | 40,960 | 8,192 | 4,732 |
| 9 sh | 1,179,648 | 57,344 | 0 | 53,248 | 1,179,648 | 57,344 | 0 | 53,248 | 8,192 | 4,876 |
| sum | 51,511,296 | 37,019,648 | 20,971,520 | 34,590,720 | 34,340,864 | 20,414,464 | 8,388,608 | 18,145,280 | | |

- Resident is 72% of the size in old mode and 59% in combined mode.
- Stacks. Each program reserves 1 MiB at the bottom of its memory: 9,437,184 bytes for the
  nine, 39% of the 24.3 MB of process memory in combined mode. Non-zero stack pages: 69,632
  bytes for all nine together. The deepest non-zero byte is 2.6 to 21.8 KB below the top.
  Non-zero is a lower bound of touched: a page written only with zeros does not show.
- Huge pages. With transparent huge pages on `always`, the kernel of Linux backs parts of
  these memories with 2 MiB pages: 21.0 MB (old) and 8.4 MB (combined) of the resident
  bytes. audiod shows the effect: 20,480 bytes non-zero, 2,109,440 resident. Over all live
  memories resident exceeds non-zero by 2.4 MB (old) and 2.3 MB (combined). On a machine
  with huge pages on `madvise` or `never` these figures would differ; not measured.
- Memories of exited processes. One to three wasm memories more than the ten live ones were
  mapped in every run, 5 s after boot and after a forced collection (sizes 524,288 to
  2,031,616 each; resident 16 KB to 1.0 MB each).

### 2.5 Does the JavaScript copy of the image stay alive in old mode

Yes. Three measurements, all after a forced collection at the idle desktop:

- smaps: a mapping of exactly 12,943,360 bytes in `[anon:v8-sandbox]`, fully resident, in
  all 5 old runs (and all headed, flag and program runs in old mode), absent in every
  combined run.
- memory-infra: array_buffer partition 13.11 MB allocated in old, 0.46 MB in combined.
- Heap snapshot (old): a `JSArrayBufferData` node of 12,943,360 bytes. Its retainers: the
  `Uint8Array` in the variable `initrd` of the scope of `main()`, held by the closure
  `showSettingsBackup` (what `settingsDialog(sys, store, canvas, kernel, initrd)` returns),
  which the keydown listener, `present` and the host's closures keep alive. File:
  `memory_account_snapshot_old_image_retainers.txt`. The combined snapshot has no such node.

`.track/OPT.md` 2026-12-01 01:27 measured a page variant that set `initrd = null` after
boot and found no difference in Pss (373.6, 371.9, 374.1 against 374.1, 371.8, 372.1 MiB),
and noted that heap snapshots did not list process memories. Here the snapshot lists them
(11 `JSArrayBufferData` nodes in old: the kernel, the image, nine processes).

### 2.6 Compiled code

- All wasm code of the page is in one executable mapping (`[anon:v8]`, `rwxp`): 2,342,912
  bytes reserved, 1.64 MB resident (old) and 1.66 MB (combined), the same in every run. A
  second executable mapping (536,870,912 bytes reserved, JavaScript code) holds 0.02 MB or
  1.35 MB resident, differing from run to run.
- Per module: not available in Chromium (one mapping, and memory-infra has no wasm entry).
  Under Node, V8 reports code 1,622,016 bytes (old) and 1,642,496 (combined) for all
  modules together, and metadata per module (section 3).
- Baseline compiler against optimizing compiler, by V8 flag (`--js-flags`), 3 runs each, MB:

| flag | wasm code resident | wasm code reserved | page renderer Pss old | page renderer Pss combined |
|---|---|---|---|---|
| none | 1.64 | 2.34 | 108.3 (102.9 to 109.6) | 65.9 (64.9 to 70.1) |
| `--liftoff-only` (baseline compiler only) | 1.45 | 4.06 | 102.8 (101.7 to 104.5) | 65.0 (63.7 to 65.9) |
| `--no-wasm-tier-up` | 1.64 | 2.34 | 106.3 (105.9 to 106.3) | 67.4 (66.8 to 68.4) |
| `--no-liftoff` (optimizing compiler only) | 2.75 | 3.15 | 107.6 (107.2 to 109.0) | 70.0 (69.9 to 72.0) |
| `--no-wasm-lazy-compilation` (every function compiled at load) | 2.26 | 3.87 | 107.3 (106.0 to 108.1) | 70.5 (69.8 to 71.0) |

  So at the idle desktop the code is baseline code plus about 0.19 MB from the optimizing
  compiler. The Pss differences between flags are inside the spread, except combined with
  `--no-liftoff` and `--no-wasm-lazy-compilation` (about 4 MB higher, ranges do not overlap
  with the unflagged median but touch its maximum).

### 2.7 Programs that have exited (50 different programs, 2 runs per mode)

The 50 programs were typed into the terminal as `for p in ...; do /bin/$p </dev/null
>/dev/null 2>&1; done`. Measured before, right after (with a forced collection), and 30 s
later (with another).

| | before | after 50 programs | 30 s later |
|---|---|---|---|
| modules in the host's cache | 10 | 60 | 60 |
| live processes | 9 | 9 | 9 |
| wasm code mapping, reserved | 2,342,912 | 5,500,928 | 5,500,928 |
| wasm code mapping, resident | 1,638,400 old, 1,658,880 comb | 3,497,984 to 3,518,464 | 3,534,848 to 3,555,328 |
| malloc allocated (memory-infra) | 17.5 to 17.7 MB | 19.6 to 20.0 MB | 17.9 to 18.5 MB |
| page renderer Pss | 102.3 to 103.9 old, 66.8 comb | 108.7 to 111.6 old, 73.2 to 73.6 comb | 107.1 to 110.3 old, 72.8 to 72.9 comb |

- The compiled code of exited programs is not freed: 1.86 MB more code is resident right
  after the 50 programs and 1.90 MB 30 s later (about 38 KB each), and the host keeps all
  60 modules in its cache.
- malloc is 0.2 to 0.9 MB higher 30 s later than before.
- The renderer is 4.8 to 6.4 MB higher 30 s later. Part of that is this script's own first
  measurement (the scan alone adds 2.3 to 3.0 MB), so the Pss rows overstate the cost of
  the programs. The code and module rows do not have that problem.

### 2.8 Headed Chromium (a real window, GPU on, 5 runs per mode)

| Pss, MB | old | combined |
|---|---|---|
| page renderer | 97.0 (94.8 to 97.8) | 60.1 (59.8 to 60.6) |
| GPU process | 63.0 (62.2 to 63.5) | 62.7 (62.0 to 64.3) |
| WebUI Top Renderer | 46.2 (45.1 to 48.1) | 47.6 (47.2 to 47.9) |
| browser | 112.4 (111.9 to 115.0) | 123.3 (121.7 to 125.0) |
| all renderers | 198.4 (191.9 to 200.2) | 161.2 (159.3 to 162.7) |
| all processes | 442.2 (435.2 to 444.1) | 414.8 (413.7 to 421.7) |

In the page renderer, against headless: wasm memories, image array and binary pages are the
same; shared memory is 2.6 MB (headless 4.5 to 10.9) and malloc 10.2 to 10.3 MB (headless
14.0 to 14.2). The GPU process is 34 MB larger than in headless runs. The windows opened on
the owner's desktop for about 10 s each, ten times, 10:17 to 10:18.

## 3. B. Node (default desktop through `tools/shot.mjs`, 5 runs per mode, MB)

| figure | empty Node | old | combined |
|---|---|---|---|
| `process.memoryUsage().rss` | 50.1 (50.1 to 50.2) | 125.4 (125.1 to 125.9) | 107.6 (107.1 to 108.5) |
| Pss | 29.5 (29.4 to 29.6) | 98.5 (98.3 to 98.8) | 80.7 (79.7 to 81.6) |
| heapUsed / heapTotal | | 8.19 / 10.62 | 8.32 / 13.24 |
| external | | 4.48 | 4.77 |
| arrayBuffers | | 0.15 | 0.45 |
| V8 malloced_memory / peak | | 0.28 / 3.57 | 0.28 / 4.02 |
| V8 code_and_metadata_size (JavaScript) | | 2.52 | 2.56 |
| smaps: wasm memories (11 mappings) | | 37.04 | 20.46 |
| smaps: node binary, file pages | | 24.87 | 24.68 |
| smaps: other anonymous (V8 heap, malloc arenas) | | 18.84 | 17.49 |
| smaps: executable anonymous memory | | 5.90 | 5.92 |
| smaps: C heap | | 5.52 | 5.50 |
| smaps: libraries | | 5.91 | 5.94 |
| huge pages inside wasm memories | | 20.97 | 8.39 |

The empty Node is `node --expose-gc` with nothing loaded. Rss counts shared file pages
whole, Pss does not: that is the 27 MB between the two rows. `prototype_combo.md` section 3
has 123.9 and 105.7 MB of rss for the same two modes (measured 3.5 s after boot, here 5 s).
Under Node the tool does not keep the image array after boot in old mode (arrayBuffers 0.15 MB).

Flags (3 runs each; each changed only what the row says):

| flag | rss old | rss combined | executable anonymous memory | what else moved |
|---|---|---|---|---|
| none | 125.4 | 107.6 | 5.90 | |
| `--liftoff-only` | 119.3 | 103.2 | 5.73 | other anonymous memory 4.9 MB (old) and 2.7 MB (combined) lower; V8 peak malloc 0.85 MB instead of 3.6 to 4.0 |
| `--no-wasm-tier-up` | 125.3 | 107.2 | 5.90 | nothing |
| `--no-liftoff` | 132.2 | 111.7 | 6.97 | C heap 14.5 MB (old) and 9.5 MB (combined) instead of 5.5; V8 peak malloc 10.8 MB |
| `--no-wasm-dynamic-tiering` | 135.4 | 108.7 | 6.03 | other anonymous memory 28.4 MB in old (18.8 without the flag) |
| `--no-wasm-lazy-compilation` | did not boot | did not boot | | the tool stopped with "unsettled top-level await"; not looked into |

`vm.measureMemory()` with `--trace-wasm-offheap-memory` (1 run per mode): WebAssembly code
1,622,016 bytes (old) and 1,642,496 (combined); metadata 1,455,860 and 1,462,284. V8's
estimate of the metadata of each module (it does not include machine code), bytes:

| module | wasm file | V8 estimate |
|---|---|---|
| kernel | 159,183 | 277,378 |
| sh | 140,131 | 212,516 |
| term | 127,315 | 210,143 |
| wm | 85,708 | 143,061 |
| bar | 78,382 | 133,126 |
| keys | 60,049 | 117,510 |
| fetch | 68,461 | 105,166 |
| routerd | 43,300 | 68,461 |
| init | 23,442 | 47,420 |
| audiod | 20,566 | 34,798 |
| cat | 15,687 | 26,555 |
| copy shim, trampoline, fork copier | 160, 89, 142 | 3,742, 3,840, 3,295 |
| whole engine | | 1,453,892 |

Machine code per module was not obtained under Node either.

## 4. C. Inside the kernel

Kernel memory, combined mode: 10,027,008 = stack 262,144 + static data 749,968 + heap
9,014,896 (in use 8,812,592 in 1,318 blocks, free 202,304 in 6 blocks). Old mode:
23,003,136 = 1,012,112 + heap 21,991,024 (in use 21,163,040 in the instrumented build,
21,132,992 in the combo build; free 827,984 in 2 blocks). The walk reached the end of the
heap with no error and its sum equals `kmem_used()`.

Heap, sorted by size, combined mode. "Non-zero" is the bytes of those blocks on pages that
hold a non-zero byte.

| owner | allocation | blocks | bytes | non-zero |
|---|---|---|---|---|
| framebuffer 1280x720 | `kernel/fb.c:95` | 1 | 3,686,416 | 3,686,416 |
| UNIX socket receive buffers, connecting side (512 KiB each) | `kernel/sock.c:167` | 4 | 2,097,216 | 24,640 |
| UNIX socket receive buffers, accepting side (512 KiB each) | `kernel/sock.c:168` | 4 | 2,097,216 | 1,241,152 |
| image blocks read so far (extents of ranged mode) | `kernel/image.c:234` | 31 | 480,784 | 480,784 |
| image file table | `kernel/image.c:102` | 1 | 131,088 | 32,784 |
| inodes | `kernel/vfs.c:123` | 602 | 70,688 | 70,688 |
| TCP receive buffer | `kernel/tcp.c:72` | 1 | 65,552 | 4,112 |
| TCP send buffer | `kernel/tcp.c:73` | 1 | 65,552 | 65,552 |
| pty output buffer | `kernel/tty.c:278` | 1 | 65,552 | 12,304 |
| directory entries | `kernel/vfs.c:196` | 592 | 33,376 | 33,376 |
| small image files loaded whole | `kernel/vfs.c:733` | 7 | 10,624 | 10,624 |
| directory hash tables | `kernel/vfs.c:183` | 9 | 2,448 | 2,448 |
| process arguments | `kernel/syscall.c:173`, `fork.c:81`, `main.c:52` | 9 | 1,936 | 1,936 |
| block tables of ranged files | `kernel/image.c:221` | 10 | 928 | 928 |
| socket structures | `kernel/sock.c:117`, `sock.c:165`, `inet.c:180`, `tcp.c:70` | 13 | 1,936 | 1,936 |
| open file structures | `kernel/proc.c:60` | 26 | 832 | 832 |
| file data written at run time (everything in /tmp, /run and elsewhere) | `kernel/vfs.c:787` | 1 | 272 | 272 |
| symbolic link targets | `kernel/vfs.c:552` | 4 | 128 | 128 |
| boot command line | `kernel/main.c:15` | 1 | 48 | 48 |
| free | | 6 | 202,304 | |

Old mode differs in three rows: the image whole (`kernel/main.c:15`, 1 block of 12,974,096
bytes in the instrumented build, 12,943,360 in the combo build, 12,900,416 non-zero), no
image blocks and no image table, and 827,984 free. No pipe exists at the idle desktop
(`kernel/pipe.c` has no block).

Static data of the kernel (linker map, `.bss` 744,548 bytes): `settings_input` 393,216
(six 64 KiB buffers of the settings files), `procs` 184,832 (64 process slots),
`ptys` 83,840 (16), `xfer` 16,384 (audio), `fd_link` 16,384, `rt` 14,336 (remote files),
`evq` 12,288 (input events), `fscred` 8,704, two 4,096-byte tar name buffers. Stack:
262,144 reserved, 24,576 non-zero.

## 5. D. Inside each process (combined mode; bytes)

| pid | program | memory | stack reserved | stack non-zero | static data | heap held | heap in use | heap free | resident |
|---|---|---|---|---|---|---|---|---|---|
| 1 | init | 1,245,184 | 1,048,576 | 4,096 | 100,100 | 96,496 | 32 | 96,464 | 32,768 |
| 2 | audiod | 2,228,224 | 1,048,576 | 4,096 | 1,113,348 | 66,288 | 64 | 66,224 | 2,109,440 |
| 3 | routerd | 1,572,864 | 1,048,576 | 12,288 | 441,348 | 82,928 | 64 | 82,864 | 36,864 |
| 4 | wm | 6,881,280 | 1,048,576 | 8,192 | 368,932 | 5,463,760 | 5,319,744 | 144,016 | 5,693,440 |
| 5 | bar | 1,441,792 | 1,048,576 | 8,192 | 18,724 | 374,480 | 311,776 | 62,704 | 327,680 |
| 6 | term | 5,636,096 | 1,048,576 | 8,192 | 114,332 | 4,473,184 | 4,115,712 | 357,472 | 4,411,392 |
| 7 | keys | 2,949,120 | 1,048,576 | 8,192 | 40,868 | 1,859,664 | 1,791,904 | 67,760 | 1,818,624 |
| 8 | sh | 1,179,648 | 1,048,576 | 8,192 | 46,372 | 84,688 | 10,112 | 74,576 | 40,960 |
| 9 | sh | 1,179,648 | 1,048,576 | 8,192 | 46,372 | 84,688 | 6,912 | 77,776 | 57,344 |
| | sum | 24,313,856 | 9,437,184 | 69,632 | 2,290,396 | 12,586,176 | 11,556,320 | 1,029,856 | 14,528,512 |

Static data is `__data_end` minus 1 MiB (data and bss). Heap held is the end of memory
minus `__heap_base`. Old mode: the same except bar 2,031,616 (heap in use 851,600), term
8,716,288 (7,140,240), keys 3,473,408 (2,332,064); sum of heap in use 15,660,832.

Largest heap users (blocks of 4 KiB and more, combined mode):

| program | owner | allocation | blocks | bytes |
|---|---|---|---|---|
| wm | a copy of every window's pixels | `bin/wm/main.c:432` | 4 | 5,053,584 (largest 3,265,232) |
| term | its window surface | `libui/ui.c:146` | 1 | 3,265,232 |
| keys | its two window surfaces | `libui/ui.c:146` | 2 | 1,647,664 |
| term | transfer buffer of the window (`win->tx`) | `libui/ui.c:227` | 1 | 262,096 |
| wm | a picture made while composing | `bin/wm/compose.c:534` | 1 | 233,648 |
| term | font tables of three fonts (per glyph mode) | `libgfx/ttf.c:245` | 3 | 155,968 |
| term | screen and scrollback rows | `bin/term/vt.c:22` | 66 | 145,728 |
| bar | its window surface | `libui/ui.c:146` | 1 | 140,688 |
| term | glyph cache tables | `libgfx/ttf.c:1135`, `ttf.c:1134` | 6 | 110,688 |
| term | shadow of the screen cells | `bin/term/render.c:146` | 1 | 72,352 |
| bar, keys | font tables, two fonts each | `libgfx/ttf.c:245` | 2 + 2 | 67,488 each |
| bar | transfer buffer | `libui/ui.c:227` | 1 | 60,384 |
| term | `bin/term/vt.c:717` | | 2 | 40,032 |

Old mode adds the whole font files (`libgfx/ttf_fd.c:96`): term 3,182,304 in 3 blocks
(largest 2,573,264), bar 609,040 in 2, keys 609,040 in 2. Together 4,400,384 bytes, against
290,944 bytes of font tables in combined mode.

## 6. E. The table

Shares are of the page renderer (108.3 MB old, 65.9 MB combined, smaps sums). Part 1 adds
up to the page renderer. Part 2 looks inside the wasm memories (sizes in the memory; the
resident share of each is in sections 2.4, 4 and 5). Part 3 is outside the page renderer.
Prototypes are those of "Memory release state after prototypes.md" and of `.track/OPT.md`.

Part 1, page renderer, resident (Pss), MB:

| item | old | combined | share old | share combined | addressed by a prototype |
|---|---|---|---|---|---|
| Chromium binary, file pages (9.6 in an empty page) | 15.27 | 15.25 | 14.1% | 23.1% | no (not UC.OS memory) |
| wasm memories of the 9 processes | 18.63 | 14.53 | 17.2% | 22.0% | partly: fonts per glyph took 4.1 of it |
| malloc (4.3 in an empty page; 9.6 before the kernel) | 13.99 | 14.15 | 12.9% | 21.5% | no |
| wasm memory of the kernel | 18.39 | 5.89 | 17.0% | 8.9% | lazy image with ranged fill took 12.5 of it |
| shared memory: canvas buffers shared with the GPU process | 10.88 (6.55 to 10.91) | 4.54 (4.51 to 8.79) | 10.0% | 6.9% | no (the mode difference is inside the spread) |
| executable V8 memory (wasm code 1.64 and 1.66) | 1.66 (1.64 to 2.97) | 3.01 (1.70 to 3.27) | 1.5% | 4.6% | no |
| V8 other | 2.31 | 2.33 | 2.1% | 3.5% | no |
| Blink buffer partition (holds the 7.06 MB allocation in old) | 9.04 | 2.00 | 8.3% | 3.0% | gone with the Blob page of the lazy image |
| ArrayBuffer partition, rest | 1.10 | 1.25 | 1.0% | 1.9% | no |
| other anonymous memory and stacks | 1.15 | 1.12 | 1.1% | 1.7% | no |
| V8 sandbox rest (JavaScript heap) | 0.74 | 0.93 | 0.7% | 1.4% | no |
| other files | 0.64 | 0.59 | 0.6% | 0.9% | no |
| wasm memories of exited processes still mapped | 1.04 (0.02 to 1.56) | 0.10 (0.02 to 0.37) | 1.0% | 0.2% | clearing the kernel table entries at exit (`.track/OPT.md` 01:27) |
| the image as a JavaScript array | 12.94 | 0 | 12.0% | 0% | gone with the Blob page of the lazy image |
| total | 108.3 | 65.9 | | | |

Part 2, inside the wasm memories, bytes of size (MB):

| item | old | combined | share old | share combined | addressed by a prototype |
|---|---|---|---|---|---|
| stacks reserved, 9 programs (0.07 non-zero) | 9.44 | 9.44 | 8.7% of size, 0.1% resident | 14.3% of size, 0.1% resident | the default stack size is an open question; several processes in one memory (mem-seg) changes it |
| wm: copies of every window's pixels | 5.05 | 5.05 | 4.7% | 7.7% | no |
| socket receive buffers, 8 of 512 KiB (1.27 to 1.33 non-zero) | 4.19 | 4.19 | 3.9% of size, 1.2% resident | 6.4% of size, 1.9% resident | growable socket buffers (`.track/OPT.md` 01:32): size only, it found no change in Pss |
| framebuffer in the kernel | 3.69 | 3.69 | 3.4% | 5.6% | no |
| term: window surface | 3.27 | 3.27 | 3.0% | 5.0% | no |
| static data of the 9 programs (audiod 1.11, routerd 0.44, wm 0.37) | 2.29 | 2.29 | 2.1% of size | 3.5% of size | no |
| keys: two window surfaces | 1.65 | 1.65 | 1.5% | 2.5% | no |
| free heap inside the programs | 1.12 | 1.03 | 1.0% | 1.6% | no |
| kernel static data (settings buffers 0.39, process table 0.18, ptys 0.08) | 0.75 | 0.75 | 0.7% | 1.1% | no |
| image blocks and tables in the kernel | 0 | 0.61 | 0% | 0.9% | this is the ranged fill itself; direct reads keep none |
| term: transfer buffer, rows, glyph caches, shadow | 0.63 | 0.63 | 0.6% | 1.0% | no |
| free heap inside the kernel | 0.83 | 0.20 | 0.8% | 0.3% | no |
| font tables in the programs | 0 | 0.29 | 0% | 0.4% | this is per glyph mode itself |
| inodes and directory entries | 0.10 | 0.10 | 0.1% | 0.2% | no |
| whole font files in the programs | 4.40 | 0 | 4.1% | 0% | fonts per glyph |
| the image whole in the kernel | 12.94 | 0 | 12.0% | 0% | lazy image |
| resident above non-zero (2 MiB pages of the Linux kernel) | 2.43 | 2.27 | 2.2% | 3.4% | no |

Part 3, outside the page renderer, Pss, MB:

| item | old | combined | addressed by a prototype |
|---|---|---|---|
| five other renderer processes of headless Chromium | 83.0 | 81.5 | no (not UC.OS; they made up 43% and 55% of the earlier "renderer" figure) |
| browser process | 103.7 | 115.4 | the Blob page adds 11.7 here |
| GPU process (24.5 with an empty page) | 28.7 | 28.0 | no |
| network service | 27.5 | 27.9 | no |
| audio service (exists once the page makes an AudioContext) | 19.3 | 19.4 | no |
| zygotes, storage service | 21.9 | 21.5 | no |

### The largest items that nothing prototyped addresses, combined mode

Resident in the page renderer unless marked. Sizes in MB.

1. Chromium binary pages: 15.25 (9.62 of them in an empty page).
2. malloc: 14.15. Of it 4.34 is an empty page, 3.69 the canvas surface, about 1.5 wasm
   metadata by V8's estimate under Node, and 4.6 not split (9.6 is reached before the
   kernel starts).
3. Pixels of the one 1280x720 desktop, held in several places, 22.0 to 26.3 in all:
   - wm's copies of every window: 5.05
   - shared canvas buffers: 4.5 to 8.8, in steps of 1.84 (old mode reached 10.9)
   - framebuffer in the kernel: 3.69
   - canvas surface in malloc: 3.69 (also counted in item 2)
   - term's own window surface: 3.27
   - keys' two window surfaces: 1.65; bar's: 0.14
4. Outside the renderer: audio service process 19.4; the Blob in the browser process 11.7
   (this one is a cost of the prototype, not of main).
5. Stacks: 9.44 of size, 0.07 resident (size only).
6. Socket buffers: 4.19 of size, 1.27 non-zero (the growable buffer patch addresses the size).
7. Executable V8 memory: 1.7 to 3.3, of which wasm code 1.66. Plus 0.038 per program ever
   started, never freed (1.90 after 50 programs), with the host's module cache.
8. V8 other: 2.33.
9. Resident above non-zero because of 2 MiB pages: 2.27 (audiod alone 2.09).
10. Static data of the programs: 2.29 of size (audiod 1.11, routerd 0.44, wm 0.37, init 0.10).
11. Blink buffer partition: 2.00. ArrayBuffer partition: 1.25.
12. Free heap inside programs: 1.03. Kernel static data: 0.75 (settings buffers 0.39).
13. term besides its surface: 0.63 (transfer buffer 0.26, rows 0.15, glyph caches 0.11, shadow 0.07).

## 7. What could not be measured, and limits

- Machine code per wasm module: Chromium and Node keep all of it in one mapping, and V8's
  per-module figures cover metadata only. Totals only.
- The split of malloc beyond the canvas surface. Memory-infra gives bucket sizes, not owners.
- The owner of the 7,061,504-byte Blink buffer in old mode.
- What the five other renderer processes contain, and whether a normal (not headless)
  Chromium with other tabs open has the same ones. The headed runs had them too.
- Resident figures with transparent huge pages off. All figures are with `always`.
- Firefox and Safari: not run.
- `--no-wasm-lazy-compilation` under Node: the tool did not boot with it.
- A page stopped inside the real `page.mjs` before the kernel: the page has no such switch.
  Stand-in pages were used (section 2.2).
- GPU memory in headed mode beyond the GPU process's Pss (video memory is not in Pss).
- The scan counts non-zero pages. A page written only with zeros is missed; resident from
  smaps does not have that limit but is rounded up by 2 MiB pages.
- The Pss rows of the 50 program runs include the script's own first measurement.
- One run each: heap snapshots, `measureUserAgentSpecificMemory`, the wasm trace of V8.
  Two runs per mode: the 50 programs. Three: each flag. Five: everything else.
- Heap walks were done under Node on the instrumented build, not in Chromium. The memory
  sizes are the same; heap in use differs from the combo build by 992 bytes (combined) and
  30,048 bytes (old, the larger image).
- Differences inside the spread: shared memory between the modes; executable V8 memory
  between the modes (the JavaScript code range is 0.02 or 1.35 MB resident in either);
  `--liftoff-only` and `--no-wasm-tier-up` against no flag.

Slips, for the record:

- The first build of `build-acct` (09:38:17, 35 s, niced, two jobs) ran while
  `.track/bench.lock` was held by the optimization stream (taken 09:37). My command checked the load gate
  but did not stop on the lock. Every later build and run waited for the lock.
- I edited the series script while a shell was running it, stopped that shell after its
  current run, and started again from a frozen copy. The 7 baseline runs of the stopped
  series are kept apart (`chr_base_aborted.jsonl` in the worktree) and are not in any table.
- A leftover `utility:TracingService` process of about 77 MB appears in later stages of the
  50 program runs. It belongs to the memory-infra dump, not to the page.

## 8. Files

Beside this file, prefix `memory_account`:

| File | What |
|---|---|
| `_tables.md` | every generated table (all series, all kinds, heap walks) |
| `_browser.mjs` | the Chromium script (smaps, memory-infra, scan, snapshot, 50 programs) |
| `_node.mjs` | the Node script (smaps, V8 figures, scan, heap walks) |
| `_run.sh`, `_series.sh`, `_gate.sh` | runners and the lock and load gate |
| `_tables.py`, `_summary.py`, `_extra.py`, `_snapshot.py`, `_reduce.py` | analysis |
| `_page_b0.html` to `_page_b3.html` | the baseline pages |
| `_instrumentation.diff` | mem-acct against the combo tree: block tags in both allocators, `kheap_info`, `proc_name`, exported `__heap_base` and `__data_end`, the kernel link map, private options of `tools/browser.mjs` |
| `_chr_main.jsonl`, `_chr_base.jsonl`, `_chr_flags.jsonl`, `_chr_progs.jsonl`, `_chr_headed.jsonl`, `_chr_coi.jsonl`, `_chr_snap.jsonl` | Chromium raw data, reduced (mappings summed by kind plus every large one; the page renderer's memory-infra dump to three levels) |
| `_node_main.jsonl`, `_node_flags.jsonl`, `_node_walk.jsonl`, `_node_wasm2.jsonl`, `_node_empty.jsonl` | Node raw data, complete |
| `_node_wasm_old.log`, `_node_wasm_comb.log` | V8's `--trace-wasm-offheap-memory` output |
| `_snapshot_old.txt`, `_snapshot_comb.txt`, `_snapshot_old_image_retainers.txt` | heap snapshot summaries |
| `_kernel.map.txt` | linker map of the instrumented kernel |
| `_runs.log` | start time and load of every run |

The analysis scripts read the complete raw files, which are too large for this folder
(287 MB): `$UC_ROOT/.worktrees/mem-acct/acct/raw/`. Regenerate the tables with
`python3 memory_account_tables.py $UC_ROOT/.worktrees/mem-acct/acct/raw`.

Left behind, nothing deleted: the worktree `.worktrees/mem-acct` (detached at `8ec4882`,
changes uncommitted), in it `build-acct/` (764 MB: the build, `dist/`, two heap snapshots of 3.5 and
3.7 MB, Chromium profiles under `tmp/chr/`) and `acct/` (scripts, pages, raw data).
`build-combo` was read, not changed.
