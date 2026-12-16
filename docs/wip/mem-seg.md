# Prototype: several processes in one WebAssembly memory (measurement only)

Written 2026-12-01 02:20 WET. Tree: detached worktree `.worktrees/mem-seg` at `b46a945`
(origin/main). Nothing was committed, pushed or sent. This is not for the main branch. It
states what was built and measured and lists the choices that stay with the owners. It
recommends nothing.

Short answer. It links, it boots, and the five stages were all reached. Every program except
`forktest` builds as a position-independent executable, with `--fatal-warnings` on. With 4 MiB
regions all nine suites of `make test` pass in the shared memory. With the 2 MiB regions the
brief asked to start with, two suites fail, both for lack of room, not for wrong behaviour.
2,000 starts make 1 memory instead of 2,001 and 2 major collections instead of 27 or 28. The
price is shown in part 5: no isolation at all between processes of one memory, a stack
overflow that no longer traps, a heap that cannot grow, and a fork that falls back to one
memory per child.

## What was built

1. `Makefile`: `SEG=1` compiles everything with `-fPIC` and links programs with
   `-Wl,--experimental-pic -Wl,-pie -Wl,--import-memory` (no `--stack-first`, no stack size,
   no `--export=__stack_pointer`: none of them apply). `SEG_SKIP="names"` copies those
   programs unchanged from a normal build (`SEG_FROM`, default `build-seg-base`). `SEG=0`
   (default) is main's build.
2. `lib/seg.s` (new, 16 lines): `__seg_heap_end()`, which reads the imported constant global
   `env.__seg_end` (C cannot read a wasm global).
3. `libc/src/malloc.c`, under `#ifdef __PIC__`: the heap is the range from `__data_end` to
   `__seg_heap_end()`, handed to the free list once. It never calls `memory.grow`; at the end
   of the region `malloc` returns 0 with `ENOMEM`. `libc/src/migranges.c`: the end of memory
   is the end of the region.
4. `kernel/`: `struct proc` gets `seg_lo, seg_hi`; new export `proc_region(pid, lo, hi)`;
   `user_ok`, `copy_from_user`, `copy_to_user`, `str_from_user` and `path_from_user` check
   against the region; `procinfo`, `sysinfo` and `/proc/meminfo` count the region's pages.
   14 lines changed in `proc.c`, a few elsewhere.
5. `boot/host.mjs`:
   - `picInfo(mod)`: a module that imports `env.__memory_base` is position-independent; its
     data size, alignment and table size are read from its `dylink.0` section.
   - `UCOS_SEG=1`: the host owns one memory (`initial 0`, `maximum` 256 MiB, grown on demand)
     and a first-fit allocator over units of `UCOS_SEG_REGION` (2 MiB). Unit 0 is never given
     out, so address 0 stays invalid.
   - Layout of a region: `[lo, lo + 1 MiB)` stack (stack pointer starts at `lo + 1 MiB`),
     then the program's data at `__memory_base = lo + 1 MiB`, then heap up to `hi`.
   - Each process gets its own `WebAssembly.Table` (`__table_base = 1`, index 0 left empty so
     that no function has address 0) and its own mutable `__stack_pointer` global.
   - After instantiation the host calls the export `__wasm_apply_data_relocs`.
   - Release: the region is zeroed and its units freed when BOTH hold: the process is reaped
     or replaced by exec, and its stack has ended. Same rule and same reasons as the pool
     prototype (`prototype_pool.md`, "When a memory may be reused").
   - `UCOS_SEG` unset: a position-independent program gets a memory of its own of the same
     size, laid out the same from address 0. This is the control arm "PIC, own memory".
   - A normally linked program runs as on main in every mode. A mixed image works.
   - Switches (Node environment only; nothing was added to the page): `UCOS_SEG`,
     `UCOS_SEG_REGION`, `UCOS_SEG_STACK`, `UCOS_SEG_HEAP`, `UCOS_SEG_MAX`,
     `UCOS_SEG_ZERO=fill|scan|none`, `UCOS_SEG_STATS=1`.
6. `bin/segtest.c` (new): the tests of part 5.

### The address question (decided here as a mechanical choice, reversible)

Pointers are NOT translated. A program's pointers are addresses in the shared memory, and it
passes them to the kernel as they are. So:
- ONE copy shim serves every process of the shared memory (three table slots for all of them,
  made once). No shim instance is made per process.
- The shim only knows the size of the whole memory, so the range check moved into the kernel:
  `copy_from_user` and `copy_to_user` refuse an address outside `[seg_lo, seg_hi)` before
  they call the shim. Shown working in part 5 (`segtest sys`: `EFAULT`).
- The other option, a per-process shim that adds a base (programs would then see addresses
  from 0), does not fit position-independent code: the code itself computes absolute
  addresses from `__memory_base`. It was not built.

## Stage 1: the link, and every obstacle met

Toolchain: clang and LLD 23.1.5. Build: `make B=build-seg SEG=1 SEG_SKIP=forktest WADS=...`.
122 of 123 programs are position-independent (Doom, `lx`, `cc`, `ld`, `wm`, `term` included),
plus the alias stubs. `forktest` is copied from the normal build.

| Obstacle | What happened | What was done |
|---|---|---|
| `--experimental-pic` | `wasm-ld --help` of LLD 23 says "Legacy enable Experimental PIC flag; ignored". The flag is accepted and does nothing; `-pie` alone decides. | kept in the command, harmless |
| `--fatal-warnings` | no warning from any of the 122 links | none needed |
| `lib/umem.s` (memcpy, memmove, memset) | no data or table reference in it; assembles and links as it is | built with `-fPIC`, unchanged |
| crt0 | plain C, no absolute address; unchanged | none |
| Stack pointer | the module imports `env.__stack_pointer` (mutable). `--export=__stack_pointer` fails: "symbol exported via --export not found". `-z stack-size` and `--stack-first` mean nothing: the linker lays out no stack. | the host makes the global and owns the stack's place and size |
| `__heap_base` | not defined in a `-pie` link: "undefined symbol: __heap_base" | `malloc` uses `&__data_end` (defined, relative to `__memory_base`) and the imported `__seg_end` |
| Reading a wasm global from C | not possible | `lib/seg.s`, one function |
| Weak reference to `__fork_main` in crt0 | an undefined weak symbol becomes two IMPORTS (`env.__fork_main` function, `GOT.func.__fork_main` global). `-Bstatic` changes nothing. The project's documented trick "weak references plus `-Wl,-u,name`" therefore changes shape under `-pie`. | the host gives a stub that traps and a global holding 0; `if (__fork_main)` is then false as intended |
| Data relocations | the module's start function does NOT apply them (it only sets internal globals). First run: 22 of 335 libc checks failed (`strftime`, `getopt`, `strsignal`, `basename`) and the shell lost its builtins. | host calls `__wasm_apply_data_relocs()` after instantiation; then 0 failed |
| Function pointers and the table | the module imports `env.__indirect_function_table` and `__table_base`; element segments sit at `__table_base` | one Table per process, `__table_base = 1` |
| `tools/wasmfork.c` (the fork stack transform) | stops: "unsupported constant expression 0x23" (the element segment offset is `global.get __table_base`). It also assumes it owns table 0 and rewrites it. | NOT ported. `forktest` stays a normal program |
| `memory.size` used as "end of my memory" | `migranges.c` (fixed here), and `clonetest`, `ktest`, `kfuzz`, `forktest`, `wm`, `doom`, `libpkg` read it; in the shared memory it is the size of everyone's memory | only `migranges.c` changed; the suites passed with the rest as they are |
| `memory.grow` in programs | `lx` calls it for guest memory (`bin/lx/host_ucos.c:104`). In the shared memory this grows everyone's memory and gives `lx` nothing it may use. | NOT handled. No Linux guest was run |
| The C compiler inside the OS | the image's `/usr/lib/libc.a` is now position-independent. `cc` in a 2 MiB region: "cc: error: out of memory". With 16 MiB regions: "ld: error: undefined symbol: __seg_end". The in-OS linker does not make such executables. | NOT handled. A mixed sysroot would be needed |

Sizes (bytes). "Relocations" is the count of stores in `__wasm_apply_data_relocs` (pointers in
static data, patched at every start). "Globals" is the count of internal address globals set
by the start function.

| Program | Normal | Position-independent | Change | Relocations | Globals |
|---|---|---|---|---|---|
| true | 2,749 | 3,481 | +26.6% | 5 | 3 |
| echo | 4,272 | 5,055 | +18.3% | 6 | 4 |
| cat | 15,687 | 17,333 | +10.5% | 7 | 5 |
| ls | 27,072 | 29,482 | +8.9% | 25 | 5 |
| sh | 140,131 | 155,332 | +10.8% | 174 | 40 |
| vi | 94,481 | 106,103 | +12.3% | 71 | 6 |
| cc | 219,814 | 246,122 | +12.0% | 541 | 29 |
| lx | 173,178 | 203,504 | +17.5% | 772 | 28 |
| doom | 487,630 | 558,438 | +14.5% | 1,322 | 370 |
| wm | 85,708 | 94,751 | +10.6% | 168 | 26 |
| term | 119,990 | 125,296 | +4.4% | 29 | 4 |
| ubench | 21,795 | 24,028 | +10.2% | 46 | 4 |
| all 122 programs in `/bin` (without forktest) | 5,570,668 | 6,099,280 | +9.5% | | |
| `initrd.tar` | 12,912,640 | 13,455,360 | +4.2% | | |

For `sh` the growth is in the code section (129,657 to 143,074 bytes: every address of a
static object is now `global.get __memory_base; i32.const; i32.add`), the import section
(29 to 200) and the global section (9 to 278). The normal `sh` of this tree is byte-identical
to the pool prototype's `build-pool-base/bin/sh` (`cmp`).

Data sizes that do not fit one 2 MiB region with a 1 MiB stack (from `dylink.0`): `ubench`
14.1 MB, `progbench` 4.2 MB, `routertest` 3.2 MB, `ktest` 1.17 MB, `audiod` 1.11 MB,
`persisttest` 1.07 MB. The first run of `ktest` ended with "the program does not fit in a
region". So the allocator was changed to give a program as many adjacent 2 MiB units as hold
its stack, its data and at least 512 KiB of heap (`ktest` 2 units, `ubench` 8).

## Stage 2 and 3: does the system run

`UCOS_SEG=1 node tools/run.mjs --build=build-seg --init=/bin/sh --input='echo hello; ls /bin;
echo abc | cat; /bin/true; echo rc=$?; x=$(echo sub); echo $x\nexit\n'` printed the expected
lines in both modes on the first five programs, then on the full image.

The nine suites of `tools/test.sh`, each configuration run twice (01:58 to 02:03 and 02:18 to
02:20, load 2.9 to 4.9), same results both times. Same kernel and same host file in all four.

| Suite | Normal build | PIC build, own memory (2 MiB) | PIC, shared, 2 MiB units, 256 MiB max | PIC, shared, 4 MiB units, 1 GiB max |
|---|---|---|---|---|
| kernel (344) | 0 failed | 0 failed | **1 failed** | 0 failed |
| kernel, admin (62) | 0 failed | 0 failed | 0 failed | 0 failed |
| C library (335) | 0 failed | 0 failed | 0 failed | 0 failed |
| uconf (66) | 0 failed | 0 failed | 0 failed | 0 failed |
| shell (250) | 250 passed | **stops** | **stops** | 250 passed |
| sound (37) | 0 failed | 0 failed | 0 failed | 0 failed |
| network (89) | 0 failed | 0 failed | 0 failed | 0 failed |
| router (24) | 0 failed | 0 failed | 0 failed | 0 failed |
| platform (27) | 0 failed | 0 failed | 0 failed | 0 failed |

The failures, stated plainly:
- kernel, 2 MiB units: "a full process table: pid 63 is used, the next spawn is EAGAIN". The
  host log says "pid 63 failed to load: no room left in the shared memory". The test fills the
  table with copies of `ktest`, 2 units each: 62 of them need 248 MiB of the 254 MiB there is,
  plus the parent. With `UCOS_SEG_MAX` at 512 MiB the suite passes (344, 0 failed, run once).
- shell, 2 MiB: the script stops after "5000 arguments to a builtin" with "sh: arithmetic
  syntax error:" and the shell exits. The next check is a 5,000-turn `for` loop. The heap of
  about 0.95 MiB is used up; `malloc` returns 0 and the shell reports it as a syntax error.
  It passes (250 of 250) with 3 MiB units, with 4 MiB units, and with 2 MiB units and a
  256 KiB stack (`UCOS_SEG_STACK=262144`). The same failure appears in "PIC, own memory",
  which proves it is the fixed heap and not the sharing.

Other runs in the shared memory:
- `clonetest basic`, `loop 100` (sum 100), `fill` (62 then EAGAIN, reaped 62), `pipe`: pass.
  Each cloned child got a memory of its own (see part 5): `loop 100` made 101 memories.
- `clonetest migrate 2 1`: prints nothing with 2 MiB units (the program needs more heap than
  the region has and exits quietly). With 8 MiB units: "migrated: state intact", and the
  process then lives in a memory of its own.
- `forktest` (not position-independent, in the mixed image): 17 checks, 0 failed, 188 own memories.
- Desktop, `UCOS_SEG=1 node tools/shot.mjs --build=build-seg --script=tools/tests/desktop.mjs`:
  - 2 MiB and 4 MiB units: the window manager starts, every `term` says "no window manager
    and no framebuffer". Not a desktop.
  - 8 MiB units: the first screenshot is written, then the run spins at 97% CPU until the
    100 s timeout (twice). Some program loops without a system call after a failed
    allocation. I did not find which one. The normal build finishes the script in 21 s.
  - 16 MiB units, 1 GiB max: six screenshots written, no error line. I looked at
    `04-htop.png`: desktop, terminal with its shell output, the key list and htop are drawn;
    the bar shows "mem 248M procs 14". The other five were not looked at.

So "fixed 2 MiB per process" runs the command-line system but not the test of a full process
table, not a long shell loop, and not the desktop. A terminal or the window manager needs
between 8 and 16 MiB as built today.

## Stage 4: measurements (Node 26.13.1)

### 2,000 starts

```
UCOS_SEG=N [UCOS_SEG_ZERO=scan] UCOS_SEG_STATS=1 node --trace-gc tools/run.mjs --build=BUILD \
  --init=/bin/sh --input='i=0; while [ $i -lt 2000 ]; do /bin/true; i=$((i+1)); done\nexit\n'   (or: sh -c :)
nice -n 19 node prototype_segments_gcbench.mjs 6 2000 prototype_segments_gc.json
```

Six rounds, the four arms alternating inside each round, 02:04:28 to 02:05:09, load 3.58 to
3.91. Wall time is the whole Node process. The same command with 0 starts: 144 to 150 ms
best in every arm, 0 major collections (3 rounds). "Memories" is counted in the host: every
`WebAssembly.Memory` it made for processes (the kernel's own is not counted).

`/bin/true`:

| Arm | Wall best / median (ms) | Mark-Compact per round | ms in them (median) | Scavenges | Memories made |
|---|---|---|---|---|---|
| normal link, own memory | 717 / 753 | 28, 28, 28, 27, 27, 27 | 52.2 | 2 | 2,001 |
| PIC, own memory (2 MiB each) | 852 / 906 | 39, 38, 38, 38, 34, 37 | 78.2 | 1 to 2 | 2,001 |
| PIC, shared memory, fill | 612 / 653.5 | 2, 2, 2, 2, 2, 2 | 5.1 | 7 to 8 | 1 |
| PIC, shared memory, page scan | 671 / 698.5 | 2, 2, 2, 2, 2, 2 | 4.8 | 7 to 8 | 1 |

`sh -c :`:

| Arm | Wall best / median (ms) | Mark-Compact per round | ms in them (median) | Scavenges | Memories made |
|---|---|---|---|---|---|
| normal link, own memory | 840 / 889 | 33, 30, 28, 30, 32, 31 | 73.2 | 2 | 2,001 |
| PIC, own memory (2 MiB each) | 1035 / 1042.5 | 50, 46, 45, 46, 44, 46 | 97.7 | 2 | 2,001 |
| PIC, shared memory, fill | 736 / 754 | 5, 5, 5, 5, 5, 5 | 11.1 | 6 to 7 | 1 |
| PIC, shared memory, page scan | 767 / 782.5 | 5, 5, 5, 5, 5, 5 | 10.6 | 6 | 1 |

What the figures say:
- One memory instead of 2,001. The shared memory ended at 6 MiB (three units: unit 0 unused,
  the shell, the child); at most 2 regions were live; 2,000 regions were released.
- Major collections: 27 or 28 down to 2 (`true`), 28 to 33 down to 5 (`sh`).
- Wall time per start, boot taken off the best runs: `true` 0.29 ms normal against 0.23 ms
  shared; `sh -c :` 0.35 against 0.29 ms. About 15% and 12% less on the best runs.
- Filling the whole 2 MiB region with zero on release is faster here than scanning it for
  touched 4 KiB pages. Only a few regions are reused, so the fill touches the same pages again.
- "PIC, own memory" is the slowest arm. It makes a 32-page memory where the normal link makes
  17 pages, a Table and a stack pointer global per process, and applies relocations. I did
  not split these costs.
- Against the pool prototype (`prototype_pool.md`): its best arm (malloc variant, pool on)
  measured 568 / 686 ms for `true` and 3 major collections, on another run at another load.
  The two prototypes were not run against each other in one alternating series.

### Speed of the code: `ubench`

`node tools/run.mjs --build=BUILD --init=/bin/ubench --args=--json`, through
`nice -n 19 node prototype_segments_ubench.mjs 5 prototype_segments_ubench.json`. Five rounds,
three arms alternating, 02:05:39 to 02:07:50. Load 2.9 to 5.4: it went above 5 during rounds
1 and 2 because of other sessions. Each figure is ubench's own best of 9 runs (process CPU
clock); the table gives the best and the median of the five rounds. Milliseconds.

| Kernel | normal best / median | PIC own best / median | PIC shared best / median | PIC shared against normal (best) | cold first run, medians (normal / own / shared) |
|---|---|---|---|---|---|
| sieve | 13.81 / 14.38 | 14.90 / 16.20 | 14.35 / 16.03 | +3.9% | 39.5 / 38.4 / 38.0 |
| sort | 116.83 / 117.75 | 116.64 / 117.10 | 117.28 / 120.06 | +0.4% | 132.2 / 132.5 / 143.2 |
| qsort | 225.60 / 229.54 | 234.03 / 235.69 | 233.69 / 239.21 | +3.6% | 334.0 / 321.3 / 363.8 |
| memcpy16 | 33.70 / 34.26 | 26.91 / 27.58 | 27.04 / 30.79 | -19.8% | 41.0 / 40.8 / 40.8 |
| memcpy4k | 4.13 / 4.21 | 4.14 / 4.22 | 4.12 / 4.31 | -0.1% | 4.4 / 4.7 / 4.6 |
| memcpy1m | 3.32 / 3.44 | 3.31 / 3.44 | 3.31 / 3.63 | -0.4% | 3.5 / 3.5 / 3.8 |
| memset16 | 24.77 / 25.18 | 28.35 / 28.55 | 28.43 / 28.66 | +14.8% | 41.3 / 47.0 / 46.4 |
| memset4k | 2.65 / 2.82 | 2.66 / 2.73 | 2.72 / 2.77 | +2.3% | 3.0 / 2.9 / 3.0 |
| mandel | 57.98 / 58.52 | 57.97 / 58.12 | 58.05 / 58.61 | +0.1% | 76.8 / 78.7 / 78.4 |
| fib | 6.31 / 6.36 | 6.27 / 6.39 | 6.27 / 6.73 | -0.7% | 7.1 / 7.1 / 9.2 |
| string | 81.41 / 83.41 | 81.64 / 81.82 | 81.42 / 83.31 | 0.0% | 104.4 / 110.3 / 140.2 |
| malloc | 242.80 / 245.13 | 245.26 / 246.82 | 246.22 / 250.31 | +1.4% | 251.5 / 254.9 / 281.2 |
| crc32 | 31.81 / 31.93 | 37.65 / 37.98 | 37.50 / 37.99 | +17.9% | 38.5 / 44.7 / 41.5 |

- Nine of thirteen kernels are within 4% either way.
- `crc32` is 18% slower and `memset16` 15% slower as position-independent code, the same in
  its own memory and in the shared one. So the cost is the code, not the sharing. `crc32`
  indexes a static table in its inner loop. I did not read the generated code to confirm why.
- `memcpy16` is 20% FASTER as position-independent code. I have no explanation. It repeats
  in all five rounds.
- Sharing the memory by itself (PIC own against PIC shared) shows no difference on best runs.

## Stage 5: risks

Commands: `UCOS_SEG=N node tools/run.mjs --build=BUILD --debug --init=/bin/sh --input='...'`,
2 MiB units, each run once unless said.

### One process writes into another (shown)

`segtest victim /tmp/v 400 & sleep 0.1; segtest poke $(cat /tmp/v); wait`

| Mode | Result |
|---|---|
| shared memory | "poke: I end at 0x800000; writing 64 bytes at 0x503a18" then "read back from 0x503a58: "SECRET-OF-THE-VICTIM-PROCESS"". The victim: "64 of 64 bytes before my secret changed". |
| PIC, own memory | the same address is the poker's own heap: reads "", the victim is intact |
| normal build | same as own memory |

Any process can read and write all of every other process in the same memory, and of the
free regions. No trap, no log line, nothing for the kernel to see. Users and file permissions
mean nothing between two processes of one memory: a process of `user` can read root's.

The kernel side holds: `segtest sys ADDR` with the neighbour's address gives
`write(...) = -1 (errno 14)` and `read(...) = -1 (errno 14)`, and the victim is intact. The
region check in the kernel works. It protects nothing by itself, since the program can do the
same with a plain load or store.

### Stale data (shown)

`segtest victim /tmp/v 0; segtest stale`: with `fill` and with `scan`, "0 of 65536 bytes at
the top of my region are not zero". With `UCOS_SEG_ZERO=none`: "65536 of 65536". As in the
pool prototype, the zeroing is required and is the only thing between two tenants in time.

### Stack overflow (shown)

`segtest stack KIB` recurses with 1 KiB frames and returns. The stack is 1 MiB.

| Case | Normal build, and PIC own memory | Shared memory |
|---|---|---|
| 900 KiB | returns | returns |
| 1,100 KiB, a victim in the region below | "trapped: memory access out of bounds", killed by signal 11, shell prints rc=139, victim intact | "came back from 1100 frames without a trap; lowest address written 0x5ecb00", rc=0. The victim: "1024 of 65536 pattern bytes at the top of my region changed" (all the bytes the frames wrote to). |
| 100,000 KiB, started from the shell | trap, rc=139, the shell goes on ("still here") | the stack ran down through the shell's own region to address 0 and trapped there. The shell printed "Segmentation fault", then nothing more: no "rc=", no "still here". In an earlier run of the same case the shell itself was "killed by signal 11" ("table index is out of bounds") and the overflowing process ended with "Maximum call stack size exceeded". |

So a stack overflow no longer stops at the stack's end. It silently corrupts the top of the
heap of the region below, then that region's data and stack, and so on down. One runaway
recursion took the shell (pid 1) with it. The stack sits at the low end of the region because
the brief said so; at the high end it would run into the process's own heap first, then its
own data. No layout gives a trap, because nothing inside one wasm memory can be made
unreadable. A check would have to be compiled in (the compiler has no such option for
wasm32 that I know of; not tested) or done by the kernel after the fact (a canary below the
stack, looked at on system calls: detects, does not prevent; not built).

### Heap (shown)

`segtest heap`: in a 2 MiB region "15 blocks of 64 KiB (960 KiB) then malloc failed, errno 12".
In the normal build the same program got 65,519 blocks (4 GiB of address space). A region
cannot grow in place. What that broke is listed in Stage 3: a long shell loop, `cc`,
`clonetest migrate`, the terminal and the window manager, and one program that spins for ever
after the failure.

`segtest grow`: in the shared memory "memory.grow(16) = 96; memory was 96 pages, is 112 pages".
Any program can grow the shared memory up to its maximum. The host's allocator copes (it
compares against the real size), but a program can commit address space for everybody, and
the pages it gained lie outside every region.

### fork (pclone), exec, pmigrate

- **exec** works as it is: the new program gets a new region; the old one is freed when the
  old instance's stack ends. Two regions are held for a moment. All suites exercise it.
- **pclone**. A copy of a position-independent process is full of absolute addresses of the
  parent's region: relocated pointers in static data, every heap pointer, every stack slot.
  They cannot be found and rewritten. So the child must sit at the SAME addresses, and that
  cannot be in the same memory. What the prototype does: the child gets a memory of its own,
  as large as the parent's region end, with the region copied to the same place. It works
  (`clonetest` basic, loop 100, fill, pipe) and it gives back everything the shared memory
  was for: one memory per forked child (101 memories for `loop 100`), and a child placed at
  address 200 MiB reserves 200 MiB of address space for itself. A child that then calls exec
  goes back into the shared memory. Other ways, not built: several shared memories, the child
  taking the same unit in another memory if it is free there; or fork only for programs that
  are not position-independent.
- **fork()** proper needs `tools/wasmfork.c`, which does not accept a position-independent
  module (Stage 1). Not ported, so `fork()` in a position-independent program was never run.
  `init` and `make` only use `fork_call`.
- **pmigrate** exists to give memory back by moving to a fresh memory at the same addresses.
  In a shared memory that has no meaning: the region is fixed and already as small as it
  gets. The prototype moves the process into a memory of its own (state intact with 8 MiB
  units), which is the opposite of the aim. In this model the call would become "give back
  the unused units at the end of my region", which nothing here does.

### The 4 GiB limit and fragmentation (arithmetic, not measured)

- One 32-bit memory holds 65,536 pages. 2 MiB units: 2,048, less unit 0, less the last one
  as built (the kernel keeps `seg_hi` in 32 bits, and 4 GiB does not fit): 2,046 regions.
  With the 16 MiB units the desktop needed: 255. The kernel's process table has 64 entries
  today, so the count is not the limit; the sizes are.
- At the 256 MiB maximum used here: 127 units of 2 MiB (the full-table test did not fit), or
  15 regions of 16 MiB.
- Whether Chromium grants one memory a 1 GiB or 4 GiB maximum next to the kernel's memory was
  not tested. Node made a 1 GiB maximum without complaint; 16 MiB units were run inside it.
- Fragmentation: with one unit size there is none. With runs of units (as built, first fit)
  a large program can fail to start while enough units are free but not adjacent. A region
  cannot be moved to make room (next point). No such failure was produced on purpose.
- The memory never shrinks. Its high-water mark stays. Freed regions are reusable at once,
  which is the point, but pages once touched stay committed unless the engine or the OS
  drops zero pages by itself (not measured: no RSS figures were taken).

### Could regions differ per program, and grow?

- Differ: yes, and the prototype already does it for static data (units from the `dylink.0`
  size). What no section of the module says is how much HEAP a program will want. `sh` needs
  more than 1 MiB for one test, `term` more than 8 MiB, `doom` and `lx` more. That figure
  would have to be declared per program (a build file like `USE_GFX`, or a custom section)
  or guessed. This is a design choice for the owners.
- Grow in place: only if the units right above are free. Possible by luck, not by design.
- Grow by moving to a bigger region: the process holds absolute addresses everywhere (the
  same reason as for fork), so its bytes cannot simply be copied to another base. It works
  only if nothing in the process holds an absolute pointer, which is false for any C program
  after its first `malloc` or its first pointer in static data. A compiler mode where every
  pointer is an offset from a base register would allow it; clang has none for wasm32, and
  every load and store would pay an add.
- A heap made of several separate pieces (malloc asking the kernel for another region
  somewhere else in the memory) needs no move and fits the existing free list, which already
  tolerates gaps. Not built. It turns the kernel into a page allocator with a system call.

### Several memories as protection domains (not built)

The host code is already per memory: one shim and one allocator for `seg.mem`. Nothing in the
kernel assumes a single shared memory, only a region per process. So one memory per user, or
per trust level, is a small step in code: pick the memory by the process's uid at `spawn` and
`exec`. What it would mean:
- Processes of one domain can still read and destroy each other, including a stack overflow.
  Today every process is protected from every other.
- A set-user-ID program (`su`, `sudo`) must start in the target domain's memory, and a
  process that changes uid must already be in a memory that fits its new identity, or be
  moved, which is the fork problem again.
- Each domain is one live memory: a handful against the 114 measured in Chromium.
- A browser tab running untrusted code beside the user's shell would want its own memory
  per untrusted program, which is today's model.
None of this was run.

## The diff and how to reverse it

```
 Makefile             |  31 +++
 boot/host.mjs        | 213 +++++++++++++++---
 kernel/kernel.h      |   4 +
 kernel/proc.c        |  14 +-
 kernel/procfs.c      |   2 +-
 kernel/syscall.c     |   4 +-
 kernel/vfs.c         |   2 +-
 libc/src/malloc.c    |  21 ++
 libc/src/migranges.c |   5 +
 9 files changed, 274 insertions(+), 22 deletions(-)
 plus the new files bin/segtest.c and lib/seg.s
```

Full diff, new files included: `prototype_segments.diff` beside this file. Drivers and raw
data beside it too: `prototype_segments_gcbench.mjs`, `prototype_segments_gc.json`,
`prototype_segments_ubench.mjs`, `prototype_segments_ubench.json`.

To reverse: everything is in `$UC_ROOT/.worktrees/mem-seg` and its two build
directories (`build-seg`, `build-seg-base`). No other tree was touched. I deleted nothing;
removing the worktree is left to whoever owns the cleanup. Without touching files:
`make SEG=0` builds main's programs and `UCOS_SEG` unset keeps every process in its own memory.

Exact build commands:
```
cd $UC_ROOT && git worktree add --detach .worktrees/mem-seg origin/main
nice -n 19 make B=build-seg-base WADS=$UC_ROOT/bin/doom/wads
nice -n 19 make B=build-seg SEG=1 SEG_SKIP=forktest WADS=$UC_ROOT/bin/doom/wads
```
Full builds took 1 min 40 s and 1 min 15 s.

## Caveats

- One laptop, 8 threads, in use by other sessions. Load 2.9 to 5.4 during timed runs (above
  5 for part of the `ubench` series). Everything under `nice -n 19`, one job at a time.
  Absolute times are pessimistic; comparisons come from alternating runs.
- Node 26.13.1 only. clang and LLD 23.1.5. No browser at all: not Chromium, not Firefox. The
  114-memory limit that motivates this was not re-tested here; under Node it does not exist.
- The start workloads run one short process at a time: at most 2 regions were ever live.
- The kernel and the host file are the prototype's in every arm, the "normal" one too. Main's
  own kernel and host were not timed in the same series.
- Medians of an even number of runs are the mean of the two middle values.
- The risk demonstrations were run once each (the 100,000 KiB overflow three times, with the
  two different endings described).

## Not done

- No browser run. No switch for the page (`?seg=` or similar) was written.
- `tools/wasmfork.c` not ported: no `fork()` in a position-independent program.
- `lx` guests, Doom, `cc`/`ld` output and the component suites (terminal, window manager,
  editor, htop, fetch, Doom, cc, package manager, persistence) were not run in shared mode.
  `cc` was shown NOT to work there.
- The program that spins with 8 MiB units on the desktop was not identified.
- No memory figures of the Node process (RSS), with or without sharing.
- No sysbench spawn rows. No split of the start cost (Table, global, relocations, zeroing).
- No stack guard or canary, no heap made of several regions, no per-program heap size, no
  second shared memory, no protection domains: described, not built.
- The worker prototype was not looked at.
- `docs/` in the worktree was not updated: the prototype is not meant to be merged.
- The explanation of the `crc32`, `memset16` and `memcpy16` differences was not looked for.

## Open choices for the owners (no recommendation)

- Whether losing isolation between processes of one memory is acceptable at all, and for
  which processes (all, one user's, only short tools).
- If so, how a region's size is known: fixed, declared per program, or a heap that can take
  more regions through the kernel.
- What fork should do for such programs: own memory per child (as here), several shared
  memories, or no fork for them.
- Whether a stack overflow that corrupts a neighbour without a trap can be lived with, or
  needs a compiled-in or kernel-side check first.
- Whether this replaces, complements or loses to recycling whole memories
  (`prototype_pool.md`), which keeps isolation and measured 3 major collections against 2 here.
