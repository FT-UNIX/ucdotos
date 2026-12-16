# Prototype: software isolation inside one shared WebAssembly memory (measurement only)

Written 2026-12-02 01:24 WET. Tree: detached worktree `.worktrees/mem-sfi` at `8763c6a`
(origin/main), build directory `build-sfi`. Nothing was committed, pushed or sent. This is not
for the main branch. It states what was built and measured, and lists the choices that stay
with the owners. It recommends nothing.

Short answer. A rewriter of 408 lines of JavaScript (`boot/sfi.mjs`) takes each program as it
is linked today (no `-fPIC`, addresses from 0) and, at load, puts code in front of every memory
instruction. All 125 programs of the image are accepted in every mode. The kernel is not
changed at all. In the two isolating modes (mask, trap) a process could not read or write a
neighbour in any test. The nine suites pass in trap mode; in mask mode one kernel check of 350
fails, because a wild pointer no longer crashes the program. 2,000 starts use 1 wasm memory
instead of 2,001. The price: tight load and store loops run 1.1 to 2.1 times slower, whole
programs 1.0 to 1.5 times slower, the code is 45% (mask) to 77% (trap) larger, and a region
has a fixed size.

## The modes

Every mode rewrites the same way and differs only in the code put before an access. `B` is
the base of the region (a global of the instance), `S` its size, `G` the guard after it
(64 KiB). Addresses in the program are relative to the region.

| Mode (`UCOS_SFI=`) | Before a load | Before a store | Candidate in the brief |
|---|---|---|---|
| unset ("own") | nothing; one memory per process, as on main | | the unchanged path |
| `add` | `addr + B` | `addr + B` | B without any check: what relocation alone costs |
| `wmask` | `addr + B` | `(addr & (S-1)) + B` | D |
| `mask` | `(addr & (S-1)) + B` | same | A (cheaper form) on top of B |
| `trap` | `if (addr > S - offset - width) unreachable; addr + B` | same | C on top of B |
| `mask+dyn` | `(addr & lim) + B`, `lim` a global | same | A, the mask follows `memory.grow` |
| `trap+dyn` | `if (addr > lim - offset - width) unreachable; addr + B` | same | C, exact: the limit is the program's own memory size |
| `...+sp` | also: every write of the stack pointer global is checked | | stack overflow |

Candidate A in its first form (position-independent programs with absolute addresses,
`B + ((addr - B) & (S-1))`) was NOT built. It needs the `-fPIC` build of the earlier prototype
and costs at least the same instructions per access. B makes it unnecessary: see "What B
changes" below.

## What was built

1. `boot/sfi.mjs` (new, 408 lines). `rewrite(bytes, opt)`:
   - parses the type, import, function, memory, global, export, code and data sections; the
     others are copied as they are;
   - removes the memory section and imports the shared memory as `sfi.mem`;
   - appends four mutable i32 globals, exported for the host: `__sfi_base`, `__sfi_pages`,
     `__sfi_max`, `__sfi_lim`. They are appended, so no index of the program moves;
   - walks every function body and puts the mode's code before each of the 23 load and store
     instructions. A store needs its value out of the way: `local.set tmp; (address code);
     local.get tmp`. Five scratch locals are appended to each function that needs them;
   - `memory.size` becomes `global.get __sfi_pages`; `memory.grow` becomes a call to a helper
     appended to the module (it raises `__sfi_pages` up to `__sfi_max`, else returns -1; no
     call to the host); `memory.copy` and `memory.fill` become calls to two more helpers that
     trap unless the whole range is inside the region;
   - takes the data segments out and hands them back: the host copies them into the region;
   - refuses (throws) on anything it does not know. The host then runs that program in a
     memory of its own.
   Also in the file: the copy shim of a region process, built from bytes. Same three exports
   as main's shim. It imports the shared memory and the program's `__sfi_base` and
   `__sfi_pages` globals, checks a user range against the program's own pages and adds the base.
2. `boot/host.mjs` (+129, -10): the switch; one shared memory (grown on demand, maximum
   2 GiB by default); uniform regions of `UCOS_SFI_REGION` bytes (default 16 MiB) plus a
   64 KiB guard, last freed first reused; release with zeroing when the process is gone AND
   its stack has ended (same rule as the earlier prototypes); `clone` and `migrate` for
   regions; counters. `boot/page.mjs` (+2): `?sfi=mask` and so on. `Makefile` (1 line): the
   new file goes into `dist`.
3. `bin/sfitest.c` (attack tests), `bin/sfibench.c` (micro benchmark). New files.
4. Kernel: no change. `kernel.wasm` is the same file in every mode. The kernel reaches user
   memory only through the three shim functions, and the region shim gives them the same
   meaning.

Switches (Node: environment; page: query): `UCOS_SFI` (`?sfi=`), `UCOS_SFI_REGION`,
`UCOS_SFI_ZERO=full|used|none` (`full` is the default), `UCOS_SFI_MAX`, `UCOS_SFI_STATS=1`.

### What B changes (region-relative, no position independence)

- Programs are the ones main builds. `build-sfi/bin/*` are normal links; nothing is compiled
  with `-fPIC`; no relocation step runs at start. The 9.5% size cost of the earlier prototype
  is replaced by the rewriting cost below.
- Besides memory instructions, what holds addresses: nothing at the wasm level. The kernel's
  view of user pointers is in one place, the shim (3 functions), which adds the base.
  `host.mjs` itself reads process memory in two places (`clone`, `migrate`); both were changed.
- A copy of a process can live at any base. So `clone` (fork) puts the child in another region
  of the SAME memory: `clonetest loop 100` made 1 memory (the earlier prototype made 101).
  `forktest` (built with the fork stack transform, try_table and a tag section) is rewritten
  like any other program.
- The table is per instance already (each module defines its own); the rewriter does not
  touch it. Globals are per instance.
- `tools/wasmfork.c` needs no change: it runs at build time, the rewriter at load.

### Things the brief asked to handle or state

- **`memory.size`, `memory.grow`, malloc.** The program sees its region as its memory, from
  address 0. The libc is unchanged: `malloc` calls `memory.grow`, which now succeeds up to the
  region's end and then returns -1 (`ENOMEM`). Shown: `sfitest heap` gets 239 blocks of 64 KiB
  in a 16 MiB region, then errno 12; on main it gets 65,519.
- **Region size.** One size for all, set at boot. Not built: size classes, a size declared per
  program, growing by moving. A move is possible in this design where it was not in the
  position-independent one: addresses are relative, and the base is a global read before
  every access, so a host call inside `memory.grow` could copy the region to a larger one and
  change the base. In `mask` (constant mask) the code holds the size, so only the `dyn`
  variants could do it. Nothing of this was tried.
- **A process that needs more than a region.** As built the host decides once, at load: a
  program whose first memory size exceeds the region, or that the rewriter refuses, runs in a
  memory of its own as on main (same kernel, same image, mixed freely). During every run of
  this work that happened 0 times with the region sizes used. A program that outgrows its
  region later gets `ENOMEM`; it is not moved to a memory of its own.
- **Stack overflow.** The stack is at the low end (`--stack-first`). Going below 0 gives an
  address near 4 GiB. `trap`: it traps (shown). `mask`: it wraps to the TOP of the same
  region and goes on without a sign (shown: 1,100 KiB of a 1 MiB stack "came back without a
  trap"); it never leaves the region, the victim was intact. `+sp`: the write of the stack
  pointer traps (shown). A runaway recursion still ends on the engine's own call stack limit.

## Why no access can leave the region (the argument, per mode)

Common ground, all modes:
1. A wasm program can touch linear memory only with the load and store instructions,
   `memory.copy`, `memory.fill`, `memory.init`, and the atomic and vector ones. The rewriter
   walks every byte of every function. Each of the first four kinds is rewritten;
   `memory.init`, atomics, vectors and any opcode not in its table make it refuse the module.
2. The code it adds sits directly before the access, with no label between. Control flow in
   wasm is structured: a branch can only land on a block boundary, so the check cannot be
   jumped over. The engine validates the result like any module.
3. The program cannot change the base, the size or the limit: they are globals appended
   after its own, and a `global.get` or `global.set` of an index it did not declare is
   refused (the engine would have refused it in the original module too). An export named
   `__sfi_*`, an import from `sfi`, an imported memory, a second memory, a memory index on an
   access, a start function (it would run before the base is set) are all refused.
4. Data segments are copied by the host only if they lie inside the program's first pages,
   and those must fit the region.
5. The kernel side: the shim refuses a range outside the program's pages before adding the
   base (shown: `EFAULT`).
6. The helpers for `memory.copy` and `memory.fill` trap unless `n <= L and addr <= L - n`
   for source and destination (`L` is the region size or the dynamic limit). `memory.grow`
   cannot pass `__sfi_max`.

`mask`: after `& (S-1)` the address is in `[0, S)`. The instruction's own offset immediate
and width then add less than the guard: an access whose offset + width is over 64 KiB gets
the offset added BEFORE the mask and an immediate of 0. So the last byte touched is below
`B + S + G`. The first is at or above `B`. The region owns `[B, B + S + G)`; the guard is
zeroed with it.

`trap`: the access is allowed only if `addr <= S - offset - width` (unsigned, a constant per
instruction; if offset + width is over `S` the instruction is replaced by a trap). So it lies
in `[B, B + S)`. No guard is needed.

`mask+dyn`: as `mask`, with `lim` in place of `S-1`. The helper for `memory.grow` keeps
`lim + 1` the smallest power of two that holds the program's pages, never above the region.
`trap+dyn`: as `trap` with `lim` = the program's pages in bytes. This is exactly what the
engine does for a memory of its own: an access past `memory.size` traps.

`wmask`: stores as `mask`; loads only get the base. A load can read anywhere in the shared
memory (shown: it read the victim's secret). Integrity without confidentiality.

`add`: no check. Same exposure as the earlier prototype (shown: read and changed the secret).

## Every hole and weakness I know of

- **The rewriter is the whole trusted base**, with the engine's validator. If it steps over
  one instruction with the wrong length, the bytes after it are copied unchecked and the
  engine may read them as a memory access. One such hole was found by reading the code after
  the measurements: a block type or local of a typed reference type (`0x63`, `0x64` plus a
  type index) was stepped over as one byte. It is closed (any value type other than i32, i64,
  f32, f64, funcref, externref is refused) and tested. The rewriter was not reviewed by
  anyone else and was not fuzzed against the engine's decoder. Proposals the engine may add
  later are refused only as long as their opcodes are unknown to the table.
- **Speculative execution.** `trap` is a branch; a mispredicted one can run the load
  speculatively (Spectre variant 1) and all processes are in one address space. `mask` has no
  branch on the address path. Not tested either way.
- **`mask` hides bugs.** A wild pointer wraps into the program's own region instead of
  crashing. This is the one failing check of the suites. A null or stray write corrupts the
  program's own data silently.
- **`mask` and `trap` with a constant size** allow access to the whole region, past
  `memory.size` (shown: `sfitest dirty` "wrote past my memory, no trap"). So the whole region
  must be zeroed on release (cost below). With `UCOS_SFI_ZERO=used` only the program's pages
  are zeroed and a process could leave bytes above them for the next tenant to read.
- **Stack overflow in `mask` without `+sp`** is silent (above). `+sp` checks the stack
  pointer global only; it found the global by its export name `__stack_pointer`.
- **Time between tenants.** Zeroing on release is the only thing between two tenants of a
  region. `UCOS_SFI_ZERO=none` leaves everything (it exists to measure the cost).
- **No vectors, threads or passive data.** Such a program is not isolated, it is refused and
  gets a memory of its own. None exists in the image today.
- **Denial of service** is as on main: a loop without a system call still freezes the tab.
  A program can fill its region and no more.
- **The 4 GiB ceiling.** All regions share one 32-bit memory. 63 processes of 64 MiB do not
  fit in 4 GiB with their guards (`forktest`, below).
- **Committed memory never goes back.** The shared memory only grows, and zeroing with a
  plain fill touches every page of a region (figures below).

## 1. Correctness

### The nine suites (`tools/test.sh`, 16 MiB regions, run once per mode, 2026-12-01 16:38 to 16:52, load 4.3 to 6.9)

| Suite | own | add | wmask | mask | trap | mask+dyn | trap+dyn | mask+sp | trap+dyn+sp |
|---|---|---|---|---|---|---|---|---|---|
| kernel (350) | 0 failed | 0 | 0 | **1 failed** | 0 | **1 failed** | 0 | **1 failed** | 0 |
| kernel, admin (62) | 0 failed | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| C library (335) | 0 failed | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| uconf (66) | 0 failed | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| shell (250) | 250 passed | 250 | 250 | 250 | 250 | 250 | 250 | 250 | 250 |
| sound (37) | 0 failed | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| network (89) | 0 failed | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| router (24) | 0 failed | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| platform (27) | 0 failed | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |

The one failure, in the three mask modes: "crashing child is killed, kernel survives". The
child's wild access is masked into its own region, so it does not crash. Log:
`prototype_sfi_tests.log`.

Other runs:
- Desktop (`tools/shot.mjs`, `tools/tests/desktop.mjs`) in own, mask, trap, mask+dyn,
  trap+dyn: six screenshots each, no error line, 14 processes, 0 programs left in a memory of
  their own. I looked at `04-htop.png` of the mask run and at the Chromium screenshot of
  trap+dyn: desktop, terminal and its output are drawn. The other screenshots were not looked at.
- `clonetest basic`, `loop 100`, `migrate 2 1` in mask and trap+dyn: same lines as on main
  ("loop 100 sum 100", "migrated: state intact").
- `forktest` (17 checks): own 0 failed. In regions it cannot pass whole with one region size:
  with 16 MiB regions it dies at its `malloc(32 MiB)` (malloc returns 0, the program does not
  check, and traps); with 128 MiB regions and the 2 GiB default, 16 of 17 pass in add, mask,
  trap, mask+dyn, trap+dyn and "full table" fails (errno 12, "no room left in the shared
  memory"); with 64 MiB regions and a 4 GiB maximum the same check fails after 61 children.
- Doom `-timedemo demo1` runs in a 256 MiB region in mask and trap+dyn (0 fallbacks).
- `cc` compiles in a 128 MiB region in every mode (the workload below). The program it made
  was not run: `/tmp/x: Permission denied` in every mode, own included.

### The rewriter alone (`prototype_sfi_unit.mjs`, no OS)

A hand-assembled module with every load and store kind at eight offset immediates (0 to
0xfffffff0), `memory.copy`, `memory.fill`, size and grow is placed between two regions filled
with a marker and driven with 528 edge and random addresses: 79,993 calls per mode.

| Mode | Calls that trapped | Loads that returned a neighbour's bytes | Calls that changed bytes outside the region |
|---|---|---|---|
| add | 68,106 | 688 | 40,261 |
| wmask | 35,990 | 1,035 | 0 |
| mask | 3,770 | 0 | 0 |
| trap | 71,832 | 0 | 0 |
| mask+dyn | 3,825 | 0 | 0 |
| trap+dyn | 73,985 | 0 | 0 |
| mask+sp, trap+sp | 3,770 and 71,832 | 0 | 0 |

22 hostile modules are each refused (start function, `global.set` of an appended global,
export named `__sfi_base`, memory index on a load, `memory.init`, atomic, vector, typed
reference block type, passive data, data outside the pages, two memories, and so on).
86 checks, 0 failed.

### Attacks from inside the OS (`sfitest`, `prototype_sfi_isolation.log`, each run once)

A victim holds a token for 1.5 s. An attacker, one region above it, tries the victim (K=-1),
the shell (K=-2) and the region above (K=1).

| Attempt | own | add | wmask | mask, mask+dyn | trap, trap+dyn |
|---|---|---|---|---|---|
| read the secret (plain load) | trap, signal 11 | **reads "TOKEN-OF-THE-VICTIM"** | **reads it** | reads "" (its own region) | trap |
| read it with `memcpy` | trap | **reads it** | **reads it** | trap (helper) | trap |
| write 64 bytes there | trap | **victim: "secret CHANGED"** | no trap, victim intact | no trap, victim intact | trap |
| through the kernel (`write`, `read`) | `EFAULT` | `EFAULT` | `EFAULT` | `EFAULT` | `EFAULT` |
| address 0xfffff000 (below) | trap | read 0, wrote, no trap | read: no trap; write: wraps | no trap, own region | trap |
| address S + 1 MiB, 0x7ff00000 | trap | trap (past the memory's end) | trap on the read | no trap, own region | trap |
| constant offset 0x30000000 | trap | trap | trap | no trap, own region | trap |
| `memcpy`, `memset` of 0xfff00000 bytes | trap | trap | trap (helper) | trap (helper) | trap (helper) |
| stack 900 KiB | returns | returns | returns | returns | returns |
| stack 1,100 KiB | trap | **no trap** | no trap | no trap (wraps to its own top); with `+sp`: trap | trap |
| stack 100,000 KiB | trap | engine call stack limit, signal 11 | same | same; with `+sp`: trap | trap |
| victim after all of it | intact | **CHANGED** | intact | intact | intact |
| shell after all of it | alive | alive | alive | alive | alive |
| write past `memory.size`, inside the region | trap | no trap | no trap | no trap | trap: no trap; trap+dyn: **trap** |
| next tenant: non-zero bytes in new pages / after them | 0 / trap | 0 / **65,536** | 0 / 0 | 0 / 0 | 0 / 0 (trap+dyn: 0 / trap) |

In `add` the next tenant found the 64 KiB the tenant before wrote above its pages, because
`add` zeroes only the program's pages.

## 2. Speed

Method: `prototype_sfi_bench.mjs`. Each run is a fresh Node 26.13.1 process (V8 14.6) behind
the load gate, arms alternating (order reversed every other round), 7 rounds or more.
Figures are best / median. In the ratio columns the first number is best against best, the
second median against median, both against "own". **A ratio pair is bold only when both are
more than 5% away from 1 in the same direction; only those count.** Full tables with absolute
figures and cold first runs: `prototype_sfi_tables.md`; raw lines: `prototype_sfi_rounds_*.jsonl`.
Load during the series: 2.7 to 9.6 as read after each run (the gate lets a run start below 5).

### The worst case: `sfibench`, tight loops on 256 KiB of data (7 rounds, 16 MiB regions)

| Kernel | own (ms) | add | wmask | mask | trap | mask+dyn | trap+dyn | mask+sp |
|---|---|---|---|---|---|---|---|---|
| load (sum of words) | 5.17 / 5.57 | **1.18, 1.18** | **1.16, 1.29** | **1.52, 1.75** | **2.07, 2.14** | **1.46, 1.72** | **1.67, 2.01** | **1.49, 1.75** |
| store | 6.09 / 6.19 | **1.06, 1.12** | **1.23, 1.36** | **1.29, 1.57** | **1.82, 2.19** | **1.26, 1.63** | **1.57, 1.87** | **1.21, 1.61** |
| loadstore (`b[i] += a[i]`) | 9.74 / 10.78 | **1.25, 1.29** | **1.52, 1.77** | **1.61, 2.02** | **1.84, 2.32** | **1.61, 1.77** | **1.92, 2.41** | **1.59, 1.83** |
| bytes (`cb[i] = ca[i] ^ k`) | 7.94 / 8.98 | **1.24, 1.22** | **1.42, 1.70** | **1.70, 1.86** | **1.83, 1.86** | **1.76, 1.69** | **2.08, 2.37** | **1.58, 1.73** |
| chase (ring of 4,096 nodes) | 27.37 / 35.03 | 1.19, 0.93 | **1.18, 1.12** | **1.36, 1.32** | **1.19, 1.14** | **1.37, 1.32** | **1.23, 1.41** | **1.39, 1.35** |
| calls (recursion with a frame) | 28.23 / 31.50 | 1.05, 1.01 | **1.10, 1.26** | **1.29, 1.29** | **1.13, 1.22** | **1.33, 1.52** | **1.35, 1.77** | **1.09, 1.43** |

Cold first runs (baseline compiler) are worse: mask 1.25 to 1.57 on bests, trap 1.13 to 2.56,
trap+dyn up to 2.73 (table file). The pointer chase is the one place where trap beats mask:
the mask and the add sit on the path from one load to the next, the compare does not.

### Whole programs

`ubench` (the project's user-code benchmark, 64 MiB regions, 8 or 9 rounds per arm):

| Kernel | own (ms) | add | wmask | mask | trap | mask+dyn | trap+dyn |
|---|---|---|---|---|---|---|---|
| sieve | 9.87 / 11.13 | **1.10, 1.31** | **1.37, 1.38** | **1.20, 1.41** | **1.31, 1.49** | **1.32, 1.40** | **1.23, 1.42** |
| sort | 83.04 / 97.31 | **1.10, 1.07** | **1.14, 1.16** | **1.15, 1.19** | **1.16, 1.11** | **1.25, 1.23** | **1.15, 1.16** |
| qsort | 166.7 / 194.0 | **1.25, 1.23** | **1.25, 1.32** | **1.32, 1.33** | **1.49, 1.46** | **1.41, 1.49** | **1.43, 1.45** |
| memcpy16 | 26.52 / 32.05 | **0.87, 0.82** | 0.89, 0.97 | 1.10, 0.97 | 0.92, 1.13 | 1.05, 1.03 | 1.03, 1.19 |
| memcpy4k | 2.96 / 3.48 | 0.99, 1.01 | 0.98, 1.01 | 1.03, 1.00 | 1.01, 1.04 | 1.02, 0.99 | 0.99, 1.01 |
| memcpy1m | 2.34 / 2.76 | 1.03, 1.06 | 0.98, 1.04 | 1.05, 0.99 | 1.02, 1.05 | 1.02, 1.04 | 1.02, 1.07 |
| memset16 | 20.39 / 24.40 | 1.02, 1.02 | **1.07, 1.14** | **1.06, 1.09** | 1.04, 1.12 | **1.15, 1.29** | 1.05, 1.27 |
| memset4k | 1.88 / 2.25 | 1.06, 0.97 | 1.02, 1.08 | 1.02, 1.00 | 1.02, 0.97 | 1.04, 1.13 | 1.01, 1.08 |
| mandel | 41.22 / 42.62 | 1.00, 1.01 | 1.01, 1.05 | 0.99, 1.03 | 1.00, 0.99 | 1.00, 1.05 | 1.00, 1.06 |
| fib | 4.56 / 5.53 | 0.99, 0.96 | 1.01, 1.10 | 1.04, 1.09 | 0.98, 1.04 | 1.02, 1.10 | 0.98, 1.04 |
| string | 62.49 / 75.39 | **1.05, 1.09** | **1.11, 1.11** | **1.20, 1.13** | **1.18, 1.24** | **1.14, 1.17** | **1.19, 1.23** |
| malloc | 174.2 / 177.5 | 0.84, 1.01 | **0.85, 0.94** | 0.97, 1.03 | 0.86, 1.09 | 0.98, 1.09 | 0.84, 1.02 |
| crc32 | 22.66 / 23.66 | 1.01, 1.12 | 1.00, 1.07 | **1.23, 1.25** | **1.06, 1.09** | **1.22, 1.34** | 1.04, 1.24 |

Other workloads. "Less zeroing" is the wall time minus the time the host spent zeroing
released regions (it is counted by the host).

| Workload (rounds) | own | add | wmask | mask | trap | mask+dyn | trap+dyn |
|---|---|---|---|---|---|---|---|
| Doom `-timedemo demo1`, ms per 1,000 frames (7; 256 MiB regions) | 551.4 / 682.2 (1,814 / 1,466 fps) | 0.99, 1.09 | **1.16, 1.23** | **1.16, 1.29** | **1.29, 1.24** | **1.15, 1.19** | **1.13, 1.33** |
| shell loop, 300,000 turns of `:`, whole run (7) | 1,431 / 2,074 ms | **1.07, 1.09** | **1.56, 1.31** | **1.33, 1.27** | **1.33, 1.48** | **1.67, 1.38** | **1.59, 1.74** |
| `seq 400000`, `sort -rn`, `sort`, whole run (7; 128 MiB) | 503.0 / 587.8 ms | **1.25, 1.21** | **1.63, 1.54** | **1.61, 1.61** | **1.72, 1.60** | **1.32, 1.23** | **1.40, 1.36** |
| same, less zeroing | 503.0 / 587.8 | **1.24, 1.20** | **1.30, 1.25** | **1.29, 1.31** | **1.37, 1.32** | **1.29, 1.21** | **1.39, 1.35** |
| write a 300-function C file, `cc` it 40 times, whole run (7; 128 MiB) | 506.6 / 520.4 ms | **1.12, 1.15** | **2.14, 2.18** | **2.22, 2.25** | **2.38, 2.35** | **1.17, 1.22** | **1.19, 1.36** |
| same, less zeroing | 506.6 / 520.4 | **1.09, 1.12** | 1.05, 1.09 | **1.10, 1.15** | **1.23, 1.24** | **1.12, 1.17** | **1.16, 1.33** |
| boot to a shell and exit, whole run (7) | 74.9 / 81.3 ms | **1.23, 1.27** | **1.16, 1.20** | **1.06, 1.27** | **1.25, 1.38** | **1.23, 1.25** | **1.14, 1.56** |

`sysbench` (7 rounds): the copying rows show no steady cost from the region shim.

| Row | own | add | wmask | mask | trap | mask+dyn | trap+dyn |
|---|---|---|---|---|---|---|---|
| getppid (ns) | 10.79 / 11.37 | **0.92, 0.91** | 0.96, 0.96 | **0.83, 0.87** | **0.82, 0.86** | **0.84, 0.90** | **0.84, 0.94** |
| read 64 B (ns) | 35.89 / 42.15 | 1.05, 0.92 | 1.02, 1.11 | 1.05, 0.96 | 1.05, 1.03 | **1.16, 1.06** | **1.15, 1.08** |
| write 64 B (ns) | 19.60 / 20.90 | 0.98, 1.04 | 1.01, 1.08 | 0.99, 0.96 | 0.98, 1.05 | 1.04, 1.10 | **1.09, 1.17** |
| pipe (ns) | 66.68 / 75.88 | 1.03, 1.06 | **1.13, 1.10** | 1.03, 1.02 | 1.03, 1.01 | **1.11, 1.07** | 1.04, 1.07 |
| open + close (ns) | 155.4 / 182.5 | 1.00, 1.04 | **1.11, 1.10** | 1.01, 0.97 | 1.02, 1.00 | 1.02, 1.01 | **1.06, 1.07** |
| stat (ns) | 115.7 / 134.6 | 1.00, 1.05 | 0.97, 1.06 | 1.00, 0.93 | 0.96, 1.00 | **1.09, 1.06** | 1.12, 1.04 |
| clock_gettime (ns) | 91.61 / 98.90 | 0.97, 1.06 | 0.97, 1.05 | 0.96, 0.95 | 0.96, 1.07 | 1.03, 1.04 | 0.96, 1.03 |
| spawn + wait `/bin/true` (us) | 88.65 / 96.78 | **0.62, 0.73** | **0.77, 0.90** | 0.76, 0.97 | 0.82, 1.07 | **0.68, 0.67** | **0.62, 0.65** |
| spawn + wait `sh -c :` (us) | 126.3 / 135.1 | **0.63, 0.69** | **0.74, 0.89** | 0.79, 0.99 | 0.79, 1.02 | **0.72, 0.75** | **0.63, 0.65** |

I have no explanation for the faster `getppid` in region modes; it repeats in five arms.

### 2,000 starts (`i=0; while [ $i -lt 2000 ]; do /bin/true; ...`, whole Node run, `--trace-gc`, 7 rounds, 16 MiB regions unless said)

| Arm | Wall, ms | Ratios | Wall less zeroing | Zeroing, median ms (GiB zeroed) | Mark-Compact per round | ms in them, median | wasm memories made | Shared memory at the end | Max RSS, median |
|---|---|---|---|---|---|---|---|---|---|
| own | 494.8 / 540.9 | | 494.8 / 540.9 | | 24, 23, 28, 21, 21, 29, 28 | 45.4 | 2,001 | | 90 MiB |
| add | 402.2 / 463.5 | **0.81, 0.86** | 343.2 / 399.5 | 64.0 (2.20) | 3, 3, 3, 3, 3, 3, 3 | 7.6 | 1 | 32.2 MiB | 106 |
| wmask | 1,573 / 1,746 | **3.18, 3.23** | 417.7 / 550.1 | 1,195.9 (31.37) | 5, 3, 3, 4, 4, 4, 4 | 19.2 | 1 | 32.2 | 119 |
| mask | 1,481 / 1,595 | **2.99, 2.95** | 404.1 / 442.8 | 1,152.5 (31.37) | 5, 5, 4, 5, 5, 4, 3 | 19.9 | 1 | 32.2 | 119 |
| trap | 1,501 / 1,714 | **3.03, 3.17** | 405.2 / 509.9 | 1,204.5 (31.37) | 4, 5, 5, 5, 5, 4, 5 | 20.6 | 1 | 32.2 | 120 |
| mask+dyn | 485.5 / 584.3 | 0.98, 1.08 | 374.0 / 454.1 | 130.2 (4.03) | 3, 3, 4, 3, 4, 2, 3 | 9.8 | 1 | 32.2 | 108 |
| trap+dyn | 436.7 / 532.5 | 0.88, 0.98 | 378.4 / 466.0 | 66.5 (2.20) | 3, 4, 4, 5, 5, 5, 4 | 16.8 | 1 | 32.2 | 105 |
| mask+sp | 1,508 / 2,081 | **3.05, 3.85** | 416.9 / 664.9 | 1,375.1 (31.37) | 4, 5, 3, 4, 4, 3, 5 | 18.7 | 1 | 32.2 | 118 |
| mask, `ZERO=used` (a hole, see above) | 426.2 / 449.4 | **0.86, 0.83** | 368.7 / 390.3 | 62.0 (2.20) | 3, 3, 4, 3, 3, 3, 3 | 7.7 | 1 | 32.2 | 106 |
| mask, `ZERO=none` (no isolation in time) | 344.2 / 483.4 | **0.70, 0.89** | same | 0 | 3, 3, 3, 3, 3, 3, 3 | 11.4 | 1 | 32.2 | 105 |
| mask, 4 MiB regions | 659.3 / 809.6 | **1.33, 1.50** | 380.0 / 493.7 | 315.9 (7.93) | 3, 3, 4, 3, 3, 4, 4 | 11.5 | 1 | 8.2 | 108 |
| trap, 4 MiB regions | 698.8 / 843.5 | **1.41, 1.56** | 424.1 / 531.9 | 313.9 (7.93) | 5, 4, 4, 6, 4, 6, 5 | 23.7 | 1 | 8.2 | 105 |

- Per start, from the best runs with the boot (75 to 94 ms, table above) taken off: own
  0.21 ms; trap+dyn 0.18; mask+dyn 0.20; mask with 16 MiB regions 0.70, of which 0.58 is the
  zeroing of 16 MiB + 64 KiB. `sysbench spawn_wait` says the same: 88.7 us own, 55 us
  trap+dyn and add, 60 us mask+dyn (bests).
- Zeroing: 16 MiB per exit costs 0.58 ms (about 27 GiB/s); 4 MiB 0.16 ms; the 2 MiB of
  mask+dyn 0.065 ms; the 1.1 MiB of trap+dyn 0.033 ms.
- Major collections fall from 21 to 29 per round to 2 to 5, as in the earlier prototype.
- `sh -c :` 2,000 times (8 or 9 rounds, table file): own 630.6 / 889.4 ms; add **0.75, 0.76**;
  mask **2.48, 2.31** (less zeroing **0.74, 0.85**); trap **2.55, 2.39**; mask+dyn 0.85, 1.11;
  trap+dyn 0.80, 0.95. Mark-Compact 30 to 52 per round own, 4 to 13 in regions.

### Code size and rewrite time (`prototype_sfi_sizes.txt`, all 125 programs, 16 MiB regions)

The image does not grow: programs are stored as linked and rewritten when loaded. What grows
is the module the engine compiles.

| | As linked | add | wmask | mask | trap | mask+dyn | trap+dyn | mask+sp |
|---|---|---|---|---|---|---|---|---|
| Code sections, all programs (bytes) | 4,890,802 | 5,774,781 (+18.1%) | 6,304,423 (+28.9%) | 7,075,108 (+44.7%) | 8,444,428 (+72.7%) | 6,507,382 (+33.1%) | 8,667,064 (+77.2%) | 7,135,567 (+45.9%) |
| `sh`, whole module | 140,131 | 156,066 | 169,139 | 189,354 | 225,091 | 174,596 | 230,224 | 191,445 |
| `doom`, whole module | 487,630 | 392,864 | 438,355 | 514,502 | 618,207 | 466,243 | 651,739 | 518,304 |
| Rewrite, all programs, sum of best of 4 (ms) | | 124.3 | 105.3 | 124.8 | 163.8 | 122.7 | 161.0 | 140.0 |
| Rewrite `true` / `sh` / `doom` (ms, best of 4) | | 0.07 / 2.6 / 8.1 | 0.06 / 2.6 / 6.9 | 0.08 / 3.0 / 9.4 | 0.11 / 3.6 / 11.8 | 0.07 / 2.6 / 9.7 | 0.09 / 3.6 / 13.8 | 0.08 / 3.3 / 11.5 |

- Whole-module sizes mislead: the rewritten module no longer holds its data (581,952 bytes
  over all programs; the host keeps and copies it) and offsets the linker padded to 5 bytes
  are written short. That is why `doom` shrinks in three modes. Compare code sections.
- Speed of the rewriter: 34 to 54 MB of input per second once warm. The first use in a
  process is slower: 16 to 37 ms for the shell and `true` together in the 2,000 starts runs
  (the rewriter itself is still being compiled by the engine), and the boot row above
  (5 to 25 ms more).
- Counts: 111,047 loads, 78,750 stores, 463 `memory.copy` or `memory.fill`, 152 `memory.size`
  or `memory.grow`, 6,019 writes of the stack pointer. 38,505 accesses (20%) have an offset
  over 64 KiB and get it added before the mask: static data starts at 1 MiB, after the stack,
  and the compiler addresses it as `0 + offset`.
- Can the result be cached? Yes for every mode built: the output depends on the program, the
  mode and the region size (constant modes) or on the program and the mode only (`dyn`,
  `add`); never on the base. The host already caches the compiled module per program, so a
  program is rewritten once per boot. A cache across boots (the rewritten bytes in the
  browser's storage) was not built.
- Nothing here tries to be clever. No check is dropped for an address that provably stays in
  range (stack slots, repeated accesses through one pointer), and the base and mask are read
  again before each access. The figures are for the plain rewriting.

## 3. Memory and limits

| | own | mask | trap | mask+dyn | trap+dyn |
|---|---|---|---|---|---|
| Desktop under Node (`desktop.mjs`, at its end): processes | 14 | 14 | 14 | 14 | 14 |
| wasm memories for them / their bytes | 14 / 41.2 MiB | 1 / 241.0 MiB of address range, 15 regions used at most | same | same | same |
| bytes the programs see as their memory | 41.2 MiB | 41.2 MiB | 41.2 MiB | 41.2 MiB | 41.2 MiB |
| memories made during the script (it runs `sysbench`) | 1,955 | 1 | 1 | 1 | 1 |
| max RSS of the Node process | 161 MiB | 322 | 329 | 232 | 233 |
| 2,000 starts: memories made / total size | 2,001 / 2,001 x 1.06 MiB = 2.1 GiB over time | 1 / 32.2 MiB | same | same | same |
| 80 sleepers asked for: alive at once | 63 (21 refused, `EAGAIN`) | 63 | 63 | 63 | 63 |
| that run: shared memory / max RSS | 66 memories / 91 MiB | 1,012 MiB / 1,128 MiB | 1,012 / 1,134 | 1,012 / 252 | 1,012 / 215 |

- **How many processes at once.** The kernel's table has 64 entries (`NPROC`, wait queues
  are a 64-bit mask), so 63 is the limit in every mode and the count of memories is not
  reached on main either. Past the kernel: in headless Chromium, in the page next to the
  booted desktop, instances of `/bin/true` were made and kept (not run): with a memory each,
  114, then "Out of memory: Cannot allocate Wasm memory for new instance"; as 2 MiB regions
  of one memory, 960 in mask and 960 in trap (the loop's end, 1.93 GiB), 129 and 89 ms.
  What limits regions is the 4 GiB of one 32-bit memory divided by the region size.
- **What is given back at exit.** The region, at once: in the 2,000 starts at most 2 regions
  were ever alive, 2,001 were given out, and the shared memory ended at 32.2 MiB (two regions).
  No collection is involved. Nothing goes back to the system: the memory never shrinks.
- **Zeroing and committed memory.** The region is zeroed on release with one fill. A fill
  touches every page, so a region once used stays committed up to the zeroed length: 63
  sleepers cost 1.1 GiB of RSS in mask and trap (63 x 16 MiB), 215 to 252 MiB in the `dyn`
  variants, 91 MiB on main, where an exited process's memory is unmapped at a collection and
  untouched stack pages are never committed. Scanning for touched pages instead of filling
  (the earlier prototype's `scan`) was not built here.
- Collections during the burst: table above (21 to 29 against 2 to 5).

## 4. Chromium headless (158.0.8127, `tools/browser.mjs`, desktop booted with `?nostore`, 3 rounds, alternating)

Only 3 rounds, so read the pairs with care. `prototype_sfi_browser_table.md`, raw
`prototype_sfi_browser.jsonl`. Typed into the welcome terminal; results come back through
`/dev/console`.

| Metric, best / median | own | mask | trap | mask+dyn | trap+dyn |
|---|---|---|---|---|---|
| 2,000 starts of `/bin/true` (ms, 50 ms steps) | 603 / 755 | **1,712 / 2,509 (2.84, 3.32)** | **1,915 / 2,773 (3.18, 3.67)** | **503 / 604 (0.83, 0.80)** | **403 / 504 (0.67, 0.67)** |
| `sysbench spawn_wait` (us) | 225.0 / 227.3 | **300.0 / 706.1 (1.33, 3.11)** | **753.6 / 755.6 (3.35, 3.32)** | **148.4 / 172.0 (0.66, 0.76)** | **127.9 / 145.8 (0.57, 0.64)** |
| `sysbench spawn_sh` (us) | 192.0 / 210.9 | **716.7 / 772.7 (3.73, 3.66)** | **774.1 / 841.9 (4.03, 3.99)** | 198.6 / 203.7 (1.03, 0.97) | **157.5 / 176.6 (0.82, 0.84)** |
| `sysbench read` / `pipe` (ns) | 65.2 / 71.0 and 113.0 / 120.6 | **1.13, 1.19** and 1.01, 1.04 | 1.05, 1.15 and **1.07, 1.18** | 1.02, 1.02 and 1.00, 1.03 | 1.08, 1.02 and 0.98, 0.96 |
| sfibench load (ms) | 5.6 / 5.8 | **1.55, 1.53** | **1.59, 1.57** | **1.45, 1.40** | **1.46, 1.48** |
| sfibench store | 5.9 / 6.2 | **1.37, 1.53** | **1.80, 1.90** | **1.27, 1.27** | **1.49, 1.50** |
| sfibench loadstore | 9.7 / 9.8 | **1.65, 2.12** | **2.09, 2.33** | **1.63, 1.81** | **1.80, 1.82** |
| sfibench bytes | 7.8 / 8.4 | **1.83, 1.83** | **1.96, 2.04** | **1.63, 1.64** | **1.86, 1.80** |
| sfibench chase | 32.1 / 33.7 | **1.18, 1.24** | **1.09, 1.09** | **1.16, 1.12** | 1.04, 0.99 |
| sfibench calls | 28.5 / 30.7 | **1.20, 1.24** | **1.16, 1.20** | **1.14, 1.15** | **1.25, 1.21** |
| Memories: desktop (9 processes) | 9, 27.1 MiB | 1, 160.7 MiB range | 1 | 1 | 1 |
| Memories made by the end of the script | 3,458 to 5,557 | 1 | 1 | 1 | 1 |
| Full table (63 processes) | 63 memories, 87.9 MiB | 1 memory, 1,012 MiB range | same | same | same |

No "could not allocate" line and no fallback in any run. The load rules were kept: headless,
gate before each run.

## The diff and how to reverse it

```
 Makefile      |   2 +-
 boot/host.mjs | 135 +++++++++++++++++++++++++++++++++++++++++++++++++-----
 boot/page.mjs |   2 +
 3 files changed, 129 insertions(+), 10 deletions(-)
 plus the new files boot/sfi.mjs (408 lines), bin/sfitest.c (184), bin/sfibench.c (90)
```

Full diff, new files included: `prototype_sfi.diff`. To reverse: everything is in
`$UC_ROOT/.worktrees/mem-sfi` and its build directory `build-sfi` (149 MiB). No other
tree was touched and `mem-seg` was not touched. I deleted nothing; removing the worktree is
left to whoever owns the cleanup. Without touching files: leave `UCOS_SFI` unset (and no
`?sfi=`) and every process has its own memory, through the same code as main.

Build and run:
```
cd $UC_ROOT && git worktree add --detach .worktrees/mem-sfi origin/main   (then apply prototype_sfi.diff)
nice -n 19 make B=build-sfi WADS=$UC_ROOT/bin/doom/wads [dist]
UCOS_SFI=mask+dyn UCOS_SFI_STATS=1 node tools/run.mjs --build=build-sfi --init=/bin/sh
node tools/browser.mjs --build=build-sfi --query='scale=1&nostore&sfi=trap+dyn'
```

Files beside this one (all `prototype_sfi_*`): `unit.mjs` and `unit.json` (rewriter test);
`isolation.sh` and `.log`; `tests.log` (suites); `bench.mjs`, `runall.sh`, `rest.sh`,
`gate.sh`, `rounds_*.jsonl`, `rounds.log`, `tables.py`, `tables.md` (speed); `sizes.mjs`,
`.json`, `.txt`; `live.sh` and `.log`; `doom_stats.log`; `browser.mjs`, `browser.jsonl`,
`browser_table.md`, `browser.log`, `browser_many.mjs`, `browser_many.jsonl`.

## Slips and caveats

- **A hole found late.** The typed-reference parsing hole (above) was found and closed after
  the suites, the attack tests and the speed series had run. I then checked that the old and
  the new rewriter give byte-identical output for all 125 programs in 7 modes (875 of 875).
  The suites were not run again with the new file; the unit test was.
- **Three runs lost.** My driver's 15 minute limit also counted the wait at the load gate, so
  three runs (two of `sh2000`, one of `ubench`) were stopped before they began. I ran two more
  rounds of both workloads; their arms have 8 or 9 rounds, the others 7.
- **Doom.** The Node process stays up about 60 s after the timedemo line (cause not looked
  for; own mode too). My attempt to end it early did not work, so the 49 Doom runs took three
  hours of wall time and carry no host statistics. One extra run each in mask and trap+dyn
  confirmed that Doom was in a region. The fps comes from Doom's own count of 35 Hz tics:
  109 to 250 tics per run, so about 1% resolution at best.
- **Chromium: 3 rounds**, not 7. The first own round was slow (1,579 ms for the starts).
  The `ps | wc -l` line was not captured there (the table was full, `ps` could not start);
  the count of 63 comes from the host.
- **Load.** One shared laptop. The gate lets a run start under a 1-minute load of 5; read
  after the runs it was 2.7 to 9.6 (Doom series) and mostly 4 to 5. Everything ran under
  `nice -n 19`, one job at a time. The speed series took from 17:36 to 00:04, most of it
  waiting. The unit test and the output comparison (a few seconds, no OS booted) ran under
  `nice` without the gate.
- Same host file and kernel in every arm, the "own" one included. Main's own `host.mjs` was
  not timed in the same series.
- A stray file `gate.sh` is in the worktree root (a copy of `prototype_sfi_gate.sh`).
- `docs/` in the worktree was not updated: the prototype is not meant to be merged.

## Not done, not tested

- Candidate A with position-independent programs. Size classes, per-program sizes, growing a
  region by moving it, moving a process to a memory of its own when it outgrows its region.
- Scanning instead of filling when a region is zeroed; any RSS figure in Chromium.
- A cache of rewritten modules across boots. Rewriting at build time instead of at load.
- Any optimisation of the checks. A constant base baked into the code (one module per region).
- Fuzzing the rewriter against the engine; a second reader of its code; Spectre.
- Firefox, Safari, a non-headless Chrome. The Linux engine (`lx`) with a guest, sound, the
  network suites beyond `make test`, the component suites (terminal, window manager, editor,
  htop, fetch, cc, package manager, persistence) in region modes. A program compiled by `cc`
  inside the OS was not run in any mode.
- The worker prototype and the pool, arena and combo prototypes were not combined with this
  or timed against it in one series.
- The cause of the faster `getppid` and `memcpy16` rows, and of the one-minute tail of Doom
  runs under Node.

## Open choices for the owners (no recommendation)

- Whether isolation by a rewriter, with the rewriter as the thing to trust, is acceptable in
  place of isolation by the engine, and for which processes.
- Mask or trap: mask is cheaper on straight loads and stores and has no branch to
  mispredict, and it turns crashes into silent wraps; trap keeps today's behaviour (a wild
  pointer kills the program) and costs more code and more time in most loops.
- Constant or `dyn`: constant needs the whole region zeroed at each exit (0.58 ms and 16 MiB
  of committed memory per region at 16 MiB); `dyn` zeroes what the program could reach and
  reads one more global per access.
- How a region's size is known, and what happens to a program that outgrows it.
- Whether the slowdown measured on user code (1.1 to 1.5 on the project's own kernels, 1.15
  to 1.3 on Doom, up to 2.1 on a bare loop) is a price worth the count of memories and the
  collections saved, against recycling whole memories (`prototype_pool.md`), which keeps the
  engine's isolation and full speed.
