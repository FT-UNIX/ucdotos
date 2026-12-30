# Performance

What has been measured, how, and what the numbers do and do not mean. Quote from this
file, with the caveats, or measure again. Do not round the caveats away.

All figures were measured on one laptop (Intel i5-8250U, 4 cores, 8 threads) with Node 26
and headless Chromium 158. During the 2026-11-26 performance pass other engineers were
compiling and testing on the same machine (load average 2 to 19), so absolute numbers are
noisy and pessimistic. Every claim of "faster" below comes from an A/B comparison: both
builds run alternately (A, B, A, B, ...) at least 10 times each, and the best and the
median of the runs are compared. A difference smaller than the spread is reported as "no
measurable difference".

## 1. System calls

`sysbench --json` (best batch of each run; "best" is the best run, "median" the median run).
"Before" is the tree before the performance pass (commit e733652), "after" is the tree with
the changes listed in section 9. Rows are timed on the process CPU clock, spawn on the wall
clock. Chromium's clock ticks every 0.1 ms, so its rows use batches of 20 ms or more.

| Operation | Node before | Node after | Chromium before | Chromium after | Difference |
|---|---|---|---|---|---|
| `getppid` | 11.8 / 13.8 ns | 10.6 / 12.2 ns | 17.6 / 19.1 ns | 13.9 / 15.4 ns | -12% Node, -19% Chromium |
| read 64 B from `/dev/zero` | 43.9 / 51.1 ns | 45.2 / 50.4 ns | 81.1 / 90.0 ns | 80.8 / 87.0 ns | none measurable |
| write 64 B to `/dev/null` | 20.0 / 23.0 ns | 18.3 / 20.2 ns | 26.4 / 30.7 ns | 23.1 / 25.2 ns | -12% Node, -18% Chromium |
| pipe write + read, 64 B | 84.6 / 96.6 ns | 84.0 / 97.3 ns | 145 / 165 ns | 133 / 142 ns | none in Node, -14% Chromium |
| open + close | 135 / 165 ns | 150 / 172 ns | 197 / 221 ns | 210 / 224 ns | medians +1 to +4%; best 7 to 13% higher in three runs (see below) |
| `stat` | 122 / 145 ns | 124 / 136 ns | 176 / 196 ns | 184 / 200 ns | none measurable |
| `clock_gettime` | 102 / 120 ns | 89 / 100 ns | 384 / 443 ns | 193 / 210 ns | -17% Node, -53% Chromium |
| spawn + wait `/bin/true` | 72.5 / 79.3 us | 74.1 / 79.3 us | 156 / 172 us | 125 / 172 us | none measurable |
| spawn + wait `sh -c :` (100 KB program) | 96 / 103 us | 98 / 105 us | 141 / 171 us | 142 / 186 us | none measurable |

Each cell is best / median of 10 alternating runs (Node at load average 3 to 6, Chromium
at 3 to 7). The cold first batch of 200 calls is unchanged by this pass: 160 to 500 ns for
the cheap calls, about 1 us for pipe and open, 1 to 3 ms for the first spawn. One earlier
Chromium A/B of the same two builds, run while the machine was overloaded, showed the
"after" side twice as slow on open, stat and spawn (medians only; best values equal) and is
not used. The open + close cost: `openat` and `close` now go through `syscall_slow`, one
more function call each; that is the likely cause of the higher best values.

Other figures: the kernel is 39 KB and is up in 0.4 to 0.9 ms. A process that only
writes (`yes > /dev/null`) sustains about 27 million system calls per second in Chromium
while the desktop stays responsive (measured before this pass).

Reference figures, not measured in this pass: native Linux on this laptop (`sysbench` built
with `cc -O2`, measured earlier): `getppid` 884 ns, read 1,005 ns, write 962 ns, pipe
2,016 ns, open + close 3,310 ns, `stat` 1,559 ns, spawn `/bin/true` 627 us (fork 251 us).
unkernel's published figures (other hardware): `getppid` 172 ns, read 172 ns, pipe 482 ns,
fork 57 us; native Linux on unkernel's machine: 110, 161, 417 ns, 73 us.

### How to read this

- **Warm versus cold.** "Warm" is the best batch after the browser engine has optimised
  the code. Until then calls cost 0.1 to 1.6 microseconds. A program that makes a call only
  a few times pays the cold price. Say which one you quote.
- **This is not a like-for-like comparison with Linux.** A UC.OS call is a function call
  with no privilege switch, and the kernel does far less per call: no permissions, no locks,
  no security checks. This laptop's native figures are also unusually slow (CPU
  vulnerability mitigations), so unkernel's machine is the fairer reference for "native".
- **Where UC.OS is behind:** starting a process (each start instantiates a wasm module and
  allocates its memory through the browser), and anything that needs the time (it comes
  from JavaScript).
- Firefox and Safari have not been measured.

## 2. Where the time of a system call goes

`tools/bench/callcost.mjs` (Node only) times a wasm loop calling the real `kernel.wasm`
entry point, directly and through the real per-process trampoline, against a stand-in
callee that only returns. `getppid`, 9 rounds of best-of-5 batches of a million calls:

| Path | ns per call, one run (best / median) | earlier runs (medians) |
|---|---|---|
| program to a callee that returns, one cross-instance call | 4.7 / 4.7 | 3.9 to 4.3 |
| the same through the trampoline (two cross-instance calls) | 8.8 / 9.0 | 7.7 to 8.4 |
| program to the real kernel through the trampoline, before | 13.6 / 13.8 | 11.3 to 12.4 |
| the same, after this pass | 11.1 / 11.5 | 9.8 to 10.4 (an intermediate version) |
| the kernel called directly, without the trampoline: before / after | 9.7 / 7.6 (medians) | |

So about a third of a warm `getppid` is the call itself, a third is the trampoline hop
(the price of an unforgeable pid, which stays), and a third was kernel work; this pass took
the kernel's share from about 4.8 to about 2.6 ns. What the
compiler emitted before the pass (`llvm-objdump -d kernel.wasm`): `syscall_pid` set up a
784-byte stack frame on every call (the path buffers of `openat`, `stat` and others were
inlined into it), kept two counters (`nsys` and `slice_calls`), and the clock check sat in
line with its floating point. After: the four hot calls (`getppid`, `getpid`, `read`,
`write`) are dispatched in `syscall_pid`, which has no stack frame; everything else is in
`syscall_slow`; the time slice uses the `nsys` counter; the clock check is out of line.

Measured and found to make no measurable difference (A/B, both Node and Chromium unless
noted): passing 6 instead of 8 arguments from the trampoline to the kernel (the program
side cannot change without a libc change); clearing the `sleeping` flag outside the hot
path (Node); moving the slice check body out of line on its own; dispatching through a
local pointer instead of `cur`; reading the clock every 1024th call instead of every 256th.

One cost remains that is not understood: with the slice check removed entirely (only as an
experiment), `getppid` in Chromium measured 12.9 to 16.0 ns median against 15.4 to 18.7 ns
with it, in four separate A/B runs (the experimental kernel also took 6 arguments, which on
its own made no difference); `read`, `write` and pipe showed no measurable
difference. Preemption itself is not the cause (an experiment with an effectively infinite
slice measured the same as the normal kernel). The check is three wasm instructions on the
hot path. Removing it would break the guarantee that a process making system calls yields
within about 8 ms, so it stays.

### The clock

Reading the time is a call from wasm into JavaScript. `tools/bench/clockcost.mjs`, ns per
call of an imported `now()`, best / median of 15 batches:

| Import | Node | Chromium |
|---|---|---|
| a wasm function (the floor) | 3.2 / 3.7 | 3.5 / 3.8 |
| an empty JavaScript function | 8.0 / 8.5 | 24.7 / 25.3 |
| `() => performance.now()` (before) | 71.5 / 75.0 | 316 / 331 |
| `performance.now.bind(performance)` (after) | 58.7 / 63.1 | 120 / 122 |
| `Date.now` (millisecond resolution, not monotonic) | 60.1 / 75.1 | 76 / 77 |

Passing the bound function instead of an arrow function halves `clock_gettime` in
Chromium (section 1). Same values, same resolution, same monotonicity.

### Copies between memories

Every `copy_from_user` and `copy_to_user` makes two cross-instance calls: `s()` for the
process size (the range check) and the copy. An experiment (not in the tree: it changes
`kernel/proc.c` and `kernel/kernel.h`) moved the range check into the shim, so each copy is
one call that returns 0 or `-EFAULT`. Node, 10 alternating runs, median: pipe write + read
107 to 89 ns, read 46.6 to 43.4 ns, `clock_gettime` 127 to 113 ns, `stat` no measurable
difference. All four test suites passed with it. Not measured in Chromium.

## 3. User code

`bin/ubench.c`: CPU-bound kernels that make no system call while timed, each in a
`noinline` function called 5 to 9 times; milliseconds per run on the process CPU clock.
The same file compiled natively with `gcc 16 -O2` on the same laptop, runs interleaved
(10 of each, machine heavily loaded, so compare the ratio, not the absolute numbers):

| Kernel | native, best / median | UC.OS Node, best / median | Node / native (medians) | UC.OS Chromium, best / median | Chromium / native | Chromium cold first run |
|---|---|---|---|---|---|---|
| sieve to 4 million | 12.1 / 15.3 | 9.8 / 18.3 | 1.19 | 11.8 / 14.8 | 0.97 | 47.6 |
| quicksort 1M ints (same code) | 90.5 / 107 | 87.6 / 118 | 1.11 | 95.1 / 122 | 1.14 | 153 |
| libc `qsort` 1M ints | 171 / 198 | 176 / 224 | 1.13 | 257 / 280 | 1.41 | 487 |
| `memcpy` 16 B x 4M | 15.3 / 17.4 | 26.9 / 34.6 | 1.99 | 30.0 / 34.4 | 1.98 | 55.3 |
| `memcpy` 4 KiB x 16K | 3.35 / 4.15 | 3.00 / 3.83 | 0.92 | 3.40 / 4.40 | 1.06 | 5.05 |
| `memcpy` 1 MiB x 64 | 2.58 / 5.56 | 2.54 / 3.16 | 0.57 | 2.60 / 3.55 | 0.64 | 4.00 |
| `memset` 16 B x 4M | 16.4 / 19.7 | 21.0 / 27.0 | 1.37 | 24.7 / 31.4 | 1.60 | 52.2 |
| `memset` 4 KiB x 16K | 1.96 / 2.42 | 1.85 / 2.43 | 1.01 | 2.00 / 2.60 | 1.08 | 3.35 |
| Mandelbrot 600x400, doubles | 41.8 / 56.8 | 40.9 / 49.6 | 0.87 | 43.7 / 54.7 | 0.96 | 81.2 |
| recursive `fib(30)` | 2.95 / 4.28 | 4.93 / 6.32 | 1.48 | 6.00 / 7.45 | 1.74 | 10.1 |
| `snprintf`/`strlen`/`strtol` x 100K | 62.9 / 78.5 | 67.7 / 81.2 | 1.03 | 83.2 / 103 | 1.31 | 139 |
| `malloc`/`free` 200K blocks | 3.45 / 4.19 | 173 / 234 | 56 | 175 / 230 | 55 | 268 |
| CRC-32 over 8 MiB | 20.9 / 27.8 | 22.5 / 30.1 | 1.08 | 23.8 / 29.8 | 1.07 | 37.6 |

Milliseconds per run. These UC.OS figures already include the `lib/umem.s` change below.
The native `memcpy` is glibc's; the 1 MiB native median is inflated by load.

- Plain loops, integer and floating point arithmetic, our own sort and large copies run at
  native speed or within 20%, under Node and in Chromium.
- Code that goes through our libc (`qsort` with a callback, `snprintf` and friends): 1.03 to
  1.13 times native under Node, 1.31 to 1.41 in Chromium.
- Function calls are slower: `fib` 1.5 times native under Node, 1.7 in Chromium.
- `malloc`/`free` churn is about 55 times slower than glibc: `libc/src/malloc.c` is a
  first-fit free list with address-ordered insertion, so every `free` walks the list. This
  is the algorithm, not WebAssembly (see section 9, proposals).
- Small `memcpy`/`memset` were 1.6 to 1.7 times native under Node before the pass (and
  much worse in Chromium): V8 compiles a `memory.copy` or `memory.fill` of unknown length
  into a call out of the generated code. The libc's versions (`lib/umem.s`) now copy up to
  16 bytes with plain loads and stores. 10 alternating runs, median (best):

  | 16-byte kernel, 4M calls | Node before | Node after | Chromium before | Chromium after |
  |---|---|---|---|---|
  | `memcpy` | 38.8 ms (33.5) | 26.9 ms (23.7) | 172 ms (147) | 60 ms (35) |
  | `memset` | 32.5 ms (28.4) | 21.8 ms (18.9) | 177 ms (118) | 57 ms (30) |

  4 KiB copies, the string kernel and the sort showed no measurable difference. Small
  copies and fills are still 1.4 to 2.0 times native after the change. The same
  change in the kernel made `read` 4 to 12% slower (median, five A/Bs): the kernel's calls
  are 64 bytes or more, and the larger function is no longer inlined by V8. With the kernel
  back on the one-instruction `lib/mem.s`, read measured 13% and pipe 27% faster (median)
  than with the short path in both. So the kernel keeps `lib/mem.s`.
- The first (cold) run is 1.5 to 3 times slower than the best: code starts in V8's baseline
  tier.

## 4. Starting a process

Steps of `start()` in `boot/host.mjs`, each repeated 300 times in isolation with the real
trampoline, shim and program (`tools/bench/spawncost.mjs`), microseconds per step:

| Step | Node, `true` | Chromium, `true` | Chromium, `sh` (100 KB) |
|---|---|---|---|
| compile the program (once, then cached) | 417 | 300 | 1,400 |
| `new WebAssembly.Suspending` | 0.9 | 1.0 | 1.3 |
| instantiate the trampoline | 13 | 13 | 13 to 20 |
| instantiate the program | 124 | 122 | 150 to 159 |
| for comparison: allocating an 18-page (1.1 MiB) memory alone | | 46 | 56 |
| instantiate the shim | 9 to 12 | 12 to 16 | 14 to 23 |
| `WebAssembly.promising(_start)` | 1.0 | 2.0 | 2.3 |

The isolated figures for instantiating the program include allocation pressure (instances
are kept until garbage collection), so they overstate it; the end-to-end `spawn_wait` row
of section 1 is the reliable number. The program instance, mostly its memory, dominates.
Synchronous and asynchronous instantiation cost the same per step.

Ideas measured (A/B, 10 runs each):

| Idea | Node | Chromium | Verdict |
|---|---|---|---|
| one trampoline per pid, made once and reused | not separately | no measurable difference | rejected |
| synchronous `new WebAssembly.Instance` for trampoline, program and shim, no awaits | `true` 114 to 98 us, `sh` 148 to 136 us (median) | `true` 175 to 159 us, `sh` 183 to 213 us (median, reproduced twice) | rejected: slower for `sh` in Chromium |

Chromium 158 refuses both synchronous `new WebAssembly.Module` and synchronous
`new WebAssembly.Instance` (even of an already compiled module) on the main thread when the
module is larger than 8 MB (`RangeError`, probed with generated modules of 8,000 and
8,200 KiB). The largest program, `doom`, is 445 KB.

## 5. Presenting the screen

The kernel keeps the bounding box of every write to `/dev/fb0` since the last frame and
tells the host once per frame; the page copies only that rectangle to the canvas
(`putImageData` with a dirty rectangle). Time the page spends per presented frame in
headless Chromium (software canvas), median of 5 alternating runs (`tools/bench/frames-ab.mjs`):

| Scenario | 1280x720 before | after | 2560x1440 (`?scale=2`) before | after |
|---|---|---|---|---|
| whole screen changes every frame (`fbdemo`) | 0.71 ms | 0.72 ms | 2.10 ms | 2.17 ms |
| one terminal cell per key (typing at the shell) | 0.72 ms | 0.042 ms | 2.57 ms | 0.035 ms |
| `fetch -a` animation, 30 frames per second | 0.64 ms | 0.089 ms | 3.67 ms | 0.20 ms |

Pixels copied per frame when typing: 921,600 before, about 1,100 after (1,900 at scale 2).
Correctness: `tools/bench/present-check.mjs` compares every canvas pixel with the kernel's
framebuffer after typing, during the animation, after it, and after two window resizes, at
scale 1 and 2: 0 differing pixels in every step. A single box means that two small changes
far apart (the bar clock and a terminal cell in the same frame) upload the rectangle that
spans both.

## 6. Download and boot

The image is 7.7 MB as a plain tar (5.5 MB of it fonts) and 3.7 MB gzipped (`gzip -9`).
`make dist` now also writes `initrd.tar.gz`; the page fetches it and unpacks it with the
browser's `DecompressionStream`, and falls back to `initrd.tar` when there is no `.gz`.
The Node tools still read the plain tar.

Boot phases in headless Chromium served from localhost, milliseconds since navigation,
best / median of 10 alternating runs (`tools/bench/boot-ab.mjs`, load average about 19):

| Phase | plain tar | gzip |
|---|---|---|
| kernel and image fetched (from page script start) | 145 / 230 | 280 / 405 |
| kernel started (`kmain` returned) | 23 / 43 | 24 / 41 |
| from kernel up to the first frame | 51 / 91 | 57 / 103 |
| first frame, since navigation | 414 / 737 | 625 / 1,021 |

On localhost the transfer takes no time, so this shows only the cost of unpacking: about
135 to 175 ms on this loaded machine. The transfer saved is 3.99 MB: about 3.2 s at
10 Mbit/s, 0.64 s at 50 Mbit/s, 0.16 s at 200 Mbit/s. Break-even is roughly 200 to
240 Mbit/s. A web server that compresses on the fly gives the same saving without the
`.gz` file. Not built: unpacking while downloading (streaming), which would hide most of
the unpacking time on a slow network.

Not done, with the reason: `WebAssembly.instantiateStreaming` for the kernel (39 KB; the
whole kernel start, including copying 7.7 MB into kernel memory and unpacking the archive,
is 23 to 43 ms); compiling the boot programs in parallel (the host does not know which
programs the desktop will start; doing it needs the host to read the archive itself).

## 7. Compiler flags

Whole tree built with each flag set (kernel, libc, every program); all three suites pass
with every one. Sizes in bytes:

| Flags | kernel.wasm | all programs | `sh` | `doom` | initrd.tar | initrd.tar.gz |
|---|---|---|---|---|---|---|
| `-O2` (current) | 39,084 | 1,775,489 | 103,574 | 445,287 | 7,731,200 | 3,745,231 |
| `-O3` | 41,719 | 1,884,605 | 118,314 | 471,124 | 7,833,600 | 3,763,580 |
| `-Os` | 32,247 | 1,429,076 | 81,711 | 384,475 | 7,383,040 | 3,670,493 |
| `-Oz` | 31,037 | 1,307,395 | 74,233 | 377,600 | 7,260,160 | 3,646,382 |
| `-O2 -flto` | 50,372 | 2,091,114 | 156,556 | 574,023 | 8,048,640 | 3,799,391 |
| `-O2 -msimd128` | 39,299 | 1,802,991 | 104,337 | 452,621 | 7,751,680 | 3,757,276 |

Speed, Node only, 10 alternating runs against `-O2` (sysbench rows and every ubench
kernel), measured while the machine was heavily loaded (load average 8 to 19), so only
large effects count:

- `-O3`: no measurable difference on any row.
- `-Os` and `-Oz`: `fib` 1.7 to 1.9 times faster, 16-byte `memset` 1.2 to 1.3 times
  slower (with the previous `lib/mem.s`), everything else within the noise. `-Oz` read and
  write measured 14 to 15% faster in one A/B; not repeated, not measured in Chromium.
- `-O2 -flto`: no row faster beyond the noise; most ubench medians were 4 to 30% slower.
- `-O2 -msimd128`: no row faster beyond the noise; sieve and sort medians were 1.2 and 1.5
  times slower in one A/B (not repeated).

wasm-opt was not used. Chromium was not measured for the flags.

## 8. Mechanisms measured in isolation

Small experiments run before the design was fixed (Node 26, same laptop):

| Mechanism | Cost |
|---|---|
| direct wasm-to-wasm call into another instance | 4 to 7 ns |
| the same call routed through a JavaScript function | 47 to 65 ns |
| a blocking call: JSPI suspend plus resume | about 190 ns |
| copy 64 bytes between two memories with a wasm shim (called from JS) | 38 ns |
| the same copy through a JavaScript typed array | 129 ns |
| a countdown check in every loop iteration (rejected design) | +51% on an empty 1 ns loop |

## 9. What the performance pass changed, and what it proposes

Kept in the tree (each measured, section numbers above):

| Change | Where | Effect |
|---|---|---|
| hot dispatch without a stack frame, one counter, clock check out of line | `kernel/syscall.c` | section 1 |
| clock import passed bound | `boot/host.mjs` | `clock_gettime` halved in Chromium |
| framebuffer damage box, partial canvas upload, one host notification per frame | `kernel/fb.c`, `boot/host.mjs`, `boot/page.mjs` | section 5 |
| libc `memcpy`/`memmove`/`memset` up to 16 bytes without bulk-memory instructions | `lib/umem.s` (new), `Makefile` | 16-byte copies and fills 1.5 times faster under Node, about 3 times in Chromium (section 3) |
| gzipped image with fallback | `Makefile`, `boot/page.mjs` | section 6; whether to ship it is an owner decision |
| boot phase marks (`window.ucosBoot`), `?stats` frame counters | `boot/page.mjs` | measurement only |

Proposals outside the files this pass could change (measured where stated):

- Bounds check inside the copy shim (section 2): pipe round trip 17% faster under Node.
- `libc/src/malloc.c`: about 55 times slower than glibc on allocation churn (section 3).
  Options that remove the list walk on `free`: size classes (segregated free lists), or a
  boundary-tag allocator that merges neighbours without searching. Not tried.
- `kernel/tty.c` `pts_write` copies through a 512-byte buffer and handles every byte with
  `out_char`; `kernel/dev.c` `/dev/zero` zeroes a 256-byte buffer and copies it, and
  `/dev/urandom` calls into JavaScript for every 4 bytes. Not measured.
- `struct proc.slice_calls` (`kernel/kernel.h`) is no longer used.

## 10. Graphics and programs

All from headless runs under Node at 1280x720 unless noted; reported by the component
authors before this pass.

| What | Figure |
|---|---|
| window manager, full-screen composite | 1.0 to 1.3 ms |
| a 600x400 window's `ui_present` until its pixels are in the framebuffer | about 1.1 ms (median) |
| window manager when idle | 0 framebuffer writes per second with the bar hidden; 1 frame per second for the clock |
| terminal, full repaint of 160x45 cells (native build) | 2.9 ms |
| terminal while a child floods output (in the OS) | about 1 ms per frame; 13 to 15 MB/s through the pty |
| terminal parser (native build) | 80 to 90 MB/s |
| fetch 3D logo, one frame (in the OS) | 0.14 to 0.35 ms |
| font rasterizer (native build) | 140,000 to 340,000 glyphs per second at 16 px |
| cached text drawing (native build) | 1.1 to 2.1 million glyphs per second |
| Doom, engine time per frame | 1.1 to 1.5 ms in game; timedemo 680 to 850 fps |
| Doom memory after loading a level | 22 MiB (25 MiB in a window) |

## 11. How to measure properly

1. Put the timed loop in a `noinline` function and call it many times. V8 does not
   replace a running wasm loop with optimised code, so a loop entered once measures
   baseline code forever. `bin/kbench.c` is the minimal example; `bin/sysbench.c` is the
   full tool (`--json`, `--only NAME,NAME`), `bin/ubench.c` the user-code one.
2. Report the best batch and the first batch.
3. Make each batch much longer than the clock's resolution. Under Node the clock is fine;
   in Chrome it ticks every 0.1 ms and in Firefox about every 1 ms.
4. Compare A/B, never against a number from another day: `tools/bench/ab.mjs --a=TREE
   --b=TREE --mode=node|browser` runs two builds alternately and prints best, median and
   worst of each row. Keep the baseline in a separate copy of the tree.
5. Say where you measured (Node or which browser), on what machine, and how loaded it was.
6. The kernel forces a yield every 8 ms; a batch that spans one is a little slower. The
   best-batch figure hides that.
7. The other tools in `tools/bench/`: `callcost.mjs` (where a call's time goes),
   `clockcost.mjs` (the clock import), `spawncost.mjs` (process start, step by step),
   `frames-ab.mjs` and `present-check.mjs` (the screen), `boot-ab.mjs` (boot phases).

## 12. fork, exec, signals and moving a process to a fresh memory

Measured on 2026-11-26 on branch `feat/fork`, the laptop loaded by other work (load average
6 to 10 during these runs): treat every figure as pessimistic and noisy. Rows marked
"pending" need a quiet machine and were not measured yet.

**The clone primitive** (`bin/clonetest bench MiB N`, Node, wall clock inside the program):

| Memory of the process | clone (the system call) | clone + wait for the child |
|---|---|---|
| 1.4 MiB (small program) | best 128 us, median 144 us | best 152 us, median 169 us |
| 65 MiB, every page written | best 37 ms, median 47 ms | best 38 ms, median 47 ms |

For comparison, spawn + wait of `/bin/true` is about 74 us (section 1). Where the time goes,
measured step by step for the small program: trampoline 13 us, program instance 37 us,
shim 18 us, the memory copy the rest. The copy is dominated by page faults in the new
memory, not by the copy itself: copying 1.4 MiB into a fresh memory took 0.74 ms, into an
already touched one 0.09 ms; 64 MiB: 35 ms against 5 ms. A typed-array `set` and a
multi-memory `memory.copy` cost the same. The host therefore copies only the 4 KiB pages
of the parent that hold a non-zero byte (the 1 MiB stack region of a small program is
mostly zero): 0.25 ms instead of 0.75 ms for the small program, no gain when every page is
written. Copy-on-write does not exist in WebAssembly; for very large processes the options
are a list of ranges from the program (as migration does), the zero-page skip, or not
copying at all (`posix_spawn`, `fork_call` of a small helper).

**fork with the stack transform** (`bin/forktest bench 50`, Node): fork + wait best 393 us,
mean 882 us; the first one 7.4 ms (the engine compiles the rewinding copies then).

**Code size of the transform** (`wasmfork --stats`; "everything" = every function that
makes a call; "can reach" = what a fork from where the shell now spawns would need):

| Program | file before | everything, throw | everything, check | can reach |
|---|---|---|---|---|
| sh | 104,139 | 358,132 (+244%) | 397,414 (+282%) | 170,437 (+64%) |
| grep | 23,462 | 71,479 (+205%) | 75,133 (+220%) | unchanged (no fork) |
| sort | 21,167 | 55,070 (+160%) | 57,224 (+170%) | unchanged |
| bc | 44,864 | 148,966 (+232%) | 166,836 (+272%) | unchanged |
| vi | 85,448 | 232,967 (+173%) | 246,524 (+189%) | unchanged |
| forktest | 26,078 | | 42,187 (+62%) | 41,191 (+58%) |

About two thirds of the growth is the rewinding copies; they are not run unless the process
forks. **Speed of the transformed code when fork is not called: pending.** One A/B run
(`tools/bench/ab.mjs`, `bin/progbench`, 8 runs each, load 8 to 10) gave medians from 0.74
to 1.32 times the original for the "everything, throw" variant, with spreads as large as
the differences: noise, not a result.

**Moving a process to a fresh memory** (`bin/clonetest migrate TOTAL LIVE`, Node): pause
from the call to the first instruction of the new instance: 96 KiB live in a 64 MiB memory
2.0 ms (1.2 ms in a 512 MiB one), 16 MiB live 5.8 ms, 64 MiB live 60 ms, 128 MiB live 138 ms.
Copy speed alone, live data into a fresh memory: pending (quiet machine).

**Does it give memory back?** Node 26, `process.memoryUsage().rss` of the whole Node process
(all its memory: JS heap, code, wasm memories):

- a 64, 256 or 1024 MiB wasm memory costs about 2 MiB until written, then its size; a second
  memory of the same size with 1 MiB written adds 1 MiB. Untouched pages cost nothing.
- a dropped memory stays resident until a full garbage collection: not released within 3 s
  of light JavaScript activity; `gc()` (25, 49, 104 ms for 64, 256, 1024 MiB) releases it.
- the whole OS: a process allocates 512 MiB, frees it and keeps 64 MiB: 642 MiB resident
  without migration; right after migrating 715 MiB (old plus live: the peak), 132 MiB
  after a `gc()`. With 96 KiB live: 579 MiB without, 66 MiB after migration and `gc()`.

Headless Chromium 158, sum of `Pss` over all processes of that browser (`/proc/PID/
smaps_rollup`; every process, shared pages divided among their users):

- the same: an untouched memory costs nothing; a written one its size; the second memory
  with 1 MiB written adds about 2 MiB.
- a dropped memory was not released within 10 s of light page activity; after
  `HeapProfiler.collectGarbage` (9, 16, 74 ms for 64, 256, 1024 MiB) it was.
- only 123 to 124 one-page wasm memories could be alive at once in a page ("could not
  allocate memory" after that; V8 reserves a large address range for each). Under Node the
  limit was about 16,360. Creating and dropping 100,000 memories in a loop never failed in
  either (V8 collects when an allocation fails), so dropped memories do not pile up to the
  limit, but they do hold real memory until a collection happens.

**Cross-memory copies** (for the question of keeping file data outside the kernel's memory):
`memory.copy` within one memory and across two memories cost the same, 18.4 ns for 64 B and
107 ns for 4 KiB (Node, best of 15 batches). 64 KiB and Chromium: pending.

**Reaching the kernel through a table slot** (so that the kernel instance could be replaced):
pending. The variant (the trampoline imports a one-slot table and does `call_indirect` on slot 0, which holds `syscall_pid`) runs in a private copy of `boot/host.mjs`; it is not in the tree.

**Signals and the system call fast path**: `syscall_pid` is unchanged instruction for
instruction except that the out-of-line slice check receives the call number. A/B of
getppid, read, write and pipe with `bin/sysbench`: pending (quiet machine).

**Giving the kernel's memory back: the three routes** (evaluation, nothing built):

- (a) Move the kernel like a process. Between two system calls its stack is empty, so its
  memory, globals and table could be carried into a new instance. Every trampoline is bound
  to the old instance's `syscall_pid` at instantiation; a trampoline that calls through a
  shared one-slot table could be re-pointed by one `table.set`. The copy shims in the
  kernel's table would be made again for the new kernel memory (no stack ever holds them).
  The cost that decides it is the extra `call_indirect` on every system call: pending (a
  quiet machine is needed to see a difference of a nanosecond).
- (b) Re-instantiate every trampoline at the move: does not work. A program's `host.syscall`
  import is fixed when the program is instantiated, and a process parked in JSPI resumes
  into code that calls that same import, which reaches the same trampoline and the old
  kernel. Only re-instantiating the programs themselves would change it, which loses their
  call stacks.
- (c) Keep file contents outside the kernel's memory, in memories that can be dropped
  whole, reached through a copy shim as process memory is: the copy itself costs the same
  as today (a read is already one cross-memory `memory.copy`, from kernel memory into the
  process; it would become one from the file's memory into the process), measured equal
  above. What it adds is an indirect call per copy (the shim) and a memory per file or per
  group of files, under Chromium's limit of about 123 live memories per page.
