# perf: faster system call entry, clock and screen updates; ubench; A/B scripts

- **Branch / worktree:** `feat/performance-pass` in `.worktrees/perf`
- **Owner:** agent finished; the development stream verified
- **State:** committed, PR #10 open
- **Updated:** 2026-11-26 07:05
- **Next step:** owner merges PR #10
- **Waiting on:** owner

## Done so far
- getppid 11.3 -> 10.7 ns best under Node in the development stream's own A/B (agent: 11.8 -> 10.6); write 21.2 -> 17.8; clock_gettime 109 -> 89
- Chromium (agent's numbers): getppid 17.6 -> 13.9 ns, clock_gettime 384 -> 193 ns
- page uploads only the damaged rectangle; pixel check 0 differences (re-run by the development stream at scale 1)
- libc short copies about 3x faster in Chromium; kernel keeps lib/mem.s
- gzip image built by `make dist`, page prefers it

## Needs from others
- kernel: a range-checked copy shim would speed pipe, read, clock_gettime 7 to 17% (proposal, touches kernel/proc.c)
- libc: malloc free walks its whole list (about 55x glibc)

## Assumptions and questions for the owners
- Ship the gzip image (QUESTIONS 4); -Oz (5); time-slice check cost (6)

## Log
### 2026-11-26 07:05
Tracking file created from the agent's report and the development stream's verification.

### 2026-11-26 08:40
Kernel hardening and zoom merged; main is `ddff3da`. The change was re-applied there in `.worktrees/perf-on-main` (one doc conflict, resolved). Tested by the development stream at low priority: ktest 109/109, libctest 290/290, sh-tests 238/238, desktop script 6 screenshots, wm suite 0 failed scripts, pixel check 0 differences in every step. Documentation pass requested from the documents stream.

### 2026-11-26 09:15
Documentation pass by the documents stream done (sizes corrected to the new main, numbers attributed, three open items added to DECISIONS). the git stream committed the tested tree as `ed03037` and opened PR #10. Code finding from the pass: `u32 slice_calls` in kernel/kernel.h is unused since this change.
