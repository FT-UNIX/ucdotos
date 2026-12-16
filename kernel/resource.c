// SPDX-License-Identifier: GPL-2.0-or-later
/* Processes and resources: resource limits, usage, priorities and scheduling policy,
 * getsid, times, prctl and personality. Linux's numbers, structures and permission rules.
 *
 * What these calls can mean on this machine (docs/syscalls/processes.md):
 * - One CPU. Affinity masks hold CPU 0 only.
 * - The kernel does not choose who runs: the host's event loop does. Nice values, policies
 *   and real-time priorities are kept, inherited and reported as Linux does, and change
 *   nothing yet.
 * - Limits are kept, inherited and reported with Linux's rules. The defaults tell the truth
 *   about the machine (64 descriptors, 63 processes, the program's own stack). They are not
 *   enforced beyond what the tables already enforce; whether to enforce them is an owner's
 *   choice. They are kept in 32 bits, as on 32-bit Linux: wasm32 is a 32-bit machine.
 * - CPU time is measured by the host around each run of a process, kernel time included,
 *   so it is all reported as user time. */
#include "kernel.h"

#define INF 0xffffffffu /* RLIM_INFINITY in the 32-bit limits kept here */
#define INF64 (~0ull)    /* RLIM64_INFINITY, in prlimit64 */
#define STACK_DEFAULT (1u << 20) /* -z stack-size in the Makefile and bin/ld */
#define NR_OPEN NFD /* Linux's fs.nr_open: no descriptor limit can be raised past the table */

static int may_admin(void) { return vfs_enforce < 2 || fscred[cur->pid].euid == 0; }
static struct proc *find(int pid) { /* 0 = the caller; zombies count, as on Linux */
  if (pid == 0) return cur;
  if (pid < 0 || pid >= NPROC || procs[pid].state == P_FREE) return NULL;
  return &procs[pid];
}
static struct proc *find_live(int pid) {
  struct proc *p = find(pid);
  return p && p->state == P_RUN ? p : NULL;
}

/* ---- inheritance ---- */
void res_inherit(struct proc *c, struct proc *par) {
  if (!par) { /* the first process: the machine's real limits */
    for (int i = 0; i < RLIMIT_NLIMITS; i++) c->rlim[i].cur = c->rlim[i].max = INF;
    c->rlim[RLIMIT_STACK].cur = STACK_DEFAULT;          /* until res_program reads the program's own */
    c->rlim[RLIMIT_CORE].cur = 0;                       /* there are no core dumps */
    c->rlim[RLIMIT_NPROC].cur = c->rlim[RLIMIT_NPROC].max = NPROC - 1;
    c->rlim[RLIMIT_NOFILE].cur = c->rlim[RLIMIT_NOFILE].max = NFD;
    c->rlim[RLIMIT_MSGQUEUE].cur = c->rlim[RLIMIT_MSGQUEUE].max = 819200; /* Linux's default */
    c->rlim[RLIMIT_NICE].cur = c->rlim[RLIMIT_NICE].max = 0;
    c->rlim[RLIMIT_RTPRIO].cur = c->rlim[RLIMIT_RTPRIO].max = 0;
    c->dumpable = 1;
    return;
  }
  memcpy(c->rlim, par->rlim, sizeof c->rlim);
  c->personality = par->personality;
  c->no_new_privs = par->no_new_privs;
  c->dumpable = par->dumpable;
  c->nice = par->nice; c->policy = par->policy; c->rtprio = par->rtprio;
  if (par->reset_on_fork) { /* sched(7): the child starts as an ordinary process */
    if (c->policy == SCHED_FIFO || c->policy == SCHED_RR) { c->policy = SCHED_OTHER; c->rtprio = 0; }
    if (c->nice < 0) c->nice = 0;
  }
  /* not inherited: pdeathsig, subreaper, usage counters (the struct starts zeroed) */
}

/* exec: as Linux, an exec that changed the effective ids clears the parent-death signal
 * (commit_creds). The new program is dumpable only if its effective ids are its real ids
 * (begin_new_exec; otherwise fs.suid_dumpable, which is 0). */
void res_exec(struct proc *p, int ids_changed) {
  struct fscred *c = &fscred[p->pid];
  if (ids_changed) p->pdeathsig = 0;
  p->dumpable = c->euid == c->uid && c->egid == c->gid;
}
/* setuid, setresuid, setfsuid and the gid calls: as Linux's commit_creds, a change of the
 * effective or file system ids clears the parent-death signal and makes the process not
 * dumpable (fs.suid_dumpable = 0). kernel/fs_sys.c calls this after the change. */
void res_creds_changed(struct proc *p) { p->pdeathsig = 0; p->dumpable = 0; }

/* ---- the program's stack ---- */
/* Programs are linked with --stack-first (the Makefile, bin/ld): the stack is the bottom of
 * linear memory, from 0 up to the initial value of __stack_pointer, and the data starts at
 * or above it. So that initial value is the stack size, fixed at link time
 * (-z stack-size=N). It is read from the binary at spawn and exec: a section walk, no copy.
 * Returns 0 when the layout is not the one described (then the size is not known). */
static int leb(const u8 *b, u32 n, u32 *i, u32 *v) { /* unsigned LEB128, 32 bits */
  u32 r = 0;
  for (int sh = 0; sh < 35; sh += 7) {
    if (*i >= n) return -1;
    u8 c = b[(*i)++];
    r |= (u32)(c & 0x7f) << sh;
    if (!(c & 0x80)) { *v = r; return 0; }
  }
  return -1;
}
static int sleb(const u8 *b, u32 n, u32 *i, s64 *v) { /* signed LEB128, up to 64 bits */
  u64 r = 0;
  int sh = 0;
  u8 c;
  do {
    if (*i >= n || sh > 63) return -1;
    c = b[(*i)++];
    r |= (u64)(c & 0x7f) << sh;
    sh += 7;
  } while (c & 0x80);
  if (sh < 64 && (c & 0x40)) r |= ~0ull << sh;
  *v = (s64)r;
  return 0;
}
static int skip(u32 *i, u32 n, u32 len) { if (len > n - *i) return -1; *i += len; return 0; }
static int skip_name(const u8 *b, u32 n, u32 *i) { u32 l; return leb(b, n, i, &l) || skip(i, n, l); }
/* A constant expression. Sets *val for i32.const; any other form leaves *is_i32 at 0. */
static int const_expr(const u8 *b, u32 n, u32 *i, s64 *val, int *is_i32) {
  *is_i32 = 0;
  for (int first = 1;; first = 0) {
    if (*i >= n) return -1;
    u8 op = b[(*i)++];
    u32 u;
    s64 s;
    if (op == 0x0b) return 0;                                     /* end */
    if (op == 0x41) { if (sleb(b, n, i, &s)) return -1; if (first) { *val = s; *is_i32 = 1; } else *is_i32 = 0; }
    else if (op == 0x42) { if (sleb(b, n, i, &s)) return -1; *is_i32 = 0; }   /* i64.const */
    else if (op == 0x43) { if (skip(i, n, 4)) return -1; *is_i32 = 0; }     /* f32.const */
    else if (op == 0x44) { if (skip(i, n, 8)) return -1; *is_i32 = 0; }     /* f64.const */
    else if (op == 0x23 || op == 0xd2) { if (leb(b, n, i, &u)) return -1; *is_i32 = 0; } /* global.get, ref.func */
    else if (op == 0xd0) { if (skip(i, n, 1)) return -1; *is_i32 = 0; }     /* ref.null */
    else return -1;                                               /* anything else: give up */
  }
}
static u32 stack_size(const u8 *b, u32 n) {
  if (!b || n < 8 || memcmp(b, "\0asm", 4)) return 0;
  u32 i = 8, nimp = 0, globals = 0, sp_index = 0;
  u64 data_low = ~0ull;
  int have_globals = 0, sp_exported = 0;
  while (i < n) {
    u8 id = b[i++];
    u32 len;
    if (leb(b, n, &i, &len) || len > n - i) return 0;
    u32 end = i + len, cnt, j = i;
    if (id == 2 || id == 6 || id == 7 || id == 11) { if (leb(b, end, &j, &cnt)) return 0; }
    if (id == 2) { /* imports: count the imported globals, which come first in the index space */
      for (u32 k = 0; k < cnt; k++) {
        u32 v;
        if (skip_name(b, end, &j) || skip_name(b, end, &j) || j >= end) return 0;
        u8 kind = b[j++];
        if (kind == 0 || kind == 4) { if (kind == 4 && skip(&j, end, 1)) return 0; if (leb(b, end, &j, &v)) return 0; }
        else if (kind == 1 || kind == 2) {
          u32 flags;
          if (kind == 1 && skip(&j, end, 1)) return 0;
          if (leb(b, end, &j, &flags) || leb(b, end, &j, &v) || ((flags & 1) && leb(b, end, &j, &v))) return 0;
        } else if (kind == 3) { if (skip(&j, end, 2)) return 0; nimp++; }
        else return 0;
      }
    } else if (id == 6) { globals = i; have_globals = 1; } /* from the count */
    else if (id == 7) { /* exports: __stack_pointer by name, when the program exports it */
      for (u32 k = 0; k < cnt; k++) {
        u32 l, idx;
        if (leb(b, end, &j, &l) || l > end - j) return 0;
        int is_sp = l == 15 && !memcmp(b + j, "__stack_pointer", 15);
        j += l;
        if (j >= end) return 0;
        u8 kind = b[j++];
        if (leb(b, end, &j, &idx)) return 0;
        if (is_sp && kind == 3) { sp_index = idx; sp_exported = 1; }
      }
    } else if (id == 11) { /* data: the lowest address an active segment writes */
      for (u32 k = 0; k < cnt; k++) {
        u32 flags, mem, sz;
        s64 off;
        int is_i32;
        if (leb(b, end, &j, &flags)) return 0;
        if (flags == 1) { if (leb(b, end, &j, &sz) || skip(&j, end, sz)) return 0; continue; } /* passive */
        if (flags == 2 && leb(b, end, &j, &mem)) return 0;
        if (flags > 2 || const_expr(b, end, &j, &off, &is_i32) || !is_i32) return 0;
        if ((u32)off < data_low) data_low = (u32)off;
        if (leb(b, end, &j, &sz) || skip(&j, end, sz)) return 0;
      }
    }
    i = end;
  }
  /* the stack pointer: the exported one, else the first global the module defines (the
   * linkers put it there: wasm-ld, and bin/ld/ld.c by construction) */
  if (!have_globals) return 0;
  if (!sp_exported) sp_index = nimp;
  else if (sp_index < nimp) return 0; /* imported: its value is not in the binary */
  u32 j = globals, cnt;
  if (leb(b, n, &j, &cnt) || sp_index - nimp >= cnt) return 0;
  for (u32 k = 0;; k++) {
    if (j + 2 > n) return 0;
    u8 type = b[j], mut = b[j + 1];
    j += 2;
    s64 v = 0;
    int is_i32;
    if (const_expr(b, n, &j, &v, &is_i32)) return 0;
    if (k < sp_index - nimp) continue;
    if (type != 0x7f || mut != 1 || !is_i32 || v <= 0 || (v & 15)) return 0;
    /* stack-first is shown by the active data starting at or above the stack top; with no
     * active segment at all the layout cannot be told, so nothing is claimed */
    if (data_low == ~0ull || data_low < (u64)v) return 0;
    return (u32)v;
  }
}
/* spawn and exec: the soft RLIMIT_STACK is the stack the program really has, but never
 * above the hard limit (Linux never raises a hard limit without privilege, and soft <= hard
 * must hold). A program of another layout keeps the limit it inherited. */
void res_program(struct proc *p, const u8 *img, u32 size) {
  u32 s = stack_size(img, size);
  if (!s) return;
  p->rlim[RLIMIT_STACK].cur = s > p->rlim[RLIMIT_STACK].max ? p->rlim[RLIMIT_STACK].max : s;
}

/* ---- orphans ---- */
int res_heir(struct proc *p) {
  int q = p->ppid;
  for (int n = 0; q > 0 && q < NPROC && n < NPROC; n++, q = procs[q].ppid)
    if (procs[q].state == P_RUN && procs[q].subreaper) return q;
  return p->pid != 1 && procs[1].state == P_RUN ? 1 : 0;
}

/* ---- usage ---- */
static u32 pages_now(struct proc *p) {
  u32 n = (p->state == P_RUN && p->mem_pages) ? p->mem_pages() : 0;
  if (n > p->peak_pages) p->peak_pages = n;
  return p->peak_pages;
}
static double cpu_at(struct proc *p, double now) { /* now: host_now(), read once by the caller */
  double ms = p->cpu_ms;
  if (p == cur && p->resumed_at > 0) ms += now - p->resumed_at; /* the run in progress */
  return ms;
}
static double cpu_now(struct proc *p) { return p == cur && p->resumed_at > 0 ? cpu_at(p, host_now()) : p->cpu_ms; }
void res_reaped(struct proc *c) {
  struct proc *par = &procs[c->ppid];
  pages_now(c);
  par->cu_cpu_ms += c->cpu_ms + c->cu_cpu_ms;
  u32 m = c->peak_pages > c->cpeak_pages ? c->peak_pages : c->cpeak_pages;
  if (m > par->cpeak_pages) par->cpeak_pages = m;
  par->cnvcsw += c->nvcsw + c->cnvcsw;
  par->cnivcsw += c->nivcsw + c->cnivcsw;
}
static void put_ms(double ms, s64 *sec, s32 *usec) {
  s64 us = (s64)(ms * 1000.0);
  *sec = us / 1000000; *usec = (s32)(us % 1000000);
}
void res_fill_rusage(struct proc *p, int who, struct k_rusage *r) {
  memset(r, 0, sizeof *r);
  double ms = 0;
  u32 peak = 0;
  if (who != RUSAGE_CHILDREN) { ms += cpu_now(p); peak = pages_now(p); r->nvcsw = p->nvcsw; r->nivcsw = p->nivcsw; }
  if (who != RUSAGE_SELF) {
    ms += p->cu_cpu_ms;
    if (p->cpeak_pages > peak) peak = p->cpeak_pages;
    r->nvcsw += p->cnvcsw; r->nivcsw += p->cnivcsw;
  }
  put_ms(ms, &r->utime_sec, &r->utime_usec);
  r->maxrss = (s32)(peak * 64); /* KiB */
}
static long sys_getrusage(int who, u32 ubuf) {
  if (who == RUSAGE_THREAD) who = RUSAGE_SELF; /* one thread per process */
  if (who != RUSAGE_SELF && who != RUSAGE_CHILDREN) return -EINVAL;
  struct k_rusage r;
  res_fill_rusage(cur, who, &r);
  return copy_to_user(ubuf, &r, sizeof r);
}
static long sys_times(u32 ubuf) {
  /* One clock read, for the return value and the run in progress. The time the process
   * last started running is not enough: a run is not bounded by the 8 ms slice, because
   * the slice is checked only every 256th system call, and a loop with no calls is never
   * checked. A benchmark that times itself with times() would read 0. */
  double now = host_now();
  if (ubuf) {
    struct k_tms t = {(s32)(cpu_at(cur, now) / 10.0), 0, (s32)(cur->cu_cpu_ms / 10.0), 0};
    if (copy_to_user(ubuf, &t, sizeof t)) return -EFAULT;
  }
  return (long)(now / 10.0); /* clock ticks since boot, 100 per second (sysconf _SC_CLK_TCK) */
}

/* ---- limits ---- */
/* Linux's check_prlimit_permission: the caller's real ids match all of the target's, or
 * the caller is privileged. */
static int may_touch_limits(struct proc *p) {
  if (p == cur || may_admin()) return 1;
  struct fscred *me = &fscred[cur->pid], *t = &fscred[p->pid];
  return me->uid == t->uid && me->uid == t->euid && me->uid == t->suid &&
         me->gid == t->gid && me->gid == t->egid && me->gid == t->sgid;
}
/* 64 to 32 bits as 32-bit Linux's rlim64_to_rlim: 0xffffffff and above are infinity */
static u32 narrow(u64 v) { return v >= INF ? INF : (u32)v; }
static u64 widen(u32 v) { return v == INF ? INF64 : v; }
static long do_prlimit(struct proc *p, unsigned res, const struct k_rlimit *nw, struct k_rlimit *old) {
  if (res >= RLIMIT_NLIMITS) return -EINVAL;
  struct k_rlimit *l = &p->rlim[res];
  if (nw) {
    if (nw->cur > nw->max) return -EINVAL;
    if (res == RLIMIT_NOFILE && nw->max > NR_OPEN) return -EPERM;
    if (nw->max > l->max && !may_admin()) return -EPERM;
  }
  if (old) *old = *l;
  if (nw) *l = *nw;
  return 0;
}
static long sys_prlimit64(int pid, unsigned res, u32 unew, u32 uold) {
  struct proc *p = find_live(pid);
  if (!p) return -ESRCH;
  if (!may_touch_limits(p)) return -EPERM;
  struct k_rlimit64 nw64, old64;
  struct k_rlimit nw, old;
  if (unew) {
    if (copy_from_user(&nw64, unew, sizeof nw64)) return -EFAULT;
    if (nw64.cur > nw64.max) return -EINVAL;   /* checked on the 64-bit values, as 64-bit Linux does */
    nw.cur = narrow(nw64.cur); nw.max = narrow(nw64.max);
  }
  long r = do_prlimit(p, res, unew ? &nw : NULL, &old);
  if (r) return r;
  old64.cur = widen(old.cur); old64.max = widen(old.max);
  return uold ? copy_to_user(uold, &old64, sizeof old64) : 0;
}
static long sys_getrlimit(unsigned res, u32 uold) {
  struct k_rlimit old;
  long r = do_prlimit(cur, res, NULL, &old);
  if (r) return r;
  return copy_to_user(uold, &old, sizeof old);
}
static long sys_setrlimit(unsigned res, u32 unew) {
  struct k_rlimit n;
  if (copy_from_user(&n, unew, sizeof n)) return -EFAULT;
  return do_prlimit(cur, res, &n, NULL);
}

/* ---- priorities and policies ---- */
/* Linux's set_one_prio and check_same_owner: the caller's effective uid is the target's
 * real or effective uid, or the caller is privileged. */
static int same_owner(struct proc *p) {
  if (may_admin()) return 1;
  u32 e = fscred[cur->pid].euid;
  return e == fscred[p->pid].uid || e == fscred[p->pid].euid;
}
/* Linux's can_nice: the limit is unsigned, and infinity allows every value */
static int can_nice(struct proc *p, int nice) { return (u32)(20 - nice) <= p->rlim[RLIMIT_NICE].cur || may_admin(); }
static int prio_match(struct proc *p, int which, int who) {
  if (p->state != P_RUN) return 0;
  if (which == PRIO_PROCESS) return p->pid == who;
  if (which == PRIO_PGRP) return p->pgid == who;
  return fscred[p->pid].uid == (u32)who;
}
static int prio_who(int which, int who) {
  if (who) return who;
  return which == PRIO_PROCESS ? cur->pid : which == PRIO_PGRP ? cur->pgid : (int)fscred[cur->pid].uid;
}
/* The raw call returns 20 - nice (1 to 40), the best of the matches, as Linux; the C
 * library turns it back into a nice value. */
static long sys_getpriority(int which, int who) {
  if (which < PRIO_PROCESS || which > PRIO_USER) return -EINVAL;
  who = prio_who(which, who);
  if (which == PRIO_PROCESS) { /* one process: no scan of the table */
    struct proc *p = find_live(who);
    return p ? 20 - p->nice : -ESRCH;
  }
  long best = -ESRCH;
  for (int i = 1; i < NPROC; i++)
    if (prio_match(&procs[i], which, who) && 20 - procs[i].nice > best) best = 20 - procs[i].nice;
  return best;
}
static long sys_setpriority(int which, int who, int nice) {
  if (which < PRIO_PROCESS || which > PRIO_USER) return -EINVAL;
  who = prio_who(which, who);
  if (nice < -20) nice = -20;
  if (nice > 19) nice = 19;
  long err = -ESRCH;
  for (int i = 1; i < NPROC; i++) {
    struct proc *p = &procs[i];
    if (!prio_match(p, which, who)) continue;
    if (!same_owner(p)) { err = -EPERM; continue; }
    if (nice < p->nice && !can_nice(p, nice)) { err = -EACCES; continue; }
    p->nice = (s8)nice;
    if (err == -ESRCH) err = 0;
  }
  return err;
}
static int rt(int policy) { return policy == SCHED_FIFO || policy == SCHED_RR; }
static long sys_sched_setscheduler(int pid, int policy, u32 uparam, int keep_policy) {
  if (pid < 0 || !uparam) return -EINVAL;
  int prio;
  if (copy_from_user(&prio, uparam, 4)) return -EFAULT; /* before the lookup, as Linux */
  struct proc *p = find_live(pid);
  if (!p) return -ESRCH;
  int reset = p->reset_on_fork;
  if (keep_policy) policy = p->policy;
  else { reset = !!(policy & SCHED_RESET_ON_FORK); policy &= ~SCHED_RESET_ON_FORK; }
  if (policy != SCHED_OTHER && policy != SCHED_BATCH && policy != SCHED_IDLE && !rt(policy)) return -EINVAL;
  if (rt(policy) ? (prio < 1 || prio > 99) : prio != 0) return -EINVAL;
  if (!may_admin()) {
    if (!same_owner(p)) return -EPERM;
    if (rt(policy)) { /* Linux's __sched_setscheduler */
      u32 lim = p->rlim[RLIMIT_RTPRIO].cur;
      if (policy != p->policy && !lim) return -EPERM;               /* no change of real-time policy */
      if ((u32)prio > p->rtprio && (u32)prio > lim) return -EPERM;  /* no raise past the limit */
    }
    if (p->policy == SCHED_IDLE && policy != SCHED_IDLE && !can_nice(p, p->nice)) return -EPERM;
    if (p->reset_on_fork && !reset) return -EPERM;
  }
  p->policy = (u8)policy; p->rtprio = (u8)prio; p->reset_on_fork = (u8)reset;
  return 0;
}
static long sys_sched_getscheduler(int pid) {
  if (pid < 0) return -EINVAL;
  struct proc *p = find_live(pid);
  if (!p) return -ESRCH;
  return p->policy | (p->reset_on_fork ? SCHED_RESET_ON_FORK : 0);
}
static long sys_sched_getparam(int pid, u32 uparam) {
  if (pid < 0 || !uparam) return -EINVAL;
  struct proc *p = find_live(pid);
  if (!p) return -ESRCH;
  int prio = p->rtprio;
  return copy_to_user(uparam, &prio, 4);
}
/* SLICE_MS is the least a run lasts before the kernel takes the CPU back, not the most:
 * the slice is checked at every 256th system call, so a run ends at the first check after
 * 8 ms, and code that makes few calls runs longer, without bound (docs/syscalls/processes.md
 * section 5.4). Nothing shorter or more exact exists to report. */
static long sys_sched_rr_get_interval(int pid, u32 uts) {
  if (pid < 0) return -EINVAL;
  struct proc *p = find_live(pid);
  if (!p) return -ESRCH;
  struct timespec ts = {0, p->policy == SCHED_FIFO ? 0 : (long)(SLICE_MS * 1e6)};
  return copy_to_user(uts, &ts, sizeof ts);
}
/* One CPU: the smallest mask the kernel uses is one unsigned long (4 bytes), as Linux
 * with nr_cpu_ids = 1 returns. */
static long sys_sched_getaffinity(int pid, u32 len, u32 umask) {
  if (len < 4 || (len & 3)) return -EINVAL;
  if (!find_live(pid)) return -ESRCH;
  u32 m = 1;
  return copy_to_user(umask, &m, 4) ? -EFAULT : 4;
}
static long sys_sched_setaffinity(int pid, u32 len, u32 umask) {
  struct proc *p = find_live(pid);
  if (!p) return -ESRCH;
  if (!same_owner(p)) return -EPERM;
  u8 b = 0;
  if (len && copy_from_user(&b, umask, 1)) return -EFAULT;
  return (b & 1) ? 0 : -EINVAL; /* the mask must include a CPU that exists */
}

/* ---- prctl, personality, getsid ---- */
static long sys_prctl(int op, u32 a2, u32 a3, u32 a4, u32 a5) {
  struct proc *p = cur;
  switch (op) {
  case PR_SET_PDEATHSIG:
    if (a2 > 64) return -EINVAL;
    p->pdeathsig = (u8)a2; return 0;
  case PR_GET_PDEATHSIG: { int s = p->pdeathsig; return copy_to_user(a2, &s, 4); }
  case PR_GET_DUMPABLE: return p->dumpable;
  case PR_SET_DUMPABLE:
    if (a2 > 1) return -EINVAL;
    p->dumpable = (u8)a2; return 0;
  case PR_SET_NAME: { /* TASK_COMM_LEN is 16: at most 15 bytes are kept */
    char n[16];
    long r = str_from_user(n, a2, sizeof n);
    if (r == -ENAMETOOLONG) n[15] = 0;
    else if (r < 0) return r;
    strlcpy(p->name, n, sizeof p->name);
    return 0;
  }
  case PR_GET_NAME: {
    char n[16];
    memset(n, 0, sizeof n);
    strlcpy(n, p->name, sizeof n);
    return copy_to_user(a2, n, sizeof n);
  }
  case PR_SET_CHILD_SUBREAPER: p->subreaper = !!a2; return 0;
  case PR_GET_CHILD_SUBREAPER: { int s = p->subreaper; return copy_to_user(a2, &s, 4); }
  case PR_SET_NO_NEW_PRIVS:
    if (a2 != 1 || a3 || a4 || a5) return -EINVAL;
    p->no_new_privs = 1; return 0;
  case PR_GET_NO_NEW_PRIVS:
    if (a2 || a3 || a4 || a5) return -EINVAL;
    return p->no_new_privs;
  }
  return -EINVAL;
}
static long sys_getsid(int pid) {
  struct proc *p = find(pid);
  return p ? p->sid : -ESRCH;
}

long sys_res_call(long nr, long a, long b, long c, long d, long e) {
  switch (nr) {
  case SYS_getrusage: return sys_getrusage(a, b);
  case SYS_times: return sys_times(a);
  case SYS_prlimit64: return sys_prlimit64(a, b, c, d);
  case SYS_getrlimit: return sys_getrlimit(a, b);
  case SYS_setrlimit: return sys_setrlimit(a, b);
  case SYS_getpriority: return sys_getpriority(a, b);
  case SYS_setpriority: return sys_setpriority(a, b, c);
  case SYS_sched_setscheduler: return sys_sched_setscheduler(a, b, c, 0);
  case SYS_sched_setparam: return sys_sched_setscheduler(a, 0, b, 1);
  case SYS_sched_getscheduler: return sys_sched_getscheduler(a);
  case SYS_sched_getparam: return sys_sched_getparam(a, b);
  case SYS_sched_get_priority_max: return rt(a) ? 99 : (a == SCHED_OTHER || a == SCHED_BATCH || a == SCHED_IDLE) ? 0 : -EINVAL;
  case SYS_sched_get_priority_min: return rt(a) ? 1 : (a == SCHED_OTHER || a == SCHED_BATCH || a == SCHED_IDLE) ? 0 : -EINVAL;
  case SYS_sched_rr_get_interval: return sys_sched_rr_get_interval(a, b);
  case SYS_sched_getaffinity: return sys_sched_getaffinity(a, b, c);
  case SYS_sched_setaffinity: return sys_sched_setaffinity(a, b, c);
  case SYS_prctl: return sys_prctl(a, b, c, d, e);
  case SYS_personality: { u32 old = cur->personality; if ((u32)a != 0xffffffffu) cur->personality = a; return old; }
  case SYS_getsid: return sys_getsid(a);
  }
  return -ENOSYS;
}
