# Work in progress: review fixes for the process calls (PR #82)

State on 2026-12-16: paused on 2026-12-04. All 7 findings fixed and verified; three small
follow-ups from the re-review are written but their test run was stopped (machine memory).

Base: the test merge 7a5ee27 (main 28d5f5c merged with `feat/syscalls-processes` at
e93861a). The PR branch has moved since (797eb0f, a research commit by its author).

## Fixes

1. `times()` stood still in a loop without calls: it reads the clock once per call (about
   42 to 115 ns per call under Node).
2. Orphans were handed to a dead subreaper: `proc_exit` reparents in one pass and sends the
   parent-death signals in a second.
3. pdeathsig and dumpable survived setuid: `set_ids()` wraps the eight set*id calls and
   clears both when euid, egid, fsuid or fsgid changes, as Linux's `commit_creds`; exec sets
   dumpable from the ids.
4. RLIMIT_NICE unlimited acted as 0: compared unsigned.
5. `waitid` with only zombies blocked under WSTOPPED or WCONTINUED: a zombie counts only with
   WEXITED.
6. `sched_setscheduler` returned the old policy: returns 0.
7. `ru_nvcsw` counted waits that did not happen: counted where the host really parks.

## Fit for WASM

- `sched_rr_get_interval` still says 8 ms, documented as the least a run lasts (the slice is
  checked every 256th call).
- RLIMIT_STACK is read from the program: the kernel walks the wasm sections for the stack
  size at spawn and exec (all 125 programs give 1 MiB; a binary linked with
  `-z stack-size=131072` gives 128 KiB).
- Limits kept in 32 bits as 32-bit Linux does (4 GiB and above reads back as infinity);
  `struct proc` 3,168 to 3,040 bytes.
- Docs: memory ceilings (4 GiB memory, under 2 GiB per call, RLIMIT_AS and RLIMIT_DATA not
  enforced, `ru_maxrss` is linear memory); the withdrawn speed claims named, new A/B tables.

## Verified (Node, 2026-12-04)

- proctest 122 checks (126 with `--admin`), was 102; the unfixed tree fails 15 of 122.
- `make dist` 0 warnings; `make test` all 11 suites pass; sh-posix 871/871; forktest 19/19;
  kfuzz seed 105 pass; ktest 358/358 under three arena settings.
- Hot path: `syscall_pid` compiles to the same instructions apart from the slot size; read
  64 B is 3 to 6 % slower on its best batch, and the difference follows the image, not the
  kernel code (a padded build and a `PROGS=sysbench` image both give the old figure).

## Written but not yet tested (re-review lows)

- `res_program` clamps the soft limit to the hard one.
- `stack_size` returns 0 when the program has no active data.
- prlimit64 refuses soft above hard before narrowing to 32 bits.
- With new proctest checks. Next step: rebuild, run proctest and `make test`.

## Left to do

- The test run above; then the final hand-over.
- When PR #78 lands: proctest goes to TEST_PROGS.
- Documents: the proctest count (102 to 122) in CLAUDE.md, DEVELOPMENT.md and STATUS.md;
  ARCHITECTURE.md on the per-program RLIMIT_STACK. Assumptions to record in DECISIONS.md
  section 2: limits in 32 bits; the RLIMIT_STACK hard limit; `sched_rr_get_interval` 8 ms.
- Not verified: Chromium, Firefox, lx guests, programs linked by the in-OS `ld`.
