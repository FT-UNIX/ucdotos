# kernel: 40 kernel bug fixes, 109 self-test checks, the kfuzz fuzzer

- **Branch / worktree:** `fix/kernel-hardening` in `.worktrees/kernel`
- **Owner:** agent finished; the development stream verified
- **State:** merged (#8, `ddff3da`)
- **Updated:** 2026-11-26 07:05
- **Next step:** owner merges PR #8 (https://github.com/42-UNIX-CLUB/ucdotos/pull/8)
- **Waiting on:** nothing

## Done so far
- 40 bugs fixed (4 could hang or trap the machine); inode reference counts; ktest 66 -> 109
- `bin/kfuzz.c` with 7 kept regression seeds (`--args="regress"`)
- the development stream re-ran on a fresh build: ktest 109/109, libctest 290/290, sh-tests 238/238; regress passed 2 of 3 runs (one run: seed 105 left 144 bytes and one name, not reproduced)
- ktest count updated in CLAUDE.md and docs/DEVELOPMENT.md

## Needs from others
- nothing

## Assumptions and questions for the owners
- One unexplained kernel trap, seed 306, seen once (QUESTIONS 10 relates)
- ktest time-slice check fails under load (QUESTIONS 7)
- One call can grow kernel memory by 2 GiB (QUESTIONS 9)

## Log
### 2026-11-26 07:05
Tracking file created from the agent's report and the development stream's verification.

### 2026-11-26 07:20
the git stream committed the 15 files as `6927f7f`, rebased cleanly onto `45d2602`, pushed, opened PR #8. Checked by the development stream with gh: open, mergeable, 15 files, 1 commit, no attribution lines.

### 2026-11-26 07:40
Merged by the owner as `ddff3da`. Stream closed.
