# Prototype: large file contents in separate WebAssembly memories (ARENA)

Measurement only. Not for main: nothing was committed, pushed or proposed, and no other
session was messaged. Written 2026-12-01 03:50 WET. Tree:
`$UC_ROOT/.worktrees/mem-arena`, detached at `b46a945` (origin/main). Diff:
`prototype_arena.diff` (10 files changed, 193 lines added, 21 removed, plus four new files:
`kernel/arena.c` 280 lines, `bin/arenabench.c`, and `bin/exttest.c` and `bin/extbench.c`
taken from the mem-ext tree, the first one extended).

Everything ran under Node v26.13.1 on a laptop that other sessions were also using (1-minute
load 1.8 to 4.5 during the runs). Nothing ran in a browser. Sizes are exact and repeat; times
are best and median over alternating rounds and should be read as ratios, not absolutes.

Short version of the result: it works. The kernel's memory stays at 15.1 MiB through every
stage. A 64-byte read of a large file costs 48 ns against 36 ns on main and 194 ns in the
mem-ext prototype. A dropped arena is really given back to the operating system once the
engine collects (RSS 113.7 to 92.0 MiB), which mem-ext did not achieve with Node's default
allocator. The costs are in section 6: a new arena pays for fresh pages (a new 20 MiB file is
written at 2.0 GB/s against 5.3 on main), release waits for a collection, and a half-empty
arena is not released at all.

Later the same night the new-file row was taken apart: see "Follow-up: the new-file row" at
the end. Its cause was the 1 MiB grow step, not the design, and sections 3 and 5 below were
measured before that change.

## 1. What was built

A regular file whose size passes a threshold moves its contents out of kernel memory into
chunks of an arena. An arena is a `WebAssembly.Memory` made by the host when the kernel asks.

- Switch: kernel boot parameter `ucos.arena=MIN,CHUNK,CAP,MAX,FLAGS,KEEP,CMIN`. Absent or MIN 0:
  off, and the kernel behaves as before apart from one test per read and write. The Node tools
  build it from the environment:

  | Variable | Meaning | Default |
  |---|---|---|
  | `UCOS_ARENA` | 1: on, threshold 256 KiB. Larger: the threshold in KiB | off |
  | `UCOS_ARENA_CHUNK` | chunk size in KiB, a power of two | 256 |
  | `UCOS_ARENA_CAP` | most one arena can hold, KiB | 65536 (64 MiB) |
  | `UCOS_ARENA_MAX` | most arenas alive at once, 1 to 8 | 8 |
  | `UCOS_ARENA_DIRECT` | 0: copies to and from a process go through a kernel buffer (two copies) | 1 (one copy) |
  | `UCOS_ARENA_COMPACT` | 0: no compaction | 1 |
  | `UCOS_ARENA_KEEP` | empty arenas that are kept instead of dropped | 0 |
  | `UCOS_ARENA_CMIN` | KiB an arena must waste before it is compacted | 4096 |
  | `UCOS_ARENA_GROW` | KiB an arena's memory grows at a time, 0: doubling (follow-up) | 2048 (was 1024 for sections 2 to 5) |
  | `UCOS_ARENA_ZERO` | `range`: zero only the ranges that need it (follow-up) | whole reused chunk |
  | `UCOS_ARENA_SPARE_MS` | ms one empty arena is kept before it is dropped (follow-up) | 0 |

  `boot({ arena: { kb, chunkKb, capKb, max, direct, compact, keep, cminKb } })` does the same
  for a caller. One build serves every side.
- Host (`boot/host.mjs`, about 75 lines): three imports, none of them in the data path.
  `arena_new(idx, max_pages)` makes a memory of 0 pages with that maximum, instantiates the
  arena shim on it and puts its four functions in the kernel's table. `arena_drop(idx)` clears
  those table entries, the entries of every direct shim made for that arena, and its own
  reference. `arena_pair(idx, pid)` makes a direct shim for one process and one arena. When a
  process instance ends (reap, exec, migrate) its direct shims are cleared too.
- Arena shim (`AMOD` in `boot/host.mjs`, 122 bytes of hand-written wasm): imports the kernel's
  memory and the arena's, exports `r(kdst, asrc, len)`, `w(adst, ksrc, len)`, `z(adst, len)`
  (zero a range) and `g(pages)` (`memory.grow` on the arena). The kernel grows an arena
  itself, 1 MiB at a time, through `g`. No JavaScript runs for a read, a write, a truncate or
  a grow.
- Direct copies: the existing per-process `SHIM` module, unchanged, instantiated a second time
  with the arena in the place of the kernel's memory. Its range check on the process side
  gives EFAULT as before. One instance per (process, arena) pair, made on the first touch
  (measured: 27 us) and kept in a kernel table `pair[pid][arena]`.
- Kernel (`kernel/arena.c`): the chunk allocator. Per arena: a stack of freed chunks, a
  high-water mark, a count of used chunks, and per chunk the owning inode and position (needed
  to move a chunk). A file kept this way has `inode->owned == 2`; `inode->data` is then a
  table of chunk references (one u32 per chunk, 0 for a hole, with the count of held chunks in
  front) and `inode->cap` its length. A reference is (arena, chunk). A 1 GiB file with 256 KiB
  chunks has a 16 KiB table. Allocation takes the lowest-numbered live arena with room and
  makes a new arena only when none has room.
- Invariant, as in mem-ext: in every chunk, bytes past the file's size are zero. A chunk taken
  from the free stack is zeroed first unless the write covers it whole. Truncate zeroes the
  tail of the last chunk.
- Sparse files as in mem-ext: a chunk exists only once written; `st_blocks` reports the chunks
  held; a truncate up costs nothing.
- Release: when chunks were freed (unlink of the last name with no descriptor open, truncate),
  the kernel looks at the arenas they came from. One with no used chunk is dropped. One with
  used chunks on a quarter or less of its high-water mark, and at least `CMIN` wasted, is
  compacted: each of its chunks is copied (through a 64 KiB kernel buffer) into another arena,
  a new one if needed, the owner's table is updated, and the arena is dropped.
- The other paths are those of mem-ext, with the host calls replaced: `reg_read`, `reg_write`,
  `reg_truncate`, `inode_free`, the store's drain (each dirty 64 KiB block is read back into a
  kernel scratch block), files loaded from the store, remote and imported files (they arrive
  in a kernel block and move out when complete).
- Programs: `spawn` and `execve` of an arena file copy it into a temporary kernel block for
  the call (the host takes its copy for the compiler before the call returns), then free it.
- `/proc/meminfo` gains lines when the mode is on: `KernelMemory`, `ArenaFiles`, `ArenaMemory`,
  `Arenas`, `ArenaMade`, `ArenaDropped`, `ArenaMoved`, `ArenaCompact`.

Two copies or one. Both were built and measured (section 5). "Two copies" needs nothing per
process: the kernel reads the arena into a 64 KiB buffer and uses the normal process shim.
"Direct" needs one more shim instance per process and arena, made lazily and cleared when
either side goes. The direct side is the default here because it measured faster on every
row; `UCOS_ARENA_DIRECT=0` gives the other.

Assumptions made, all reversible by a parameter or one line: threshold 256 KiB; 256 KiB
chunks; 64 MiB per arena; at most 8 arenas (512 MiB of large files in all); compaction at one
quarter used and 4 MiB wasted; no empty arena kept; a file returns inside only at size 0;
when no arena has room a file that is still inside stays inside (grows in kernel memory as on
main) and a file already outside gets ENOSPC.

## 2. Suites, mode off and on

Commands, each behind the load guard (`sh .worktrees/integ-in/waitload.sh 500 30 2500`, and
no `bench.lock`), with `nice -n 19`, one at a time:
`[VARS] make B=build-arena WADS=$UC_ROOT/bin/doom/wads test`, then
`node tools/run.mjs --build=build-arena --init=/bin/exttest` and
`node tools/tests/{persist,persist-crash,integ-store,store-full,vfs-tar}.mjs --build=build-arena`.
Log: `prototype_arena_tests.log`. Start loads 2.6 to 4.5.

Settings: "on" is `UCOS_ARENA=1`. "two copies" adds `UCOS_ARENA_DIRECT=0`. "stress" is
`UCOS_ARENA=2 UCOS_ARENA_CHUNK=4 UCOS_ARENA_CAP=4096 UCOS_ARENA_CMIN=64`: nearly every file
over 2 KiB is an arena file, in 4 KiB chunks, in arenas of 4 MiB, so the ordinary suites cross
chunk and arena edges all the time.

| Suite | off | on, direct | on, two copies | stress, direct | stress, two copies |
|---|---|---|---|---|---|
| kernel (ktest) | 344, 0 failed | 344, 0 | 344, 0 | 344, 0 | 344, 0 |
| kernel, `users --admin` | 62, 0 | 62, 0 | 62, 0 | 62, 0 | 62, 0 |
| C library | 335, 0 | 335, 0 | 335, 0 | 335, 0 | 335, 0 |
| uconf | 66, 0 | 66, 0 | 66, 0 | 66, 0 | 66, 0 |
| shell and tools | 250 of 250 | 250 | 250 | 250 | 250 |
| sound | 37, 0 | 37, 0 | 37, 0 | 37, 0 | 37, 0 |
| network | 89, 0 | 89, 0 | 89, 0 | 89, 0 | 89, 0 |
| router | 24, 0 | 24, 0 | 24, 0 | 24, 0 | 24, 0 |
| platform (offline) | 27, 0 | 27, 0 | 27, 0 | 27, 0 | 27, 0 |
| exttest | 44, 0 | 48, 0 | 48, 0 | 47, 0 | 47, 0 |
| persist | 11, 0 | 11, 0 | 11, 0 | 11, 3 failed, see below | 11, 3 failed, see below |
| persist-crash | 10, 0 | 10, 0 | 10, 0 | 10, 0 | 10, 0 |
| integ-store | 7, 0 | 7, 0 | 7, 0 | 7, 0 | 7, 0 |
| store-full | 6, 0 | 6, 0 | 6, 0 | 6, 0 | 6, 0 |
| vfs-tar | 11, 0 | 11, 0 | 11, 0 | 11, 0 | 11, 0 |

The persist failures in the stress columns are the cap of that setting, not a fault of the
code: persist writes a 50 MiB file, and 8 arenas of 4 MiB hold 32 MiB, so the fill gets
ENOSPC. Rerun of persist alone with `UCOS_ARENA_CAP=32768` and the rest of the stress setting
unchanged (the 50 MiB file then spans two arenas): 11 checks, 0 failed, direct and two copies.

`exttest` is the mem-ext program (growth in odd pieces, pread and pwrite across chunk edges,
EFAULT both ways, truncate down and up, holes, O_APPEND, hard link, open after unlink,
truncate to 0, 1 GiB sparse file, a copied `/bin/sh` and `/bin/apt` run by spawn and exec)
with these additions:

- a 20 MiB file, then a 1 MiB file, then `rm` of the first: the small file must be intact and
  writable afterwards. Mode on, default setting, this is a compaction: the log shows
  `arena memory 21696 -> 1216 kB, compactions 1, moved 1024 kB`. In the stress setting the
  20 MiB file spans 6 arenas of 4 MiB and 5 of them are dropped (`arenas 6 -> 1`).
- mode on: nothing is held once every large file is gone (`ArenaFiles 0 kB, ArenaMemory 0 kB,
  Arenas 0`).
- `exttest cap`, run with `UCOS_ARENA=1 UCOS_ARENA_CAP=4096 UCOS_ARENA_MAX=3` (12 MiB in all):
  7 checks, 0 failed. A file is written until the write fails: 12288 KiB went in, the next
  write returned ENOSPC, the size is what was written, every byte reads back, a second
  failing write changes nothing, a new 1 MiB file can still be written (it stays in kernel
  memory: `KernelMemory` 15424 to 16512 kB), and after `rm` of the first the arenas are empty
  and a large file fits again.

One more check by hand, mode on and off: a 2,688,895 byte file written under `/root` with
`--store`, `sync`, a second boot (same SHA-256; `ArenaFiles: 2816 kB` after the read, so the
loaded file moved out), one line appended, `sync`, a third boot: same SHA-256 as the same
bytes made on Linux, both modes.

## 3. Memory

Command: `[UCOS_ARENA=1] UCOS_MEMTRACK=1 node --expose-gc prototype_arena_mem.mjs --big`.
A shell on the console, one command per stage. "Kernel" is `memory.buffer.byteLength` of the
kernel. "Arenas" is the sum over the live arena memories. "Memories" counts the WebAssembly
memories not yet finalized: the kernel, every process memory ever attached, every arena
(a `FinalizationRegistry` in the host, on only with `UCOS_MEMTRACK`). RSS is Node's. The file
is `seq 1 3000000` (20.9 MB). The mem-ext column is the same script on that tree
(`UCOS_EXT=1 ... --tree=$UC_ROOT/.worktrees/mem-ext --build=build-ext2`), run in the
same minute; it matches the figures in `prototype_extfiles.md`. The arena side was run twice:
the second run differed by at most 0.6 MiB of RSS. Raw: `prototype_arena_mem.jsonl` (lines: off,
arena, mem-ext, arena again, arena with one empty arena kept).

All sizes in MiB. "a / b" is before / after the forced collection.

| Stage | off: kernel | off: RSS | arena: kernel | arena: arenas | arena: live arenas | arena: memories | arena: RSS | mem-ext: kernel | mem-ext: RSS | mem-ext: ArrayBuffers |
|---|---|---|---|---|---|---|---|---|---|---|
| booted | 15.1 | 87.8 / 75.1 | 15.1 | 0 | 0 | 2 / 2 | 87.0 / 74.5 | 15.0 | 87.2 / 74.7 | 12.8 / 0.1 |
| 20.9 MB file written | 79.4 | 145.7 / 146.0 | 15.1 | 22.2 | 1 | 4 / 4 | 113.5 / 113.5 | 15.0 | 113.7 / 113.7 | 22.1 / 22.1 |
| file read once (`cat`) | 79.4 | 146.1 / 146.1 | 15.1 | 22.2 | 1 | 5 / 4 | 113.6 / 113.6 | 15.0 | 113.8 / 113.8 | 22.2 / 22.1 |
| `rm` | 79.4 | 146.1 / 146.1 | 15.1 | 0 | 0 | 5 / 3 | 113.6 / 91.8 | 15.0 | 113.9 / 113.9 | 22.2 / 0.1 |
| second 20.9 MB file | 79.4 | 146.1 / 146.1 | 15.1 | 22.2 | 1 | 5 / 4 | 113.8 / 113.8 | 15.0 | 114.2 / 114.2 | 22.1 / 22.1 |
| second file cut to 0 (`: > file`) | 79.4 | 146.1 / 146.1 | 15.1 | 0 | 0 | 4 / 3 | 113.8 / 92.0 | 15.0 | 114.2 / 114.2 | 22.1 / 0.1 |
| two 20.9 MB files at once | 159.6 | 207.6 / 207.6 | 15.1 | 44.2 | 1 | 6 / 4 | 137.2 / 137.2 | 15.0 | 138.0 / 138.0 | 44.1 / 44.1 |
| first of the two removed | 159.6 | 207.6 / 207.6 | 15.1 | 44.2 | 1 | 5 / 4 | 137.2 / 137.2 | 15.0 | 138.0 / 138.0 | 44.1 / 22.1 |
| second of the two removed | 159.6 | 207.6 / 207.6 | 15.1 | 0 | 0 | 5 / 3 | 137.2 / 93.6 | 15.0 | 138.0 / 138.0 | 22.1 / 0.1 |
| new file, ftruncate to 1 GiB | 1183.7 | 1173.8 / 1173.8 | 15.1 | 0 | 0 | 4 / 3 | 93.6 / 93.6 | 15.0 | 138.2 / 138.2 | 0.2 / 0.1 |
| ftruncate back to 0 | 1183.7 | 1173.8 / 1173.8 | 15.1 | 0 | 0 | 4 / 3 | 93.6 / 93.6 | 15.0 | 138.2 / 138.2 | 0.1 / 0.1 |
| `rm` of it | 1183.7 | 1173.8 / 1173.8 | 15.1 | 0 | 0 | 4 / 3 | 93.6 / 93.6 | 15.0 | 138.2 / 138.2 | 0.1 / 0.1 |

(The kernel is 15.1 MiB at boot here and 21.6 MiB in the Chromium baseline: the Node tools
boot a shell on a 640x400 screen, not the desktop. The memories column at rest is 3: the
kernel, the shell, and one dead process memory the collection had not reached.)

Readings.

- The kernel's memory does not move with the mode on: 15.1 MiB through every stage. Off, it
  goes to 79.4 MiB for one file, 159.6 for two, 1183.7 for a 1 GiB truncate, and stays.
- An arena holds what the file holds plus slack: 22.2 MiB for 20.9 MB (growth is by 1 MiB).
- After `rm` the arena is gone from the kernel's and the host's books at once (arenas 0), and
  after the collection the memory count falls by one and RSS falls by 21.8 MiB (113.6 to
  91.8). With mem-ext under the same default allocator RSS did not fall (113.9 to 113.9; its
  notes needed `MALLOC_MMAP_THRESHOLD_` to see a fall). A wasm memory is its own mapping, so
  the pages go back when the engine frees it, whatever the allocator.
- Without the forced collection nothing is given back at the `rm` itself: RSS is still 113.6.
  How long that lasts is in the next table.
- "First of the two removed": the arena stays at 44.2 MiB although half of it is free. The
  two files were written one after the other into the same arena; the first one's 85 chunks
  are on the free list, the second one's 85 are above them, and an arena cannot shrink.
  Compaction does not start because the arena is half used, not a quarter. Those 22 MiB are
  reused by the next large file but are not released until the second file goes too.
- The 1 GiB truncate costs nothing in either prototype.
- With `UCOS_ARENA_KEEP=1` (last raw line) the arena is never dropped: 22.2 MiB stay after the
  first `rm`, 44.2 MiB after the two files, RSS 137.9 at the end. That setting buys speed
  (section 5) with exactly the memory this prototype exists to give back.

Release without a forced collection. Command: `UCOS_ARENA=1 UCOS_MEMTRACK=1 node
prototype_arena_gcwait.mjs` (no `--expose-gc`). Output: `prototype_arena_gcwait.txt`.

| Time | Event | RSS (MiB) | Memories made / finalized |
|---|---|---|---|
| 0.3 s | 20.9 MB file written | 112.2 | 3 / 0 |
| 0.3 s | `rm` (arena dropped) | 112.2 | 4 / 0 |
| 15.4 s | after 15 s with nothing running | 112.2 | 4 / 0 |
| 15.7 s | after 50 runs of `ls` | 93.1 | 54 / 40 |
| 17.2 s | second file written, then `rm` | 118.2 | 307 / 303 |
| 17.8 s | after 100 more runs of `ls` | 97.5 | 407 / 363 |

So in Node an idle system keeps a dropped arena for at least 15 seconds, and ordinary activity
(here, starting programs) brings the collection that frees it. One run; the moment of a
collection is the engine's choice.

## 4. Count of memories

- At most `UCOS_ARENA_MAX` arenas are alive in the kernel's books (default 8). In the runs
  above the default setting never had more than one.
- A direct shim is an instance, not a memory. It holds a reference to the arena and to the
  process memory, which is why the host clears them on both sides.
- A dropped arena still counts as a memory for the engine until it is collected. The 1 MiB
  create and delete cycle of `arenabench` makes and drops an arena per cycle; a separate loop
  that made 20,000 memories of this shape in Node without a turn of the event loop and
  without a forced collection did not fail (446 ms, 22 us each), so V8 collects under that
  pressure by itself here. Whether Chromium does the same near its limit of about 114 live
  memories per page was not measured. If `arena_new` fails, the kernel treats it as "no room":
  a file still inside stays inside, a file already outside gets ENOSPC.

## 5. Speed

`bin/extbench.c` (the same file as in the mem-ext tree, compared with `cmp`) on a 20 MiB file
in `/tmp`: each row is the best of 5 batches inside one run (8 for the 64-byte rows, 200,000
calls per batch); then 7 rounds, the five variants alternating, best run / median run. Wall
clock. Load 1.77 to 1.86. Command: `node prototype_arena_speed.mjs --rounds=7
--variants=off,arena,arena2,keep,ext`. Raw: `prototype_arena_speed.json`. "off" and the arena
columns are `build-arena`; "mem-ext" is that tree's `build-ext2` with `UCOS_EXT=1`.

| Row | off | arena, direct | arena, two copies | arena, direct, keep 1 | mem-ext |
|---|---|---|---|---|---|
| read 64 B, sequential (ns) | 35.7 / 36.4 | 47.3 / 48.1 | 56.9 / 58.3 | 48.2 / 49.1 | 180.6 / 193.9 |
| pread 64 B, random offset (ns) | 120.1 / 123.6 | 132.8 / 133.8 | 149.2 / 152.5 | 133.6 / 136.4 | 286.8 / 293.2 |
| pwrite 64 B, random offset (ns) | 130.1 / 138.7 | 153.9 / 163.3 | 166.1 / 173.0 | 149.5 / 159.2 | 267.3 / 286.8 |
| read, 4 KiB (MB/s) | 10720 / 10590 | 12540 / 12380 | 10790 / 10390 | 11910 / 11650 | 9364 / 8190 |
| rewrite in place, 4 KiB (MB/s) | 9622 / 9480 | 9318 / 9138 | 8380 / 8274 | 9042 / 8934 | 7883 / 7847 |
| read, 64 KiB (MB/s) | 17480 / 16670 | 14920 / 14770 | 10800 / 10570 | 14420 / 14090 | 14440 / 13950 |
| rewrite in place, 64 KiB (MB/s) | 15010 / 14790 | 14570 / 14160 | 10950 / 10880 | 14670 / 14120 | 14010 / 13480 |
| new 20 MiB file, 4 KiB writes (MB/s) | 4342 / 4167 | 2073 / 2059 | 1990 / 1968 | 9257 / 8606 | 6820 / 6553 |
| new 20 MiB file, 64 KiB writes (MB/s) | 5359 / 5252 | 2018 / 1965 | 1943 / 1907 | 12500 / 12290 | 11050 / 2376 |
| `cat file > /dev/null` (ms, with starting sh and cat) | 1.70 / 1.81 | 1.92 / 2.03 | 2.28 / 2.37 | 1.89 / 1.96 | 1.87 / 1.95 |

Medians of the arena, direct column against off: 64-byte sequential read +12 ns (+32%), pread
+10 ns (+8%), pwrite +25 ns (+18%); 4 KiB read 17% faster, 4 KiB rewrite 4% slower; 64 KiB
read 11% slower, rewrite 4% slower; new file 2.0 to 2.7 times slower; `cat` 12% slower.

Readings.

- The per-call cost of an arena file is 10 to 25 ns over an inside file, against 150 to 160 ns
  for mem-ext. That was the point of the experiment: with the copy in wasm, the small-call
  penalty of mem-ext (5.3 times on a 64-byte sequential read) becomes 1.3 times.
- Direct against two copies: direct is better on every row, by 10 to 20 ns on small calls and
  by 25 to 30% on 64 KiB calls (the second copy is a real copy of the data). Its price is one
  shim instance per process and arena, 27 us on the first touch.
- New files are the weak row. Each batch of the bench unlinks the file and writes it again, so
  with the default setting each batch drops the arena and writes into a new one, whose pages
  are all fresh: the operating system zeroes and maps each one on first touch. A separate
  timing of the pieces, per cycle of a 1 MiB file: new memory 17 us, arena shim 16 us, pair
  shim 27 us, grow 5 us, first copy of 1 MiB into the fresh memory 506 us. So about 0.5 ms
  per MiB is the fresh pages and about 65 us is the machinery. With one empty arena kept
  (`keep 1`) the pages are warm and the same rows are 2 to 2.3 times faster than main (no
  doubling copies in the kernel heap). This also fits the two "new file" rows that the
  mem-ext notes left unexplained: there the chunks are warm or fresh depending on whether a
  collection ran, and its 64 KiB row here is 11050 best against 2376 median.
- 4 KiB reads are faster from an arena than from the kernel heap in all three arena columns.
  I did not find out why (chunk offsets are multiples of 256 KiB, kernel blocks are not
  aligned; not tested).

Arena-only timings. `bin/arenabench.c`, 7 alternating rounds, best / median, load 3.3 to 3.4.
Command: `node prototype_arena_speed.mjs --prog=/bin/arenabench
--variants=off,arena,nocompact,keep`. Raw: `prototype_arena_abench.json`.

| Row | off | arena | arena, no compaction | arena, keep 1 |
|---|---|---|---|---|
| `unlink` of a 48 MiB file, alone (ms) | 0.004 / 0.005 | 0.023 / 0.028 | 0.023 / 0.028 | 0.006 / 0.007 |
| the same with a 1 MiB file after it (ms) | 0.003 / 0.003 | 0.633 / 0.730 | 0.005 / 0.005 | 0.667 / 0.703 |
| the same with a 4 MiB file after it (ms) | 0.004 / 0.005 | 2.275 / 2.499 | 0.005 / 0.006 | 2.294 / 2.494 |
| the same with a 12 MiB file after it (ms) | 0.004 / 0.004 | 6.636 / 7.438 | 0.006 / 0.007 | 6.662 / 7.043 |
| create 1 MiB file, close, unlink (us per cycle) | 45.2 / 46.9 | 552.0 / 617.2 | 547.9 / 650.2 | 42.5 / 46.9 |

- Dropping an arena costs about 20 us in the `unlink`.
- Compaction costs about 0.57 ms per MiB moved, inside the `unlink` that triggers it (two
  copies through the 64 KiB buffer, into fresh pages). The kernel never suspends, so the whole
  system waits. With the default rule (at most a quarter of a 64 MiB arena) the worst case is
  16 MiB, about 9 ms: longer than the 8 ms time slice.
- A program that creates and removes one large file at a time pays for a new arena every
  time: 0.55 ms per MiB-sized cycle against 0.05 ms.

Small-file paths. `sysbench --json`, 7 rounds, alternating, best / median, load 1.8 to 3.6
(`prototype_arena_sysb.json`). "main" is unmodified `.worktrees/live/build-live`, same commit.

| Row | main | prototype, off | prototype, arena on |
|---|---|---|---|
| getppid (ns) | 10.02 / 11.19 | 10.01 / 11.35 | 10.03 / 11.79 |
| read 64 B /dev/zero (ns) | 36.61 / 43.05 | 37.70 / 44.27 | 37.72 / 44.23 |
| write 64 B /dev/null (ns) | 17.09 / 19.43 | 17.51 / 20.15 | 17.53 / 20.01 |
| pipe (ns) | 67.04 / 73.58 | 71.22 / 73.52 | 69.92 / 77.25 |
| open + close (ns) | 156.2 / 169.6 | 154.1 / 174.3 | 153.5 / 179.8 |
| stat (ns) | 117.7 / 124.7 | 112.0 / 130.7 | 112.0 / 133.0 |
| clock_gettime (ns) | 88.82 / 89.49 | 88.77 / 94.75 | 88.79 / 97.00 |
| spawn + wait (us) | 74.68 / 80.89 | 79.00 / 81.58 | 76.66 / 81.81 |
| spawn sh -c (us) | 106.2 / 114.1 | 109.9 / 113.9 | 107.4 / 115.8 |

No row moves outside the spread between rounds (the medians of getppid, which no part of this
change touches, differ by as much as any other row). `kernel.wasm`: 149,783 bytes on main,
157,869 here (+8,086). The kernel's static data grows by 64 KiB (the copy buffer) and 2 KiB
(the pair table).

## 6. Risks and open points

Facts and trade-offs only; no choice is made here.

1. At the cap. Large files have a fixed budget: `MAX` arenas times `CAP` (8 x 64 MiB = 512 MiB
   by default; main has no such limit short of 4 GiB of kernel memory). What happens when it
   is full, as built and tested (`exttest cap`): a file already in an arena gets ENOSPC on the
   write that needs a chunk; a file that would cross the threshold stays in kernel memory and
   grows there as on main, with no upper limit and no release. So a full arena set does not
   stop the system, but it silently brings back the growth the design is meant to prevent,
   and which of two files gets ENOSPC depends on which one moved out earlier. Other
   behaviours are one line each (ENOSPC for both; no fallback). `df` and `statfs` know nothing
   of arenas. A file larger than one arena spans several (tested: 50 MiB over two 32 MiB
   arenas, 20 MiB over six of 4 MiB). The cap also limits the largest file: 512 MiB.
2. Fragmentation. An arena cannot shrink, so its cost is its high-water mark, not its live
   chunks. Measured: two 20.9 MB files in one arena, the first removed, 44.2 MiB still held
   for 22 MiB of data until the second goes (section 3). The allocator fills the lowest live
   arena first, which keeps the count of arenas low and makes such sharing the normal case.
   Other policies by construction: one arena per large file (release at `rm` is then exact,
   but a few large files use up the 8 arenas, and each new file pays for fresh pages); a
   lower compaction ratio (more is given back, more is copied). Inside an arena there is no
   fragmentation in the usual sense: chunks are fixed, any free chunk serves any file. Slack
   is half a chunk per file on average, and up to 1 MiB of grown but unused arena.
3. Release depends on the garbage collector, twice. (a) The backing memory is freed when the
   engine collects the `WebAssembly.Memory` object, not when the kernel drops the arena:
   15 s idle in Node freed nothing; activity did (section 3). (b) The object is only
   collectable if every reference is gone: the kernel's table entries for the arena shim and
   for every direct shim, the host's list, and any `Uint8Array` view somebody took. The host
   clears all of these in `arena_drop`; a missed one would keep 64 MiB alive with no error.
   The measurement in section 3 is the check that none is missed today. What Chromium does
   (delay, and whether the pages return to the system) was not measured. OPT.md's collection
   nudge question applies here as it did to mem-ext.
4. Count of memories. See section 4. In steady state it is small (one arena in every run
   here). The open part is dropped arenas that are not yet collected, in a browser with a
   limit of about 114: each waits for a collection like a dead process's memory does today.
   A program that creates and deletes large files in a loop makes one per iteration.
   `UCOS_ARENA_KEEP=1` removes that churn and the fresh-page cost, and gives up the release of
   the last arena (measured both ways).
5. Fresh pages. Every new arena starts with untouched memory and pays about 0.5 ms per MiB on
   first write (section 5). main pays this once per high-water mark, for good; this design
   pays it again after every release. That is the direct price of giving memory back.
6. Compaction cost and limits. 0.57 ms per MiB moved, in the caller's `unlink` or `truncate`,
   with the whole system waiting; worst case with the default rule about 9 ms. It can make a
   new arena to move into, so for a moment both exist. It needs the owner of each chunk (8
   bytes per chunk of kernel memory: 2 KiB per arena at 256 KiB chunks, 128 KiB at 4 KiB). It
   runs only when chunks are freed, never in the background. It was exercised by one test
   (`exttest`, 1 MiB moved, default setting) and by `arenabench` (1, 4 and 12 MiB, contents
   checked at two bytes); the stress suites ran with compaction on but their arenas are too
   small to waste 64 KiB at a quarter used very often (`ArenaCompact` was not recorded per
   suite). Compaction through a direct arena-to-arena shim (one copy) was not built.
7. Persistence. Works as in mem-ext and no better: the five store suites pass (section 2, with the cap
   remark for persist in the stress setting) and the three-boot check passes. Each dirty 64 KiB block of an arena file is
   copied arena to kernel scratch, scratch to batch, batch to storage. A file loaded from the
   store, a remote file and an imported file still arrive in a kernel block of the full size
   and are moved out when complete, so the kernel's high-water mark still rises by that
   file's size once. A sparse file in the persistent part would queue its whole size as zero
   blocks (`reg_truncate` marks the range dirty); not tested, all sparse tests were in `/tmp`.
   Arena contents are not persistent by themselves: after a reboot every file starts inside
   or lazy, as on main.
8. Program start from an arena file. Works (exttest: a copied `/bin/apt`, 293 KiB, by spawn;
   in the stress setting every copied program). The kernel copies the file into a temporary
   kernel block for the host to compile from, then frees it: the kernel heap needs that much
   free or grows by it (a copied `doom` would grow it by its size, once). Such a program is
   never in the compile cache, as written files never were. A host call that compiles from
   the arena directly would avoid the copy and needs the chunk list passed out; not built.
9. The kernel reads two files through `inode->data` at boot (`/etc/ucos/persist.conf`, the
   remote manifest). Both readers now skip a file that is in an arena; before anything is
   written neither can be.
10. Trust. The arena shim does no range checks: a wrong offset from the kernel traps inside
    the kernel (which would leave its stack pointer wrong) instead of returning an error. All
    offsets come from the kernel's own allocator. The process side of a direct copy is
    checked by the shim as before.
11. Stale table slots. The kernel keeps the table index of each direct shim and zeroes a
    process's row in `proc_attach`; the host clears and reuses the slots when the instance
    ends. Between an exec and the attach of the new instance the row is stale. No system call
    of that pid can run in that window, so nothing uses it; it is an invariant to keep, not a
    check.
12. A failed write part of the way (no chunk) is cleaned up by truncating back to the size.
    `exttest cap` exercises it for an appending write; a failing write into a hole was not
    tested.
13. Worker processes. Direct shims need the arena memory and the process memory in one
    instance on one thread. `boot/worker-proto` keeps process memories elsewhere; not looked
    at. The two-copies mode needs only the kernel's memory and the arena's.
14. The page does not pass the option, so the mode cannot be switched on in a browser without
    a small page change.

## 7. Caveats

- Node only (v26.13.1). No Chromium, no Firefox. The figures the task quotes from Chromium
  (189 ns against 55, 2.5 times) are not reproduced here; the Node figures for the same rows
  are in section 5.
- Loaded laptop: 1-minute load 1.8 to 4.5 during the runs. Every build, suite and bench went
  through the load guard and `nice -n 19`, one at a time. Short stand-alone timings (the
  20,000 memory loop, the per-piece breakdown of a new arena) ran with `nice` but without the
  guard; each takes under a second.
- `extbench` times on the wall clock and its batches are short (a 20 MiB pass is 1.2 to 10 ms).
  `arenabench` rows are single calls of 0.003 to 7 ms on a clock that the kernel reads through
  `performance.now()`; the sub-10 us rows are at the clock's resolution.
- The memory stages were run twice for the arena side and once for off and for mem-ext. The
  release-without-forcing run is one run.
- The first stress setting cannot hold persist's 50 MiB file (section 2). The persist result
  for stress is from a second setting with 32 MiB arenas.
- All suites and all measurements ran on the same kernel build (03:31). `arenabench` was added
  to the image after the suites; the kernel was not rebuilt differently.

## 8. Not done

- Any browser measurement: Chromium PSS, the delay of an unforced collection there, the limit
  of live memories with dropped arenas pending, Firefox.
- Store, remote and import data going straight to arenas (they still pass through a kernel
  block of the full size).
- Programs compiled straight from an arena (they pass through a temporary kernel block).
- A direct arena-to-arena copy for compaction; compaction in the background or in slices.
- Any policy other than "lowest arena first" (for example one arena per large file), and any
  compaction ratio other than one quarter.
- `df`/`statfs` accounting; a total cap other than `MAX` times `CAP`; ENOSPC instead of the
  fallback into kernel memory.
- Image files over the threshold moving out without being written (they stay in the image).
- The worker-process prototype.
- A test of a sparse file in the persistent part; a test of a failing write into a hole; a
  test of `arena_new` failing in the engine (only the kernel's own cap was reached).
- An explanation of the faster 4 KiB reads.
- Chunk sizes other than 256 KiB and 4 KiB; arena caps other than 64, 32 and 4 MiB.
- Docs in the tree (ARCHITECTURE, STATUS) were not touched: this is not for main.

## 9. Files

All in this directory:

- `prototype_arena.md`: this file.
- `prototype_arena.diff`: the whole change against `b46a945`, new files included.
- `prototype_arena_tests.log`: every suite run, the cap test, the three-boot check.
- `prototype_arena_mem.mjs`, `prototype_arena_mem.jsonl`: memory stages.
- `prototype_arena_gcwait.mjs`, `prototype_arena_gcwait.txt`: release without a forced collection.
- `prototype_arena_speed.mjs`, `prototype_arena_speed.json` (extbench),
  `prototype_arena_sysb.json` (sysbench), `prototype_arena_abench.json` (arenabench).

The build is `$UC_ROOT/.worktrees/mem-arena/build-arena`. The mem-ext tree was read
and run, not changed.

## Follow-up: the new-file row

Added 2026-12-01 04:10 WET, after a Chromium measurement by another session found a new 32 MiB
file in 4 KiB writes 2.6 times slower than main (16.5 against 6.30 ms best). Same tree, same
rules, Node only. Kernel rebuilt at 04:01 with three additions, each behind a parameter:
the grow step (`UCOS_ARENA_GROW`), range zeroing (`UCOS_ARENA_ZERO=range`) and a timed spare
arena (`UCOS_ARENA_SPARE_MS`). `kernel.wasm` is now 158,685 bytes.

Result in one paragraph. The time went into first-touch page faults, and those were slow
because an arena grew 1 MiB at a time. On this machine (`transparent_hugepage/enabled` is
`always`) memory that becomes usable in steps of 2 MiB or more is backed by 2 MiB pages;
in smaller steps it is backed by 4 KiB pages for good. With a 2 MiB step the new-file row
goes from 2.0 times slower than main to 1.9 times faster, and the read and `cat` rows that
were 11 to 12% behind main catch up. With huge pages switched off for the process the grow
step does nothing, and only reuse of a warm arena helps: one empty arena kept for a short
while gives the same speed and keeps the count of memories at 3 instead of 102 in the
create-and-delete loop. The default grow step is now 2 MiB. Range zeroing and the spare
arena are off by default.

### Where the time goes

Outside the system first. `node prototype_arena_fresh.mjs` copies 20 MiB into an arena
memory in 4 KiB pieces with the project's own shim, 15 runs per row, best / median
(`prototype_arena_fresh.txt`):

| Case | Time |
|---|---|
| warm memory (written once before) | 1.60 / 1.64 ms |
| fresh memory, grown 256 KiB at a time (80 grow calls) | 8.68 / 8.96 ms |
| fresh, 1 MiB at a time (20 calls) | 8.54 / 8.74 ms |
| fresh, 4 MiB at a time (5 calls) | 1.49 / 1.57 ms |
| fresh, 16 MiB at a time (2 calls) | 1.56 / 1.63 ms |
| fresh, doubling from 1 MiB (6 calls) | 2.31 / 2.46 ms |
| fresh, one grow of 20 MiB | 1.64 / 1.71 ms |
| one `memory.grow` call of 256 KiB, by itself | 1.36 / 1.59 us |
| first `memory.fill` of 20 MiB of grown memory | 1.94 / 2.12 ms |
| second `memory.fill` of the same 20 MiB | 0.58 / 0.60 ms |

A grow call costs 1.4 us, so 80 of them are 0.1 ms: the number of calls is not the cost. The
size of the step is. `prototype_arena_thp.mjs` fills 20 MiB of fresh memory after growing it
in steps and reads `AnonHugePages` from `/proc/self/smaps_rollup`: steps of 256 KiB and 1 MiB
take 10.8 and 10.6 ms and gain 0 kB of huge pages; a step of 2 MiB takes 1.63 ms and gains
20480 kB.

CPU profile of the create-and-delete loop (100 cycles of a 20 MiB file in 4 KiB writes),
`node --cpu-prof` at 0.1 ms, self time (`prototype_arena_profile.txt`):

| Setting | Sampled | Largest self times |
|---|---|---|
| off | 632 ms | kernel `memcpy` 301 ms (48%: the doubling copies of `reg_reserve`), process shim copy 85 ms, wasm to JavaScript 82 ms |
| arena, grow 1 MiB | 1108 ms | direct shim copy 880 ms (79%) |
| arena, grow 2 MiB | 356 ms | direct shim copy 135 ms (38%) |
| arena, grow 2 MiB, spare 50 ms | 323 ms | arena shim `z` (zeroing reused chunks) 70 ms, direct shim copy 53 ms |
| the same with range zeroing | 354 ms | direct shim copy 94 ms, wasm to JavaScript 71 ms |

Nothing else of size shows. `reg_write` itself is 15 to 19 ms in every setting.

### The four questions

1. Is each new chunk zeroed although fresh pages are zero? No, and it was not in the first
   version either: `hwm` per arena was there from the start, and only a chunk taken from the
   free stack was zeroed (whole, unless the write covers it). Reused chunks only occur when an
   arena survives a delete, so this matters with a spare or kept arena. `UCOS_ARENA_ZERO=range`
   goes further: bytes past the file's size are left unspecified and zeroed only when they
   become visible (a write past the end, a truncate up, a write into a hole of a reused
   chunk), so a file written front to back zeroes nothing. Measured with a spare arena: the
   64 KiB new-file row gains 18% (12020 to 14190 MB/s median); the 4 KiB row does not move
   (8846 to 8930, inside the spread), and the loop is 2% slower (2.125 to 2.175 ms per cycle).
   The profile says why: the 70 ms of zeroing go away and the copy grows from 53 to 94 ms.
   The zeroing had been bringing the chunk into the cache for the 4 KiB writes that follow.
2. Is `memory.grow` called once per chunk? No: once per MiB. That was the fault, but through
   the step size, not the call count (table above and below).
3. Per-call work. A write of an arena file does: one table index, one decode of the chunk
   reference, one load of the pair slot, one indirect call. No JavaScript. Rewriting in
   place in 4 KiB calls, median of 7: 9556 MB/s against 9684 off, which is 429 against 423 ns
   per call, 6 ns more. Over the 5120 calls of a 20 MiB file that is 0.03 ms of 2.5. Not
   looked at further.
4. What else the profile shows: on main, half the time of this workload is the kernel copying
   the file to a block twice the size each time it doubles. Arena files never do that, which
   is why they are faster than main once their pages are cheap.

### Grow step, in the system

`extbench`, 7 alternating rounds, best / median, load 2.3 to 2.7. Command:
`node prototype_arena_speed.mjs --variants="off,arena,a:GROW=256,a:GROW=2048,a:GROW=4096,a:GROW=16384,a:GROW=0"`
(run when the default was still 1024). Raw: `prototype_arena_grow.json`.

| Row | off | grow 256 KiB | grow 1 MiB | grow 2 MiB | grow 4 MiB | grow 16 MiB | doubling |
|---|---|---|---|---|---|---|---|
| new 20 MiB file, 4 KiB writes (MB/s) | 4352 / 4086 | 2039 / 1971 | 2052 / 1974 | 8294 / 7943 | 8076 / 7822 | 8102 / 7932 | 6123 / 5821 |
| new 20 MiB file, 64 KiB writes (MB/s) | 5391 / 5336 | 1972 / 1880 | 1988 / 1930 | 11480 / 11150 | 11740 / 10910 | 11340 / 11210 | 7724 / 7477 |
| read, 64 KiB (MB/s) | 17240 / 16600 | 14540 / 14340 | 14740 / 14290 | 17450 / 16900 | 17170 / 16650 | 17080 / 16710 | 17000 / 16020 |
| `cat file > /dev/null` (ms) | 1.63 / 1.74 | 1.98 / 2.01 | 1.93 / 2.13 | 1.64 / 1.71 | 1.66 / 1.76 | 1.65 / 1.73 | 1.68 / 1.79 |
| pwrite 64 B (ns) | 131.4 / 140.3 | 158.3 / 160.5 | 159.2 / 162.1 | 149.2 / 153.5 | 147.0 / 152.3 | 143.1 / 153.0 | 148.1 / 151.4 |
| read 64 B, sequential (ns) | 33.9 / 35.1 | 46.5 / 46.7 | 46.4 / 47.2 | 46.3 / 47.3 | 46.6 / 47.3 | 45.9 / 46.8 | 46.1 / 46.8 |

- 256 KiB and 1 MiB are the same. 2, 4 and 16 MiB are the same. The step is at 2 MiB.
- Doubling, which starts from one chunk, is in between: its first steps are small.
- The 64 KiB read and `cat` rows, 11 to 12% behind main before, are level with main: the
  kernel's own heap was on huge pages all along and the arenas were not.
- The 64-byte sequential read keeps its 12 ns.

### New file, with and without huge pages, spare arena, range zeroing

`extbench`, 7 alternating rounds, best / median, load 2.2 to 2.4. "No huge pages" runs Node
after `prctl(PR_SET_THP_DISABLE)`, which holds across exec (`THP_enabled: 0` in
`/proc/self/status`). Command: `node prototype_arena_speed.mjs
--variants="off,a:GROW=1024,arena,a:SPARE_MS=200,a:SPARE_MS=200;ZERO=range,offnothp,a:THP=0,a:THP=0;SPARE_MS=200;ZERO=range"`.
Raw: `prototype_arena_newfile.json`.

| Setting | new file, 4 KiB writes (MB/s) | against off (median) | new file, 64 KiB writes (MB/s) | against off (median) |
|---|---|---|---|---|
| off | 4267 / 4079 | | 5565 / 5253 | |
| arena, grow 1 MiB (the first version) | 2048 / 1917 | 2.1 times slower | 1953 / 1880 | 2.8 times slower |
| arena, grow 2 MiB (default now) | 8227 / 7932 | 1.9 times faster | 11410 / 11030 | 2.1 times faster |
| arena, spare 200 ms | 9098 / 8846 | 2.2 times faster | 12480 / 12020 | 2.3 times faster |
| arena, spare 200 ms, range zeroing | 9230 / 8930 | 2.2 times faster | 14340 / 14190 | 2.7 times faster |
| off, no huge pages | 4010 / 3879 | | 5177 / 5021 | |
| arena, grow 2 MiB, no huge pages | 2028 / 2000 | 1.9 times slower than off without | 1964 / 1879 | 2.7 times slower |
| arena, spare 200 ms, range zeroing, no huge pages | 8767 / 8587 | 2.2 times faster | 14280 / 13870 | 2.8 times faster |

In time for the 20 MiB file in 4 KiB writes (median): off 4.90 ms, first version 10.4 ms,
grow 2 MiB 2.52 ms, spare 2.26 ms; without huge pages 5.16, 10.0 and 2.33 ms.

Suites on the final kernel (`prototype_arena_tests.log`, after the line "FOLLOW-UP runs"),
every suite of section 2 including the five store suites and `exttest`:

| Setting | Result |
|---|---|
| off | all pass |
| `UCOS_ARENA=1` (grow 2 MiB) | all pass, exttest 48 |
| `UCOS_ARENA=1 UCOS_ARENA_ZERO=range UCOS_ARENA_SPARE_MS=200` | all pass, exttest 48 |
| stress (2 KiB threshold, 4 KiB chunks, 32 MiB arenas) with range zeroing and spare 50 ms | all pass, exttest 47 |
| stress with 4 MiB arenas, range zeroing, spare 50 ms, doubling | all pass except persist (3 of 11: the 50 MiB file against a 32 MiB total, as in section 2) |

One expectation of `exttest` was changed for the spare arena: after the compaction test the
arenas may hold a spare one beside the live one (`ArenaSpare` in `/proc/meminfo`).

### The create-and-delete loop

`arenabench loop 100 20 4096`: 100 times, write a 20 MiB file in 4 KiB writes, close, unlink.
Run through `prototype_arena_loop.mjs`, which also reports the highest count of WebAssembly
memories not yet finalized (kernel and process included). 7 alternating rounds, best /
median, load 2.1 to 2.2. Command: `node prototype_arena_speed.mjs --runner=loop
--args="100 20 4096" --variants="off,a:GROW=1024,arena,a:SPARE_MS=50,a:SPARE_MS=1000;ZERO=range,a:KEEP=1,offnothp,a:THP=0,a:THP=0;SPARE_MS=50"`.
Raw: `prototype_arena_loop.json`.

| Setting | whole loop (ms) | median cycle (ms) | peak memories | arenas made / dropped |
|---|---|---|---|---|
| off | 529.7 / 549.9 | 4.86 / 5.00 | 2 | 0 / 0 |
| arena, grow 1 MiB (the first version) | 1005 / 1024 | 9.66 / 9.80 | 102 | 100 / 100 |
| arena, grow 2 MiB | 265.5 / 272.5 | 2.28 / 2.34 | 102 | 100 / 100 |
| arena, spare 50 ms | 244.4 / 250.2 | 2.09 / 2.13 | 3 | 1 / 0 |
| arena, spare 1000 ms, range zeroing | 252.2 / 265.4 | 2.16 / 2.18 | 3 | 1 / 0 |
| arena, `KEEP=1` (for ever) | 245.8 / 255.9 | 2.08 / 2.15 | 3 | 1 / 0 |
| off, no huge pages | 555.9 / 567.1 | 4.93 / 5.03 | 2 | 0 / 0 |
| arena, grow 2 MiB, no huge pages | 1001 / 1086 | 9.58 / 10.31 | 102 | 100 / 100 |
| arena, spare 50 ms, no huge pages | 256.8 / 262.1 | 2.14 / 2.16 | 3 | 1 / 0 |

- Without a spare, every cycle makes and drops an arena and none of the 100 dropped memories
  was finalized before the loop ended (0.27 to 1.0 s): 102 at the peak. Node has no limit
  there. Chromium's is about 114; whether it collects in time when it is reached was not
  measured. "Not finalized" is an upper bound on "still holding memory": the registry's
  callback needs a turn of the event loop after the collection.
- With one spare kept for 50 ms the loop uses one arena from start to end: 3 memories, and
  the time of `KEEP=1`.
- The spare is given up when its time is over. `UCOS_ARENA=1 UCOS_ARENA_SPARE_MS=200 node
  --expose-gc prototype_arena_spare.mjs`: after `rm` of a 20.9 MB file, 1 arena of 22 MiB at
  0 and 100 ms, none at 250 ms; RSS after a collection 91.9 MiB, as without a spare (91.5).
  The timer is the kernel's own (`timer_set`), so it fires with nothing running.
- How the spare works: when an arena becomes empty and no spare exists, it is kept, its chunks
  marked stale, and a timer set. If a file takes a chunk from it, it is an ordinary arena
  again. If the timer finds it still empty, it is dropped. A second arena that becomes empty
  while a spare exists is dropped at once. A count-based delay (drop after N other
  operations) was not built.

### What did not help

- Growing in steps smaller than 2 MiB, whatever the number of calls (256 KiB and 1 MiB are
  equal). Growing in steps larger than 2 MiB (no further gain).
- Doubling from one chunk: better than 1 MiB, worse than a fixed 2 MiB.
- Range zeroing for 4 KiB writes: no gain (it helps 64 KiB writes into a reused arena by 18%).
- Anything in the per-call path: 6 ns per 4 KiB call.
- The grow step when huge pages are off: nothing. There only the spare arena helps.

### What changed in the tree

- `kernel/arena.c`: grow step parameter (default 2 MiB), `arena_expose` and the weaker
  invariant behind flag 4, the spare arena with its timer, two more `/proc/meminfo` lines
  (`ArenaReused`, `ArenaSpare`). `kernel/vfs.c`: one line (truncate up calls `arena_expose`).
- `boot/host.mjs`: the three new variables, and the peak count of memories.
- `bin/arenabench.c`: the `loop` mode. `bin/exttest.c`: the two expectations named above.
- `prototype_arena.diff` is the whole change again, now 10 files changed plus the four new
  ones.

### Caveats and open points of the follow-up

- The 2 MiB effect is a property of Linux with transparent huge pages set to `always` (this
  machine: Arch, kernel 7.3.5). Many systems ship `madvise`, where it would not appear unless
  the engine asks for huge pages; other operating systems were not looked at. The "no huge
  pages" rows show what remains then. The Chromium figure quoted at the top of this section
  was taken with the 1 MiB step; nothing here was run in Chromium.
- Huge pages cost memory for small arenas. One 289 KiB file in an arena: `AnonHugePages`
  +2 MiB with the 2 MiB step, +0 with 1 MiB (RSS 82.2 against 80.9 MiB, one run each, noise
  about 0.5). The arena's size is 2 MiB against 1 MiB.
- The spare arena holds its whole high-water size for the delay (22 MiB for 200 ms above), and
  an arena that is reused over and over is never dropped while the reuse goes on.
- The memory stages of section 3 were not rerun with the 2 MiB step. Sizes there round up to
  2 MiB instead of 1 MiB per arena.
- Range zeroing changes an invariant that compaction, truncate and the store's drain rely
  on. The suites pass with it in three settings; it was written and tested in one night.
- The spare and profile timings are single runs. Loads 1.6 to 2.7 for everything in this
  section.

Files added for the follow-up, all in this directory: `prototype_arena_fresh.mjs` and `.txt`,
`prototype_arena_thp.mjs`, `prototype_arena_profile.txt`, `prototype_arena_grow.json`,
`prototype_arena_newfile.json`, `prototype_arena_loop.mjs`, `prototype_arena_loop.json`,
`prototype_arena_spare.mjs`, `prototype_arena_spare.jsonl`.

## Follow-up 2

Added 2026-12-01 04:52 WET. Two experiments asked for after a second Chromium run by another
session (with the 2 MiB step: new files faster than main, the 64-byte read 8 to 11% slower).
Same tree and rules, Node only, loads 2.2 to 4.5. Kernel rebuilt at 04:27 (HOT, RA,
`memfd_create`) and at 04:43 (HOT set only by sequential reads); `kernel.wasm` is 159,944
bytes. Everything new is behind a parameter and off by default, except `memfd_create`, which
is a new system call.

### Experiment A: the 64-byte read

What was added:

- `UCOS_ARENA_HOT=1` (FLAGS 8). One global record of the last chunk a direct read touched:
  inode, chunk number, the chunk's offset in its arena, the pair shim's table slot, the pid.
  `reg_read` and `reg_write` test it first and, on a match, call the shim at once: no table
  lookup, no call into `arena.c`. It is set only when a read continues where the previous one
  ended, and cleared by anything that could make it wrong (a chunk freed, a truncate, a
  compaction, an arena dropped, any process attached). 20 bytes of kernel memory in all.
- `UCOS_ARENA_RA=1` (FLAGS 32). A 4 KiB window per open file, allocated on the first small
  read (4,112 bytes of kernel memory per open file that reads an arena file in pieces of
  1 KiB or less; freed at the last close). A read that continues the previous one and misses
  the window fills it with one arena-to-kernel copy; reads inside it are served through the
  process's ordinary shim. Any write, truncate or size change of any arena file makes every
  window stale (one global counter).

Rows: `arenabench small`, one 20 MiB file, best of 8 batches of 200,000 calls per run
(20,000 for 4 KiB); 7 alternating rounds, best / median, load 2.3 to 2.6. Command:
`node prototype_arena_speed.mjs --prog=/bin/arenabench --args=small
--variants="off,arena,a:HOT=1,a:RA=1,a:HOT=1;RA=1"`. Raw: `prototype_arena_small3.json`
(final kernel). `prototype_arena_small.json` and `_small2.json` are two earlier runs with HOT
not yet limited to sequential reads; they also hold the two-copies column.

| Row (ns per call) | off | arena | arena, HOT | arena, RA | arena, HOT and RA |
|---|---|---|---|---|---|
| read 64 B, sequential | 32.5 / 34.7 | 42.9 / 45.0 | 34.2 / 38.2 | 40.8 / 43.1 | 42.8 / 47.7 |
| pread 64 B, random offsets | 122.8 / 125.1 | 138.7 / 143.3 | 140.2 / 143.6 | 142.7 / 145.4 | 149.4 / 151.4 |
| read 4 KiB, sequential | 330.4 / 336.0 | 311.9 / 325.9 | 302.8 / 311.0 | 312.3 / 330.8 | 311.7 / 315.7 |
| pwrite 64 B then pread of the same range (pair) | 250.8 / 260.4 | 271.2 / 282.0 | 268.8 / 288.8 | 281.6 / 288.1 | 291.3 / 302.9 |

1. What the extra 10 ns are. Not counted by instruction; inferred from HOT. A read of an
   arena file does, beyond what a read of an inside file does: a call into `arena_read`
   (another file, not inlined), its loop set-up, the chunk table index and bounds test, the
   decode of the reference into arena and offset, the load of the pair slot for (pid, arena),
   and then the same kind of indirect call into a shim that `copy_to_user` makes. HOT skips
   everything but the shim call and removes 8.7 of the 10.4 ns (best). So the cost is the
   kernel's own lookup path, not the shim and not the arena memory. The two-copies mode adds
   another 6.5 ns on this row (53.2 against 46.8 in `_small2.json`).
2. HOT brings the sequential 64-byte read level with main: 34.2 against 32.5 ns best, 38.2
   against 34.7 median; in the two earlier runs 39.2 against 41.0 and 34.7 against 32.9 best.
   4 KiB reads gain a little more (303 against 312). Random pread and the write-then-read
   pair are unchanged by it (within 2 ns of plain arena) now that only sequential reads set
   the record. Before that limit HOT made those two rows worse: pread 142.9 against 133.8 and
   the pair 284.3 against 267.8 (best, `_small2.json`), because every random read rewrote the
   record for nothing.
3. RA does not bring the row level: 40.8 against 42.9 plain and 32.5 off in the final run
   (39.5 against 46.8 and 42.4 against 55.5 in the earlier two). It replaces the lookup with
   a window test and adds a copy, costs 4 KiB per open file, and makes the write-then-read
   pair 10 ns worse. With both on, RA serves the sequential reads, so HOT never sets its
   record and the result is RA's.

What did not help: RA; HOT for random access (nothing to remember); HOT before it was limited
to sequential reads (it cost random reads 9 ns). Not tried: a record per open file instead of
one global one (would keep two interleaved readers both fast; costs 16 bytes per open file),
inlining the single-chunk case of `arena_read` into `reg_read`, a cheaper pair lookup. The
random pread stays 16 ns (13%) and the write-then-read pair 20 ns (8%) behind main; nothing
here addresses them.

Suites, final kernel (`prototype_arena_tests.log`, after "kernel rebuilt 04:43"): every
suite of section 2 passes in off, `UCOS_ARENA=1`, `UCOS_ARENA=1` with HOT and RA, and stress
(2 KiB threshold, 4 KiB chunks, 32 MiB arenas) with HOT and RA; exttest 44, 48, 48, 47. RA
and HOT broke no suite. In the stress setting most reads in the suites are arena reads, so
both paths are exercised widely there; no test targets stale windows or stale records
directly.

### Experiment B: releasable memory for programs

The primitive was missing (`open` with `O_TMPFILE` returns EOPNOTSUPP). Added:
`memfd_create(name, flags)`, Linux's number 279, 12 lines in `kernel/fs_sys.c` plus the libc
wrapper. It makes a regular inode with no name, opened read-write; the inode goes with its
last descriptor, as any unlinked open file does. Such an inode is marked so that its contents
go to an arena whatever the size (when the mode is on; with the mode off it is an ordinary
file in kernel memory). `ftruncate` down frees whole chunks; to 0 frees everything. The name
argument is not kept; `MFD_CLOEXEC` is the only flag. Checked by `exttest gaps` (16 checks, 0
failed in five arena settings, 14 with the mode off): small write and read back, a 15-byte
memfd is in an arena, 2 MiB, truncate to 0 and reuse, close frees the chunks.

The model: `bin/scrollbench.c`. Lines of 80 to 200 bytes (140 on average) appended to a byte
ring of 16 MiB capped at 100,000 lines, the oldest dropped; the index (offset and length,
8 bytes per line) stays in the program's memory both ways; the bytes are in `malloc` memory
or in a memfd. A repaint copies out 50 consecutive lines from a random position.

Speed. `scrollbench time`: best of 5 batches of 100,000 appends and 2,000 repaints (the ring
is full and dropping from the second batch); 7 alternating rounds, best / median, load 3.0 to
3.3. Command: `node prototype_arena_speed.mjs --prog=/bin/scrollbench --args=time
--variants="off,arena,a:HOT=1"`. Raw: `prototype_arena_scrolltime.json` (the HOT column there
is from before the sequential-only limit; `prototype_arena_scrolltime2.json` is a second,
noisier run on the final kernel with the same ordering of the rows).

| Row | malloc | memfd, mode off (kernel memory) | memfd, arena | memfd, arena, HOT |
|---|---|---|---|---|
| append one line, one `pwrite` per line (ns) | 23.2 / 24.0 | 133.1 / 148.2 | 150.2 / 165.6 | 146.5 / 163.7 |
| append one line, through a 4 KiB buffer in the program (ns) | | 36.0 / 39.4 | 37.5 / 41.0 | 36.2 / 38.5 |
| repaint, one copy or `pread` per line (ns per 50 lines) | 1168 / 1243 | 2614 / 2844 | 3212 / 3663 | 2688 / 2936 |
| repaint, one `pread` for the whole span (ns per 50 lines) | | 474 / 499 | 503 / 551 | 500 / 548 |

- One system call per line costs 125 ns more than a `memcpy` (6.5 times). Batching through a
  4 KiB buffer brings an append to 37.5 ns against 23.2: +14 ns per line.
- A repaint read one line at a time costs 64 ns per line against 23 (2.7 times). Read as one
  span it is 503 ns for 50 lines, less than half of what the 50 `memcpy` calls of the malloc
  version take (the malloc side was not given a one-copy variant; this is not a claim that
  files are faster than memory, only that one system call per repaint is cheap).
- In absolute terms: a full repaint of 50 lines costs 0.5 to 3.2 us either way.

Memory. `[UCOS_ARENA=1] UCOS_MEMTRACK=1 node --expose-gc prototype_arena_scroll.mjs
malloc|file`: the program starts, 100,000 lines are appended (14.0 MB held), then "clear"
(malloc: `free`; file: `ftruncate(fd, 0)`). All sizes in MiB, RSS after a forced collection.
Raw: `prototype_arena_scroll.jsonl` (the arena run twice; equal within 0.1).

| Stage | malloc: process | kernel | arenas | RSS | memfd, mode off: process | kernel | RSS | memfd, arena: process | kernel | arenas | RSS |
|---|---|---|---|---|---|---|---|---|---|---|---|
| started | 18.0 | 14.1 | 0 | 75.7 | 1.9 | 14.1 | 74.0 | 1.9 | 14.1 | 0 | 73.6 |
| 100,000 lines | 18.0 | 14.1 | 0 | 91.5 | 1.9 | 46.4 | 124.1 | 1.9 | 14.1 | 14.0 | 105.0 |
| cleared | 18.0 | 14.1 | 0 | 91.5 | 1.9 | 46.4 | 124.3 | 1.9 | 14.1 | 0 | 91.0 |

- malloc: the process is 18 MiB from the start (our `malloc` grows the memory for the 16 MiB
  block at once) and stays 18 MiB after `free`. RSS rises by 15.8 MiB as the ring is written
  and never falls.
- memfd with the mode off: the bytes are in the kernel's memory instead, which grows by
  32.3 MiB (the doubling) and never shrinks. Worse than malloc.
- memfd in an arena: the process stays at 1.9 MiB and the kernel at 14.1. The arena is
  14.0 MiB while the lines are held and is gone after the clear; RSS falls by 14.0 MiB.
- RSS in the two memfd columns is about 17 MiB higher than the sizes explain, at "filled" and
  after the clear. A comparison of `/proc/self/smaps` between the stages shows the arena as
  one 14.0 MiB mapping that appears and disappears whole; the rest is Node itself (its JS
  heap total goes from 6.9 to 13.1 MiB, pages of the node binary and its C heap become
  resident). It appears with file activity in every mode (the mode-off column has it too) and
  I did not find what in the host causes it; the kernel reads the clock through JavaScript on
  every write, which is a candidate. It is why the cleared arena column ends at 91.0 and not
  near 74.

What `term` and `vi` would have to change (from reading, nothing rewritten):

- `bin/term/vt.c`. The scrollback is a ring of pointers, one `malloc` block per line,
  `cols` cells of 16 bytes each (`vt_cell`, `vt.h` line 24): 1,920 bytes per line at 120
  columns, so the default 5,000 lines are 9.6 MB and the maximum of 100,000 lines 192 MB of
  process memory that never comes back. Writers: `sb_push` (line 32), which takes the row
  that scrolls off and hands back a recycled buffer, and `sb_clear` (line 54). Readers:
  `vt_view_row` (line 830) returns a pointer to the cells and is used by the renderer
  (`render.c` line 172), by selection and copy (`main.c` lines 334, 343), by the row-to-text
  helper (`vt.c` line 859) and by resize when it pulls lines back (`vt.c` line 784).
  Change needed: `sb_push` writes the row with one `pwrite` at `index * cols * 16` (a fixed
  slot per line if the width is fixed; today each line keeps its own width in `sb_w`, so
  either slots of a maximum width or an offset table as in the model); `vt_view_row` cannot
  return a pointer into a file, so it would `pread` into a per-call buffer, or the view would
  read its visible rows once per scroll with one `pread`; `sb_clear` becomes `ftruncate(fd,
  0)`; a resize that pulls lines back reads them. Cost with the measured figures: one more
  system call per line scrolled off, about 125 ns plus the copy of 1.9 KB (the 4 KiB read
  row above is 310 ns per call, so about 0.3 us per line; `cat` of 100,000 lines would spend
  about 30 ms more) unless rows are batched; a repaint of a scrolled-back view of 50 rows is
  one `pread` of 96 KB, in the order of 10 us. The live screen (`t->scr`) stays in memory and
  is not affected. A terminal showing its live screen never reads the scrollback at all.
  The cap matters here: 100,000 lines at 120 columns are 192 MB, more than
  two arenas of 64 MiB, and every terminal window has its own.
- `bin/vi/vi.c`. The buffer is an array of pointers to reference-counted lines (`Line`, line
  19: `refs, len, cap, s`), each line's text its own `malloc` block grown by doubling (line
  78); undo snapshots are copies of the pointer array that share the lines (lines 36 to 45).
  Nearly every command reads `l->s` directly, and edits change it in place. Moving the text
  to a file is not a change of the storage calls as in `term`; it changes the data structure:
  a line would be (offset, length) into an append-only file (a piece table), an edit would
  append the new text and repoint the line, a read would `pread` the line into a scratch
  buffer (about 64 ns per line read one at a time, 37 ns per line appended through a buffer),
  and undo would keep working as it does (old text is never overwritten). Releasing memory
  after closing a big file would then be `ftruncate` to 0, but only when no undo snapshot
  still points into the file; garbage from edits needs a compaction pass of its own. What vi
  does per keystroke is small next to these costs; a search or a `:%s` over a 100,000-line
  file would add about 6 ms of `pread` calls (64 ns each) unless it reads in blocks. This is
  a rewrite of the buffer layer (roughly lines 18 to 130 and every user of `L[y]->s`), not an
  adaptation.

What did not help, or is a limit, in experiment B: a memfd without the arena mode (it moves
the growth into the kernel); one system call per line (6.5 times a `memcpy`). Not measured:
the terminal or the editor themselves; many memfds at once against the cap of arenas; a memfd
shared by two processes.

### Other checks added in this round

`exttest gaps` (`prototype_arena_tests.log`, last block): 16 checks, 0 failed with
`UCOS_ARENA=1`, with two copies, with HOT and RA, with range zeroing and a spare arena, and in
the stress setting; 14 with the mode off. It covers `fork_call` when the parent already has
a pair shim (the child reads and writes the same open arena file, the parent sees it), a
child using a closed descriptor, a hard link to an arena file, `chroot` and opening, reading,
writing and unlinking the file by its name inside, and the memfd checks above. `forktest`
(the stack-transform fork): 17 checks, 0 failed with `UCOS_ARENA=1` and in the stress
setting, but its files are 23 bytes, so it shows only that fork still works with the mode on.

### Files of this round

`prototype_arena_small.json`, `_small2.json`, `_small3.json`; `prototype_arena_scroll.mjs`,
`prototype_arena_scroll.jsonl`, `prototype_arena_scrolltime.json`, `_scrolltime2.json`;
`prototype_arena.diff` (updated: adds `abi/abi.h`, `libc/include/unistd.h`,
`libc/src/unistd.c`, `bin/scrollbench.c`). The handover for the development session is in
`arena_handover.md`.

