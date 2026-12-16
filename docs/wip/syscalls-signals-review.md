# Work in progress: review fixes for the signal calls (PR #81)

State on 2026-12-16: paused on 2026-12-04. All findings fixed and the suites pass; one
benchmark (A/B of the delivery path) and the final report are left.

Base: the test merge 22464d3 (main 28d5f5c merged with `feat/syscalls-signals` at b4f720a).
The PR branch has moved since (5c3e773, a docs commit by its author).

## Fixes, per review finding

1. `sigwait_set` stayed set after EINTR: cleared when a handler is about to run.
2. Nested delivery left the temporary mask: the saved mask moves into `struct sigtake`
   (`SIGTAKE_HELD_MASK`) and is put back on EINTR or resume.
3. `sleep` and `nanosleep` returned early with `rem` unwritten: the kernel sets the sleep
   deadline and `rem` address before blocking and writes `rem` on EINTR. `sleep()` returns
   whole seconds left, truncating as current glibc does.
4. `tkill` and `tgkill` dropped the signal on a full queue: now EAGAIN (`sig_send` returns
   int).
5. A forged `SI_TIMER` could be sent from a program: `sig_send_timer()` sets a kernel-only
   mark; `sig_on_dequeue` is called only for marked signals.
6. `sigtimedwait` gave EINTR while a waited signal was pending: the waited set wins; the
   handler runs at the next call (a documented difference from Linux).
7. `sigaltstack` inside an `SS_AUTODISARM` handler: on-stack status inferred from the stack
   pointer, the saved stack restored on return, as Linux's `restore_altstack` does.
8. `sigtake` at the slice check: a non-kicked sigtake runs the ITIMER_REAL check; a kicked
   one returns at once without a clock read.

## Fit for WASM

- Host timer: delays rounded up, an early fire is armed again. Node: 1.5 ms sleeps 2.31 to
  2.17 ms.
- Real-time queue: slabs of 32 entries, one ring per signal number, O(1) per entry. Heap for
  a full quota 49,152 to 33,792 bytes; taking 512 entries queued behind 512 of another number
  2.01 to 0.15 ms.
- `ucontext` in Linux's field order. `SI_QUEUE`: the kernel fills `si_pid` and `si_uid`.
- Docs: a WASM stack overflow traps (no SIGSEGV); the alternate stack has no guard.

## Verified

- sigtest 82 checks: the unfixed tree fails 14, the fixed tree 0.
- `make dist` 0 warnings; `make test` all 11 suites pass; sh-posix 871/871; forktest 19/19;
  kfuzz seed 105 (20,000 calls) and the 7 regress seeds pass; sigtest fuzz seeds 21, 22 and
  24 at 200,000 calls pass with heap difference 0. The last run covered the final code.

## Left to do

1. A/B of the delivery path, base against fixed, with timeouts on each run. Earlier figures:
   kill(self) plus handler 451 to 484 ns before, 567 to 694 ns after; the last change (kicked
   sigtake returns at once) is meant to remove that cost. Add the figures to
   `docs/syscalls/signals.md` section 4. Note: the unfixed tree's `sigbench signals` once hung
   for about 7 hours (it had run 4 times cleanly before); not investigated.
2. Optional: the short-timeout measurement in Chromium.
3. Interfaces the time branch (#83) depends on:
   `int sig_send_timer(p, sig, const struct ksig *)`;
   `struct ksig { s32 code; u32 w[3]; u32 ktag; }` (ktag is kernel-only, 0 for every other
   send, handed back in `sig_on_dequeue(p, sig, struct ksig *)`); `sig_send` and
   `sig_send_info` return 0 or -EAGAIN; `rem` is written through `cur->sleep_until` and
   `cur->left_uaddr` set before `block_nr`.
4. When PR #78 lands: sigtest, sigbench and sigbenchf go to TEST_PROGS.
5. Documents: ARCHITECTURE.md ("one kernel heap block each") and the sigtest count (65 to 82)
   in STATUS.md and DEVELOPMENT.md.
