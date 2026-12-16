# Processes and resources: system calls

Part of the syscall parity work started on 2026-12-01 (one file per area under
`docs/syscalls/`). This file covers process identification, waiting, resource limits and
usage, priorities, scheduling policy, CPU affinity, `prctl` and `personality`, and the C
library around them. Branch `feat/syscalls-processes`.

## 1. Status of every call

Numbers are Linux's generic ones (`abi/abi.h`). "Kernel" is where the call is answered.
Every row marked done has checks in `bin/proctest.c` (`node tools/run.mjs --init=/bin/proctest`;
add `--admin` for the two set-user-ID checks of `PR_SET_NO_NEW_PRIVS`).

| Call (nr) | Status | Kernel | What it does here |
|---|---|---|---|
| `waitid` (95) | done | `kernel/proc.c` | `P_ALL`, `P_PID`, `P_PGID` (id 0 = own group), `WEXITED`, `WSTOPPED`, `WCONTINUED`, `WNOHANG`, `WNOWAIT`, Linux's 5th argument (rusage). As Linux, a dead child counts only for a wait that takes `WEXITED`: with only dead children, `WSTOPPED` or `WCONTINUED` alone gives `ECHILD`. Writes the six siginfo fields Linux writes (signo, errno, code, pid, uid, status). `P_PIDFD` gives `EBADF` (`EINVAL` for a negative id), which is what Linux answers for a descriptor that is not a pidfd: none is, until the Linux-only area adds `pidfd_open`. |
| `wait4` (260) | extended | `kernel/proc.c` | Now fills `rusage` (it was ignored) and refuses unknown option bits with `EINVAL`, as Linux. `__WALL`, `__WCLONE`, `__WNOTHREAD` are accepted and mean nothing (one thread per process). Shares one implementation with `waitid`. |
| `getsid` (156) | done | `kernel/resource.c` | Zombies keep their session, as Linux. |
| `getpgid` (155) | fixed | `kernel/syscall.c` | Answered `ESRCH` for a zombie; Linux answers its group. |
| `getrlimit` (163), `setrlimit` (164) | done | `kernel/resource.c` | The 32-bit `struct rlimit`; infinity is `0xffffffff`. The C library uses `prlimit64` instead. |
| `prlimit64` (261) | done | `kernel/resource.c` | The kernel keeps limits in 32 bits, as 32-bit Linux does (wasm32 is a 32-bit machine): through the 64-bit interface, a value of 4 GiB (`0xffffffff`) or more becomes infinity and reads back as `RLIM64_INFINITY`, as Linux's `rlim64_to_rlim`. Linux's rules: soft above hard is `EINVAL` (checked on the 64-bit values, before they are narrowed); raising a hard limit needs root; `RLIMIT_NOFILE` can never go above the table (64, Linux's `nr_open`) even for root; another process needs matching real ids or root. Limits are inherited by spawn and fork and kept by exec. Kept and reported, not enforced (section 5.3). |
| `getrusage` (165) | done | `kernel/resource.c` | `RUSAGE_SELF`, `RUSAGE_CHILDREN`, `RUSAGE_THREAD` (= self). Fills `ru_utime`, `ru_maxrss`, `ru_nvcsw`, `ru_nivcsw` (section 2). `ru_maxrss` is the most linear memory the process had, not resident memory (section 2.3). |
| `times` (153) | done | `kernel/resource.c` | Ticks of 10 ms (`_SC_CLK_TCK` = 100). Returns ticks since boot. One clock read per call, for the return value and for the run in progress in `tms_utime`. (The first version used the time the caller last started running, to save the read. That is wrong: a run is not bounded by the 8 ms slice, and work with no system calls read 0 elapsed.) |
| `getpriority` (141), `setpriority` (140) | done | `kernel/resource.c` | `PRIO_PROCESS`, `PRIO_PGRP`, `PRIO_USER`. The raw call returns 20 - nice, as Linux; the C library converts. Linux's permission rules (`EPERM` for another user's process, `EACCES` for lowering without `RLIMIT_NICE` or root). Kept, inherited, reported; no effect on running yet (section 5.4). |
| `sched_setscheduler` (119), `sched_setparam` (118), `sched_getscheduler` (120), `sched_getparam` (121) | done | `kernel/resource.c` | `SCHED_OTHER`, `BATCH`, `IDLE`, `FIFO`, `RR`, and `SCHED_RESET_ON_FORK`. `SCHED_DEADLINE` gives `EINVAL` (Linux sets it only through `sched_setattr`). Real-time policies need root or `RLIMIT_RTPRIO`, with Linux's rules: without the limit no change of real-time policy (FIFO to RR included), and no priority above the current one and the limit. The parameter is copied before the process is looked up (`EFAULT` before `ESRCH`), as Linux. Kept, inherited, reported; no effect yet. |
| `sched_get_priority_max` (125), `_min` (126) | done | `kernel/resource.c` | 1 to 99 for FIFO and RR, 0 for the others, as Linux. |
| `sched_rr_get_interval` (127) | done | `kernel/resource.c` | 8 ms (`SLICE_MS`); 0 for `SCHED_FIFO`. This is the least a run lasts, not the most: the slice is checked only at every 256th system call, so a run ends at the first check after 8 ms, and code that makes few calls runs longer, without bound (section 5.4). |
| `sched_getaffinity` (123), `sched_setaffinity` (122) | done | `kernel/resource.c` | One CPU. The raw call returns 4 (one `unsigned long`), as Linux with one CPU. A mask without CPU 0 is `EINVAL`. |
| `prctl` (167) | done (part) | `kernel/resource.c` | `PR_SET_NAME`/`PR_GET_NAME` (15 bytes, changes `/proc/PID/comm` and `ps`), `PR_SET_PDEATHSIG`/`GET` (sent when the parent exits, after the new parent is set), `PR_SET_CHILD_SUBREAPER`/`GET` (orphans go to the nearest live subreaper ancestor, dead ones too), `PR_SET_NO_NEW_PRIVS`/`GET` (exec then grants no set-user-ID or set-group-ID), `PR_GET_DUMPABLE`/`SET` (kept; there are no core dumps). As Linux, a change of the effective or file system ids clears the parent-death signal and makes the process not dumpable (`fs.suid_dumpable` 0): by exec of a set-user-ID program, and by `setuid`, `setresuid`, `setfsuid` and the gid calls (`commit_creds`). After exec the program is dumpable only if its effective ids equal its real ids. Every other option is `EINVAL`. |
| `personality` (92) | done | `kernel/resource.c` | Kept, inherited, returned; no flag has an effect. `0xffffffff` asks without changing. |
| `execveat` (281) | not built | | `fexecve` works without it (below). Section 6. |

C library (`libc/src/proc.c`, new headers `sys/resource.h`, `sys/times.h`, `sched.h`,
`sys/prctl.h`, `sys/personality.h`; additions to `sys/wait.h` and `unistd.h`):
`waitid wait3 wait4 getsid getrlimit setrlimit prlimit getrusage times getpriority
setpriority nice sched_yield sched_get_priority_max sched_get_priority_min sched_getparam
sched_setparam sched_getscheduler sched_setscheduler sched_rr_get_interval
sched_getaffinity sched_setaffinity sched_getcpu CPU_ZERO CPU_SET CPU_CLR CPU_ISSET
CPU_COUNT prctl personality getlogin getlogin_r fexecve ulimit` (`ulimit.h`), and the type
`id_t`.

- `prctl` reads only the arguments an option takes. A variadic argument that was not passed
  is garbage on wasm, so `prctl(PR_SET_NAME, name)` must not read four. The two
  `NO_NEW_PRIVS` options and unknown options read four, and the kernel wants the unused ones
  0, as Linux (`prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0)`; a shorter call is as undefined as on
  Linux).

- `sched_setscheduler` returns 0, as Linux's call and glibc do. POSIX asks for the previous
  policy, but programs written for Linux test `if (sched_setscheduler(...))`, which would
  take a previous policy of 1 or 2 as a failure.
- `fexecve` goes through `/proc/self/fd/N`, which reaches the open file itself, so it works
  after the file is renamed. Linux names the process after the descriptor number in this
  case too.
- `getlogin` returns `$LOGNAME`, as musl does. There are no login records (utmp). After
  `su`, which sets `LOGNAME`, it names the new user, where POSIX would keep the login
  user. Assumption, reversible: section 5.6.
- `nice` turns `EACCES` into `EPERM`, as POSIX asks.

## 2. What already held the answers, and what is new

The owner asked to reuse what exists instead of duplicating it. What each call reads:

| Answer | Comes from | New? |
|---|---|---|
| CPU time | `proc->cpu_ms`, measured by the host around every run (`proc_account`), the same figure `procinfo.cpu_us`, `CLOCK_PROCESS_CPUTIME_ID` and `ps` use | no |
| Memory high-water mark | the shim's `s()` (pages of the process's memory), the same figure `procinfo.mem_pages` uses. wasm memory never shrinks, so the current size is the peak, except after `pmigrate` | a peak kept at each read and at exit |
| Session, group, parent | `proc->sid`, `pgid`, `ppid` (job control) | no |
| Children's totals | added up by `wait` when it collects a child, as Linux (a child freed because `SIGCHLD` is ignored is not counted, as Linux) | yes: `cu_cpu_ms`, `cpeak_pages`, `cnvcsw`, `cnivcsw` |
| Voluntary and involuntary switches | counted in `block_timeout()`, which the host calls exactly when it parks a process: voluntary for a wait, involuntary when `preempt()` (the time slice) parked it. A call that sets up a wait and then returns without waiting (a `writev` that reports part of its work, a signal handler that is to run) counts nothing, as Linux counts only real sleeps | yes: two counters |
| Limits, nice, policy, prctl state | nothing existed | yes: 176 bytes per process slot (limits in 32 bits) |
| Name | `proc->name` (what `procinfo`, `ps`, `/proc/PID/comm` show) | no |
| Process count, descriptor count | `NPROC`, `NFD` | reported as the limits' defaults |

Not reused on purpose: `sysinfo` reports the whole machine, not a process.

Resolution: CPU times come from the host's `performance.now()`. Under Node it is fine
grained; in Chromium without cross-origin isolation it steps by 0.1 ms (Firefox about
1 ms, PERFORMANCE.md), so `ru_utime` there moves in 100 us steps though it is reported in
microseconds. A clock read also costs more in Chromium than in Node.

### 2.1 A bug found on the way: the last run before exit was not counted

The host adds a run's CPU time when the process parks. A process that exits never parks
again: the host throws before accounting. Every process lost its last stretch of CPU
time, up to one 8 ms slice, in `procinfo.cpu_us` (so in `ps` and `htop`) as well. Found
because a child that computed 40 ms was reported as 32.1 ms in five runs out of five.
Fixed in `proc_exit` (the run in progress is added when the exiting process is the
running one), and `proc_account` now clears `resumed_at`, so "running" is known exactly
and a parked process killed from a host event is never charged for its sleep.

### 2.2 Defaults of the limits (assumption: they tell the truth about this machine)

| Limit | Soft / hard | Why |
|---|---|---|
| `RLIMIT_NOFILE` | 64 / 64 | `NFD`. Linux's default is 1024 / 4096; a program that reads 64 sees the real table. |
| `RLIMIT_NPROC` | 63 / 63 | `NPROC` - 1 (slot 0 is never used), and `sysconf(_SC_CHILD_MAX)` already said 63. |
| `RLIMIT_STACK` | the program's stack / infinity | Read from the program at spawn and exec (section 2.4); 1 MiB for every program the build makes (`-z stack-size=1048576`). Changing the soft limit changes nothing for the running program. |
| `RLIMIT_CORE` | 0 / infinity | There are no core dumps. |
| `RLIMIT_MSGQUEUE` | 819200 / 819200 | Linux's default; the IPC area decides what it means. |
| `RLIMIT_NICE`, `RLIMIT_RTPRIO` | 0 / 0 | Linux's defaults. |
| every other | infinity / infinity | |

### 2.3 Memory: the real ceilings, and what `ru_maxrss` means

- A program's memory is one wasm32 linear memory: at most 4 GiB (65,536 pages of 64 KiB).
- System call arguments and results are i32. A result of 2 GiB or more would read as a
  negative number, an error, so one call moves less than 2 GiB (`readv` and `writev` refuse
  a total above `0x7fffffff`, as Linux; `ssize_t` is 32 bits). The 64-bit limits are not
  affected: `prlimit64` passes pointers to `{u64, u64}`.
- The kernel's own memory is another wasm32 memory, under the same 4 GiB.
- The browser sets the real ceiling, usually lower: a tab's memory budget and what the
  device has. 64 processes hold at least 72 MiB (section 5.2).
- `RLIMIT_AS` and `RLIMIT_DATA` report infinity, as 32-bit Linux does by default. They are
  not enforced: a program grows its memory with `memory.grow`, which the kernel never
  sees (section 5.3).
- `ru_maxrss` is the most linear memory the process has had (the instance's committed
  memory, in KiB), not resident memory: the engine may not have touched every page, and
  the cost of the instance itself and of the kernel's tables for it is not counted.

### 2.4 `RLIMIT_STACK`: the program's own stack

Programs are linked with `--stack-first` (the Makefile and `bin/ld`): the stack is the
bottom of linear memory, from 0 up to the initial value of `__stack_pointer`, and the data
follows. So that initial value is the stack size, fixed at link time (`-z stack-size=N`,
rounded up to 16 bytes). The kernel reads it from the binary at spawn and exec
(`stack_size` in `kernel/resource.c`): a walk over the section headers, with the import
section (for imported globals), the global section, the export section (to find
`__stack_pointer` by name if it is exported, else the first defined global, where both
linkers put it) and the data section (the lowest active segment must be at or above the
stack top, or the layout is not stack-first). A binary of any other layout keeps the limit
it inherited. A program with no active data segment is not claimed either: its layout
cannot be told. The soft limit becomes the stack size, clamped to the hard limit: Linux
never raises a hard limit without privilege, so a caller that lowered it gets a soft limit
below the real stack. Exec is not refused (Linux does not refuse it).

`lx` must keep answering `RLIMIT_STACK` for its guests itself: a guest's stack is the 8 MiB
that `lx` maps (`bin/lx/mem.c`), not the engine's own wasm stack (section 4).

### 2.5 Fixes after the review of 2026-12-03

| Finding | What was wrong | Now |
|---|---|---|
| `times()` stood still | the return value and `tms_utime` came from the time the process last started running, and a run is not bounded (the slice is checked every 256th call; a loop with no calls is never checked): 469 ms of work read 0 ticks | one clock read per call |
| an orphan handed to a dead subreaper | `proc_exit` sent parent-death signals inside the loop that hands orphans to the heir; a fatal one ran that child's exit, whose pty hangup could kill the heir, and the rest of the loop still gave the heir's freed pid as parent (a zombie nobody reaps; a later process inherits children it never had) | two passes: every orphan gets its new parent first, then the signals go out. The heir's own exit passes on what it holds |
| parent-death signal and dumpable kept across `setuid` | only exec reset them | `setuid`, `setgid`, `setreuid`, `setregid`, `setresuid`, `setresgid`, `setfsuid`, `setfsgid` reset them when an effective or file system id changes; exec sets dumpable from euid == uid and egid == gid |
| `RLIMIT_NICE` unlimited acted as 0 | the limit was compared as signed (infinity = -1) | compared unsigned, as Linux |
| `waitid` with only `WSTOPPED`/`WCONTINUED` blocked | a dead child counted as a child that could still report | it counts only with `WEXITED` |
| `sched_setscheduler` returned the old policy | the C library asked for it first | returns 0 |
| `ru_nvcsw` counted waits that did not happen | counted when a call set up a wait | counted when the host parks |

Each has a check in `proctest` that fails on the first version of the branch.

## 3. Tests and measurements

### 3.1 Tests

| Suite | Result on this branch |
|---|---|
| `proctest` (new) | 122 checks, 0 failed; 126 with `--admin` (was 102 and 106 before the review fixes) |
| kernel `ktest` | 358 checks, 0 failed, with arenas on, off (`UCOS_ARENA=0`) and in the stress setting (`UCOS_ARENA=2,4,32768,8,64,2048,50`) |
| kernel, admin session | 62 checks, 0 failed |
| C library `libctest` | 335 checks, 0 failed |
| shell `sh-tests` | 253 passed |
| shell conformance `sh-posix` | 871 of 871 |
| `forktest` | 19 checks, 0 failed |
| `make test` (all eleven suites, `processes` among them) | all passed; `make dist` 0 warnings |
| `kfuzz` seed 105, 20,000 calls | PASS, heap difference 0, ktest ok after |

These on 2026-12-04 under Node, after the review fixes (branch merged with `main` at
28d5f5c). The same `proctest` on the first version of the branch fails 15 of 122: every
check for the seven findings, plus the new `RLIMIT_STACK` and 32-bit limit checks, which
describe new behaviour. The reviewers' probes (`revproc`, `revheir`, `rvtimes`) give
Linux's answers after the fixes. Earlier figures, 2026-12-01, before the review:

| `kfuzz regress` | 7 seeds, PASS |
|---|---|
| `kfuzz` new seeds, 20,000 calls, 4 workers | 8001 to 8006: PASS on this build and on the base build. 7001 to 7009: see below |

Load average 0.7 to 2 on 2026-12-01.

**kfuzz runs that end without a verdict.** With the new case 61, some runs never print
PASS or FAIL: the supervisor stops in its 20 ms `usleep` and never comes back. Then node
either exits once every worker has gone (no verdict) or hangs (seen once, 40 minutes).
A diagnostic build that logs every supervisor step shows the last step is always the
`usleep`, never the blocking read in `drain()`. To separate the kernel from the fuzzer, the
same new `kfuzz` binary ran on the base kernel (`main` at `b46a945`) and on this branch's
kernel, seeds 7001, 7003, 7005, 7009, four rounds each, alternating: no verdict in 4 of
16 runs on the base kernel (2 hangs, 2 exits), and 5 of 16 on this kernel (all exits). The
old `kfuzz` on the base kernel gave a verdict in 11 of 11 runs, but it makes a different
sequence of calls. So the stall exists without this branch's kernel code and is exposed by
the new call sequence. Part of the cause, found by the time session with a debug print in
`proc_exit` and then counted: the supervisor (pid 1) is
killed by `SIGHUP` (exit code 257) while it is parked in `usleep`. When a pty's master
closes, `hangup()` in `kernel/tty.c` sends `SIGHUP` to the session of the pty's foreground
group. A worker that skipped `setsid` (about 20%) can open a pty whose foreground group is
the supervisor's, so a later close by another worker hangs up the supervisor's session.
`hangup()` calls `sig_send` directly, so the rule that a uid-1000 process cannot signal
pid 1 does not apply. On Linux a hangup reaches a session only through its controlling
terminal. Node then exits when only parked workers are left, or hangs when one still
holds a timer, which matches both endings seen. The count, also by the time session: in 30
runs, 12 stalled and 5 of those were pid 1 killed by this `SIGHUP`; with a no-op `SIGHUP` handler in the
supervisor, stalls fell to 2 of 30. So the hangup explains part of the stall and the rest
is unexplained. The files branch fixes `hangup()` in `kernel/tty.c` (hangup on Linux's
terms); the other options were the kfuzz supervisor catching `SIGHUP` and workers always
calling `setsid`. The remaining stalls are not investigated.

The `--debug` runs of the base build (seeds 7001 to 7007) each ended with
`kfuzz: FAIL ... 1 names left behind` (`/tmp/kfuz`, 160 or 176 bytes of heap). The
same seeds without `--debug` passed on base. Not investigated.

`kfuzz` has a new case (61) with every call of this area. Adding a case changes the call
sequence of every seed (the case is drawn from `below(62)` instead of `below(61)`), as the
earlier additions did.

### 3.2 Cost

On 2026-12-01, `main` against the first version of the branch: Node only,
`tools/bench/ab.mjs` (sysbench, alternating runs, best and median), load average 0.7 to
2.1.

| Row | base `main` best / median | this branch best / median | median ratio |
|---|---|---|---|
| `getppid` | 7.95 / 8.74 ns | 7.93 / 8.65 ns | 0.99 |
| read 64 B | 30.7 / 33.0 ns | 30.7 / 32.9 ns | 1.00 |
| write 64 B | 13.6 / 14.8 ns | 13.8 / 15.0 ns | 1.02 |
| pipe | 55.7 / 58.7 ns | 55.4 / 59.0 ns | 1.01 |
| open + close | 127 / 137 ns | 127 / 136 ns | 0.99 |
| `stat` | 96.7 / 104 ns | 97.1 / 104 ns | 1.00 |
| `clock_gettime` | 71.4 / 75.1 ns | 69.9 / 76.1 ns | 1.01 |
| spawn + wait `true` (10 runs) | 50.4 / 57.6 us | 51.8 / 60.3 us | 1.05 |
| spawn + wait `true` (16 runs, repeated) | 50.4 / 58.8 us | 51.9 / 59.7 us | 1.02 |
| spawn + wait `sh -c :` (16 runs) | 68.9 / 90.1 us | 71.8 / 91.8 us | 1.02 |

The hot path is unchanged (`syscall_pid` was not touched). Spawn is about 1.5 us (3%)
slower on the best batch in all three measurements, with byte-identical programs. What
this branch adds per spawn and wait: a copy of the limits (256 bytes then, 128 now), a few fields, one
shim call for the memory size and one clock read at exit. That should be under 0.3 us, so
most of the 1.5 us is not explained (code layout in the engine is a guess, not checked).

The review fixes, measured on 2026-12-04 under Node only: `tools/bench/ab.mjs`, sysbench,
16 runs alternating between the first version of the branch (A) and the fixed tree (B),
load average 4.6 to 8.5. Best of the runs, then the median ratio B/A:

| Row | A best | B best | median B/A |
|---|---|---|---|
| `getppid` | 10.9 ns | 10.5 ns | 0.84 |
| read 64 B | 35.8 ns | 38.1 ns | 1.06 |
| write 64 B | 17.2 ns | 17.7 ns | 0.98 |
| pipe | 67.5 ns | 71.2 ns | 0.98 |
| open + close | 155 ns | 154 ns | 0.93 |
| `stat` | 113 ns | 112 ns | 0.94 |
| `clock_gettime` | 88.7 ns | 88.5 ns | 0.94 |
| spawn + wait `true` | 80.4 us | 80.6 us | 0.98 |
| spawn + wait `sh -c :` | 112 us | 112 us | 0.98 |

`syscall_pid` compiles to the same instructions on both sides, apart from the slot size
constant and the order of two blocks around the slice check. The read row was 3% to 6%
slower on B's best in three runs. It does not come from the kernel's code: the same
kernel (byte for byte apart from its build date) in a smaller image (`PROGS=sysbench`)
measured 35.9 ns against 35.8 ns, and a build with 128 bytes of padding to restore the
old `struct proc` size measured the same as without (35.8 / 35.9 ns). The difference
follows the image, so it is most likely where things land in kernel memory; that was not
measured further.

The calls of this area, measured again on 2026-12-04 after the review fixes, under Node
only (no browser run): `proctest bench` (best of 30 batches of 20,000 calls, and the first
200 calls cold), six rounds alternating between the first version of the branch (A,
`7a5ee27`) and the fixed tree (B), both built from the same sources apart from the fixes,
in one script. The machine was loaded (load average 8 to 11 on 8 threads), so rows that
did not change differ by up to 8% between the sides. Best over the six rounds:

| Call | A best | B best | what it costs |
|---|---|---|---|
| `getppid` (reference) | 10.6 ns | 11.5 ns | unchanged code |
| `getsid` | 18.5 ns | 18.5 ns | |
| `getpriority(PRIO_PROCESS)` | 21.7 ns | 20.4 ns | a direct lookup, no scan of the table |
| `getpriority(PRIO_PGRP)` | 83.6 ns | 86.5 ns | a scan of the table, as Linux walks the group |
| `getrlimit` | 33.4 ns | 36.2 ns | the 16-byte copy out through the shim; B widens two 32-bit values |
| `sched_getparam` | 34.3 ns | 36.8 ns | unchanged code: this is the noise |
| `times` | 42.4 ns | 115 ns | B reads the clock once (bug 1): the price of a correct answer. A clock read is 60 to 100 ns under Node and costs more in Chromium |
| `getrusage(RUSAGE_SELF)` | 130 ns | 134 ns | one clock read for the run in progress, plus the memory-size shim call |
| `waitid` with no children | 101 ns | 105 ns | a scan of the table for children, as `wait4` always did |

The earlier version of this table compared `getpriority` with a figure from another run
(67 ns) and gave `times` as 101 to 26 ns, which did not match its own rows. Both claims
are withdrawn; the table above is the one to use.

Enforcement prototype (section 5.3): `RLIMIT_NOFILE` in `fd_alloc` and `dup3`,
`RLIMIT_NPROC` at spawn, `RLIMIT_CPU` at the time-slice check, built from this branch and
compared with it (10 runs): every row's best equal within 2% (getppid 8.75 / 8.74 ns, open +
close 126 / 126 ns, spawn 51.3 / 51.7 us) and medians within the noise in both directions
(pipe 0.93, read 0.95, open + close 1.04, spawn 0.98). The prototype is not in the branch,
and only its cost was measured, not its behaviour.

## 4. Linux distributions in the browser: what this area means for `lx`

Distribution programs run through `lx` (riscv64), which has its own system call layer
(`bin/lx/sys.c`, `sys_proc.c`) on top of this kernel. Today, for this area:

| Call | `lx` now | With this branch |
|---|---|---|
| `getsid` | asks the kernel, falls back to `getpgid` on `ENOSYS` | the kernel answers: right with no change to `lx` |
| `waitid` | built on `wait4` with `WNOHANG` only: no `WNOWAIT`, no stopped or continued children, si_status guessed from a wait status | the kernel has all of it; `lx` could pass the call through (the guest's siginfo has 64-bit offsets, so the six fields need moving) |
| `wait4` | passes only `WNOHANG` (`hb_wait4`: `options & 1`), zeroes rusage | the kernel takes `WUNTRACED`, `WCONTINUED` and fills rusage |
| `prlimit64`, `getrlimit`, `setrlimit` | fixed answers (stack 8 MiB, 64 descriptors), `setrlimit` ignored | the kernel keeps real, inherited limits; the guest's `struct rlimit64` is the kernel's layout. Except `RLIMIT_STACK`: the kernel reports the engine's own wasm stack, but the guest runs on the 8 MiB stack `lx` maps, so `lx` must keep answering that one itself. A guest's limits of 4 GiB or more read back as infinity (32-bit storage, section 1) |
| `getrusage`, `times` | own CPU time only, children always 0 | the kernel has children's totals, peaks and switch counts |
| `getpriority`, `setpriority` | always 20, set ignored | kept by the kernel |
| `sched_*` | answers 0 for everything | the kernel keeps policies; `sched_getaffinity` agrees (one CPU) |
| `prctl` | `PR_SET_NAME` ignored, `PR_GET_NAME` returns the engine's name; `PDEATHSIG`, `SUBREAPER`, `NO_NEW_PRIVS` ignored | the kernel acts on all four; a name set by a guest could show in `ps` |
| `personality` | (not listed in `lx`) | the kernel keeps it |

So the kernel is now the better place for all of these, and native wasm programs need them
too (`make`, shells, `time`, any program that calls `getrlimit` or `sysconf`). Passing them
through from `lx` is a change in `bin/lx/`, which this branch does not touch.

What a distribution needs beyond this area, from what is visible here: process counts
(section 5.2), pids that are not reused at once (section 5.1), `/proc/PID/stat`, `statm`
and `/proc/stat`, which `ps`, `top` and `procps` read and which `procfs` does not have
(section 6), and `pidfd_open` and `waitid(P_PIDFD)` (systemd uses them; Linux-only area).

## 5. Options for the owners

No recommendation is made. Measurements are in section 3.2.

### 5.1 How pids are allocated

Today: pid = slot index; the lowest free slot is taken, skipping numbers still used as a
live group or session id. A pid is reused at once. Consequences seen: the shell's wrong
status for a reused pid (STATUS.md section 2); `kill` of a remembered pid can reach a new
process (with 63 numbers and immediate reuse this happens within one burst of spawns);
stale wake-ups (harmless, by design).

| Option | What changes | Cost |
|---|---|---|
| A. Keep | nothing | the problems above stay |
| B. Cycle inside the 64 slots | `pid_alloc` starts after the last pid handed out | a few lines in `pid_alloc`; reuse comes after 63 spawns instead of at once. A `make` build spawns hundreds per second, so it narrows the window, does not close it |
| C. Separate the pid from the slot | pids count up to a maximum (Linux's default `pid_max` is 32768) and wrap, skipping live ones; the slot stays an index. The trampoline would pass the slot, not the pid, so `syscall_pid` stays one array index (no cost on the hot path). Every place that takes a pid from a program needs a pid-to-slot lookup: a scan of 64 slots, or a 32768-entry map (32 KB of kernel memory at one byte per pid with 64 slots) | about 58 uses of `procs[...]` and 28 of `fscred[...]` to review across 10 kernel files, the host's pid-keyed tables in `boot/host.mjs`, and `procfs` names. Touches the same files the other areas are editing |

### 5.2 How big the process table is

Today: 64 slots, fixed; `waitq` is one 64-bit mask, which is why (17 wait queues are
declared in kernel structures: pipes 2, sockets 3, terminals 3, network sockets 2, one per
process, and others).

Facts for the choice:
- A slot costs 3,176 bytes of kernel memory (`struct proc` 3,040 after this branch, was
  2,864; `struct fscred` 136). 64 slots = 203 KB. The limits are kept in 32 bits (128
  bytes); in 64 bits they were 256 and `struct proc` 3,168.
- A process costs at least 1,152 KiB of wasm memory (18 pages: the 1 MiB stack and data),
  measured with `ps` for `sh`, `sleep` and `ps` alike, plus its instance. 64 processes
  hold at least 72 MiB; 256 at least 288 MiB; 1,024 at least 1.1 GiB. Memory, not the
  table, is the ceiling a browser tab hits first.
- `lx` processes are bigger: the guest's memory lives inside the engine's memory (not
  measured here).

| Option | What changes | Cost |
|---|---|---|
| A. 64, fixed | nothing | `RLIMIT_NPROC` and `_SC_CHILD_MAX` say 63; `forktest` sees `EAGAIN` after 62 children |
| B. Larger fixed (128, 256, 1024) | `waitq` becomes an array of 64-bit words; `wq_wake` walks the words | per wait queue 16, 32 or 128 bytes instead of 8; per slot 3,176 bytes (256 slots = 813 KB, 1024 = 3.3 MB of kernel memory at boot); loops over the table (`kill -1`, `id_in_use`, `sysinfo`, wait) grow linearly |
| C. Growable | slots allocated on demand (pointer table), wait queues as growable bitmaps or lists | kernel memory follows the live count; one more load on the hot path (`procs[pid]` becomes a pointer read) unless the trampoline passes the slot pointer; more code in the most central file |
| D. Shrink `struct proc` first | the 65 `k_sigaction` entries (1,560 bytes) and the three siginfo arrays (780 bytes) are 74% of a slot; moved to a block allocated when a process installs its first handler | makes B or C cheaper; touches the signals area |

### 5.3 Which resource limits to enforce, and how

Today every limit is kept, inherited and reported with Linux's rules, and none is
enforced beyond what the tables already enforce (64 descriptors and 63 processes are hard
facts anyway). What enforcing each one would mean on wasm:

| Limit | How it could be enforced here | Cost measured or estimated |
|---|---|---|
| `RLIMIT_NOFILE` | compare in `fd_alloc` (`EMFILE`), `F_DUPFD` (`EINVAL`) and `dup2`/`dup3` (`EBADF`). A cross-system tester found exactly this difference from Linux (soft limit 16: `dup` past 16 and `F_DUPFD` at 20 still succeed here) | prototype: open + close best 126 / 126 ns, median +4% (noise level); one compare |
| `RLIMIT_NPROC` | count the caller's real uid at spawn and clone (`EAGAIN`; root exempt, as Linux) | prototype: spawn + wait best 51.7 / 51.3 us (not measurable); a loop over 64 slots against a 50 us spawn |
| `RLIMIT_CPU` | at the time-slice check (every 256th call, already reads the clock): `SIGXCPU` at the soft limit, `SIGKILL` at the hard one. A loop with no system call is never checked (the known limit of slicing) | prototype: `getppid` 8.75 / 8.74 ns (the check is off the hot path) |
| `RLIMIT_AS`, `RLIMIT_DATA` | the real ceiling is the wasm32 memory, 4 GiB, and the browser's budget below it (section 2.3). A program grows its own memory with `memory.grow`, with no system call, so the kernel never sees it. (a) the C library's `malloc` checks the limit: cooperative, a program can bypass it, and a change by another process is not seen; (b) programs import their memory and the host gives it a `maximum` from the limit at spawn and exec: the engine enforces it for free, but only from the next exec, and every program must be linked with `--import-memory`; (c) not enforced | (a) one compare per memory growth; (b) a link and host change, no runtime cost |
| `RLIMIT_STACK` | fixed at link time; cannot change for a running or new program without relinking. Reported per program (section 2.4) | report only |
| `RLIMIT_FSIZE` | in the regular file write path (`SIGXFSZ`, `EFBIG`): the files area | one compare per write |
| `RLIMIT_CORE`, `MEMLOCK`, `RSS`, `LOCKS` | nothing to enforce (no cores, no swap; Linux ignores `RSS` and `LOCKS`) | none |
| `RLIMIT_SIGPENDING`, `MSGQUEUE`, `RTPRIO`, `RTTIME`, `NICE` | belong with queued signals (signals area), message queues (IPC area) and a scheduler (5.4) | |

The choice per limit: enforce as above, enforce some, or keep reporting only.

### 5.4 What priorities and policies can do

The kernel does not pick who runs. A process runs until it blocks or the kernel takes the
CPU back at a system call; then the host's event loop resumes whichever promise is ready.
The slice is counted in calls, not in time: every 256th call the kernel reads the clock,
and a process that has run more than 8 ms is parked. So 8 ms is the least a run lasts
before it can be parked, not the most. A process making slow calls is checked less often
(DECISIONS.md section 2 gives about 25 ms for calls of 0.1 ms each), and a loop with no
calls is never checked and freezes the tab. `sched_rr_get_interval` reports the 8 ms and
says nothing more exact, because nothing more exact exists. `sched_yield` returns 0 without
parking. Nice values and policies are kept and reported, and change nothing. Options:

| Option | What it does | Cost |
|---|---|---|
| A. Keep and report only (now) | programs that set them work; nothing is faster or slower | none |
| B. Slice length by priority | `SLICE_MS` scaled per process (for example nice 19 runs 2 ms, nice -20 runs 16 ms; FIFO never sliced) at the existing check | one load and compare in `slice_over`, which runs every 256th call; the 8 ms slice is an assumption recorded in DECISIONS.md section 2, which an owner can overturn, so changing it per process needs their word |
| C. A run queue in the host | the host resumes ready processes in priority order instead of promise order | a change in `boot/host.mjs` (firmware), and JSPI decides when a resumed stack actually runs |
| D. Wait for the Worker model | with processes in Workers, priorities could decide which ones get a Worker; browsers expose no thread priorities | depends on WORKER-PROCESSES.md |

### 5.5 System time

All CPU time is reported as user time (`ru_stime` and `tms_stime` are 0). The kernel
runs on the caller's thread and the host measures one figure. Splitting it needs a clock
read at every kernel entry and exit (about 100 to 200 ns each, PERFORMANCE.md), which is
more than a cheap call costs. Options: keep (now); measure kernel time only for calls that
block or take the slow path; estimate it.

### 5.6 Where `getlogin` gets its answer

`$LOGNAME` (now, as musl). Others: the owner of the controlling terminal; a login uid kept
by the kernel per session (set by init or a future login program, as Linux's
`/proc/self/loginuid`), which would survive `su`.

## 6. Not built, and dependencies on other areas

- `execveat` (281): `fexecve` works through `/proc/self/fd`; a kernel call would need
  `sys_execve` split so that it takes an inode, plus `AT_EMPTY_PATH`. Not in any area's
  list; it is exec, so it would sit here.
- `/proc/PID/stat`, `statm`, `limits`, `/proc/stat`, `/proc/loadavg`: what `ps`, `top` and
  procps read. `/proc/PID/limits` could now be generated from the limits.
- `waitid(P_PIDFD)`: needs `pidfd_open` (Linux-only area).
- `RLIMIT_SIGPENDING` with queued real-time signals: signals area.
- `RLIMIT_MSGQUEUE`: IPC area.
- `RLIMIT_FSIZE` enforcement: files area.
- Per-thread values (`RUSAGE_THREAD`, `gettid`, per-thread nice) once threads exist:
  threads area. Today a thread is the process.
- `sched_yield` (124) returns 0 without yielding. A program that spins on `sched_yield`
  keeps the CPU until the first slice check after 8 ms (every 256th call). Excluded from this area by the work split;
  noted for whoever takes it.
- Init (pid 1) frees an orphan that is already dead at once, instead of adopting it and
  waiting for it (older than this branch; Linux hands it to init, which reaps it). A
  subreaper does adopt it, unless it ignores `SIGCHLD` or set `SA_NOCLDWAIT`, in which case
  it is freed too. The visible difference: init never sees such an orphan in `wait`.
- `ru_maxrss` after `pmigrate`: the peak is kept from before the move only if it was read
  before (at exit or by `getrusage`).

## 7. Not tested

- `PRIO_USER` with several users' processes.
- `prlimit64` on another user's process with matching ids (only the refused case and root
  are tested).
- Any of this in a browser: every run above is under Node.
- `lx` guests: `lx` was not changed and not run against this kernel.
