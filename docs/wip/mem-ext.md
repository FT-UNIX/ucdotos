# Prototype: large file contents outside the kernel's memory (EXT)

Measurement only. Not for main: nothing was committed, pushed or proposed.
Written 2026-12-01 03:10 WET. Tree: `$UC_ROOT/.worktrees/mem-ext`, detached at
`b46a945` (origin/main). Diff: `prototype_extfiles.diff` (10 files, 172 lines added, 18
removed, plus two new programs `bin/exttest.c` and `bin/extbench.c`).

Everything below ran under Node on a laptop that other sessions were also using (1-minute load
2.7 to 5.4 during the runs). Nothing ran in a browser. Sizes are exact and repeat; times are
best and median over alternating rounds and should be read as ratios, not absolutes.

## 1. What was built

A regular file whose size passes a threshold moves its contents out of kernel memory into
chunks held by `boot/host.mjs`. The kernel keeps only the size; the handle is the inode number.

- Switch: kernel boot parameter `ucos.ext=KIB` (0 or absent: off, the kernel behaves as before
  apart from one test per read and write). The Node tools set it from the environment:
  `UCOS_EXT=1` (threshold 256 KiB) or `UCOS_EXT=KIB`; `UCOS_EXT_CHUNK=KIB` sets the chunk
  size (default 256, a power of two). `boot({ ext: { kb, chunkKb } })` does the same for a
  caller. One build serves both sides.
- Host: `Map` from handle to an array of `Uint8Array` chunks, with holes. Four new imports:
  `ext_read(h, off, pid, ptr, len)`, `ext_write(...)` (pid 0 means kernel memory),
  `ext_trunc(h, size)` (frees whole chunks past the size, zeroes the rest of the last one;
  size 0 forgets the file), `ext_blocks(h)`. The host checks the process-side range itself
  and returns -EFAULT. Copies of 96 bytes or less use a byte loop, larger ones
  `TypedArray.set`. A view of each memory is kept until that memory grows.
- Kernel (`kernel/vfs.c`): `inode->owned == 2` marks an outside file (`data` is NULL).
  `reg_read`, `reg_write`, `reg_truncate` and `inode_free` branch on it. A file moves out in
  `reg_write` or `reg_truncate` when the new end passes the threshold (its bytes are copied
  out once, the kernel block is freed). Truncating to 0 makes it an ordinary file again.
  Invariant: every byte past the size is zero in every chunk, so a hole needs no work.
- Sparse: a chunk exists only once written. `st_blocks` of an outside file reports the chunks
  held. `/proc/meminfo` gains two lines when the mode is on (`KernelMemory`, `ExtFiles`).
- Programs: `spawn` and `execve` of an outside file pass the handle with flag 2; the host
  joins the chunks into one buffer for the compiler. Such a program is never in the compile
  cache (written files never were: the cache takes only image files, keyed by address).
- Persistence (`kernel/store.c`): the drain reads each dirty 64 KiB block back into a kernel
  scratch block for the batch. A file loaded from the store, a remote file and an imported
  file still arrive in a kernel block and are moved out when complete, if over the threshold.
- Image files stay where they are (slices of the image in kernel memory) until written to.

Assumptions made, all reversible by changing one line: threshold 256 KiB; handle = inode
number; a file returns inside only at size 0; no cap on the total held outside.

## 2. Suites, mode off and on

Commands: `make B=build-ext2 WADS=$UC_ROOT/bin/doom/wads`, then
`[UCOS_EXT=...] sh tools/test.sh build-ext2` (what `make test` runs), then
`node tools/run.mjs --build=build-ext2 --init=/bin/exttest` and
`node tools/tests/{persist,persist-crash,integ-store,store-full,vfs-tar}.mjs --build=build-ext2`.
Log: `prototype_extfiles_tests.log`.

| Suite | off | on, 256 KiB / 256 KiB chunks | on, 256 KiB / 1 MiB chunks | on, 2 KiB / 4 KiB chunks (stress) |
|---|---|---|---|---|
| kernel (ktest) | 344, 0 failed | 344, 0 | 344, 0 | 344, 0 |
| kernel, `users --admin` | 62, 0 | 62, 0 | 62, 0 | 62, 0 |
| C library | 335, 0 | 335, 0 | 335, 0 | 335, 0 |
| uconf | 66, 0 | 66, 0 | 66, 0 | 66, 0 |
| shell and tools | 250 of 250 | 250 | 250 | 250 |
| sound | 37, 0 | 37, 0 | 37, 0 | 37, 0 |
| network | 89, 0 | 89, 0 | 89, 0 | 89, 0 |
| router | 24, 0 | 24, 0 | 24, 0 | 24, 0 |
| platform (offline) | 27, 0 | 27, 0 | 27, 0 | 27, 0 |
| exttest (new) | 40, 0 | 42, 0 | 42, 0 | 42, 0 |
| persist | 11, 0 | 11, 0 | 11, 0 | 11, 0 |
| persist-crash | 10, 0 | 10, 0 | 10, 0 | 10, 0 |
| integ-store | 7, 0 | 7, 0 | 7, 0 | 7, 0 |
| store-full | 6, 0 | 6, 0 | 6, 0 | 6, 0 |
| vfs-tar | 11, 0 | 11, 0 | 11, 0 | 11, 0 |

The stress column makes nearly every file larger than 2 KiB an outside file, so the ordinary
suites exercise the new paths. The 1 MiB column is from the build before the last one-line
change (the write error path); the other three columns are from the final code.

`exttest` checks, in both modes: growth in odd pieces across the threshold, read back, pread
and pwrite across chunk edges, EFAULT on both directions, truncate down inside a chunk then up
(the cut part reads zero), lseek past the end then write, O_APPEND, a hard link, a file open
after its last name is gone (read and write), truncate to 0 and small again, ftruncate to
1 GiB with reads and a write at the far end, back to 3 bytes, a copied `/bin/sh` run by spawn
and by `exec`, and a copy of `/bin/apt` (293 KiB, over the threshold) that must behave like
the original. Mode on only: the 1 GiB file holds under 8 MiB and gives its blocks back.

One more check by hand, mode on and off: a 2.69 MB file written under `/root` with
`--store`, `sync`, a second boot (same SHA-256; `ExtFiles: 2816 kB` after the read, so the
loaded file moved out), one line appended, `sync`, a third boot: same SHA-256 as the same
bytes made on Linux.

## 3. Memory

Command: `[UCOS_EXT=1 [UCOS_EXT_CHUNK=..]] node --expose-gc prototype_extfiles_mem.mjs
--build=build-ext2 --big`. A shell on the console, one command per stage. "Kernel" is
`memory.buffer.byteLength` of the kernel. RSS and "ArrayBuffers" are Node's
`process.memoryUsage()`. The file is `seq 1 3000000` (20.9 MB, the same as the Chromium
baseline in OPT.md). Two runs per mode; the second differed by at most 1.3 MiB of RSS. Raw:
`prototype_extfiles_mem.jsonl`, `prototype_extfiles_mem2.jsonl` (in the first file the three
"on" lines are all 256 KiB chunks; the label of the third was a mistake of mine).

All figures in MiB.

| Stage | off: kernel | off: RSS | off: RSS after gc | on 256K: kernel | on: RSS | on: RSS after gc | on: ArrayBuffers before / after gc |
|---|---|---|---|---|---|---|---|
| booted | 15.0 | 87.4 | 74.7 | 15.0 | 87.0 | 74.3 | 12.8 / 0.1 |
| 20.9 MB file written | 79.4 | 145.6 | 145.7 | 15.0 | 113.2 | 113.3 | 22.1 / 22.1 |
| file read once (`cat`) | 79.4 | 145.7 | 145.7 | 15.0 | 113.5 | 113.5 | 22.2 / 22.1 |
| `rm` | 79.4 | 145.8 | 145.8 | 15.0 | 113.7 | 113.7 | 22.2 / 0.1 |
| second 20.9 MB file | 79.4 | 145.9 | 145.9 | 15.0 | 113.7 | 113.7 | 22.1 / 22.1 |
| second file cut to 0 (`: > file`) | 79.4 | 145.9 | 145.9 | 15.0 | 113.7 | 113.7 | 22.1 / 0.1 |
| new file, ftruncate to 1 GiB | 1103.4 | 1169.9 | 1169.9 | 15.0 | 113.7 | 113.7 | 0.2 / 0.1 |
| ftruncate back to 0 | 1103.4 | 1169.9 | 1169.9 | 15.0 | 113.7 | 113.7 | 0.1 / 0.1 |
| `rm` | 1103.4 | 1169.9 | 1169.9 | 15.0 | 113.7 | 113.7 | 0.1 / 0.1 |

(The kernel is 15.0 MiB at boot here and 21.5 MiB in the Chromium session of OPT.md: the
Node tools boot a shell on a 640x400 screen, not the desktop.)

Readings.

- Mode on, the kernel's memory does not move at all: 15.0 MiB through every stage. Mode off it
  goes to 79.4 MiB for one 20.9 MB file and to 1103 MiB for a 1 GiB truncate, and stays.
- The chunks are dropped at `rm` and at truncate, but the engine frees them only at a
  collection: 22.2 MiB of ArrayBuffers were still counted after `rm` until the forced
  collection (0.1 after). The script does not measure how long an unforced collection takes.
- Node's RSS does not fall after the collection with the default allocator. The freed
  memory is reused: the second file costs no RSS. With glibc told to keep large blocks
  apart (`MALLOC_MMAP_THRESHOLD_=131072` in the environment of Node), RSS does fall:

| Stage, mode on, `MALLOC_MMAP_THRESHOLD_=131072` | 256K chunks: RSS / after gc | 1M chunks: RSS / after gc |
|---|---|---|
| 20.9 MB file written | 111.8 / 112.0 | 110.5 / 110.6 |
| `rm` | 112.3 / 90.2 | 111.0 / 89.1 |
| second file written | 112.3 / 112.3 | 111.1 / 111.1 |
| second file cut to 0 | 112.3 / 90.3 | 111.1 / 89.3 |
| 1 GiB truncate, back, `rm` | 90.4 / 90.4 | 89.4 / 89.4 |

  So whether the operating system gets the pages back is the allocator's choice, not the
  design's. Chromium allocates ArrayBuffers differently; this was not measured there.
- Peak for one 20.9 MB file: +26 MiB of RSS mode on against +58 MiB off (kernel growth 64.4 MiB,
  not all of it touched).
- Chunk size made no visible difference to these sizes: 64 KiB (350 chunks), 256 KiB (88)
  and 1 MiB (22) all ended within 1.5 MiB of each other.

## 4. Speed

`bin/extbench.c` on a 20 MiB file in `/tmp`: each row is the best of 5 batches inside one run
(8 for the 64-byte rows, 200,000 calls per batch); then 7 rounds, variants alternating
(off, on 256K, on 1M), best run / median run. Wall clock. Load 3.4 to 4.1.
Command: `node prototype_extfiles_speed.mjs --build=build-ext2 --rounds=7`. Raw:
`prototype_extfiles_speed.json`.

| Row | off | on, 256 KiB chunks | on, 1 MiB chunks | median, on 256K against off |
|---|---|---|---|---|
| new file, 64 KiB writes (MB/s) | 5194 / 5033 | 2618 / 2515 | 2681 / 2477 | -50% |
| rewrite in place, 64 KiB (MB/s) | 15260 / 14260 | 13650 / 13320 | 13430 / 13310 | -7% |
| read, 64 KiB (MB/s) | 17240 / 16810 | 13950 / 13710 | 14240 / 13800 | -18% |
| new file, 4 KiB writes (MB/s) | 4188 / 3929 | 7032 / 6457 | 7270 / 6618 | +64% |
| rewrite in place, 4 KiB (MB/s) | 9892 / 9436 | 8166 / 7690 | 7967 / 7708 | -19% |
| read, 4 KiB (MB/s) | 13820 / 13080 | 8870 / 8528 | 8298 / 7719 | -35% |
| pread 64 B, random offset (ns) | 119.8 / 122.9 | 288.4 / 292.4 | 286.9 / 288.8 | +138% (+170 ns) |
| pwrite 64 B, random offset (ns) | 133.3 / 139.9 | 270.7 / 283.5 | 263.6 / 273.3 | +103% (+144 ns) |
| read 64 B, sequential (ns) | 33.8 / 35.0 | 189.8 / 198.7 | 181.3 / 193.4 | +467% (+164 ns) |
| `cat file > /dev/null` (ms, includes starting sh and cat) | 1.65 / 1.71 | 1.89 / 1.93 | 1.93 / 1.96 | +13% |

Readings.

- Each call on an outside file costs about 145 to 170 ns more than on an inside one. That is
  the whole story for small calls (a 64-byte sequential read is 5.5 times slower) and fades as
  the call grows (4 KiB: 19 to 35% slower; 64 KiB: 7 to 18%). It matches the figure already in
  PERFORMANCE.md section 8 (38 ns through the shim, 129 ns through a typed array).
- A new file written in 64 KiB calls is half as fast outside. Written in 4 KiB calls it is
  faster outside than inside. I did not find out why the two differ; candidates are fresh
  zeroed pages for every new chunk against the kernel's doubling copy, and whether dropped
  chunks had been collected and reused by then. Treat both "new file" rows as unexplained.
- 256 KiB and 1 MiB chunks are the same within the spread.

Small-file paths. `sysbench --json`, 5 rounds, alternating, best / median, load 2.9 to 3.4
(`prototype_extfiles_sysb.json`):

| Row | off | on, 256 KiB chunks | on, 1 MiB chunks |
|---|---|---|---|
| getppid (ns) | 10.02 / 10.06 | 10.03 / 11.37 | 10.02 / 10.37 |
| read 64 B /dev/zero (ns) | 35.75 / 36.93 | 35.98 / 42.10 | 35.97 / 38.10 |
| write 64 B /dev/null (ns) | 17.16 / 17.44 | 17.32 / 19.66 | 17.15 / 17.68 |
| pipe (ns) | 68.71 / 69.44 | 69.38 / 78.97 | 69.56 / 71.49 |
| open + close (ns) | 154.5 / 158.6 | 152.6 / 156.9 | 152.5 / 163.6 |
| stat (ns) | 114.1 / 117.6 | 113.2 / 116.9 | 114.9 / 122.7 |
| clock_gettime (ns) | 87.97 / 88.88 | 88.52 / 89.10 | 88.37 / 88.83 |
| spawn + wait (us) | 76.05 / 77.25 | 75.52 / 76.43 | 75.63 / 76.92 |
| spawn sh -c (us) | 108.1 / 109.0 | 106.9 / 108.7 | 107.1 / 107.4 |

The best runs agree within 1%. The medians of the first four rows are 13% worse in the 256 KiB
column, getppid included, which no part of this change touches, and the 1 MiB column (the same
kernel code) does not show it: that is the machine, not the prototype.

Against unmodified main (`.worktrees/live/build-live`, same commit), `fsbench calls /tmp/f`
(a small inside file), 7 alternating rounds, best / median in ns:

| | pwrite 64 B | open + close | stat |
|---|---|---|---|
| main | 110 / 124 | 128 / 137 | 91 / 104 |
| prototype, off | 113 / 128 | 127 / 142 | 91 / 106 |
| prototype, on | 112 / 125 | 127 / 139 | 95 / 102 |

No difference outside the spread. `kernel.wasm`: 149,783 bytes on main, 151,317 here (+1,534).

## 5. What each listed item does in the prototype

| Item | State |
|---|---|
| spawn and exec of a program file | Work for outside files (exttest: copied sh and apt). The host reads the chunks into one buffer first: one more copy of the program than before, for the moment of compiling. |
| compile cache keyed by address | Unchanged. Only image files were ever cached; an outside file is always a written file. |
| mmap-like users | The kernel has no mmap of files (`grep` finds none). `lx` reads files in through read. Nothing to break. |
| persistence, dirty data in batches | Works (5 store suites in 4 settings, and the three-boot check). Each dirty 64 KiB block of an outside file is copied chunk to kernel scratch, scratch to batch, batch to IndexedDB: one copy more than an inside file. |
| files loaded from the store on first use | Work. They are still filled into a kernel block of the full size, then moved out. The kernel's high-water mark therefore still rises by the file's size once, on the load. Not measured. |
| remote files, imported files | Same as the store: fetched into a kernel block, moved out when complete (ktest's remote checks pass in the stress setting). Same high-water remark. |
| `/proc` | Unchanged apart from the two new lines in `/proc/meminfo` when the mode is on. |
| hard links, open while unlinked | Work (exttest). Chunks go when the inode is freed: last link and last descriptor. |
| O_APPEND, pread, pwrite, readv, writev, lseek past the end | Work (exttest, ktest and libctest in the stress setting). They all go through the same two functions. |
| truncate up and down | Work. Down frees whole chunks at once and zeroes the tail of the last. Up costs nothing. |
| `/etc/ucos/persist.conf` and the remote manifest | Read by the kernel through `inode->data` at boot, before anything can be written. If either were ever an outside file at that moment the kernel would read through NULL. Not guarded. |

## 6. Risks and open design points

Facts and trade-offs only; no choice is made here.

1. JavaScript is now in the data path of large files. Measured cost: about 145 to 170 ns per
   call in Node, whatever the size. CLAUDE.md says of the copy shim "No JavaScript in the data
   path either"; this design gives that up for files over the threshold. A program that reads
   a large file 64 bytes at a time through raw system calls is 5 times slower; one that goes
   through stdio buffers (4 KiB or more per call) loses 19 to 35%. Chromium's wasm to
   JavaScript call cost differs from Node's (PERFORMANCE.md section 1 quotes 120 to 330 ns
   for an import call there): not measured here.
2. The host must reach the caller's memory by pid. It uses `procs.get(pid)`, which exists only
   on the main thread host. The worker prototype (`boot/worker-proto`) keeps process memories
   elsewhere; this was not looked at.
3. Threshold. Lower: more files escape the kernel heap (less kernel growth from medium files,
   for example a 200 KiB file doubling to 256 KiB), but more files pay the per-call cost, and
   every file wastes up to one chunk of slack. Higher: fewer files pay, more stays in the
   kernel for good. With 256 KiB, of the programs in the image only `apt` and `doom` would be
   outside if copied. Files never come back inside except at size 0, so a file that shrinks
   to 1 KiB keeps one chunk.
4. Chunk size. Measured: no speed or size difference between 64 KiB, 256 KiB and 1 MiB on a
   20 MB file. What it trades by construction: slack per file (half a chunk on average),
   the granularity of truncate and of sparse holes, the number of objects the engine tracks
   (a 2 GiB file is 8192 chunks of 256 KiB), and how a chunk maps to a storage block (the
   store uses 64 KiB blocks).
5. Release is at a collection, not at `rm`. In Node 22 MiB stayed counted until the forced
   collection. OPT.md (01:44) already studies a collection nudge; the same question applies.
   Whether the operating system gets pages back depends on the embedder's allocator
   (section 3). Chromium was not measured.
6. No cap. The host makes chunks until `new Uint8Array` throws, and the kernel then returns
   ENOSPC. `df` and `statfs` know nothing of outside bytes. A cap (total, or per file) would be
   one comparison in `extWrite`; where the limit comes from is an owner question
   (QUESTIONS 9 already lists "cap file size").
7. Sparse files and persistence. `reg_truncate` marks the whole new range dirty, so a 1 GiB
   truncate of a file in the persistent part would queue 1 GiB of zero blocks for IndexedDB
   (or fail on the quota check first). All sparse tests here were in `/tmp`, which is not
   stored. The store format has no way to say "hole".
8. What persistence would need to gain from this instead of only coping with it: the host
   holds the chunks and also talks to IndexedDB, so dirty blocks could go from chunk to
   storage without entering kernel memory, and a stored file could be loaded straight into
   chunks. Both need the batch format or a second path beside it (the batch today is one
   kernel buffer of up to 8 MiB of data, `BUDGET`), and crash consistency of data against
   metadata would have to be thought through again. Not attempted.
9. A failed write part of the way (no memory for a chunk) is cleaned up by truncating back to
   the size. This path was never exercised by a test.
10. Handles are inode numbers, 32 bits, never reused in one boot. Nothing ties a chunk set
    to a kernel instance; a kernel restart inside one page would need the map cleared.
11. Could OPFS replace the ArrayBuffers later (from reading only, nothing run):
    - On the main thread OPFS is asynchronous (`getFile`, `createWritable`); synchronous
      handles exist only in Workers (PERSISTENCE.md lines 11 to 12). The kernel never
      suspends, so a read of a chunk that is not in memory would have to be park and retry
      (`-ERESTARTSYS`, as `store_need_data` does today for a whole file). Reads and
      positioned writes are safe to retry; the retry rule in CLAUDE.md holds.
    - PERSISTENCE.md section 4 measured main-thread OPFS: rewriting one 64 KiB block of a
      100 MiB file took 722 ms (the swap file) against 3.2 ms in IndexedDB; reading 100 MiB
      back took 0.17 s against 1.8 s. So OPFS from the main thread suits whole-file or
      whole-chunk-file reads, not in-place writes. One OPFS file per chunk would avoid the
      swap-file cost on large files at the price of many small files (not measured).
    - With the kernel in a Worker (PERSISTENCE design b, WORKER-PROCESSES approach D), sync
      handles would make chunk reads and writes synchronous and the ArrayBuffers a cache.
      That is the larger architecture change those documents describe.
    - What the prototype already has that such a design could keep: the handle and chunk
      interface (`read`, `write`, `trunc`, `blocks`), holes, and the kernel holding only the
      size. What it lacks: a notion of a chunk being absent but not a hole, eviction, quota,
      and the two-tab rule (sync handles are exclusive per file).

## 7. Caveats

- Node only (v26.13.1). No Chromium, no Firefox, no page: the page does not
  pass the option, so the mode cannot be switched on in a browser without a small page change.
- Loaded laptop. The first three suite runs (the 1 MiB column among them) ran without the
  load guard: zsh did not split my guard command, the error went to a discarded stream, and I
  saw it only later. Their start loads were 3.3, 3.2, 4.3, 5.2 and 5.4 (the last two above
  the limit of 5). All later steps, the final suites included, used the guard.
- The same zsh trap made my first "1 MiB" and "2 KiB / 4 KiB" runs really 256 KiB / 256 KiB.
  They were rerun correctly; the table in section 2 holds only the correct runs. The log file
  keeps all of them, labelled.
- `build-ext` (the name asked for) was left broken by the session restart in the middle of
  its first build (a program in it failed to start with ENOEXEC although its file was whole;
  I did not find which object was stale). All results are from a clean `build-ext2`.
  `build-ext` was not deleted.
- The speed and memory figures were taken before the last one-line change (the cleanup after
  a failed write, an error path). The suites were rerun after it; the timings were not.
- `extbench` times on the wall clock and its batches are short (a 20 MiB pass is 1.5 to 8 ms).

## 8. Not done

- Any browser measurement (Chromium PSS, the collection delay without forcing, Firefox).
- A cap on kernel growth or on outside bytes.
- Store, remote and import data going straight to chunks (they still pass through a kernel
  block of the full size).
- A guard for the two kernel readers of `inode->data` at boot (section 5, last row).
- `df`/`statfs` accounting for outside bytes.
- Image files over the threshold moving out without being written (they stay in the image).
- The worker-process prototype.
- A test of chunk allocation failure; a test of a sparse file in the persistent part.
- An explanation of the two "new file" speed rows.
- Tuning of the JavaScript copy (for example a wasm copy helper per chunk is impossible
  without one memory per chunk; a cheaper lookup of the caller's memory was not tried).
- Docs in the tree (ARCHITECTURE, STATUS) were not touched: this is not for main.

## 9. Files

All in this directory:

- `prototype_extfiles.md`: this file.
- `prototype_extfiles.diff`: the whole change against `b46a945`, new programs included.
- `prototype_extfiles_tests.log`: every suite run.
- `prototype_extfiles_mem.mjs`, `prototype_extfiles_mem.jsonl`, `prototype_extfiles_mem2.jsonl`: memory stages.
- `prototype_extfiles_speed.mjs`, `prototype_extfiles_speed.json`, `prototype_extfiles_sysb.json`: speed rounds.
