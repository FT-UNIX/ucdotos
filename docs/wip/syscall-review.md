# System-call pull requests: review in progress (saved 2026-12-16)

This is unfinished review work, saved before a disk cleanup. It covers the
system-call pull requests #79 to #86 and #77, and round 4 of the web engine
pull request #74. Nothing here is merged or decided.

## How the review works

- Each pull request branch is merged onto `main` (28d5f5c) as a test merge,
  and that merged tree is built and tested. Doc conflicts were resolved by hand
  for the test only.
- Two reviewers read each merged tree, one for correctness and one for how
  well the code fits WebAssembly as the machine. The second one looks at:
  host-timer sleeps for short waits, calls that retry from the start, kernel
  memory that never shrinks, i32 arguments, every use of `i->data` on large
  files (`IS_ARENA`), and size and speed.
- Findings go back to the author, who fixes them. The fixed tree is tested and
  reviewed again before it is pushed to the pull request's own branch.

The test merges are saved as branches:

| Branch | Merge of main and | PR | Notes |
|---|---|---|---|
| `wip/sysrev-merge-signals` | b4f720a | #81 | clean merge |
| `wip/sysrev-merge-processes` | e93861a | #82 | CLAUDE.md resolved |
| `wip/sysrev-merge-time` | db24f14 | #83 | CLAUDE.md, DEVELOPMENT resolved; DECISIONS rows renumbered 42 to 46 for the test only |
| `wip/sysrev-merge-memory` | 4894404 | #79 | CLAUDE.md resolved |
| `wip/sysrev-merge-files` | a4d26dc | #84 | CLAUDE.md, DEVELOPMENT, STATUS resolved; `kernel/tty.c` keeps main's code plus `t->sid = cur->sid;` for the test only. The fix must drop `sid`. |

Since then, `feat/syscalls-signals`, `feat/syscalls-processes` and
`feat/syscalls-time` have moved on the remote: 5c3e773, 797eb0f and d81e93c.
The review results below are for the commits in the table.

## Test results on the merged trees

The same steps ran on every tree:

- `make dist`, with the warning count and image sizes;
- `make test`;
- the terminal's basic and apps suites;
- the desktop screenshots;
- `make-tests`, `sh-posix` and `forktest`;
- `ktest` with `UCOS_ARENA` unset, `0` and `2,4,32768,8,64,2048,50`;
- `kfuzz 105 20000 p=4 noktest`.

| Tree | kernel.wasm | initrd.tar.gz | Result |
|---|---|---|---|
| main 28d5f5c (reference) | 163,489 with #74 merged | | |
| signals | not recorded here | | all passed |
| processes | 170,512 | 5,344,428 | all passed; proctest 102 checks |
| time | 173,979 | 5,429,355 | all passed; timetest 116 checks |
| memory | 164,481 | 5,396,119 | all passed; mmtest 64 checks |
| files | 178,359 | | build passed with 0 warnings; the tests were stopped when the machine ran low on memory |

Suite counts on every finished tree:

| Suite | Result |
|---|---|
| ktest | 358 checks, 0 failed |
| ktest (session entitled to administration) | 62 checks, 0 failed |
| libctest | 335 checks |
| uconftest | 66 checks |
| sh-tests | 253 checks |
| audiotest | 37 checks |
| nettest | 89 checks |
| routertest | 24 checks |
| platform-local | 27 passed |
| arenatest | 49 checks |
| term basic | 23 passed |
| term apps | 38 passed |
| make-tests | 32 checks |
| sh-posix | 871 cases |
| forktest | 19 checks |
| kfuzz | passed; heap difference 0 |

#74 round 4 was tested on its merged tree 21adb9d, and everything passed:

| Suite | Result |
|---|---|
| jstest | 1656 passed |
| webtest | 97 checks |
| browser-desktop | 0 exceptions |
| web-stall | 31 of 31 cases; the longest host stall was 445 ms |
| native web engine run | 24 passed; the image fuzz tried 36,000 files with no crash |

## Findings, by pull request

The full notes are in `syscall-review/findings/`. Files named `NN-comment.md`
are draft review comments. They have not been posted.

### #81 signals

- High: after EINTR, `sigwait_set` is left set.
- Medium: nested delivery leaves the temporary mask in place.
- Medium: `sleep` and `nanosleep` end early and don't write `rem`.
- Lower:
  - `tkill` drops the signal when the queue is full;
  - `SI_TIMER` can be forged;
  - more in the notes.

### #82 processes

- Findings:
  - High: `times()` is frozen.
  - Medium: an orphan can be handed to a subreaper that has already died.
  - Several low findings.
- Fix tree dde4c41 fixed all 7, and the re-review is in
  `82-fix-rereview.md`. Its wasm-header fuzz (`rv82x fuzz 400`) did not run,
  because memory was low.
- Three further low findings were fixed afterwards. That tree is not tested
  here yet.

### #83 time

- High:
  - `tz.c` can overflow the heap when it reads a TZif file;
  - TZ paths are honoured in set-user-ID programs.
- High: `host_timer` is not capped for timers longer than 24.8 days.
- High: blocked periodic timers pin the machine. In one run, 2 s of timer
  became 120 s of CPU.
- Medium:
  - a sleep slot can be overwritten;
  - `rem` timing;
  - CPU timers get lost;
  - the CPU-timer scan is global;
  - absolute realtime times.
- How it fits with #81.
- Size: the kernel is 6.4% larger, and each program that uses `localtime`
  gains about 9 KB.

### #79 memory

- The study's figure for fork cost is wrong, because `host.clone` copies only
  non-zero 4 KiB pages.
- `MADV_DONTNEED` should scan, then zero.
- `RLIMIT_AS` can only be enforced through the memory's declared maximum.
- Address 0 counts as mapped.
- `docs/syscalls/memory-state.md` holds a personal local path and handover
  notes. Both should be removed.

### #84 files

The review was read-only, because the build was stopped by low memory.

- Critical: copies to and from large files (arenas) truncate. They can also
  leak kernel heap, or write into the caller's memory. The truncation was
  measured; the leak and the write were found by reading the code.
- High: in the merged `tty.c`, `t->sid` can be matched after its pid is reused,
  and that sends SIGHUP to an unrelated session.
- High: socket and pipe buffers have no bound. One run grew them by 61 MB.
- Medium:
  - FIFO `POLLHUP`;
  - cost claims that are wrong;
  - docs that are stale since #73.

### #74 web engine, round 4

- libjs, medium:
  - bound-function chains stall;
  - `indexOf` stalls;
  - the `concat` length wraps;
  - `eval` can overwrite a `const`.
- libjs: several lows. Every earlier reproducer passes.
- libweb, high: a 95 KB page crashes `web` in `reconstruct_afe`.
- libweb, medium:
  - adoption is quadratic;
  - `outerHTML` dereferences NULL.
- libweb, low:
  - a race in the sites file;
  - a trailing dot;
  - `--dump-dom` recursion;
  - the dump modes ignore `--no-scripts`;
  - the event queue holds only 64 events.

## Not reviewed yet

- #85 ipc: conflicts in `kernel/kernel.h` and `tools/test.sh`.
- #86 linux-only.
- #80 threads.
- #77 conformance tool.

## Probes and harnesses

- `syscall-review/probes/<copy>/`: reproducer programs. Each goes in `bin/` of
  the merged tree for its pull request and is built with the normal `make`.
- `syscall-review/probes/time-b/ucstat-counters.diff`: counters added to
  `boot/host.mjs` and `tools/run.mjs` for the timer measurements.
- `syscall-review/web-r4/libjs/`: the scripts used for the libjs stall tests,
  `stall.c`, and the test scripts in `t/`.
- `syscall-review/web-r4/libweb/`:
  - the native harnesses: `h/`, built with `h/build.sh`;
  - the hostile and scale scripts;
  - the HTML reproducers.

Paths inside the scripts point at `sysrev-work/<copy>`. That was a local copy
of the merged tree.

## Left out on purpose

- Build output, harness binaries and object files.
- The image fuzz inputs, the generated large pages (`pages/`, from
  `scale*.sh`) and the test images.
- Copies of source files from the reviewed commits, which can be recreated
  from git.
- Raw logs. Their results are summarised above.
- Fake secret files that the local-file reproducers read: a `.env`, a token
  file, a `passwd` and a `secret.txt` under `repro/home/`. They hold made-up
  values, but the token looks real enough that the secret scanner would flag
  it. To rebuild them, make small files with the names the reproducers open.
