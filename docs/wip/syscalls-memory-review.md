# Work in progress: review fixes for the memory calls (PR #79)

State on 2026-12-16: paused on 2026-12-04. The fixes are written; the kfuzz `mm` mode
showed a small kernel heap difference, a guard for it is written but not run, and the last
verification run is left.

Base: the test merge 5a32e4b (main 28d5f5c merged with `feat/syscalls-memory` at 4894404,
which is still the PR head).

## Fixes

- MADV_DONTNEED zeroed memory it never touched (+256 MiB resident for 256 MiB): the copy shim
  gains `z(dst, len)`, which reads each 4 KiB page and writes zeros only where a byte is not
  zero. The kernel calls it per MiB and yields at the end of a slice with -ERESTARTSYS,
  recording how far it got. 256 MiB never touched: 292 to 582 ms and +256 MiB before, 101 to
  263 ms and about -1 MiB after.
- Address 0: the lowest 64 KiB is a hole for every call (ENOMEM, as Linux).
- Locks recorded per process (a list of ranges, merged and split), dropped at exit and exec,
  not inherited by a fork child; MCL_FUTURE supported; DONTNEED, FREE, COLD and PAGEOUT give
  EINVAL on a locked page (checked against Linux's `mm/madvise.c`); `msync(MS_INVALIDATE)`
  gives EBUSY on one.
- `mincore` checks the range and vector first; kfuzz's `mincore` vector has its own buffer;
  `tools/bench/malloc/malloc-bins.c` never takes the last page.
- mmtest 99 checks (was 64), plus `bench dontneed` and `bench fork` modes.
- Docs: `memory.md` (a restored section 4 heading, a new section 11 on the review),
  `memory-state.md` (a private path and session notes removed), ARCHITECTURE.md, STATUS.md
  and the mmtest count in CLAUDE.md. These three belong to the documents session: review
  them before they go in. RLIMIT_AS is documented only, not built (only a declared memory
  maximum can cap a memory; an open owner choice).

## Verified (before the last three edits)

- mmtest: the unfixed tree fails 20, the fixed tree passes 99/99.
- `make dist` 0 warnings; `make test` every suite passes; sh-posix 871/871; ktest, forktest
  and mmtest under three arena settings; kfuzz 105 and regress pass.
- **Failed: kfuzz `mm` mode, kernel heap difference 96 bytes (seed 105) and 48 bytes (seed
  7001).** Likely cause: a process killed inside its own call can still call mlock after its
  exit freed the lock list. A guard (`state != P_RUN` returns -ERESTARTSYS) is written, not
  run.
- Hot-path A/B, 12 runs: every median within about 1 %.

## Written after those runs, not tested

- The restart fix for a signal handler running between DONTNEED rounds (progress was stuck
  at about 1 MiB per round).
- The lock list is not rebuilt when nothing changes.
- The dead-process guard above.
- The mmtest bench calls `munlockall` first (the old DONTNEED bench figure of 64 ns came from
  EINVAL calls and is invalid).

## Left to do

1. Full verification: dist warnings, `make test`, sh-posix, three arena settings, kfuzz 105,
   `mm` mode for seeds 105 and 7001 to 7003 (heap difference must be 0), regress, benches,
   fork and DONTNEED timed alternating against the unfixed tree.
2. Fill the `FILL_` placeholders in `memory.md` (3.4, 3.12, D2, D9, section 11) and
   `memory-state.md`, the test table, the STATUS evidence column.
3. Final report: corrected PR-text sentences, D1 to D9, mmtest to TEST_PROGS after #78 (and
   both bench `run.sh` scripts need `$B/test`).

Fork cost, measured but not yet alternating: in UC.OS resident memory is about +9 MiB in both
builds; `fork_call` took 91 to 176 ms fixed and 53 to 58 ms unfixed, on a loaded machine.
