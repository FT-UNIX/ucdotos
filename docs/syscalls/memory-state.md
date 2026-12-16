# Memory: state of the area

**This area is incomplete.** How memory is mapped, managed, collected and recycled is
still being designed. This note gives the exact picture of what exists, so that the design
starts from facts. Nothing here decides that design; the open options in `memory.md`
section 4 are input for it, not choices.

Branch `feat/syscalls-memory` (pull request #79). The kernel's memory model is unchanged:
every process is one wasm memory that only grows. Large files no longer live in kernel
memory: since #73 (`kernel/arena.c`, ARCHITECTURE.md section 18) they keep their contents in
arenas, separate wasm memories that are dropped when empty.

## 1. Owner decisions so far

| Decision | State |
|---|---|
| D1 who keeps a process's memory map | The owner's first answer was **B, the kernel**. A later message put all of mapping under the memory design work, so it is not recorded in `DECISIONS.md`. Open until that is confirmed. |
| D2 allocator and layout | Deferred to the memory design. |
| D3 page size programs are told | Deferred to the memory design. Today it is 64 KiB. |
| D4 to D9 (giving memory back, file and shared mappings, mprotect, malloc, fork copying) | Deferred to the memory design. D9 is mostly answered by what `main` already does (`memory.md` 3.4). |

## 2. What is built and tested

`kernel/mm.c` implements nine calls. They follow Linux's order of checks and its error
codes for 32-bit machines. A process's wasm memory from 64 KiB up to its current size counts
as one private anonymous mapping; the lowest page, [0, 64 KiB), counts as never mapped, as
on Linux. The page size is 64 KiB (`MM_PAGE`).

| Call | Behaviour |
|---|---|
| `madvise` | NORMAL, RANDOM, SEQUENTIAL, WILLNEED and the other hints are accepted and change nothing. DONTNEED zeroes the range through the copy shim's `z()`, which writes only the 4 KiB pages that hold a non-zero byte: untouched pages stay untouched. A long range is split across kernel entries at the end of the time slice. DONTNEED, FREE, COLD and PAGEOUT on a locked page answer EINVAL (the pages before it are advised first); DONTNEED_LOCKED zeroes locked pages too. REMOVE, WIPEONFORK, the GUARD advice, HWPOISON and SOFT_OFFLINE give EINVAL. HUGEPAGE, MERGEABLE and COLLAPSE succeed: an assumption, marked in a comment so it can be reversed. A partly mapped range is advised on its mapped part, then ENOMEM, as Linux. |
| `mincore` | Every page reports resident. A partly mapped range fills the mapped part, then ENOMEM. A range or vector past 4 GiB is ENOMEM or EFAULT first, as Linux's `access_ok`. |
| `msync` | Validates flags and range as Linux, then returns 0. MS_INVALIDATE on a locked page is EBUSY. |
| `mlock`, `munlock`, `mlock2`, `mlockall`, `munlockall` | Validate as Linux and record the locked pages (a sorted list of ranges per process, dropped at exit and exec, not inherited by a fork child). `mlockall(MCL_FUTURE)` locks memory grown later. Nothing is ever swapped, so a lock changes no page; it only stops DONTNEED and the others above. No EPERM and no RLIMIT_MEMLOCK yet (that limit belongs to the processes area). |
| `membarrier` | QUERY and GLOBAL only. |

C library: new `include/sys/mman.h` and `src/mman.c`, with wrappers and `posix_madvise`
(glibc's behaviour: it returns the error number, and DONTNEED is a no-op). `mmap`, the
`MAP_` and `PROT_` names and `MAP_FAILED` are left out on purpose until a design exists.

Shared files touched: one case group in `kernel/syscall.c`; in `kernel/kernel.h` the
prototypes and the fields of `struct proc` for locks, the shim's `z()` and a long DONTNEED's
progress; `proc_attach` takes the fourth shim function (`kernel/proc.c`, `boot/host.mjs`);
exit and exec drop the locks (`kernel/proc.c`, `kernel/fork.c`); `sigtake` counts the
handlers it hands out (`kernel/signal.c`); a section in `abi/abi.h` (numbers and the `MADV_`,
`MS_`, `MCL_` and `MEMBARRIER_` constants); one stale comment in `libc/src/migrate.c`. The
Worker prototype (`boot/worker-proto/ext.mjs`) passes no `z()`: there DONTNEED answers EINVAL.

Tests:
- `bin/mmtest.c`: FILL_MMTEST checks, 0 failed.
- `bin/kfuzz.c`: an opt-in `mm` mode. Its seeds pass with a kernel heap difference of 0, and `kfuzz regress` passes 7 of 7.
- `tools/test.sh`: one line, so `make test` runs mmtest. All suites are green.
- sysparity (cross-system tester, branch `feat/syscall-conformance`): 9 of 14 memory calls matched the Linux kernel exactly before the review fixes. The other 5 are missing.

Docs: `memory.md` (summary, measurements, D1 to D9, the WASM-first review), a row in
`STATUS.md`, a bullet in `ARCHITECTURE.md` section 6, rows in `CLAUDE.md` and
`DEVELOPMENT.md`.

## 3. What is not built

`brk`, `mmap`, `munmap`, `mremap` and `mprotect` answer ENOSYS. There is no new `malloc`.
The sysparity cases for all five calls are written and wait in
`bin/sysparity/memory.c` on the conformance branch. They check the build as soon as it
exists, including these Linux behaviours:
- `munmap` of a range that is already unmapped returns 0.
- `mremap` on an unmapped address gives EFAULT.
- `mmap` ignores unknown flag bits under `MAP_PRIVATE`, but gives EINVAL for them under `MAP_SHARED_VALIDATE`.
- A `MAP_SHARED` mapping sees a later `pwrite` to its file.

Resource limits: there is no `prlimit64` yet. `RLIMIT_AS` could only be enforced through a
memory's declared maximum, which needs programs that import their memory (`memory.md` D1).

## 4. Known problems, measured

| Problem | Numbers |
|---|---|
| `malloc` alignment | pointers come back at 8 mod 16. `max_align_t` needs 16 |
| `malloc` speed under churn | 126 to 138 ms on the churn test. The prototype with boundary tags and bins: 7.9 to 10.6 ms. glibc: 4.3 ms |
| Memory is never given back | wasm memory never shrinks. `pmigrate` costs 0.7 ms plus 0.35 to 0.45 ms per MiB kept, and the old memory returns only when the browser collects garbage: Node kept 217 MiB for 10 s without a forced collection |
| `madvise(DONTNEED)` frees nothing | it zeroes, it cannot release. FILL_DONTNEED_STATE |
| 4 KiB assumptions | Linux software that advises, unmaps or protects 4 KiB-aligned ranges gets EINVAL under 64 KiB pages, and a 4 KiB length advises the whole 64 KiB page (as on Linux with 64 KiB pages) |
| `MADV_DONTNEED` over initialised data | Linux gives back the file's values of a `.data` page; here the page reads as zero (there is no file mapping). Zeroing the C library's own data ended the reviewer's test program |

Fork, for comparison: `host.clone` copies only the 4 KiB pages that hold a non-zero byte
(since #40). FILL_FORK_STATE

Kernel memory for files: before #73, one write at a large offset made the kernel claim
521 MiB from the browser, kept after the file was deleted. With arenas, a file over 256 KiB
keeps only the 256 KiB chunks written (holes stay holes), and an empty arena is dropped, so
that memory goes back to the browser. The arenas hold at most 512 MiB in all (8 of 64 MiB);
past that, what a write does is open (ARCHITECTURE.md section 18).

## 5. Material to reuse or replace

Prototypes only, not wired into the kernel or the C library:
- `tools/bench/malloc/`: an allocator with boundary tags and bins, a stress test and a memory-use test.
- `tools/bench/vmalloc/`: five address-space allocators compared (free list, buddy, bitmap, segfit, slab), plus the cost of copying files eagerly. Run with `sh tools/bench/vmalloc/run.sh BUILD`.
- `tools/bench/wasm-memory.mjs`: resident memory, fill, copy, fork copy, grow and DONTNEED facts for wasm memories.
- `memory.md` section 3 has every number with its load and method.

Contracts with other areas, to keep or replace:
- **Shared segments (agreed with threads and IPC, `memory.md` D6):** one segment object owned by memory: `seg_create`, `seg_attach`, `seg_detach`, `seg_put`, `seg_info`, `seg_on_free`. System V's namespace stays in IPC (`ipc.md` section 6).
- **Threads (`threads.md` section 5):** a per-switch notice keyed by thread group, a `futex_key(addr)` hook so process-shared futexes key by segment and offset, and a task count so `pmigrate` can refuse a process with several threads. Kernel writes into another group's shared segment (`clear_child_tid`, robust lists) must reach the segment's master copy.
- **Processes:** `RLIMIT_AS` and `RLIMIT_DATA` cannot be enforced by the kernel today, because `memory.grow` makes no system call (`processes.md` 5.3). Routing growth through a system call would only be cooperative: the `memory.grow` instruction stays available to every program. What can enforce a limit is the memory's declared maximum (`memory.md` D1).
