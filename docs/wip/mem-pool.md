# Prototype: recycled process memories (measurement only)

Written 2026-12-01 01:43 WET. Tree: detached worktree `.worktrees/mem-pool` at `b46a945`
(origin/main). Nothing was committed, pushed or sent. This is not for the main branch. It
states what was measured and lists the choices that stay with the owners; it recommends nothing.

## What was built

1. `Makefile`: `MEMIMPORT ?= 1` adds `-Wl,--import-memory` to `ULDFLAGS`. Every program then
   imports `env.memory` and no longer exports one. Stack-first is kept. `MEMIMPORT=0` is main's link.
2. `boot/host.mjs` (the only host file touched):
   - `memImport(bytes)` reads the import section once per compiled module to know whether the
     program imports a memory and with what minimum. A program that defines its memory (main's
     link, or one made by `cc`/`ld` inside the OS) runs as before and is never pooled.
   - `takeMemory` gives a pooled memory (last in, first out), zeroed over its whole current
     size, grown to the program's minimum if smaller, or makes a new one.
   - `release` puts a memory back when BOTH hold: the process's stack has ended (the promise
     in `run` settled) and its copy shim is out of the kernel's table. Not before.
   - A reaped and unwound process has its three table slots set to null. An exec or migrate's
     old instance is detached when the new shim overwrites the slots.
   - Pool limits: 32 memories, 64 pages each; a larger memory is dropped.
   - Switches (environment in Node, `?pool=` and so on in a page, the page side NOT tested):
     `UCOS_POOL=0` new memory per process, `1` pool with `Uint8Array.fill(0)` (default in this
     tree), `2` pool with a wasm scan that fills only 4 KiB pages holding a non-zero byte;
     `UCOS_POOL_NOZERO=1`, `UCOS_POOL_DETACH=1`, `UCOS_POOL_STATS=1`, `UCOS_POOL_MAX`, `UCOS_POOL_PAGES`.
3. `libc/src/malloc.c`: an optional variant behind `make MALLOCFIX=1` (off by default). See
   "The page ratchet" below. It was added because of a finding, it was not in the brief.
4. `bin/stalecheck.c`: a test program for stale data.

Three builds, same tree, same host file:

| Build | Command |
|---|---|
| `build-pool` | `make B=build-pool WADS=$UC_ROOT/bin/doom/wads` |
| `build-pool-base` (main's link) | `make B=build-pool-base MEMIMPORT=0 WADS=...` |
| `build-pool-mfix` | `make B=build-pool-mfix MALLOCFIX=1 WADS=...` |

`build-pool-base/bin/sh` is byte-identical to `.worktrees/live/build-live/bin/sh` (`cmp`).
With `--import-memory`, `true` goes from 2,749 to 2,790 bytes, `sh` from 140,131 to 140,173,
`lx` from 173,178 to 173,221. Declared minimums: `true` 17 pages, `forktest` 18, `lx` 23, `doom` 24.

## 1. Does the system still work

`UCOS_POOL=N nice -n 19 make B=BUILD [MEMIMPORT=0|MALLOCFIX=1] WADS=... test`, one after the
other, 01:28 to 01:32, load 4.1 to 4.9. Full output: `prototype_pool_tests.log`.

| Suite | import, pool ON (fill) | import, pool OFF | import, pool ON (page scan) | import + malloc variant, pool ON | main link, prototype host |
|---|---|---|---|---|---|
| kernel (344) | 0 failed | 0 failed | **1 failed** | 0 failed | **1 failed** |
| kernel, admin (62) | 0 failed | 0 failed | 0 failed | 0 failed | 0 failed |
| C library (335) | 0 failed | 0 failed | 0 failed | 0 failed | 0 failed |
| uconf (66) | 0 failed | 0 failed | 0 failed | 0 failed | 0 failed |
| shell (250) | 250 passed | 250 passed | 250 passed | 250 passed | 250 passed |
| sound (37) | 0 failed | 0 failed | **1 failed** | 0 failed | 0 failed |
| network (89) | 0 failed | 0 failed | 0 failed | 0 failed | 0 failed |
| router (24) | 0 failed | 0 failed | 0 failed | 0 failed | 0 failed |
| platform (27) | 0 failed | 0 failed | 0 failed | 0 failed | 0 failed |

The three failures, stated plainly:
- I reran `ktest` three times in each of the two failing configurations (and three times with
  pool fill). Eight of nine runs had 0 failed. One run of the main-link build failed "a spinning
  process is preempted (parent sleeps 40 ms, wakes on time)". `docs/STATUS.md:61` lists that
  check as sensitive to load. The check that failed in the page-scan run of the suite was not
  captured (the test script keeps only the last line). I assume it was the same one; not proven.
- I reran the sound suite three times with `UCOS_POOL=2`: 37 checks, 0 failed each time. The
  failing check of the first run was not captured. Commit `66699a9` mentions an intermittent
  sound check. Not proven to be that one.

Other runs with pooling, all on `build-pool`:
- `--init=/bin/forktest`: 17 checks, 0 failed in modes 0, 1 and 2. In mode 1: 65 memories made,
  124 reused.
- `--init=/bin/clonetest --args=...`: `basic`, `loop 100` (sum 100; 3 made, 98 reused), `fill`
  (62 then EAGAIN, reaped 62; 32 pooled, 30 dropped because the pool was full), `pipe`,
  `migrate 64 1` and `migrate 2 1` ("state intact") in modes 0, 1 and 2.
- Migrate taking its new memory from the pool: `/bin/true; /bin/true; clonetest migrate 1 1;
  clonetest basic` under `sh`: "state intact", 4 reuses. Run once.
- `lx` (23 pages) started on a recycled 17-page memory that the host grew: it printed its usage
  text and exited 2, as with the pool off. No Linux guest was run (see "Not done").
- A program compiled inside the OS (`cc -o a a.c; ./a`) defines its memory: ran, exit 7, twice,
  counted as "defined", never pooled.
- `node tools/shot.mjs --build=build-pool --script=tools/tests/desktop.mjs` with pool on: six
  screenshots written. I looked at one (`04-htop.png`): desktop, terminal, htop and the key
  list drawn. The other five were not looked at.

## The page ratchet (found while testing)

`malloc`'s first call always grows the memory by at least one page, then also claims the gap
below (`libc/src/malloc.c`, `grow`). `crt0` calls `malloc` for `argv`. So today every process
runs at 18 pages, not 17, and with recycling every reuse adds one page to the memory:

| 2,000 starts of `/bin/true`, pool on | memories made | dropped (over 64 pages) | pages zeroed in total | per reuse |
|---|---|---|---|---|
| malloc as on main | 43 | 41 | 80,030 | 40.9 pages |
| malloc variant (`MALLOCFIX=1`) | 2 | 0 | 33,983 | 17.0 pages |

The variant: the first request takes the room already between `__heap_base` and the end of
memory and grows only if that is too small. It changes the C library for every program, so it
is the owners' choice, not part of the pooling idea. Both sides are measured below.

## 2. Major collections and time, 2,000 starts under Node

Command per run (driver: `prototype_pool_gcbench.mjs`, raw data `prototype_pool_gc.json`):

```
UCOS_POOL=N UCOS_POOL_STATS=1 node --trace-gc tools/run.mjs --build=BUILD --init=/bin/sh \
  --input='i=0; while [ $i -lt 2000 ]; do /bin/true; i=$((i+1)); done\nexit\n'      (or: sh -c :)
nice -n 19 node gcbench.mjs 6 2000 gc.json
```

Six rounds, the seven arms alternating inside each round, 01:34 to 01:35, load 4.57 to 5.99.
Wall time is the whole Node process, boot included. The same command with 0 starts took 141 to
160 ms best, 156 to 190 ms median, in every arm, with 0 major collections. "Mark-Compact" is the
count of such lines; "ms in them" is the sum of their pause figures (median of rounds).

`/bin/true`, 2,000 starts:

| Arm | Wall best / median (ms) | Mark-Compact per round | ms in them | Scavenges |
|---|---|---|---|---|
| defined memory (main's link) | 810 / 885 | 28, 27, 27, 31, 28, 28 | 66.0 | 2 |
| imported, pool off | 796 / 872 | 28, 27, 28, 29, 27, 27 | 65.3 | 2 |
| imported, pool on, fill | 953 / 1095 | 3, 3, 3, 3, 3, 3 | 9.3 | 6 to 7 |
| imported, pool on, page scan | 944 / 984 | 4, 4, 4, 4, 4, 4 | 11.9 | 5 to 7 |
| imported + malloc variant, pool off | 753 / 795 | 27, 28, 29, 28, 27, 28 | 60.9 | 2 |
| imported + malloc variant, pool on, fill | 568 / 686 | 3, 3, 3, 3, 3, 3 | 10.4 | 7 to 8 |
| imported + malloc variant, pool on, page scan | 603 / 675 | 3, 3, 3, 3, 3, 3 | 10.4 | 6 to 8 |

`sh -c :`, 2,000 starts:

| Arm | Wall best / median (ms) | Mark-Compact per round | ms in them | Scavenges |
|---|---|---|---|---|
| defined memory (main's link) | 922 / 938 | 28, 29, 30, 30, 29, 31 | 75.0 | 2 |
| imported, pool off | 921 / 1101 | 32, 31, 28, 31, 30, 33 | 86.8 | 2 |
| imported, pool on, fill | 1046 / 1185 | 5, 6, 6, 6, 7, 7 | 27.6 | 6 to 7 |
| imported, pool on, page scan | 1061 / 1137 | 7, 6, 7, 7, 7, 7 | 22.3 | 6 to 7 |
| imported + malloc variant, pool off | 872 / 1023 | 33, 30, 31, 33, 33, 30 | 91.8 | 2 |
| imported + malloc variant, pool on, fill | 628 / 760 | 5, 5, 5, 6, 5, 5 | 17.8 | 6 to 8 |
| imported + malloc variant, pool on, page scan | 718 / 856 | 6, 5, 6, 5, 6, 5 | 17.9 | 6 to 8 |

What the figures say:
- Pooling takes major collections from about 28 to 3 (`true`) and about 30 to 5 or 6 (`sh`).
  Importing the memory without pooling changes nothing measurable.
- With malloc as on main, pooling makes the run SLOWER: 953 / 1095 against 810 / 885 ms. Each
  reuse zeroes 41 pages on average instead of 17 (the ratchet).
- With the malloc variant, pooling is faster: 568 / 686 against 753 / 795 ms for `true` (same
  build, pool off), 628 / 760 against 872 / 1023 ms for `sh`. Less the 150 ms of boot, that is
  about 0.21 against 0.30 ms per start for `true` on the best runs.
- The time saved (about 185 ms best for `true`) is more than the collection pauses saved
  (about 50 ms). The rest is presumably the cost of making and first touching 2,000 memories; I
  did not measure that split.
- The page scan is not better than a plain fill here. It makes a wasm instance per reuse.
- The brief expected about 22 major collections; measured 27 to 31 on the main link.

## 3. sysbench spawn rows

Command per run: `UCOS_POOL=N node tools/run.mjs --build=BUILD --init=/bin/sysbench --args=--json`
(the same call `tools/bench/ab.mjs` makes for `docs/PERFORMANCE.md` section 1; `ab.mjs` itself
compares two trees and cannot set an environment variable per side, so I used
`prototype_pool_sysb.mjs`). `nice -n 19 node sysb.mjs 8 sysb.json`: 8 rounds, 7 arms
alternating, 01:36 to 01:41, load 3.77 to 5.56. Raw data `prototype_pool_sysb.json`.
Microseconds, best / median of the 8 runs. "value" is sysbench's best batch of a run, which
hides collections; "average" is over all batches of the run and shows them.

| Arm | spawn + wait `/bin/true`, value | same, average | spawn + wait `sh -c :`, value | same, average |
|---|---|---|---|---|
| defined memory (main's link) | 113.0 / 116.5 | 247.7 / 264.8 | 164.3 / 167.9 | 312.2 / 349.8 |
| imported, pool off | 121.4 / 122.5 | 262.0 / 279.0 | 172.6 / 180.1 | 321.3 / 367.7 |
| imported, pool on, fill | 146.2 / 153.9 | 344.0 / 374.3 | 208.3 / 210.4 | 419.9 / 478.2 |
| imported, pool on, page scan | 147.4 / 156.8 | 345.4 / 381.6 | 208.7 / 221.5 | 420.3 / 428.0 |
| imported + malloc variant, pool off | 113.3 / 116.4 | 252.8 / 272.4 | 167.4 / 172.6 | 334.0 / 362.2 |
| imported + malloc variant, pool on, fill | 102.9 / 105.4 | 155.9 / 176.8 | 133.0 / 136.2 | 181.6 / 214.0 |
| imported + malloc variant, pool on, page scan | 130.4 / 132.0 | 178.1 / 183.2 | 163.9 / 165.5 | 216.7 / 229.7 |

- Same picture as part 2. Pool on with main's malloc: 30% slower on the value row. Pool on
  with the malloc variant and fill: 9% faster on the value row (102.9 / 105.4 against 113.0 /
  116.5), 33 to 37% lower on the average row (155.9 / 176.8 against 247.7 / 264.8).
- "Imported, pool off" is 5 to 7% above main's link on the value rows, but the malloc-variant
  build with the pool off is level with main. I cannot tell from this whether importing costs
  something that the malloc variant gives back, or whether it is noise between builds.
- The cold first batch (first 200 calls) shows no pattern: 3.2 to 3.9 ms best for `true` in all arms.
- The other rows (`getppid` 14.2 to 14.8 ns, pipe 96 to 103 ns, open + close 220 to 233 ns)
  show no difference between arms.

## 4. Correctness risks

**Stale data.** `stalecheck write` fills 256 KiB of heap and 600 KiB of stack and leaves a text
marker; `stalecheck scan`, the next process, counts non-zero bytes before using the memory.
Command: `UCOS_POOL=1 [UCOS_POOL_NOZERO=1] node tools/run.mjs --build=build-pool --init=/bin/sh
--input='stalecheck write; stalecheck scan; echo rc=$?\nexit\n'`.

| Case | Pages seen | Non-zero bytes, stack region | Non-zero bytes, heap region | Text found |
|---|---|---|---|---|
| main's link | 18 | 0 | 25 | none |
| pool off | 18 | 0 | 25 | none |
| pool on, fill or page scan | 26 | 0 | 25 | none |
| pool on, zeroing skipped | 24 | 352,351 | 262,171 | "SECRET-OF-THE-PREVIOUS-PROCESS" |

The 25 bytes are the scanner's own start-up allocations (same on a new memory). So zeroing is
required, and a recycled memory can carry another user's data to the next process if any path
skips it. The zeroing is the only thing between two users' processes.

**The memory is larger than the program asked for.** The scanner got 26 pages where a new
process has 18. A recycled memory keeps its largest size (up to the 64-page limit), so
`/proc/meminfo`, `sysinfo` and `procinfo` report more per process, and a program that reads
`memory.size` at start sees a size that depends on the previous tenant. The suites passed with
that; no program was found that breaks. With the malloc variant the scanner saw 22 pages after a
writer of 22: the size still carries over.

**Different initial sizes.** A pooled 17-page memory is grown to the program's minimum (`lx` 23,
`doom` 24, `forktest` 18). Tested only by starting `lx` (usage text) and by `forktest`. A memory
that grew past 64 pages (an `lx` guest window, a terminal with its fonts, 94 pages or more per `ucos_fit.md` part 1) is
dropped, as today. Programs with a declared maximum are never pooled (none exist in the image).

**Fork (pclone) and pmigrate.** The child or the new instance takes only a pooled memory no
larger than the source, then grows to the same size, so sizes match as on main. The clone
copier skips zero pages of the parent on the grounds that the child is zero: true only because
the pooled memory was zeroed. With zeroing skipped a forked child would keep stale pages; not
run. `forktest` 17 of 17 with 124 reuses; `clonetest` as listed in part 1.

**When a memory may be reused.** Two facts in the code set the rule used here:
- `kernel/proc.c` (`proc_free`): "a process killed inside its own call with no parent to wait
  for it is freed at once but runs until it next blocks". So the kernel still copies through a
  reaped process's shim. The memory cannot go back at `reap`.
- After `exec` or `pmigrate` the old instance still runs from the return of the system call to
  its `block()`. The memory cannot go back at `exec` either.
So the prototype releases at the end of `run` and only once the shim is out of the table. If
that rule were wrong somewhere, two processes would share a memory. The suites did not show
it; that is not a proof.

**Table slots.** Confirmed from the counters: with the pool off, the shim of a dead process
stays in the kernel's table until the slot is reused (in `forktest`, 63 of 189 memories were
still attached at the end; note 2 of `ucos_fit.md` inferred this). With the pool on, the
slots are set to null once the process is reaped and unwound (2,000 of 2,000 in the loop). A
kernel call through a stale slot would then trap inside the kernel instead of reading a dead
memory. None happened in any run.

**Paths not exercised:** an `exec` whose new program fails to load (the old memory then stays
attached until the slot is reused, as on main); a clone or migrate that fails half way; the
pool under the worker prototype.

**Worker prototype.** Not run. Read only: `boot/worker-proto/worker.mjs:63-65` instantiates with
`{ host }` alone and reads `inst.exports.memory`, so a program linked with `--import-memory`
would not start there. `tools/worker-proto/proto.mk` passes its own `ULDFLAGS` on the make
command line, which overrides the `+=` added here, so its builds would keep a defined memory.
`tools/bench/spawncost.mjs:49,53` also reads `exports.memory` and would need the same change.

**Live memories in Chromium.** Not measured. From `experiments.md` (114 live memories per
page): a pool of 32 holds up to 32 of them for good. Whether that matters next to dead
memories waiting for a collection was not tested.

## 5. The diff and how to reverse it

```
 Makefile          |  11 ++++
 boot/host.mjs     | 159 +++++++++++++++++++++++++++++++++++++++++++++++++-----
 libc/src/malloc.c |  13 +++++
 3 files changed, 171 insertions(+), 12 deletions(-)
 plus the new file bin/stalecheck.c (46 lines)
```

Full diff (new file included): `prototype_pool.diff` in this folder.

To reverse: everything lives in the worktree `$UC_ROOT/.worktrees/mem-pool` and its
three build directories (`build-pool`, `build-pool-base`, `build-pool-mfix`). No other tree was
touched. `git -C .worktrees/mem-pool checkout -- Makefile boot/host.mjs libc/src/malloc.c` and
removing `bin/stalecheck.c` gives back `b46a945`. I deleted nothing; removing the worktree is
left to whoever owns the cleanup. Without touching files: `make MEMIMPORT=0` builds main's
programs, and `UCOS_POOL=0` turns the pool off at run time.

## Caveats

- One laptop, 8 threads, in use by other sessions: load 3.8 to 6.0 during the timed runs.
  Everything ran under `nice -n 19`, one job at a time. Absolute times are pessimistic; the
  comparisons come from alternating runs.
- Node 26.13.1 only. clang and wasm-ld 23.1.5. No browser was run: not Chromium, not Firefox.
  The collection schedule of a browser tab can differ from Node's.
- The workloads are loops that start one short process at a time. The pool never held more
  than 2 memories in them. A desktop session with many live processes was not measured.
- Wall times include Node start and boot (about 150 ms).
- Medians of 6 or 8 runs are the mean of the two middle values.

## Not done

- No browser measurement, and the `?pool=` page switch was never exercised.
- No Linux guest under `lx` with pooling (the guest images need files outside the repository).
- The component suites (terminal, window manager, editor, htop, fetch, Doom, cc, package
  manager, persistence) were not run. Five of the six desktop screenshots were not looked at.
- The two suite failures were not traced to a named check in the failing run itself.
- No "zero only what was touched" beyond the 4 KiB page scan. Tracking the high-water mark of
  the stack would need help from the program or the kernel; not tried.
- Memory use of the Node process (RSS) with and without the pool was not measured.
- `docs/` in the worktree was not updated: the prototype is not meant to be merged.

## Open choices for the owners (no recommendation)

- Whether programs should import their memory at all (it changes the contract with `bin/ld`,
  the worker prototype and `spawncost.mjs`).
- Whether `malloc`'s first request should use the room already there. Without it pooling
  measured slower than main; with it, faster. It also changes every process from 18 to 17 pages.
- Pool size and page limit (32 and 64 here, picked from the brief, not tuned).
- Whether clearing a dead process's table slots is wanted by itself (`UCOS_POOL_DETACH=1`
  does it with the pool off; not measured separately).
