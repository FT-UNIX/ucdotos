# Time: clocks, sleeps, timers, time zones

What the kernel and the C library do with time, what is measured, what is still open.
Written by the time session on 2026-12-01, on branch `feat/syscalls-time` from `main` at
`b46a945`. Section 5 lists the choices that are the owners' to make; nothing there is
decided.

## 1. Every call, and where it stands

| Call (number) | Status | Where | Tests |
|---|---|---|---|
| `clock_gettime` (113) | done: all 11 Linux clock ids, and the CPU clock of any process (Linux's `CPUCLOCK` encoding) | `kernel/time.c` | timetest "clocks" |
| `clock_getres` (114) | done: `CLOCK_REALTIME` 1 ms (Date.now counts whole ms); the others the measured step of the host clock | `kernel/time.c` | timetest |
| `clock_settime` (112) | refused with `EPERM` (owner decision 5.3); `EINVAL` for clocks Linux cannot set either, CPU clocks included | `kernel/time.c` | timetest |
| `clock_nanosleep` (115) | done: relative and `TIMER_ABSTIME`, remaining time on `EINTR`; on process CPU clocks too (ours, or another process's); `EOPNOTSUPP` for `CLOCK_MONOTONIC_RAW`, the coarse clocks and thread CPU clocks (the raw Linux call; glibc turns the last into `EINVAL`) | `kernel/time.c` | timetest "sleeps" |
| `nanosleep` (101) | moved into `kernel/time.c`; now fills `rem` on `EINTR` and always fails with `EINTR` when a handler runs, even with `SA_RESTART` (Linux does; before, it slept on) | `kernel/time.c` | timetest |
| `gettimeofday` (169) | done (the libc still uses `clock_gettime`) | `kernel/time.c` | timetest |
| `settimeofday` (170) | refused with `EPERM`, after Linux's argument checks | `kernel/time.c` | timetest |
| `adjtimex` (171), `clock_adjtime` (266) | reading works (`TIME_OK`, synchronised, `tai` 0); any change `EPERM`; struct is Linux's 208-byte `__kernel_timex` | `kernel/time.c` | timetest |
| `timer_create` (107) | done: `SIGEV_SIGNAL`, `SIGEV_NONE`, `SIGEV_THREAD_ID` (our own thread), wall clocks and CPU clocks (ours or another process's); 256 per process, 1,024 per user (real uid) in all its processes | `kernel/time.c` | timetest "POSIX timers" |
| `timer_settime` (110), `timer_gettime` (108) | done: relative, absolute, periodic, disarm, old value; no new value: `EINVAL`, as Linux | `kernel/time.c` | timetest |
| `timer_getoverrun` (109) | done; counted up to the moment the signal is taken (see 2.3) | `kernel/time.c` | timetest |
| `timer_delete` (111) | done; timers also go at exit and at `execve` | `kernel/time.c` | timetest (kernel heap checked) |
| `setitimer`/`getitimer` `ITIMER_VIRTUAL`, `ITIMER_PROF` | done (were `EINVAL`); both count all the time the process runs | `kernel/time.c`, two lines in `kernel/signal.c` | timetest |
| `SIGEV_THREAD` | `ENOTSUP` in the libc: needs a thread to run the function in | `libc/src/timer.c` | timetest |
| libc: `tzset`, `tzname`, `timezone`, `daylight`; `localtime`, `mktime`, `ctime`, `strftime %z %Z %s` follow the zone | done: POSIX TZ strings, zone files (RFC 8536 version 1 to 4), `/etc/localtime`, the zone table (`TZ=Europe/Lisbon` with no zone file: today's rule, 2.4) | `libc/src/tz.c`, `libc/src/time.c`, `rootfs/usr/share/zoneinfo/tzrules.tab` | timetest "time zones"; 565,572 points against glibc (2.6) |
| libc: `strptime`, `ctime_r`, `timespec_get`, `timespec_getres`, `clock_getcpuclockid`, `adjtime`, `ntp_adjtime`, `sys/timex.h` | done | `libc/src/strptime.c`, `libc/src/timer.c` | timetest "strptime" |
| libc: `clock()` | fixed: was the wall time since boot, is now processor time (C and POSIX) | `libc/src/unistd.c` | timetest |
| libc: `sleep()` | fixed: returns the seconds left when cut short (was always 0) | `libc/src/unistd.c` | timetest |

The suite is `node tools/run.mjs --init=/bin/timetest` (`--args=kernel` skips the libc
parts). It is in `tools/test.sh`, so `make test` runs it.

**ABI change.** `struct tm` gained glibc's `tm_gmtoff` and `tm_zone` at the end. Every
program that uses `struct tm` must be rebuilt (the whole image is rebuilt by `make` anyway;
a program built against the old headers and run on the new libc would pass a struct that
is too short).

## 2. How it works

### 2.1 Clocks

Two host clocks stand behind every clock id: `host_now()` (`performance.now`, monotonic,
milliseconds since the page started) and `host_epoch()` (`Date.now`, whole milliseconds
since 1970).

| Clock ids | Source |
|---|---|
| `REALTIME`, `REALTIME_COARSE`, `REALTIME_ALARM`, `TAI` | `host_epoch()` (TAI = REALTIME: the TAI offset is 0, as on a Linux machine where nothing set it) |
| `MONOTONIC`, `MONOTONIC_RAW`, `MONOTONIC_COARSE`, `BOOTTIME`, `BOOTTIME_ALARM` | `host_now()` |
| `PROCESS_CPUTIME_ID`, `THREAD_CPUTIME_ID`, `((~pid) << 3) | which` | the CPU time the host counts while a process runs, plus the running stretch |

A coarse clock reads the precise one: allowed, a coarse clock only promises no better
resolution. `CLOCK_PROCESS_CPUTIME_ID` counts the time the process runs, its system calls
included; the kernel cannot split user time from system time.

### 2.2 Sleeps

Each process keeps a small stack of sleep records in `time.c` (four deep), innermost last.
A sleep is known by the address of its request, so the retry after every wake-up continues
the same sleep (the rule in DEVELOPMENT.md that every blocking call is re-run), and a sleep
made inside a signal handler pushes its own record and leaves the one it interrupted alone.
It does not use `cur->sleep_until`: that field is shared by every timed call (a 10 ms
`nanosleep` in a handler that interrupted a 300 ms `mq_timedreceive` once slept 268 ms;
found by the IPC session). timetest checks it with a 300 ms `ppoll`.

When a signal handler is about to run while a sleep is in progress, the sleep is cut: the
time it had left is written to `rem` at once, before the handler runs, as Linux writes it,
and the sleep ends with `EINTR` (a sleep never restarts after a handler, on Linux either).
The hook is `sig_hook_interrupted`, a function pointer the signal code calls; `time_init`
sets it at kernel start. Before, the time left was measured after the handlers (a 300 ms
handler gave `rem` 163 ms instead of about 960), and a handler's own sleep took over the
one record of the process (the outer sleep started over and returned 0 after a second).

`SLEEP_RETRY_CUT` in `time.c`: main's signal layer makes an interrupted call again after
the handlers and turns it into `EINTR` with a flag (`eintr_next`) that a delivery nested in
the handler can take for its own call (section 7). So a cut sleep keeps its record, and its
retry fails with `EINTR` in `time.c` even when the flag went elsewhere. The cost: a handler
that sleeps on the very same `struct timespec` as the sleep it cut gets `EINTR` at once.
The signals branch (#81) fails the call in the libc instead (`SIGTAKE_EINTR`), with no
retry; at that merge the constant goes to 0 and the cost goes away.

Deadlines: a relative sleep on any wall clock and an absolute `CLOCK_MONOTONIC` one are kept
in `performance.now` time. An absolute `CLOCK_REALTIME` deadline stays in `Date.now` time and
is looked at again at least once a second (`REAL_RECHECK_MS`), so it follows a step of the
computer's clock or a suspend instead of being turned into a monotonic deadline once. One
clock read per entry: the first entry computes the deadline from it, a retry the time left.
CPU-clock sleeps keep the measured pid and its generation (`pgen`, bumped when a process
ends), so a new process with the same pid is never counted.

### 2.3 POSIX timers

A timer on a wall clock sits on the kernel's timer heap (`kernel/timer.c`: a binary heap,
decision 5.2 d; the network uses it too), so it fires on time even when its process is
parked in a call with no timeout. The heap is an array of pointers, each timer keeping its
slot: insert, cancel, move and taking the earliest are O(log n). It grows by doubling and
shrinks when a quarter full. A POSIX timer reserves its slot at `timer_create`, so arming one
never fails for lack of memory.

When a timer expires it sends its signal with `sig_send_timer`. If the signal is now pending
(blocked, or waiting for the process's next system call), the timer is **parked**: it is not
armed again until the signal is taken or dropped. The signal code then calls
`sig_on_dequeue`; the timer counts the expiries it missed while parked, from its schedule, as
that signal's overrun (`timer_getoverrun` in the handler, `si_overrun` once siginfo carries
it), and arms for the next one. This is what Linux does. A timer whose signal stays blocked
costs nothing after its first expiry. A signal that did not become pending (ignored, acted on
at once, or merged into a pending one of the same number) brings no report, so the timer looks
again later, each time twice as long, from 1 ms to 64 ms, without moving its schedule.

Each arming has a tag, unique on the machine, that travels with the signal (`ktag`, seen by
the kernel only). A signal from before a `timer_settime` or a `timer_delete`, or from another
timer that got the same id (ids are reused at once), is recognised as stale. A process cannot
forge it: `sig_send` always stores 0 there. Timers are found by tag in the owner's list; no
table is indexed by a value a process gave.

Limits: 256 timers per process (`MAX_TIMERS`) and 1,024 per user, counted by real uid over
all its processes (`TIMERS_PER_UID`), as Linux bounds them with `RLIMIT_SIGPENDING` (each
Linux timer holds one preallocated signal). Then `EAGAIN`.

A `SIGEV_NONE` timer is never put on the heap; `timer_gettime` works out its remaining time.
An absolute `CLOCK_REALTIME` timer follows `Date.now`: at each expiry check its deadline moves
by what `Date.now` moved against `performance.now` (changes over 2 ms), and its host wait is
at most one second.

A timer on a CPU clock, `ITIMER_VIRTUAL` and `ITIMER_PROF` count CPU milliseconds of the
process they measure. They are checked when the host reports that process's CPU time
(`proc_account`: every blocking call and the end of every time slice), and at the time-slice
check of its system calls (every 256th call, `time_slice_check` from `slice_over`, which
reads the clock there anyway). A process that computes and makes system calls gets them on
time (ITIMER_PROF every 2 ms over 100 ms of calls: 35 to 50 signals of 50 in timetest; before,
about one per 8 ms slice). A stretch with no system call cannot be interrupted (nothing can
stop running WebAssembly): its expiries come at the first check after it, the missed ones
counted as overruns, or merged into one signal for the interval timers. Each measured pid has
its own list of armed CPU timers and a count (`time_cpu_armed`), so a park or a slice check of
a process that nothing measures costs one load; before, one armed CPU timer anywhere made
every park of every process scan every POSIX timer on the machine. When a process ends, the
CPU timers that measure it are disarmed and its generation moves on.

### 2.4 Time zones (libc)

Order: `TZ=":NAME"` or `TZ="NAME"` names a zone file (absolute, or under
`/usr/share/zoneinfo`); a `TZ` that names no file is read as a POSIX TZ string (with the
RFC 8536 extensions: hours up to 167, negative times, `<+03>` names); `TZ` unset reads
`/etc/localtime`; otherwise UTC. A `TZ` that is neither a file nor a valid string is UTC
under the name it gives, and dst without a rule takes the US rule, both as glibc. `mktime`
resolves an hour that happens twice and a time inside a gap the way glibc does (checked
against glibc on the build machine). Zone files are read into the heap and freed after
parsing.

The zone table (decision 5.4 c): `TZ=NAME` with no zone file of that name looks NAME up in
`/usr/share/zoneinfo/tzrules.tab`, one line per zone, its name and the POSIX TZ string it
follows today. The file is read only then (17,141 bytes, 598 zones; 4,957 gzipped), not
compiled into the C library, so programs that use local time do not grow by it. It is made
by `tools/zonetab.mjs` from the compiled zone files of the build machine (IANA's time zone
database 2026f, public domain): the footer of each file is its rule after the last
transition. Dates before a zone's last rule change come out with today's rule. A zone whose
recent years are a list of transitions rather than a rule gets the rule the list ends with:
Africa/Casablanca reads `<+00>0` all year, while its zone file gives +01 for July 2026. `TZ`
unset still means `/etc/localtime`, then UTC (the default zone is deferred, 5.4).

Zone files are checked as the reference code checks them: at most 2,000 transitions, 256
types, 256 bytes of names and 50 leap seconds, the two indicator counts 0 or the number
of types, and no offset of -2^31 (RFC 8536); every size is worked out in 64 bits. Before, the six counts were added in a 32-bit
`long` and a crafted 64-byte file read about 20 KB past its buffer or wrote 2^29 entries into
`malloc(0)`. Each field of a POSIX TZ offset is bounded as its digits come. A set-user-ID or
set-group-ID program (real and effective ids differ) ignores a `TZ` that names a file by an
absolute path other than `/etc/localtime`, as glibc; relative names with `..` were already
refused.

### 2.5 A change to the firmware: the kernel's timer fires at every yield

This is a change to `boot/host.mjs` and is listed on its own so it can be reviewed apart.

The host already wakes due sleepers at every yield, because "some event loops serve a
steady stream of messages ahead of timers". The kernel's own timer (one `setTimeout`, for
the network and now POSIX timers) did not get the same treatment. Node serves up to a
thousand messages before it looks at its timers again, so while one process kept running
(yielding every 8 ms through the message channel) no kernel timer fired: in timetest, a
5 ms timer whose signal was blocked for 100 ms of busy work had sent nothing at all. Each
yield now also fires the kernel's timer when it is due: one comparison per yield.

It touches the scheduling of every process and overlaps with what the threads session
studies in `host.mjs`. The linux-only session measured the same starvation on its branch,
without this change: 25 reads of a 20 ms timerfd behind a spinning process took 205 s (505 ms
after it fixed its own blocking read), and 10 `epoll_wait` or `ppoll` calls on a timerfd took
80 s; its `pollbench` timer-spin mode reproduces it, and should be run on the merged tree. Cost on the cheap system call path: none measurable. Best batch of
`kbench` (getppid), five runs each, Node, load 1.75: kernel and host from `main` 6.9 ns; `main`
kernel with this host 6.9 ns; this kernel with `main`'s host 6.9 to 7.3 ns; this kernel and
host 6.9 ns. In Chromium (headless, load 2.3), three runs each: `main`'s firmware 11.5 to
12.0 ns, this firmware 10.5 to 12.5 ns.

### 2.6 The host's timers wait the time asked (review of 2026-12-04)

Three changes to `boot/host.mjs`, in `waitUntil`, used by the kernel's timer and by every
parked process's timeout:
- **No early wake.** `setTimeout` takes whole milliseconds in browsers (a WebIDL `long`: 1.5
  becomes 1) and fires up to 1 ms early in Node (libuv keeps its clock in whole ms). The host
  now asks for the time rounded up and, if the callback still comes early, waits again for the
  rest without resuming the program. Before, the kernel saw the sleep not yet over and parked
  the process a second time (a resume, a retry and a park for nothing).
- **No wait over 2^31-1 ms.** Above it `setTimeout` waits 1 ms in Node and 0 in browsers; a
  30-day timer made the kernel's timer fire about 850 times a second for its whole life. The
  kernel caps what it asks (`HOST_MAX_MS` in `kernel/timer.c`) and the host makes a longer
  wait in pieces.
- **Browsers: the wake-up goes through the message channel.** A program resumed inside a
  timer's task raises the timer nesting level, and from the fifth level browsers wait at least
  4 ms whatever was asked. Under Node, which has no such clamp, the wake-up stays in the timer
  callback.
The yield handler also reads `performance.now` once instead of twice.

## 3. Measurements

All on the build machine, Node 24 and headless Chromium, with seven other sessions sharing
it (load average given). Method: docs/PERFORMANCE.md (noinline batches, best and first).

**No slower on the paths that were there.** sysbench, best and median of four runs each, Node,
load 1.4: getppid `main` 8.12 / 8.16 ns, this branch 8.13 / 8.14; read 29.19 / 32.35 against
29.31 / 29.40; pipe 55.30 / 55.45 against 55.10 / 55.48; clock_gettime 75.34 / 75.47 against
72.68 / 76.56. spawn + wait, four runs: `main` 50.1 to 51.9 us, this branch 51.5 to 52.3 us
(about 1% higher, within what the runs vary by, not studied further).

**Reading the time** (`timebench`, best batch, ns per call):

| Call | Node (load 1.9) | Chromium (load 2.2) |
|---|---|---|
| getppid (floor) | 7.0 | 7.0 |
| clock_gettime(CLOCK_MONOTONIC) | 73 to 77 | 118 to 122 |
| clock_gettime(CLOCK_REALTIME) | 77 to 85 | 82 to 84 |
| clock_gettime(CLOCK_PROCESS_CPUTIME_ID) | 76 to 84 | 122 to 131 |
| gettimeofday (libc, through clock_gettime) | 79 to 86 | 83 to 99 |
| gettimeofday (system call 169) | 77 to 83 | 80 to 113 |
| time(NULL) | 78 to 86 | 82 to 113 |
| clock_getres(CLOCK_MONOTONIC) | 27 to 29 | 27 to 41 |
| timer_gettime | 86 to 96 | not run |
| timer_settime, no other timer armed | 792 to 908 before the change to `kernel/timer.c` below; 133 to 145 after | not run |
| timer_settime, 255 other timers armed | 1,126 to 1,188 (the walk of the sorted list) | not run |

In Chromium `CLOCK_REALTIME` (Date.now) is cheaper than `CLOCK_MONOTONIC` (performance.now),
as PERFORMANCE.md found for the bare imports.

**`kernel/timer.c`: fewer calls into the host.** Asking the host for a new timeout
(clearTimeout and setTimeout) was most of a `timer_settime`. When the earliest deadline only
moves later, the timeout the host holds is now kept; it fires early once and the kernel asks
for the right time then. 792 to 908 ns became 133 to 145 ns. TCP's retransmission timer,
pushed back on every acknowledgement, takes the same path. nettest 89/0 and routertest 24/0
after the change.

**The host clock's step.** `clock_getres(CLOCK_MONOTONIC)` measures it: 125 to 288 ns under
Node (mostly the cost of the call), 0.1 ms in Chrome, about 1 ms in Firefox (not run here).

**Time zones against glibc.** The libc's `localtime` against glibc's (Python's `time`
module) for 12 real zone files copied from the build machine into a test image only
(Lisbon, New York, Sydney, Kolkata, Sao Paulo, Chatham, Casablanca, Dublin, St Johns,
Tehran, Apia, Troll): every 522,007 s from 1900 to 2100 and every 30 minutes through 2026
and 2027, 47,131 points per zone, 565,572 in all: 0 differ. `mktime(localtime(t)) == t` for
all of them except two points in Casablanca, which glibc gets wrong too (section 7).

**Against Linux.** The uc-os-dev session's conformance tester (raw system calls on the build
machine's Linux 7.2.8 as the reference): all 16 time calls pass, 44 cases (2026-12-01, after
four fixes it found: `clock_settime` on a CPU clock, `clock_nanosleep` on a thread CPU clock,
on our own process CPU clock, and `timer_settime` with no new value).

**Stability.** `make test` (now with timetest) all green: ktest 344/0 and 62/0, libctest 335/0,
uconftest 66/0, timetest 116/0, sh-tests 250/0, audio 37/0, nettest 89/0, routertest 24/0,
platform-local 27/0. kfuzz (20,000 calls, 4 workers) seeds 1 to 6 PASS with heap difference 0,
and `regress` PASS; seeds 9 to 14 PASS. Some runs ended with no verdict: see section 7, one
cause older than this branch, one in it (fixed in 66560ce).

**After the sleep fix** (66560ce, 2026-12-04, fresh build): `make test` all green with the same
counts, and `kfuzz regress` 7 of 7 with heap difference 0. kfuzz on a private copy with the
files branch's three-line hangup fix added, seeds 5, 7 and 8, 20,000 calls, 4 workers, 10 runs
each, six busy loops (load 4.8 to 11.3): 0 runs without a verdict in 30. All 30 fuzzed cleanly
(heap difference 0, no names left behind); in one (seed 5, load 10.9) the ktest that follows
failed one check, see section 7.

**After the review fixes** (2026-12-04). Node 24, the build machine shared with other
sessions. "Before" is 8582e18 (this branch merged with main), "after" this tree; both with a
counter added to a private copy of `boot/host.mjs` (calls of `timer_fire`, parks by kind).

| Case | Before | After |
|---|---|---|
| 16 processes, 256 periodic 1 ms timers each, signal blocked, each sleeps 2 s (whole run under `/usr/bin/time`) | 153.4 s wall, 149.6 s CPU | 2.25 s wall, 0.37 s CPU (the cap lets 1,024 timers be made); with the cap lifted, all 4,096 made: 2.44 s, 0.63 s |
| the same, 4,096 timers whose signal is ignored (back-off), cap lifted | not run | 2.41 s wall, 0.58 s CPU |
| an idle `sh` sleeping 2 s, for scale | | 2.12 s wall, 0.12 s CPU |
| a 30-day timer, then a 1 s sleep: kernel timer firings | 710 (Node prints `TimeoutOverflowWarning` each time) | 0 |
| 100 sleeps of 0.5 / 1 / 1.5 / 2 / 5 ms: mean, and parks | 1.66 / 1.46 / 2.52 / 2.56 / 5.65 ms; 102 / 103 / 188 / 201 / 202 parks | 1.19 / 1.21 / 2.21 / 2.22 / 5.23 ms; 100 parks each |
| absolute 1 ms loop, 200 times | 201.0 ms, 14 iterations over 2 ms late | 200.9 ms, 0 |
| `nanosleep(1 s)` cut at 40 ms, the handler sleeps 10 ms | returns 0 after 1,051 ms, `rem` not written | `EINTR` after 52 ms, `rem` 959 ms |
| the same, a 300 ms handler making calls | returns 0 after 1,343 ms | `EINTR` after 341 ms, `rem` 960 ms |
| ITIMER_PROF every 2 ms, 100 ms of CPU in system calls (timetest) | 12 signals | 49 |
| absolute `CLOCK_REALTIME` sleep and timer 5 s ahead, `Date.now` stepped 10 s forward after 0.5 s (a private harness) | 5,002 ms and 5,004 ms | 1,001 ms and 1,002 ms |
| crafted zone file B (`revtz`) | the child dies of signal 11 | UTC, exit 0 |

The system call paths that were there are unchanged: `sysbench`, best of four runs each,
alternating, Node: getppid 14.2 and 14.2 ns, read 50.5 and 50.4, write 24.3 and 24.3, pipe
95.5 and 95.3, open and close 217 and 218, stat 159 and 159, clock_gettime 127 and 127,
spawn and wait 117 and 119 us (before, after). The hot path of `syscall_pid` has no new code;
`slice_over` (every 256th call) gained one load. `timebench`: `timer_settime` with no other
timer armed 234 ns before, 249 after (the arming's tag, the CPU list check); with 255 others
armed 2,063 ns before, 973 after (the heap). Size: `kernel.wasm` 173,979 bytes before,
179,291 after (gzip 69,732 and 71,797); programs that read time zones grow by about 1 KB
(`stat` 35,057 to 36,165 bytes, `find` 73,115 to 74,230, `dpkg` 206,584 to 207,611); the
zone table is a file of 17,141 bytes in the image, not code.

Periodic timers faster than the host's timer step are unchanged: with a handler and `pause`,
100 us and 1 ms timers give about 830 to 870 signals a second under Node (setTimeout cannot
wait under 1 ms there; the expiries in between are counted as overruns). Running the kernel's
timer from the message channel instead would spin a CPU core while it waits; not done.

Fuzzing the zone file reader: `libc/src/tz.c` built natively for 32-bit x86 (as wasm32, `long`
is 32 bits) with AddressSanitizer and libFuzzer, inputs either a zone file or a TZ string,
seeded with the 392 zone files of the build machine and the two crafted files. The reader
from 8582e18 fails at once on both crafted files (heap-buffer-overflow, a read and an 8-byte
write); this one ran FUZZ_RESULT. All 599 zone files of the build machine still load.

## 4. What the "run any distro in the browser" goal needs from this area

Distribution programs run today only through `lx` (riscv64), which has its own system call
layer on this kernel (`bin/lx/sys.c`):

| Call | `lx` now | Better in the kernel? | Native wasm programs |
|---|---|---|---|
| `clock_gettime` | passes the clock id through | done in the kernel: every id now answers, CPU clocks of other pids too | need it |
| `clock_getres` | answers 1 ns for every clock | the kernel now answers the real step; `lx` could pass it through | rarely |
| `nanosleep`, `clock_nanosleep` | converted; `rem` not filled | the kernel now fills `rem` and does absolute sleeps; `lx` could pass them through | need it |
| `gettimeofday`, `times` | converted | `times` belongs to the processes session | need it |
| `setitimer`/`getitimer` | `ENOSYS` with a timer | the kernel now has all three; `lx` must turn the host signal into a guest signal (it emulates signals itself) | need it |
| `timer_*` | `ENOSYS` | the kernel has them; same signal mapping needed in `lx` | some (glib, systemd, libuv use timerfd instead: linux-only session) |
| `adjtimex`, `clock_settime` | `ENOSYS` | the kernel answers like a container without `CAP_SYS_TIME`; chrony, ntpd and systemd-timesyncd expect exactly that in a container | no |
| time zone files | the guest reads its own `/usr/share/zoneinfo` from its root | not a kernel matter | the libc reads TZif now; the data question is 5.4 |

Distributions also expect `/etc/localtime` and `/usr/share/zoneinfo` (Debian's `tzdata`
package installs both), which apt could already install into a guest root.

## 5. Choices for the owners, and what was decided

Decided by the owner (ruislayer) on 2026-12-03 (DECISIONS.md 39 to 43 on the branch; they get
new numbers after main's). Built after the review of 2026-12-04: 5.2 d (the binary heap,
2.3) and 5.4 c (the zone table, as one file read on demand, 2.4). Not built: 5.1 F, 5.2 b,
5.3 d, the default zone. The options below stay as the record of what was weighed.

| Topic | Decision |
|---|---|
| 5.1 faster clock | A: reading the clock stays a system call. F: yes, one cheap time source inside the kernel with a documented accuracy |
| 5.2 timer structure | b: `ITIMER_REAL` moves onto the timer list. d: a binary heap; the PR lists the options with their measurements |
| 5.3 setting the clock | d: root may set an offset for the machine, and `adjtimex` may slew it. Open: lost at reload (b) or kept in the store (c) |
| 5.4 zone data | c: one table of today's rule per zone; the PR lists the other options with their sizes. Default zone: the visitor's, not taken from the browser; deferred |
| 5.5 realtime resolution | `Date.now` stays |


### 5.1 A faster clock

Today every clock read is a system call that calls the host. Options:

Measured with a prototype (`clockproto`, not in the tree), best batch in ns per call, three
runs each, the rows of one run compared with each other. Load 2 to 5. The absolute figures
for A in this program are higher than `timebench` gives (73 and 118 ns); the reason was not
found, so only the comparison inside one run is quoted.

| Option | Node | Chromium | Accuracy | What it changes |
|---|---|---|---|---|
| A. Keep: every read is a system call that calls the host (now) | 123 to 135 | 164 to 207 | exact (the host clock's step: 0.1 ms in Chrome) | nothing |
| B. The libc imports the host clock itself (`performance.now`, `Date.now`), no kernel | 88 to 92 (performance.now), 93 to 103 (Date.now) | 126 to 152 (performance.now), 76 to 96 (Date.now) | exact | programs import more than `syscall` and `block` from the host (an architecture rule today: ARCHITECTURE.md); `lx` and programs built before keep working; CPU clocks still need the kernel |
| C. The kernel answers from the last time it read the clock, no host call (`CLOCK_*_COARSE`, or all clocks) | 50 to 54 | 47 to 59 | wrong by the time since the kernel last read the clock: measured 50.0 ms stale after 50 ms of computing without a system call. Refreshing it at every entry costs what A costs; at every 256th call (as the time slice does) the error is at most 256 calls' worth while the program makes calls, unbounded when it does not | only the kernel; a coarse clock may be wrong by a tick on Linux (1 to 10 ms), not by an unbounded amount |
| D. The host writes the time into each program's memory when it resumes it; the libc reads it with a load | not built; a memory load is about 1 ns | not built | as C, and worse: a loop that waits for the time to pass without a system call never sees it change | a fixed place in every program's memory written by JavaScript (no JavaScript in the data path today) |
| E. A clock inside WebAssembly | none exists | | | |

F. **A cheap time source inside the kernel** (not visible to programs). Kernel code reads the
host clock for its own timestamps: file times (`vfs_now`), TCP round trips, and now the IPC
session's System V times. One `host_epoch()` read costs about 70 ns; the IPC session built
its own cache (resume time plus an offset read once) and halved `msgsnd`+`msgrcv` and `semop`
(0.20 to 0.10 us, their measurement). Other areas are starting to do the same, each with
its own error and its own offset. One kernel function, defined here with a documented
accuracy, would replace them: for example the time the host passed at the last resume
(exact to within the current running stretch, which a time slice bounds at 8 ms for a
process that makes system calls) plus one wall-clock offset that `clock_settime` (5.3) would
update. Choosing it, its accuracy and who must use it is for the owners.

### 5.2 One timer structure

Today there are four ways a deadline is kept:
1. the kernel's sorted timer list with one host `setTimeout` (`kernel/timer.c`): network,
   POSIX timers on wall clocks, the CPU timer kick;
2. one host `setTimeout` per parked process (`block(ms)`): `nanosleep`, `ppoll`, timed reads;
3. `ITIMER_REAL`, checked lazily: at every 256th system call and when the process blocks
   (each blocking call shortens its own timeout to the alarm, `block_sig` in `proc.c`);
4. CPU timers, checked when the host reports CPU time.

| Option | What changes | Facts |
|---|---|---|
| a. Keep the four | nothing | works; tests green |
| b. Move `ITIMER_REAL` onto the list (1) | `signal.c` (sys-signals' file), `block_sig` no longer needs the alarm | one `struct ktimer` per process that uses `alarm`; the alarm then fires for a parked process without every blocking path having to shorten its timeout; the lazy check at every 256th call goes away |
| c. Also move the per-process timeouts (2) onto the list | `block()` and the host's `makeBlock` | one host timer for the whole machine; the kernel wakes processes itself; host code gets smaller; insertion cost grows with the number of sleepers |
| d. The structure itself | `kernel/timer.c` | sorted list today: insert O(n), next O(1). Measured: `timer_settime` with 255 other armed timers costs 1,126 to 1,188 ns against 133 to 145 ns with none (Node), the walk of the list. A binary heap is O(log n) both ways; a timer wheel is O(1) but rounds deadlines to its tick. With (c) and 64 processes the list stays short |

### 5.3 What setting the clock means in a browser

The page cannot set the computer's clock.

| Option | Facts |
|---|---|
| a. Refuse (now) | `EPERM`, as Linux answers a process without `CAP_SYS_TIME` (a container). `date -s` fails; chrony, ntpd and systemd-timesyncd are written to cope |
| b. Root may set it, as an offset per machine, lost at reload | `CLOCK_REALTIME`, `gettimeofday`, `time()` follow; file times need a matching change in `vfs_now` (its strictly increasing rule would hold stamps at the old maximum after a step back, unless it is reset at the step) |
| c. As b, kept in the store across reloads | the offset survives; a wrong clock survives too |
| d. b or c, plus `adjtimex` slewing | only for time daemons; a browser's clock is already kept by the computer |

### 5.4 Where time zone data comes from

The libc reads zone files and POSIX TZ strings; the image has no zone files.

| Option | Size | Facts |
|---|---|---|
| a. None (now) | 0 | only `TZ="WET0WEST,M3.5.0/1,M10.5.0"`-style strings work; local time is UTC by default |
| b. IANA's tz database, compiled to zone files | 600 files, 701,557 bytes; 182,624 bytes as tar.gz (measured on the build machine's tzdata, without `right/` and `posix/`) | third-party data (public domain), so an owner must allow it; needs a compiler from the source text (`tzdata.zi` is about 102 KB), which would be ours, or ship the compiled files |
| c. Only today's rule per zone: a table of name and POSIX TZ string | 599 zones, 16,989 bytes (4,838 gzipped); 94 distinct rules | dates before the last rule change come out wrong; still IANA data |
| d. From the browser: the page asks `Intl` for the zone name and probes `Date` for its offsets, then writes `/etc/localtime` for that one zone | one file, a few KB | no data in the image; the browser's ICU carries the database; `boot/` (firmware) code; history only as far as probed |
| e. Debian's `tzdata` package through apt | installs a, b's files into a root | fits the package manager; needs apt with a network or a mirror |

A separate product question: should local time default to UTC (now) or to the visitor's
zone (option d makes that possible)?

### 5.5 Resolution of the realtime clock

`CLOCK_REALTIME` comes from `Date.now`: whole milliseconds. File times already use the boot
wall time plus `performance.now` (finer). Options: keep `Date.now`; or use the file-time
source for `CLOCK_REALTIME` too (finer and consistent with file times, but it does not
follow a change of the computer's clock until reload, and a double holds about 0.24 µs at
today's epoch); or the latter, resynced to `Date.now` now and then. Cost: Node about the same (77 to 85 ns against 73 to 77 for performance.now through `clock_gettime`); Chromium `Date.now` is cheaper (82 to 84 ns against 118 to 122).

## 6. Dependencies on other areas

- **signals (#81), the interfaces this branch uses.** This branch has main's signal code
  plus the smallest change that gives the time code what #81 provides, under #81's names, so
  that at the merge `kernel/signal.c` is #81's and `kernel/time.c` keeps its code:
  - `struct ksig { s32 code; u32 w[3]; u32 ktag; }`: a timer's signal carries code `SI_TIMER`,
    `w[0]` timer id, `w[1]` overrun, `w[2]` `sigev_value`, `ktag` its arming's tag.
  - `int sig_send_timer(p, sig, info)`: needed result: **1 when the signal is now pending as
    the timer's (so `sig_on_dequeue` will see it), 0 otherwise** (ignored, acted on at once,
    merged into a standard signal already pending, or `-EAGAIN` from the real-time quota). #81
    returns 0 or `-EAGAIN` today: the 1 is the change it needs.
  - `sig_on_dequeue(p, sig, info)`: called when a timer's signal is taken, **and also when it
    is dropped without delivery** (`discard`: SIGCONT and stop signals, `sigaction` to ignore;
    `apply_default` from `after_unblock`). Otherwise a parked timer would stay parked. The time
    code writes `info->w[1]` (the overrun) there, before the siginfo is copied out.
  - `sig_hook_interrupted(p)` at `SIGTAKE_FIRST` and `sig_hook_eintr[0](p)` at `SIGTAKE_EINTR`,
    as #81 has them. `time_init()` (called from `kernel/main.c`) sets all three.
  - **One mechanism for `rem`**: the time code writes it when the sleep is cut. #81's
    `sys_nanosleep` goes (the call is `do_sleep` in `time.c`), sleeps never set `left_uaddr`,
    so `SIGTAKE_EINTR` writes nothing for them. `SLEEP_RETRY_CUT` goes to 0 (2.2).
  - Linux preallocates one queue entry per timer, so a timer's signal is never refused for
    lack of room. With #81's per-uid quota (`SIGQ_USER`, 1,024) a timer on a real-time signal
    can get `-EAGAIN`; the timer then backs off. A parked timer holds one entry at most, and
    `TIMERS_PER_UID` is the same 1,024, so exempting `SIGQ_KTIMER` sends from the quota (or
    charging the entry at `timer_create`) would match Linux; that is #81's code.
  - `si_value`, `si_timerid` and `si_overrun` reach handlers once #81's siginfo is merged
    (`w[0..2]`); main's `struct sigtake` has no room for them.
- **signals:** `ITIMER_REAL` stays where it is (decision 5.2 b, not built: it is in #81's file).
- **threads:** `SIGEV_THREAD`; per-thread CPU clocks and `pthread_getcpuclockid`; timers
  directed at one thread.
- **processes:** `times` and `getrusage` read the same CPU time; a growable process table
  would need the per-pid arrays in `time.c` (`ptimers`, `itimers`, `sl`, `sl_n`, `cpu_list`, `time_cpu_armed`, `pgen`) to
  move into `struct proc`.
- **linux-only:** `timerfd` should reuse the POSIX timer code and the timer list instead of
  a second implementation.

## 7. Not done, not tested

- Two Linux 7.2 details left as they are (seen by the conformance tester of the uc-os-dev
  session, kept out of its comparison): Linux still reports the old expiry from
  `timer_gettime` on a disarmed `SIGEV_NONE` timer (here it reads 0), and Linux rounds the
  remaining time of `ITIMER_VIRTUAL` and `ITIMER_PROF` up by one tick (here it is exact).
- Setting the clock (5.3), the fast clock (5.1 F), `ITIMER_REAL` on the heap (5.2 b), the
  default zone (5.4).
- Tested under Node and Chromium only, not Firefox (clock step about 1 ms) or Safari. The
  host changes of 2.6 (rounding up, the message-channel wake-up) were measured under Node
  only; the browser path was not run.
- main's signal layer still loses an `EINTR` in one case: a delivery nested in a handler (a
  handler's own blocking call, or the time slice ending inside a handler) takes the outer
  call's `eintr_next`. For sleeps the time code no longer depends on it (2.2: a cut sleep
  fails with `EINTR` on its retry). For other calls it stays until #81 merges. The handler's
  own call may get a spurious `EINTR` meanwhile.
- With `SLEEP_RETRY_CUT` (main's signal layer): a handler that sleeps on the very same
  `struct timespec` as the sleep it cut gets `EINTR` at once.
- A timer deleted while its signal is pending: the signal is still delivered (Linux 6.13 and
  later drop it). A timer whose signal is ignored backs off (1 to 64 ms) instead of being
  parked until the action changes, as Linux 6.13 does with its "ignored" list; measured cost
  with 4,096 such timers: 2.41 s for a 2 s run, 0.58 s CPU.
- Timers faster than the host's timer step (1 ms under Node, 4 ms clamp in browsers) give
  their expiries as overruns, not as more signals.
- **kfuzz sometimes ended with no verdict: two causes, one older than this branch, one in it.**
  Some runs of seeds 5, 7 and 8 stopped 10 to 13 s in: the supervisor's progress lines stop,
  then Node exits (or hangs) because only parked processes are left.
  1. *Older than the branch:* the supervisor, pid 1, dies of SIGHUP (exit code 257) during a
     worker's system call. `hangup()` in `kernel/tty.c` sends SIGHUP to the whole session of
     a pty's foreground group when another session closes its master, and kfuzz leaves about
     20% of its workers in the supervisor's session and group. The sys-processes session saw
     it on an unchanged `main` kernel (4 of 16 runs). In a private build of this branch, 30
     runs: 12 without a verdict, 5 of them with pid 1 killed by SIGHUP; with a no-op SIGHUP
     handler in the supervisor, 2 of 30, neither killed. The files branch's three-line fix
     (the pty remembers the session that set its foreground group) removes it: in an
     alternating run of 30 each, 7 against 6 stalls, with 4 against 0 SIGHUP deaths.
  2. *In this branch, fixed (not committed yet):* `do_sleep` read the clock twice, once to
     test whether the sleep was over and once for the timeout handed to the host. When the
     deadline fell between the two reads, the second was negative, and the host takes a
     negative timeout as "wait for ever": pid 1 stayed parked in `nanosleep` with its
     deadline passed and no timer behind it (state dumped at the stall: last call 101, the
     host's deadline stale, not among its sleepers, the kernel's timer never armed). Load
     widens the gap between the reads: 0 stalls in 28 runs on an idle machine. Bisect under
     load (six busy loops), every variant with the hangup fix, 20 runs each: this branch 2,
     without the lazy re-arm 1, without the per-yield kernel timer 2, without the sleep
     record (one clock read, as `main`) 0. The fix reads the time left once. Alternating, under the same load, 40 runs each:
     this branch 3 stalls, with the fix 0. In all 3 stalls the dump shows the host received
     a negative timeout from `nanosleep` (-0.000015 to -0.000107 ms). Pooled, the variants
     that read the clock twice stalled 8 times in 100 runs and those that read it once 0 times
     in 60 (Fisher's exact test, one-sided, p about 0.02).
     No fast regression check: the race hits about once in 15,000 sleeps under load, and an
     armed `alarm()` masks it (the alarm replaces the bad timeout).
     With both fixes (a private copy of 66560ce plus the hangup fix, same seeds, six busy
     loops, load 4.8 to 11.3): 0 runs without a verdict in 30. The real merge of the files and
     time branches has not been fuzzed.
- Once, after a kfuzz run at load 10.9, ktest's "a spinning process is preempted" failed: the
  parent woke on time (100.6 ms, limit 150), but the spinning child had not made more than
  1,000 calls. ktest alone, 30 runs on 66560ce and 30 on its base b46a945, alternating, under
  six busy loops (load 2.2 to 9.6): 0 failures on both sides. Not explained; it may need the
  state a fuzz run leaves behind, or more load.
- Once in about 55 runs, before the sleep-time fixes, "an interrupted absolute sleep" failed
  and did not come back in 40 more runs; it prints its values if it happens again.
- An hour that happens twice where both readings are standard time (Africa/Casablanca,
  2026-09-20 01:00): `mktime` cannot tell them apart from `tm_isdst`; glibc gets the same
  two round trips wrong.
