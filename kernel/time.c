// SPDX-License-Identifier: GPL-2.0-or-later
/* Clocks, sleeps and POSIX timers (docs/syscalls/time.md).
 *
 * Two host clocks stand behind every clock id: host_now() (performance.now, monotonic,
 * milliseconds since the page started) and host_epoch() (Date.now, milliseconds since 1970,
 * in whole milliseconds). The CPU clocks come from the time the host has counted while a
 * process ran (proc_account) plus the current stretch for the caller.
 *
 * POSIX timers sit on the kernel's one timer heap (kernel/timer.c), so a timer fires on
 * time even when its process is parked in a call with no timeout. A SIGEV_NONE timer is
 * never put on the heap: its remaining time is worked out when someone asks.
 *
 * Setting the clock (clock_settime, settimeofday, adjtimex with modes) answers EPERM, as
 * Linux does for a process without CAP_SYS_TIME: what setting the clock should mean in a
 * browser is an open question for the owners (docs/syscalls/time.md, section 5). */
#include "kernel.h"
#include "net.h" /* struct ktimer, timer_set, timer_cancel */

#define MAX_TIMERS 256 /* per process; Linux bounds them by RLIMIT_SIGPENDING */

/* ---- reading the clocks ---- */

/* The smallest step of host_now(), measured once, the first time someone asks: 0.1 ms in
 * Chrome, about 1 ms in Firefox, well under a microsecond under Node (where the figure is
 * mostly the cost of the call). Bounded, so a clock that never moves cannot hang us. */
static s64 mono_res_ns(void) {
  static s64 res;
  if (res) return res;
  double best = 1e9;
  for (int k = 0; k < 3; k++) {
    double a = host_now(), b = a;
    for (int i = 0; i < 20000 && b == a; i++) b = host_now();
    if (b > a && b - a < best) best = b - a;
  }
  res = best >= 1e9 ? 1000000 : (s64)(best * 1e6);
  if (res < 1) res = 1;
  return res;
}

static double cpu_ms_of(struct proc *p) {
  double ms = p->cpu_ms;
  if (p->resumed_at > 0) ms += host_now() - p->resumed_at; /* running now (0 while parked: proc_account) */
  return ms;
}

/* The process a CPU clock id names, or NULL. Linux's encoding: pid = ~(id >> 3), the low two
 * bits say PROF, VIRT or SCHED (3 is invalid), bit 2 makes it a thread clock. With one thread
 * per process, a thread id is a pid. */
static struct proc *cpu_clock_proc(int clk) {
  if ((clk & 3) == 3) return NULL;
  int pid = ~(clk >> 3);
  if (pid == 0) return cur;
  if (pid < 0 || pid >= NPROC || procs[pid].state == P_FREE) return NULL;
  return &procs[pid];
}

enum { K_REAL, K_MONO, K_CPU, K_BAD };
static int clock_kind(int clk) {
  switch (clk) {
  case CLOCK_REALTIME: case CLOCK_REALTIME_COARSE: case CLOCK_REALTIME_ALARM: case CLOCK_TAI: return K_REAL;
  case CLOCK_MONOTONIC: case CLOCK_MONOTONIC_RAW: case CLOCK_MONOTONIC_COARSE:
  case CLOCK_BOOTTIME: case CLOCK_BOOTTIME_ALARM: return K_MONO;
  case CLOCK_PROCESS_CPUTIME_ID: case CLOCK_THREAD_CPUTIME_ID: return K_CPU;
  }
  return clk < 0 && cpu_clock_proc(clk) ? K_CPU : K_BAD;
}
/* The clock in milliseconds; 0 or -EINVAL. CLOCK_TAI equals CLOCK_REALTIME, as on a Linux
 * machine where nothing has set the TAI offset (adjtimex reports tai 0). The coarse clocks
 * read the precise one: allowed, a coarse clock only promises no better resolution. */
static int clock_ms(int clk, double *ms) {
  switch (clock_kind(clk)) {
  case K_REAL: *ms = host_epoch(); return 0;
  case K_MONO: *ms = host_now(); return 0;
  case K_CPU: *ms = cpu_ms_of(clk < 0 ? cpu_clock_proc(clk) : cur); return 0;
  }
  return -EINVAL;
}

static void ms_to_ts(double ms, struct timespec *ts) {
  if (ms < 0) ms = 0;
  ts->tv_sec = (s64)(ms / 1000.0);
  s64 ns = (s64)((ms - (double)ts->tv_sec * 1000.0) * 1e6);
  ts->tv_nsec = (long)(ns < 0 ? 0 : ns > 999999999 ? 999999999 : ns);
}
static int ts_valid(const struct timespec *ts) { return ts->tv_sec >= 0 && ts->tv_nsec >= 0 && ts->tv_nsec < 1000000000; }
static double ts_to_ms(const struct timespec *ts) { return (double)ts->tv_sec * 1000.0 + (double)ts->tv_nsec / 1e6; }

static long sys_clock_gettime(int clk, u32 uts) {
  double ms;
  if (clock_ms(clk, &ms)) return -EINVAL;
  struct timespec ts;
  ms_to_ts(ms, &ts);
  return copy_to_user(uts, &ts, sizeof ts);
}
static long sys_clock_getres(int clk, u32 uts) {
  int k = clock_kind(clk);
  if (k == K_BAD) return -EINVAL;
  if (!uts) return 0;
  struct timespec ts = {0, 0};
  s64 ns = k == K_REAL ? 1000000 : mono_res_ns(); /* Date.now counts whole milliseconds */
  ts.tv_sec = ns / 1000000000; ts.tv_nsec = (long)(ns % 1000000000);
  return copy_to_user(uts, &ts, sizeof ts);
}
static long sys_gettimeofday(u32 utv, u32 utz) {
  if (utv) {
    struct timespec ts;
    ms_to_ts(host_epoch(), &ts);
    struct { s64 sec; long usec; } tv = {ts.tv_sec, ts.tv_nsec / 1000};
    if (copy_to_user(utv, &tv, sizeof tv)) return -EFAULT;
  }
  if (utz) { int tz[2] = {0, 0}; if (copy_to_user(utz, tz, sizeof tz)) return -EFAULT; } /* the kernel's zone is UTC */
  return 0;
}

/* ---- setting the clock: refused until the owners decide what it means here ---- */

static long sys_clock_settime(int clk, u32 uts) {
  if (clk != CLOCK_REALTIME) return -EINVAL; /* only CLOCK_REALTIME can be set; CPU clocks too give EINVAL (measured on Linux 7.2) */
  struct timespec ts;
  if (copy_from_user(&ts, uts, sizeof ts)) return -EFAULT;
  if (!ts_valid(&ts)) return -EINVAL;
  return -EPERM;
}
static long sys_settimeofday(u32 utv, u32 utz) {
  if (utv) {
    struct { s64 sec; long usec; } tv;
    if (copy_from_user(&tv, utv, sizeof tv)) return -EFAULT;
    if (tv.sec < 0 || tv.usec < 0 || tv.usec >= 1000000) return -EINVAL;
  }
  if (utz) { int tz[2]; if (copy_from_user(tz, utz, sizeof tz)) return -EFAULT; }
  return -EPERM;
}
/* adjtimex: reading works; any change is refused like clock_settime. The host's clock is
 * kept by the computer's own time service, so the kernel reports it as synchronised. */
#define ADJ_OFFSET_SINGLESHOT 0x0001
#define ADJ_OFFSET_READONLY 0x2000
#define ADJ_ADJTIME 0x8000
static long sys_clock_adjtime(int clk, u32 utx) {
  if (clk != CLOCK_REALTIME) return clock_kind(clk) == K_BAD ? -EINVAL : -EOPNOTSUPP;
  struct k_timex tx;
  if (copy_from_user(&tx, utx, sizeof tx)) return -EFAULT;
  if (tx.modes & ADJ_ADJTIME) {
    if (!(tx.modes & ADJ_OFFSET_SINGLESHOT)) return -EINVAL;
    if (!(tx.modes & ADJ_OFFSET_READONLY)) return -EPERM;
  } else if (tx.modes) return -EPERM;
  u32 modes = tx.modes;
  memset(&tx, 0, sizeof tx);
  tx.modes = modes;
  tx.maxerror = tx.esterror = 1000; /* microseconds: the realtime clock counts whole milliseconds */
  tx.constant = 2;
  tx.precision = 1;
  tx.tolerance = 500 << 16;         /* MAXFREQ_SCALED: 500 ppm */
  tx.tick = 10000;                  /* 1,000,000 / USER_HZ (100) */
  struct timespec ts;
  ms_to_ts(host_epoch(), &ts);
  tx.time_sec = ts.tv_sec; tx.time_usec = ts.tv_nsec / 1000;
  if (copy_to_user(utx, &tx, sizeof tx)) return -EFAULT;
  return 0; /* TIME_OK */
}

/* ---- sleeping ---- */

/* A process's sleeps in progress, innermost last: a sleep made inside a signal handler
 * gets its own record and leaves the one below it alone. A sleep is known by the address
 * of its request, so the retry after a wake-up continues it.
 *
 * When a signal handler is about to run while a sleep is in progress, the sleep is cut
 * (time_sleep_interrupted): the time it had left goes to rem at once, as Linux writes it
 * before the handler runs, and the sleep fails with EINTR (time_sleep_eintr ends it). A
 * sleep never restarts after a handler, as on Linux.
 *
 * SLEEP_RETRY_CUT: main's signal layer makes the interrupted call again after the handlers
 * and fails it with EINTR from a flag that a nested delivery can take (docs/syscalls/time.md
 * section 7). So a cut sleep keeps its record, and its retry fails with EINTR here even if
 * the flag went elsewhere. The signals branch (#81) fails the call in the libc instead
 * (SIGTAKE_EINTR), with no retry: set this to 0 at that merge, so that a handler sleeping
 * on the same request as the sleep it cut starts a sleep of its own. */
#define SLEEP_RETRY_CUT 1
#define SLEEP_DEPTH 4
enum { SL_LIVE = 1, SL_CUT = 2 };
struct tsleep {
  u32 key;        /* the request's address | 1 */
  u8 state;       /* SL_LIVE or SL_CUT */
  u8 real_abs;    /* an absolute CLOCK_REALTIME deadline: until is in host_epoch milliseconds */
  int cpu_pid;    /* a sleep on a CPU clock: the process it counts; 0 = a wall clock */
  u32 cpu_gen;    /* pgen[cpu_pid] when the sleep began */
  double until;   /* host_now milliseconds; host_epoch (real_abs); or CPU milliseconds of cpu_pid */
  u32 rem;        /* where a relative sleep reports the time it had left; 0 = nowhere */
};
static struct tsleep sl[NPROC][SLEEP_DEPTH];
static u8 sl_n[NPROC];
/* Bumped when a process ends: a CPU clock, sleep or timer that names the old process stops
 * there, and does not count the CPU time of a new process given the same pid. */
static u32 pgen[NPROC];
static double cpu_now(int pid);
/* The longest a realtime-absolute deadline is waited for in one go. Date.now follows the
 * computer's clock (a time service step, a suspend), so the deadline is looked at again at
 * least this often; it is never computed once and turned into a monotonic one. */
#define REAL_RECHECK_MS 1000.0

static struct tsleep *sleep_top(int pid) { return sl_n[pid] ? &sl[pid][sl_n[pid] - 1] : NULL; }
/* Time left in ms; <= 0 when over (also when the measured process ended). */
static double sleep_left(struct tsleep *z) {
  if (z->cpu_pid) return pgen[z->cpu_pid] != z->cpu_gen ? 0 : z->until - cpu_now(z->cpu_pid);
  return z->until - (z->real_abs ? host_epoch() : host_now());
}
static void sleep_report(struct tsleep *z) {
  if (!z->rem) return;
  struct timespec ts;
  ms_to_ts(sleep_left(z), &ts);
  copy_to_user(z->rem, &ts, sizeof ts); /* a bad pointer here is the program's loss, as on Linux */
}

/* A signal handler ends a sleep with EINTR even with SA_RESTART (block_nr), as on Linux. On a
 * CPU clock: another process's CPU time cannot grow faster than the wall clock, so waiting
 * the CPU time still missing, then looking again, wakes on time; our own process uses no CPU
 * while it sleeps, so with one thread its sleep lasts until a signal, as on Linux.
 * One clock read per entry: the first entry computes the deadline from it, a retry the time
 * left. A negative timeout makes the host wait for ever, so it is never handed one. */
static long do_sleep(int clk, int flags, u32 ureq, u32 urem) {
  int pid = cur->pid;
  struct tsleep *z = sleep_top(pid);
  double remain;
  if (z && z->key == (ureq | 1) && (z->state == SL_LIVE || SLEEP_RETRY_CUT)) {
    if (z->state == SL_CUT) { sl_n[pid]--; return -EINTR; } /* the retry of a sleep a handler cut */
    remain = sleep_left(z);
    if (remain <= 0) { sl_n[pid]--; return 0; }
  } else {
    struct proc *m = NULL;
    if (clock_kind(clk) == K_CPU) { m = clk < 0 ? cpu_clock_proc(clk) : cur; if (!m || m->state == P_FREE) return -EINVAL; }
    struct timespec ts;
    if (copy_from_user(&ts, ureq, sizeof ts)) return -EFAULT;
    if (!ts_valid(&ts)) return -EINVAL;
    double ms = ts_to_ms(&ts), now;
    int abs = flags & TIMER_ABSTIME, real_abs = abs && clock_kind(clk) == K_REAL;
    if (m) now = cpu_now(m->pid);
    else if (real_abs) now = host_epoch();
    else now = host_now(); /* a relative sleep on any wall clock, or an absolute monotonic one */
    remain = abs ? ms - now : ms;
    if (remain <= 0) return 0;
    if (sl_n[pid] == SLEEP_DEPTH) { /* nested deeper than this: the outermost is forgotten */
      memmove(&sl[pid][0], &sl[pid][1], (SLEEP_DEPTH - 1) * sizeof sl[pid][0]);
      sl_n[pid]--;
    }
    z = &sl[pid][sl_n[pid]++];
    z->key = ureq | 1;
    z->state = SL_LIVE;
    z->real_abs = (u8)real_abs;
    z->cpu_pid = m ? m->pid : 0;
    z->cpu_gen = m ? pgen[m->pid] : 0;
    z->until = abs ? ms : now + ms;
    z->rem = abs ? 0 : urem;
  }
  double wait = z->cpu_pid == pid ? -1 : z->real_abs && remain > REAL_RECHECK_MS ? REAL_RECHECK_MS : remain;
  long r = block_nr(wait);
  if (r == -ERESTARTSYS && cur->block_ms == -2 && cur->state == P_RUN && z->state == SL_LIVE) { /* a handler is to run now */
    sleep_report(z);
    z->state = SL_CUT;
  }
  return r;
}
static long sys_clock_nanosleep(int clk, int flags, u32 ureq, u32 urem) {
  switch (clock_kind(clk)) {
  case K_BAD: return -EINVAL;
  case K_CPU: /* a thread clock: Linux answers EOPNOTSUPP (glibc turns it into EINVAL) */
    if (clk == CLOCK_THREAD_CPUTIME_ID || (clk < 0 && (clk & 4))) return -EOPNOTSUPP;
    return do_sleep(clk, flags, ureq, urem);
  }
  if (clk == CLOCK_MONOTONIC_RAW || clk == CLOCK_MONOTONIC_COARSE || clk == CLOCK_REALTIME_COARSE) return -EOPNOTSUPP; /* as Linux */
  if (clk == CLOCK_REALTIME_ALARM || clk == CLOCK_BOOTTIME_ALARM) { if (fscred[cur->pid].euid != 0 && vfs_enforce >= 2) return -EPERM; }
  return do_sleep(clk, flags, ureq, urem);
}
/* Hook (sig_hook_interrupted): a signal handler is about to run while p is in a call. A sleep
 * in progress reports the time it has left now, before the handler, as Linux does. */
static void time_sleep_interrupted(struct proc *p) {
  struct tsleep *z = sleep_top(p->pid);
  if (p != cur || !z || z->state != SL_LIVE) return; /* rem is in the caller's memory */
  sleep_report(z);
  z->state = SL_CUT;
}
/* Hook (sig_hook_eintr[0]): the interrupted call fails with EINTR. The sleep it was ends. */
static void time_sleep_eintr(struct proc *p) {
  if (sl_n[p->pid]) sl_n[p->pid]--;
}

/* ---- POSIX timers ----
 * A timer on a wall clock sits on the kernel's timer heap (kernel/timer.c). When it expires,
 * it sends its signal with sig_send_timer. If the signal is now pending (blocked, or waiting
 * for the process's next system call), the timer is parked: it is not armed again until the
 * signal is taken or dropped (sig_on_dequeue: ptimer_taken). Then it counts the expiries it
 * missed as the overrun of that signal, from its schedule, and arms for the next one, as Linux
 * does. A timer nobody takes signals from therefore costs nothing. A signal that did not
 * become pending (ignored, acted on at once, or merged into one of the same number already
 * pending) brings no report, so the timer looks again later, each time twice as long, from
 * 1 ms to 64 ms; its schedule does not move.
 * Each arming has a tag (seq), unique on the machine, that travels with the signal (ktag),
 * so a signal from before a timer_settime or a timer_delete, or from another timer that got
 * the same id, is recognised as stale. Timers are found by tag in the owner's list; no table
 * is ever indexed by a value a process supplied.
 * One user (real uid) may have TIMERS_PER_UID timers in all its processes, as Linux bounds
 * them with RLIMIT_SIGPENDING. */
#define TIMERS_PER_UID 1024
#define BACKOFF_MAX 64.0
struct ptimer {
  struct ktimer kt;    /* on the timer heap while armed (wall clocks; never for SIGEV_NONE) */
  struct ptimer *next; /* the owner's timers */
  struct ptimer *cpu_next; /* CPU-time timers: on cpu_list[cpu_pid] while armed and not parked */
  int id, pid, clock, notify, signo;
  u32 value;           /* sigev_value */
  u32 seq;             /* the tag of the current arming (never 0) */
  u8 uq;               /* the slot of tuid[] it is counted in */
  u8 real_abs;         /* an absolute CLOCK_REALTIME expiry: due follows changes of Date.now */
  u8 queued;           /* parked: its signal is pending and ptimer_taken will be told */
  u8 cpu_linked;
  double due;          /* host_now milliseconds (CPU milliseconds of cpu_pid for a CPU timer) of the next expiry; 0 = disarmed */
  double interval;     /* milliseconds; 0 = one shot */
  double real_off;     /* real_abs: host_epoch - host_now when due was last lined up with Date.now */
  int overrun;         /* expiries since its signal was sent, not counting that one */
  int overrun_last;    /* overrun of the signal last taken (timer_getoverrun) */
  double backoff;      /* ms: while signals bring no report, the next look is at least this far away */
  int cpu_pid;         /* a CPU-time timer: the process whose CPU time it counts; 0 = not one */
  u32 cpu_gen;         /* pgen[cpu_pid] when created */
};
static struct ptimer *ptimers[NPROC];
static struct { u32 key, n; } tuid[NPROC]; /* timers per uid: key uid + 1 (0 free) */
static u32 tseq;

static struct ptimer *ptimer_find(int id) {
  for (struct ptimer *t = ptimers[cur->pid]; t; t = t->next) if (t->id == id) return t;
  return NULL;
}
static u32 next_seq(void) { if (++tseq == 0) tseq = 1; return tseq; }
static int tuid_slot(u32 uid) {
  int free_slot = -1;
  for (int i = 0; i < NPROC; i++) {
    if (tuid[i].key == uid + 1) return i;
    if (!tuid[i].n && free_slot < 0) free_slot = i;
  }
  if (free_slot >= 0) tuid[free_slot].key = uid + 1;
  return free_slot;
}
/* Move a periodic timer's deadline past now; returns the expiries skipped. */
static s64 ptimer_forward(struct ptimer *t, double now) {
  if (t->interval <= 0) { t->due = 0; return 0; }
  double late = now - t->due;
  s64 n = late > 0 ? (s64)(late / t->interval) : 0;
  t->due += (double)(n + 1) * t->interval;
  if (t->due <= now) t->due = now + t->interval; /* rounding at huge counts */
  return n;
}
static void ptimer_add_overrun(struct ptimer *t, s64 n) {
  s64 v = (s64)t->overrun + n;
  t->overrun = v > 0x7fffffff ? 0x7fffffff : (int)v; /* DELAYTIMER_MAX */
}
/* A realtime-absolute timer: move due by what Date.now moved against performance.now since
 * it was last lined up. Changes under 2 ms are the two clocks' rounding and are left. */
static void real_sync(struct ptimer *t, double now) {
  if (!t->real_abs) return;
  double off = host_epoch() - now, d = off - t->real_off;
  if (d > 2 || d < -2) { t->due -= d; t->real_off = off; if (t->due <= 0) t->due = 1e-9; }
}
static void ptimer_fire(void *arg);
static void ptimer_arm(struct ptimer *t, double now, double at_least) {
  real_sync(t, now);
  double ms = t->due - now;
  if (ms < at_least) ms = at_least;
  if (t->real_abs && ms > REAL_RECHECK_MS) ms = REAL_RECHECK_MS;
  timer_set(&t->kt, ms, ptimer_fire, t);
}

/* ---- CPU-time timers: POSIX timers on a CPU clock, ITIMER_VIRTUAL and ITIMER_PROF ----
 * Their deadlines are in CPU milliseconds of the process they measure. They are checked when
 * the host reports that process's CPU time (proc_account: at every blocking call and the
 * end of every time slice), and at the time-slice check of its system calls (every 256th
 * call, time_slice_check), so a process that computes and makes calls gets them on time. A
 * stretch with no system call at all cannot be interrupted (nothing can stop running
 * WebAssembly): its expiries come at the first check after it, the missed ones counted as
 * overruns (POSIX timers) or merged into one signal (interval timers), as Linux merges
 * signals that are already pending.
 * Each measured pid has its own list of armed CPU timers and a count (time_cpu_armed), so a
 * park or a slice check of a process that nothing measures costs one load. */
struct itimer_cpu { double due[2], ival[2]; }; /* [0] ITIMER_VIRTUAL, [1] ITIMER_PROF */
static struct itimer_cpu itimers[NPROC];
static struct ptimer *cpu_list[NPROC];
u16 time_cpu_armed[NPROC];
static u64 cpu_due_mask;       /* pids whose CPU timers are due, for cpu_kick */
static struct ktimer cpu_kick; /* runs cpu_deliver on the next turn */
#define SIGVTALRM 26
#define SIGPROF 27

static double cpu_now(int pid) { return procs[pid].state == P_FREE ? 0 : cpu_ms_of(&procs[pid]); }
static void cpu_link(struct ptimer *t) {
  if (t->cpu_linked || !t->cpu_pid) return;
  t->cpu_next = cpu_list[t->cpu_pid]; cpu_list[t->cpu_pid] = t;
  t->cpu_linked = 1; time_cpu_armed[t->cpu_pid]++;
}
static void cpu_unlink(struct ptimer *t) {
  if (!t->cpu_linked) return;
  for (struct ptimer **pp = &cpu_list[t->cpu_pid]; *pp; pp = &(*pp)->cpu_next)
    if (*pp == t) { *pp = t->cpu_next; break; }
  t->cpu_linked = 0; time_cpu_armed[t->cpu_pid]--;
}
static void itimer_count(int pid, int w, double newdue) {
  struct itimer_cpu *it = &itimers[pid];
  if (!it->due[w] && newdue) time_cpu_armed[pid]++;
  if (it->due[w] && !newdue) time_cpu_armed[pid]--;
  it->due[w] = newdue;
}
static int cpu_due_any(int pid, double now) {
  struct itimer_cpu *it = &itimers[pid];
  if ((it->due[0] && now >= it->due[0]) || (it->due[1] && now >= it->due[1])) return 1;
  for (struct ptimer *t = cpu_list[pid]; t; t = t->cpu_next) if (now >= t->due) return 1;
  return 0;
}
static void ptimer_deliver(struct ptimer *t, s64 missed);
/* Deliver every CPU timer of pid that is due. A delivery can kill a process and free its
 * timers, so the scan starts again after each one; each fired timer moves past now, is
 * disarmed or is parked, so this ends. */
static void cpu_deliver_pid(int pid) {
  for (int n = 0; n < 4096 && time_cpu_armed[pid] && procs[pid].state == P_RUN; n++) {
    double now = cpu_now(pid);
    struct itimer_cpu *it = &itimers[pid];
    int w = it->due[0] && now >= it->due[0] ? 0 : it->due[1] && now >= it->due[1] ? 1 : -1;
    if (w >= 0) {
      if (it->ival[w] > 0) { s64 k = (s64)((now - it->due[w]) / it->ival[w]); it->due[w] += (double)(k + 1) * it->ival[w]; }
      else itimer_count(pid, w, 0);
      sig_send(&procs[pid], w ? SIGPROF : SIGVTALRM, 0x80, 0, 0);
      continue;
    }
    struct ptimer *t = cpu_list[pid];
    while (t && now < t->due) t = t->cpu_next;
    if (!t) return;
    s64 missed = ptimer_forward(t, now);
    if (!t->due) cpu_unlink(t); /* one shot: done */
    ptimer_deliver(t, missed);
  }
}
static void cpu_deliver(void *arg) {
  (void)arg;
  while (cpu_due_mask) {
    int pid = __builtin_ctzll(cpu_due_mask);
    cpu_due_mask &= cpu_due_mask - 1;
    cpu_deliver_pid(pid);
  }
}
/* From proc_account: pid's CPU time grew. Delivery happens from a kernel timer on the next
 * turn: the host is in the middle of parking that process here. */
void time_cpu_account(int pid) {
  if (!time_cpu_armed[pid] || !cpu_due_any(pid, cpu_now(pid))) return;
  cpu_due_mask |= 1ull << pid;
  if (!cpu_kick.armed) timer_set(&cpu_kick, 0, cpu_deliver, NULL);
}
/* From the time-slice check of a system call (kernel/syscall.c), when time_cpu_armed[cur]:
 * the clock was just read there. Inside a system call, so the signals go out at once. */
void time_slice_check(double now) {
  struct proc *p = cur;
  double c = p->cpu_ms + (p->resumed_at > 0 ? now - p->resumed_at : 0);
  if (cpu_due_any(p->pid, c)) cpu_deliver_pid(p->pid);
}

/* One expiry, and the ones missed since (missed): the signal goes out, and the timer parks if
 * it became pending. The signal can kill the owner, and its exit frees its timers: the
 * caller looks at the owner's state before it touches t again. */
static void ptimer_send(struct ptimer *t, s64 missed) {
  ptimer_add_overrun(t, missed);
  int pid = t->pid;
  struct ksig k = {SI_TIMER, {(u32)t->id, (u32)t->overrun, t->value}, t->seq};
  int queued = sig_send_timer(&procs[pid], t->signo, &k);
  if (procs[pid].state != P_RUN) return; /* the signal killed it: t is gone */
  if (queued) { t->queued = 1; t->backoff = 0; return; }
  /* not pending (ignored, acted on, or merged): no report will come */
  t->overrun_last = t->overrun; t->overrun = 0;
  t->backoff = t->backoff ? (t->backoff * 2 < BACKOFF_MAX ? t->backoff * 2 : BACKOFF_MAX) : 1;
}
static void ptimer_deliver(struct ptimer *t, s64 missed) {
  int owner = t->pid;
  ptimer_send(t, missed);
  if (procs[owner].state != P_RUN) return; /* the owner died: t was freed (time_proc_end) */
  if (t->queued) { cpu_unlink(t); return; } /* parked until ptimer_taken */
  if (t->cpu_pid) return; /* a CPU timer stays on its list; its next look is at the next check */
  if (t->due) ptimer_arm(t, host_now(), t->backoff);
}
static void ptimer_fire(void *arg) {
  struct ptimer *t = arg;
  double now = host_now();
  real_sync(t, now);
  if (t->due > now) { ptimer_arm(t, now, 0); return; } /* early: a capped wait, or the clock moved */
  s64 missed = ptimer_forward(t, now);
  ptimer_deliver(t, missed);
}
/* Hook (sig_on_dequeue): a timer's signal was taken (a handler is about to run) or dropped.
 * The timer counts the expiries it missed while parked, as that signal's overrun, and arms
 * for the next one. */
static void ptimer_taken(struct proc *p, int sig, struct ksig *info) {
  (void)sig;
  struct ptimer *t = ptimers[p->pid];
  while (t && t->seq != info->ktag) t = t->next;
  if (!t || !t->queued) return; /* stale: re-armed or deleted since */
  t->queued = 0;
  double now = t->cpu_pid ? cpu_now(t->cpu_pid) : host_now();
  if (t->interval > 0 && t->due && t->due <= now) ptimer_add_overrun(t, ptimer_forward(t, now) + 1);
  info->w[1] = (u32)t->overrun;
  t->overrun_last = t->overrun; t->overrun = 0;
  if (!t->due) return;
  if (t->cpu_pid && pgen[t->cpu_pid] != t->cpu_gen) { t->due = 0; return; } /* its clock's process ended while it was parked */
  if (t->cpu_pid) cpu_link(t); else ptimer_arm(t, now, 0);
}

/* setitimer and getitimer for ITIMER_VIRTUAL (1) and ITIMER_PROF (2), from the signal
 * code. Both count the whole time the process runs: the kernel cannot tell time spent in
 * the program from time spent in its system calls (ITIMER_VIRTUAL should count only the
 * first). */
static void ms_to_tv(double ms, s64 *sec, long *usec) {
  if (ms < 0) ms = 0;
  *sec = (s64)(ms / 1000.0);
  *usec = (long)((ms - (double)*sec * 1000.0) * 1000.0);
}
long time_getitimer_cpu(int which, u32 uval) {
  struct itimer_cpu *it = &itimers[cur->pid];
  int w = which - 1;
  struct k_itimerval v;
  memset(&v, 0, sizeof v);
  if (it->due[w]) { double left = it->due[w] - cpu_now(cur->pid); ms_to_tv(left > 0 ? left : 0.001, &v.value_sec, &v.value_usec); }
  ms_to_tv(it->ival[w], &v.interval_sec, &v.interval_usec);
  return copy_to_user(uval, &v, sizeof v);
}
long time_setitimer_cpu(int which, u32 unew, u32 uold) {
  struct itimer_cpu *it = &itimers[cur->pid];
  int w = which - 1;
  struct k_itimerval v;
  if (copy_from_user(&v, unew, sizeof v)) return -EFAULT;
  if (v.value_sec < 0 || v.value_usec < 0 || v.value_usec >= 1000000 || v.interval_sec < 0 || v.interval_usec < 0 || v.interval_usec >= 1000000) return -EINVAL;
  if (uold) { long e = time_getitimer_cpu(which, uold); if (e) return e; }
  double val = (double)v.value_sec * 1000.0 + v.value_usec / 1000.0;
  it->ival[w] = val > 0 ? (double)v.interval_sec * 1000.0 + v.interval_usec / 1000.0 : 0;
  itimer_count(cur->pid, w, val > 0 ? cpu_now(cur->pid) + val : 0);
  return 0;
}

static void ptimer_free(struct ptimer *t) {
  timer_cancel(&t->kt);
  cpu_unlink(t);
  if (tuid[t->uq].n) tuid[t->uq].n--;
  timer_unreserve(1);
  kfree(t);
}
static long sys_timer_create(int clk, u32 usev, u32 uid) {
  int cpu_pid = 0;
  switch (clock_kind(clk)) {
  case K_BAD: return -EINVAL;
  case K_CPU: {
    struct proc *m = clk < 0 ? cpu_clock_proc(clk) : cur;
    if (!m || m->state != P_RUN) return -EINVAL;
    if (clk < 0 && (clk & 4) && m != cur) return -EINVAL; /* a thread clock: only our own thread */
    cpu_pid = m->pid;
    break;
  }
  }
  if (clk == CLOCK_MONOTONIC_RAW || clk == CLOCK_MONOTONIC_COARSE || clk == CLOCK_REALTIME_COARSE) return -EOPNOTSUPP; /* as Linux */
  if ((clk == CLOCK_REALTIME_ALARM || clk == CLOCK_BOOTTIME_ALARM) && fscred[cur->pid].euid != 0 && vfs_enforce >= 2) return -EPERM;
  /* A process killed inside its own call runs on until it next blocks (see fd_alloc): its
   * timers were freed by its exit and must not come back. */
  if (cur->state != P_RUN) return -EAGAIN;
  struct k_sigevent ev;
  int n = 0, id = 0;
  for (struct ptimer *t = ptimers[cur->pid]; t; t = t->next) n++;
  if (n >= MAX_TIMERS) return -EAGAIN;
  for (int again = 1; again;) { /* the smallest free id */
    again = 0;
    for (struct ptimer *t = ptimers[cur->pid]; t; t = t->next) if (t->id == id) { id++; again = 1; }
  }
  if (usev) {
    if (copy_from_user(&ev, usev, sizeof ev)) return -EFAULT;
    switch (ev.notify) {
    case SIGEV_THREAD_ID: if (ev.tid != cur->pid) return -EINVAL; /* one thread: its id is the pid */
      /* fall through */
    case SIGEV_SIGNAL: case SIGEV_THREAD: if (ev.signo <= 0 || ev.signo > 64) return -EINVAL;
      /* fall through */
    case SIGEV_NONE: break;
    default: return -EINVAL;
    }
  } else { memset(&ev, 0, sizeof ev); ev.notify = SIGEV_SIGNAL; ev.signo = SIGALRM; ev.value = (u32)id; }
  int uq = tuid_slot(fscred[cur->pid].uid);
  if (uq < 0 || tuid[uq].n >= TIMERS_PER_UID) return -EAGAIN; /* the user's share, as RLIMIT_SIGPENDING */
  if (copy_to_user(uid, &id, sizeof id)) return -EFAULT;
  struct ptimer *t = kzalloc(sizeof *t);
  if (!t) return -EAGAIN;
  if (timer_reserve(1)) { kfree(t); return -EAGAIN; }
  tuid[uq].n++;
  t->id = id; t->pid = cur->pid; t->clock = clk; t->notify = ev.notify; t->signo = ev.signo; t->value = ev.value;
  t->cpu_pid = cpu_pid; t->cpu_gen = cpu_pid ? pgen[cpu_pid] : 0; t->uq = (u8)uq; t->seq = next_seq();
  t->next = ptimers[cur->pid];
  ptimers[cur->pid] = t;
  return 0;
}
static int ptimer_clock_gone(struct ptimer *t) { return t->cpu_pid && pgen[t->cpu_pid] != t->cpu_gen; }
/* Remaining time and interval of t, as of now. */
static void ptimer_get(struct ptimer *t, struct k_itimerspec *v) {
  if (ptimer_clock_gone(t)) t->due = 0;
  double now = t->cpu_pid ? cpu_now(t->cpu_pid) : host_now(), left = 0;
  real_sync(t, now);
  if (t->due) {
    if (t->notify == SIGEV_NONE && t->due <= now) { /* nothing fires it: catch up here */
      ptimer_forward(t, now);
    }
    if (t->due && t->due <= now && t->interval > 0) /* parked, or a delayed look: the next expiry on the schedule */
      left = t->due + (double)((s64)((now - t->due) / t->interval) + 1) * t->interval - now;
    else if (t->due) { left = t->due - now; if (left <= 0) left = 1e-6; } /* expired, not yet handled: 1 ns, as Linux */
  }
  ms_to_ts(left, &v->value);
  ms_to_ts(t->interval, &v->interval);
}
static long sys_timer_gettime(int id, u32 uval) {
  struct ptimer *t = ptimer_find(id);
  if (!t) return -EINVAL;
  struct k_itimerspec v;
  ptimer_get(t, &v);
  return copy_to_user(uval, &v, sizeof v);
}
static long sys_timer_settime(int id, int flags, u32 unew, u32 uold) {
  struct ptimer *t = ptimer_find(id);
  if (!t) return -EINVAL;
  struct k_itimerspec v, old;
  if (!unew) return -EINVAL; /* as Linux */
  if (copy_from_user(&v, unew, sizeof v)) return -EFAULT;
  if (!ts_valid(&v.value) || !ts_valid(&v.interval)) return -EINVAL;
  if (uold) { ptimer_get(t, &old); if (copy_to_user(uold, &old, sizeof old)) return -EFAULT; }
  timer_cancel(&t->kt);
  cpu_unlink(t);
  t->overrun = t->overrun_last = 0; t->queued = 0; t->backoff = 0; t->real_abs = 0;
  t->seq = next_seq(); /* a signal of the old arming still pending is stale now */
  if (v.value.tv_sec == 0 && v.value.tv_nsec == 0) { t->due = 0; t->interval = 0; return 0; } /* disarm */
  if (ptimer_clock_gone(t)) { t->due = 0; t->interval = 0; return -ESRCH; } /* its clock's process ended, as Linux */
  double value = ts_to_ms(&v.value), now = t->cpu_pid ? cpu_now(t->cpu_pid) : host_now();
  t->interval = ts_to_ms(&v.interval);
  if (flags & TIMER_ABSTIME) {
    double c = now;
    if (!t->cpu_pid) clock_ms(t->clock, &c); /* the timer's own clock */
    value -= c;
    if (!t->cpu_pid && clock_kind(t->clock) == K_REAL) { t->real_abs = 1; t->real_off = c - now; }
  }
  t->due = now + (value > 0 || t->interval <= 0 ? (value > 0 ? value : 0) : value); /* a periodic deadline in the past: the expiries since count as overruns, as Linux */
  if (t->due <= 0) t->due = 1e-9;
  if (t->notify == SIGEV_NONE) return 0;
  if (t->cpu_pid) { /* checked when the host reports CPU time; already due: at once */
    cpu_link(t);
    if (value <= 0) { cpu_deliver_pid(t->cpu_pid); return cur->state == P_RUN ? 0 : -ERESTARTSYS; }
    return 0;
  }
  if (value > 0) { ptimer_arm(t, now, 0); return 0; }
  ptimer_fire(t); /* already due: the signal is sent before the call returns, as on Linux */
  return cur->state == P_RUN ? 0 : -ERESTARTSYS;
}
static long sys_timer_getoverrun(int id) {
  struct ptimer *t = ptimer_find(id);
  if (!t) return -EINVAL;
  return t->overrun_last;
}
static long sys_timer_delete(int id) {
  for (struct ptimer **pp = &ptimers[cur->pid]; *pp; pp = &(*pp)->next) {
    struct ptimer *t = *pp;
    if (t->id != id) continue;
    *pp = t->next;
    ptimer_free(t);
    return 0;
  }
  return -EINVAL;
}

/* execve: the POSIX timers go (POSIX), and so do the sleeps in progress. Interval timers
 * (setitimer) survive execve. */
void time_proc_exec(struct proc *p) {
  struct ptimer *t = ptimers[p->pid];
  ptimers[p->pid] = NULL;
  while (t) { struct ptimer *n = t->next; ptimer_free(t); t = n; }
  sl_n[p->pid] = 0;
}
/* exit: everything goes, the CPU interval timers too; CPU timers of other processes that
 * measure this one stop (their clock is gone), so a new process with this pid is not
 * counted against them. */
void time_proc_end(struct proc *p) {
  int pid = p->pid;
  time_proc_exec(p);
  itimer_count(pid, 0, 0); itimer_count(pid, 1, 0);
  memset(&itimers[pid], 0, sizeof itimers[pid]);
  while (cpu_list[pid]) { struct ptimer *t = cpu_list[pid]; t->due = 0; cpu_unlink(t); }
  pgen[pid]++;
  cpu_due_mask &= ~(1ull << pid);
}

void time_init(void) {
  sig_hook_interrupted = time_sleep_interrupted;
  sig_hook_eintr[0] = time_sleep_eintr;
  sig_on_dequeue = ptimer_taken;
}

long time_syscall(long nr, long a, long b, long c, long d) {
  switch (nr) {
  case SYS_clock_gettime: return sys_clock_gettime(a, b);
  case SYS_clock_getres: return sys_clock_getres(a, b);
  case SYS_clock_settime: return sys_clock_settime(a, b);
  case SYS_clock_nanosleep: return sys_clock_nanosleep(a, b, c, d);
  case SYS_nanosleep: return do_sleep(CLOCK_MONOTONIC, 0, a, b);
  case SYS_gettimeofday: return sys_gettimeofday(a, b);
  case SYS_settimeofday: return sys_settimeofday(a, b);
  case SYS_adjtimex: return sys_clock_adjtime(CLOCK_REALTIME, a);
  case SYS_clock_adjtime: return sys_clock_adjtime(a, b);
  case SYS_timer_create: return sys_timer_create(a, b, c);
  case SYS_timer_settime: return sys_timer_settime(a, b, c, d);
  case SYS_timer_gettime: return sys_timer_gettime(a, b);
  case SYS_timer_getoverrun: return sys_timer_getoverrun(a);
  case SYS_timer_delete: return sys_timer_delete(a);
  }
  return -ENOSYS;
}
