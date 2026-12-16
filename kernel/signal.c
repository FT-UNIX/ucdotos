// SPDX-License-Identifier: GPL-2.0-or-later
/* Signals. Nothing can interrupt running WebAssembly, so a signal reaches a program only
 * when it enters the kernel:
 *  - Default actions (terminate, stop, continue, ignore) happen in the kernel, at once,
 *    when the signal is sent, unless the signal is blocked.
 *  - A signal with a handler is made pending and the target is "kicked": its system call
 *    counter is moved so that its next call takes the out-of-line slice check, which
 *    sees the kick (sig_kicked). The hot path of syscall_pid is unchanged.
 *  - Delivery: the kicked call (or a blocking call, from block()) returns -ERESTARTSYS
 *    with "do not wait". The libc's wrapper then asks for the signal with SYS_sigtake,
 *    calls the handler on the program's own stack, restores the mask and makes the call
 *    again. A call that was blocked when the signal came then fails with EINTR, unless
 *    every handler that ran had SA_RESTART (and the call is not a sleep). */
#include "kernel.h"

#define BIT(s) (1ull << ((s) - 1))
#define UNBLOCKABLE (BIT(SIGKILL) | BIT(SIGSTOP))
#define STOPSIGS (BIT(SIGSTOP) | BIT(SIGTSTP) | BIT(SIGTTIN) | BIT(SIGTTOU))
/* default action "ignore": SIGCHLD, SIGCONT, SIGURG (23), SIGWINCH */
#define DFL_IGNORE (BIT(SIGCHLD) | BIT(SIGCONT) | BIT(23) | BIT(SIGWINCH))

static u64 handled(struct proc *p) { /* signals that have a handler */
  u64 m = 0;
  for (int s = 1; s < 65; s++) if (p->sa[s].handler > 1) m |= BIT(s);
  return m;
}
/* signals a handler should run for now; one rt_sigtimedwait is waiting for is not one of them */
static u64 deliverable(struct proc *p) {
  u64 d = p->sig_pending & ~p->sig_blocked & ~p->sigwait_set;
  return d ? d & handled(p) : 0; /* most calls that block have nothing pending: skip the scan */
}

/* ---- pending signals and their siginfo ----
 * A standard signal (1 to 31) is not queued: while one is pending, another of the same
 * number is dropped and the first one's siginfo is kept, in sig_info[]. A real-time signal
 * (32 to 64) is queued: each send takes one entry, charged to the real uid of the receiver,
 * as Linux's RLIMIT_SIGPENDING: one user may have at most SIGQ_USER of them pending, in all
 * its processes, and cannot use up anyone else's.
 * Delivery order: the lowest signal number first; entries of one number in the order sent.
 * Every step below is O(1) per entry: one queue per signal number, and the uid's slot is
 * kept in the entry. */
struct sigslab;
struct sigq { struct sigq *next; struct sigslab *slab; u8 sig, uqs, kflags; struct ksig info; };
#define SIGQ_KTIMER 1 /* kflags: sent by the kernel's POSIX timers (sig_send_timer), not by a process */

/* Entries come from slabs: blocks of SIGQ_SLAB entries taken from the kernel heap when none
 * is free and given back as soon as all their entries are free. One kmalloc per SIGQ_SLAB
 * sends at most, no allocator header per entry (32 bytes an entry instead of 48), and the
 * heap is back where it was once the queues are empty. */
#define SIGQ_SLAB 32
struct sigslab { struct sigslab *prev, *next; struct sigq *free; u32 used; struct sigq e[SIGQ_SLAB]; };
static struct sigslab *slabs_part; /* slabs with at least one free entry */
static void slab_unlink(struct sigslab *s) {
  if (s->prev) s->prev->next = s->next; else slabs_part = s->next;
  if (s->next) s->next->prev = s->prev;
}
static struct sigq *sigq_alloc(void) {
  struct sigslab *s = slabs_part;
  if (!s) {
    if (!(s = kmalloc(sizeof *s))) return NULL;
    s->used = 0; s->free = NULL; s->prev = s->next = NULL;
    for (int i = SIGQ_SLAB - 1; i >= 0; i--) { s->e[i].slab = s; s->e[i].next = s->free; s->free = &s->e[i]; }
    slabs_part = s;
  }
  struct sigq *q = s->free;
  s->free = q->next;
  s->used++;
  if (!s->free) slab_unlink(s); /* full: off the list */
  return q;
}

/* Queued entries per uid. A slot holds key uid + 1 (0: never used); a key is in at most one
 * slot, so a process can keep the slot it last used (proc->uq_slot) and skip the scan.
 * A slot whose count is 0 is free for another uid. At most NPROC uids can hold entries. */
static struct { u32 key, n; } uq[NPROC];
static int uq_slot(struct proc *p, u32 uid) {
  u32 key = uid + 1, c = p->uq_slot;
  if (c < NPROC && uq[c].key == key) return (int)c;
  int free_slot = -1;
  for (int i = 0; i < NPROC; i++) {
    if (uq[i].key == key) { p->uq_slot = (u8)i; return i; }
    if (!uq[i].n && free_slot < 0) free_slot = i;
  }
  if (free_slot >= 0) { uq[free_slot].key = key; p->uq_slot = (u8)free_slot; }
  return free_slot;
}
static void sigq_free(struct sigq *q) {
  if (uq[q->uqs].n) uq[q->uqs].n--;
  struct sigslab *s = q->slab;
  int was_full = !s->free;
  q->next = s->free; s->free = q;
  if (--s->used == 0) { if (!was_full) slab_unlink(s); kfree(s); return; }
  if (was_full) { s->prev = NULL; s->next = slabs_part; if (slabs_part) slabs_part->prev = s; slabs_part = s; }
}
/* The queue of one real-time signal is a ring: rtq[i] is its last entry, whose next is the first. */
#define RTQ(p, sig) ((p)->rtq[(sig) - SIGRT_FIRST])
/* make sig pending with this siginfo; -EAGAIN when a real-time signal finds no room */
static int enqueue(struct proc *p, int sig, const struct ksig *info, int kflags) {
  if (sig < SIGRT_FIRST) {
    if (!(p->sig_pending & BIT(sig))) {
      p->sig_info[sig - 1] = *info;
      if (!(kflags & SIGQ_KTIMER)) p->sig_info[sig - 1].ktag = 0;
      if (kflags & SIGQ_KTIMER) p->sig_ktimer |= (u32)BIT(sig); else p->sig_ktimer &= ~(u32)BIT(sig);
    }
    p->sig_pending |= BIT(sig);
    return 0;
  }
  int slot = uq_slot(p, fscred[p->pid].uid);
  struct sigq *q = slot >= 0 && uq[slot].n < SIGQ_USER ? sigq_alloc() : NULL;
  if (!q) {
    /* As Linux: kill() of a real-time signal still makes it pending, without its own
     * siginfo (the receiver sees SI_USER from pid 0); sigqueue and the kernel get EAGAIN. */
    if (info->code != SI_USER || kflags) return -EAGAIN;
    p->sig_pending |= BIT(sig);
    return 0;
  }
  uq[slot].n++;
  q->uqs = (u8)slot; q->sig = (u8)sig; q->kflags = (u8)kflags; q->info = *info;
  if (!(kflags & SIGQ_KTIMER)) q->info.ktag = 0;
  struct sigq *t = RTQ(p, sig);
  if (t) { q->next = t->next; t->next = q; } else q->next = q;
  RTQ(p, sig) = q;
  p->sig_pending |= BIT(sig);
  return 0;
}
/* Called with each signal a POSIX timer sent (sig_send_timer) as it is taken (by a handler's
 * delivery, sigtimedwait or signalfd): the timer sets si_overrun and re-arms there
 * (kernel/time.c). A process can claim si_code SI_TIMER with rt_sigqueueinfo, as on Linux;
 * such a signal never reaches this hook, since only the kernel sets SIGQ_KTIMER. */
void (*sig_on_dequeue)(struct proc *p, int sig, struct ksig *info);
/* take one pending sig and its siginfo */
static void dequeue(struct proc *p, int sig, struct ksig *out) {
  int ktimer = 0;
  if (sig < SIGRT_FIRST) {
    *out = p->sig_info[sig - 1];
    ktimer = (p->sig_ktimer & (u32)BIT(sig)) != 0;
    p->sig_pending &= ~BIT(sig); p->sig_ktimer &= ~(u32)BIT(sig);
  } else if (RTQ(p, sig)) {
    struct sigq *t = RTQ(p, sig), *q = t->next;
    if (q == t) { RTQ(p, sig) = NULL; p->sig_pending &= ~BIT(sig); }
    else t->next = q->next;
    *out = q->info;
    ktimer = q->kflags & SIGQ_KTIMER;
    sigq_free(q);
  } else { /* pending without an entry (the user's quota was full) */
    memset(out, 0, sizeof *out);
    p->sig_pending &= ~BIT(sig);
  }
  if (ktimer && sig_on_dequeue && out->code == SI_TIMER) sig_on_dequeue(p, sig, out);
}
/* drop every pending instance of the signals in m */
static void discard(struct proc *p, u64 m) {
  m &= p->sig_pending;
  p->sig_pending &= ~m;
  p->sig_ktimer &= ~(u32)m;
  for (u64 rt = m >> (SIGRT_FIRST - 1); rt; rt &= rt - 1) {
    int sig = __builtin_ctzll(rt) + SIGRT_FIRST;
    struct sigq *t = RTQ(p, sig);
    if (!t) continue;
    RTQ(p, sig) = NULL;
    struct sigq *q = t->next;
    t->next = NULL;
    while (q) { struct sigq *n = q->next; sigq_free(q); q = n; }
  }
}
static void after_unblock(struct proc *p);
/* Hooks of other areas, called at the delivery steps below. Pointers, set by each area at
 * kernel start, so that this file builds and runs whether or not those areas are merged. */
void (*sig_hook_interrupted)(struct proc *p); /* kernel/time.c: a handler is about to cut a sleep */
void (*sig_hook_eintr[2])(struct proc *p);    /* kernel/time.c (rem), kernel/ipc.c: the call ends with EINTR */
/* for signalfd (kernel/lnxfd.c) and others that take signals without a handler */
int sig_dequeue(struct proc *p, u64 mask, struct k_siginfo *out) {
  u64 ready = p->sig_pending & mask;
  if (!ready) return 0;
  int sig = __builtin_ctzll(ready) + 1; /* lowest first: standard signals before real-time ones */
  struct ksig k;
  dequeue(p, sig, &k);
  memset(out, 0, sizeof *out);
  out->signo = sig; out->code = k.code; out->w[0] = k.w[0]; out->w[1] = k.w[1]; out->w[2] = k.w[2];
  return sig;
}
u64 sig_pending_set(struct proc *p) { return p->sig_pending; } /* a queued real-time signal keeps its bit while any is queued */

/* A call that waits with a temporary signal mask, as sigsuspend, ppoll and pselect6 do. On
 * its first entry: the mask is swapped (a retry keeps it). On a normal return: the old mask
 * comes back. When a handler is about to run, SIGTAKE_FIRST hands the old mask to the libc's
 * deliver() and the call is over as far as the kernel knows (in_sigsuspend 0), so calls made
 * inside the handler start afresh; SIGTAKE_EINTR puts the old mask back after the handlers,
 * as Linux does. */
long sig_mask_begin(u64 set) {
  struct proc *p = cur;
  if (p->in_sigsuspend) return 0;
  p->sig_saved_mask = p->sig_blocked;
  p->sig_blocked = set & ~UNBLOCKABLE;
  p->in_sigsuspend = 1;
  after_unblock(p);
  return p->state == P_RUN ? 0 : -ERESTARTSYS;
}
void sig_mask_end(void) {
  struct proc *p = cur;
  if (!p->in_sigsuspend) return;
  p->sig_blocked = p->sig_saved_mask;
  p->in_sigsuspend = 0;
  if (deliverable(p)) sig_kick(p); /* one the old mask lets through runs at the next call */
}
void sig_left_write(u32 uts, double deadline) {
  if (!uts) return;
  double left = deadline > 0 ? deadline - host_now() : 0;
  if (left < 0) left = 0;
  struct timespec ts;
  ts.tv_sec = (s64)(left / 1000.0);
  ts.tv_nsec = (long)((left - (double)ts.tv_sec * 1000.0) * 1e6);
  copy_to_user(uts, &ts, sizeof ts);
}

void sig_flush(struct proc *p) { discard(p, ~0ull); p->sigwait_set = 0; }

void sig_kick(struct proc *p) {
  if (p->sig_kick) return;
  p->sig_kick = 1;
  u32 add = 255 - (u32)(p->nsys & 255); /* the next ++nsys has low byte 0: the slow check runs */
  p->nsys += add;
  p->kick_skew += add;
}

static void notify_parent(struct proc *c, int code, int status) {
  struct proc *par = c->ppid > 0 ? &procs[c->ppid] : NULL;
  if (!par || par->state != P_RUN) return;
  wq_wake(&par->child_wq);
  if (!(par->sa[SIGCHLD].flags & SA_NOCLDSTOP)) sig_send(par, SIGCHLD, code, c->pid, status);
}
static void stop(struct proc *p, int sig) {
  if (p->stopped) return;
  p->stopped = 1; p->stop_sig = sig; p->wait_report = 1;
  sig_kick(p);              /* it parks at its next system call */
  host_wake(p->pid);        /* a parked one retries its call and parks again, stopped */
  notify_parent(p, 5 /* CLD_STOPPED */, sig);
}
static void cont(struct proc *p) {
  p->sig_pending &= ~STOPSIGS;
  if (!p->stopped) return;
  p->stopped = 0; p->wait_report = 2;
  host_wake(p->pid);
  notify_parent(p, 6 /* CLD_CONTINUED */, SIGCONT);
}
/* the default action of an unblocked signal with no handler */
static void apply_default(struct proc *p, int sig) {
  p->sig_pending &= ~BIT(sig);
  if (BIT(sig) & DFL_IGNORE) return;
  if (BIT(sig) & STOPSIGS) { stop(p, sig); return; }
  proc_exit(p, 256 + sig);
  host_wake(p->pid); /* let its suspended stack unwind */
}

/* Send sig with this siginfo. As Linux: a blocked signal is kept pending even when its
 * action is to ignore it (sigwait, sigtimedwait and signalfd rely on that); an unblocked
 * ignored one is dropped; an unblocked one with the default action acts at once. */
static int send(struct proc *p, int sig, const struct ksig *info, int kflags) {
  if (sig <= 0 || sig > 64 || p->state != P_RUN) return 0;
  if (sig == SIGKILL) { proc_exit(p, 256 + SIGKILL); host_wake(p->pid); return 0; }
  if (sig == SIGCONT) cont(p);
  if (BIT(sig) & STOPSIGS) discard(p, BIT(SIGCONT));
  u32 h = p->sa[sig].handler;
  int blocked = (p->sig_blocked & BIT(sig)) && !(BIT(sig) & UNBLOCKABLE);
  if (!blocked) {
    if (h == 1 && sig != SIGSTOP) return 0;                 /* ignored */
    if (h == 0 && (BIT(sig) & DFL_IGNORE)) return 0;        /* ignored by default */
    if (h == 0 || sig == SIGSTOP) { apply_default(p, sig); return 0; }
  }
  int r = enqueue(p, sig, info, kflags);
  if (r) return r;
  if (p->sigwait_set & BIT(sig)) { host_wake(p->pid); return 0; } /* rt_sigtimedwait takes it */
  if (blocked) return 0;
  if (p->sleeping && !p->stopped) { /* it is parked in a blocking call: that call is interrupted */
    p->blk_signal = 1 | (p->blk_norestart << 1);
    host_wake(p->pid);
  }
  sig_kick(p);
  return 0;
}
int sig_send_info(struct proc *p, int sig, const struct ksig *info) { return send(p, sig, info, 0); }
/* For POSIX timers (kernel/time.c): as sig_send_info, and the signal reaches sig_on_dequeue
 * when it is taken. Only the kernel can mark a signal this way. */
int sig_send_timer(struct proc *p, int sig, const struct ksig *info) { return send(p, sig, info, SIGQ_KTIMER); }
/* code, from_pid and status go to siginfo: code is Linux's si_code (0 kill, 0x80 kernel, CLD_* for
 * SIGCHLD); si_uid is the real uid of from_pid (the sender, or the child for SIGCHLD).
 * Returns what sig_send_info returns. */
int sig_send(struct proc *p, int sig, int code, int from_pid, int status) {
  struct ksig k;
  k.code = code;
  k.w[0] = (u32)from_pid;
  k.w[1] = from_pid > 0 && from_pid < NPROC ? fscred[from_pid].uid : 0;
  k.w[2] = (u32)status;
  k.ktag = 0;
  return send(p, sig, &k, 0);
}

/* At a system call entry, when the process was kicked. Returns 1 when the call must not
 * run now and syscall_pid returns cur->kick_ret instead. */
int sig_kicked(long nr) {
  struct proc *p = cur;
  p->sig_kick = 0;
  p->nsys -= p->kick_skew;
  p->kick_skew = 0;
  /* the libc's own delivery call is never intercepted: the kick waits for the next call */
  if (nr == SYS_sigtake) { /* the kick waits for the next call, if it still has work */
    if (p->stopped || deliverable(p)) sig_kick(p);
    return 0;
  }
  if (p->stopped) {
    sig_kick(p); /* check again when it is woken */
    p->nsys--;
    block_raw(-1);
    p->kick_ret = -ERESTARTSYS;
    return 1;
  }
  /* An rt_sigtimedwait being retried finds a signal of its set: it takes it, as Linux does,
   * and the handlers run right after it returns (the kick stays). */
  if (nr == SYS_rt_sigtimedwait && (p->sig_pending & p->sigwait_set)) { sig_kick(p); return 0; }
  if (deliverable(p)) {
    p->sigwait_set = 0; /* an rt_sigtimedwait being retried is interrupted: it ends with EINTR */
    p->nsys--; /* the call is made again after the handlers */
    if (p->blk_signal) { p->in_delivery = p->blk_signal; p->blk_signal = 0; }
    p->block_ms = -2; /* the host returns at once: no waiting */
    p->kick_ret = -ERESTARTSYS;
    return 1;
  }
  return 0;
}

/* From block(), block_nr(): the calling process is about to wait. A signal with a handler
 * that can be delivered interrupts the wait instead. */
long sig_interrupt(int norestart) {
  struct proc *p = cur;
  if (p->alarm_at) alarm_check(host_now());
  if (p->state != P_RUN) return -ERESTARTSYS; /* the alarm killed it */
  p->blk_norestart = (u8)norestart;
  if (!deliverable(p)) return 0;
  p->sigwait_set = 0;
  p->in_delivery = 1 | (norestart << 1);
  p->blk_signal = 0;
  p->block_ms = -2;
  p->sleeping = 0;
  return -ERESTARTSYS;
}

/* SYS_sigtake(struct sigtake *, u64 *restore, flags): the libc's side of delivery
 * (libc/src/signal.c, deliver()).
 *  - restore, if not 0, is the mask the handler that just returned had found: it is put
 *    back first, as Linux's sigreturn does, so the next signal is chosen with that mask,
 *    in the same call.
 *  - SIGTAKE_FIRST (the first call of one delivery): t.interrupted reports whether the call
 *    that brought the libc here was a blocking call cut short by a signal (bit 0), one that
 *    is never restarted (bit 1), and the kernel forgets it. The libc keeps it for that
 *    delivery only, so a delivery nested inside a handler (the time slice ended in it)
 *    cannot take the outer call's EINTR.
 *    When a handler is about to run, t.deadline also takes the call's deadline
 *    (sleep_until), so a timed call inside the handler cannot use it or clear it.
 *    A call with a temporary mask (sigsuspend, ppoll with a mask) hands its saved mask over
 *    the same way (t.saved_mask, SIGTAKE_HELD_MASK), so a call inside the handler that
 *    swaps the mask itself, or a delivery nested in the handler, cannot take it.
 *    An rt_sigtimedwait that was waiting stops waiting when a handler is about to run (it
 *    ends with EINTR); if a signal of its set is pending, no handler runs now: the call is
 *    made again, takes that signal, and the handlers run after it.
 *  - SIGTAKE_EINTR (the last call, when the libc decided the call fails with EINTR): end
 *    that call: no deadline is left, the saved mask is put back. t.deadline carries the
 *    call's deadline again, for a call that reports the time it had left.
 *  - SIGTAKE_RESUME (the last call, when the call restarts and had a deadline or a saved
 *    mask): it gets t.deadline back; a saved mask is put back.
 * Returns the next signal to run a handler for, or 0 when there is none. */
static long sys_sigtake(u32 uout, u32 umask, u32 flags) {
  struct proc *p = cur;
  if (flags & SIGTAKE_RESUME) { /* handlers ran and the call restarts: its deadline comes back */
    struct sigtake r;
    if (copy_from_user(&r, uout, sizeof r)) return -EFAULT;
    p->sleep_until = r.deadline;
    p->left_uaddr = r.left_uaddr;
    if (r.interrupted & SIGTAKE_HELD_MASK) { /* not reached today: a held mask always ends the call with EINTR */
      p->sig_blocked = r.saved_mask & ~UNBLOCKABLE;
      after_unblock(p);
      return p->state == P_RUN ? 0 : -ERESTARTSYS;
    }
    return 0;
  }
  if (flags & SIGTAKE_EINTR) {
    struct sigtake r;
    if (copy_from_user(&r, uout, sizeof r)) return -EFAULT;
    if (r.left_uaddr && r.deadline > 0) sig_left_write(r.left_uaddr, r.deadline); /* ppoll's timeout, nanosleep's rem */
    p->sleep_until = 0; p->left_uaddr = 0;
    for (int i = 0; i < 2; i++) if (sig_hook_eintr[i]) sig_hook_eintr[i](p);
    if (r.interrupted & SIGTAKE_HELD_MASK) { p->sig_blocked = r.saved_mask & ~UNBLOCKABLE; after_unblock(p); }
    return p->state == P_RUN ? 0 : -ERESTARTSYS;
  }
  if (umask) {
    u64 m;
    if (copy_from_user(&m, umask, 8)) return -EFAULT;
    p->sig_blocked = m & ~UNBLOCKABLE;
    after_unblock(p); /* default actions of signals unblocked now */
    if (p->state != P_RUN) return -ERESTARTSYS;
  }
  struct sigtake t;
  memset(&t, 0, sizeof t);
  if (!user_ok(uout, sizeof t)) return -EFAULT; /* check first: nothing below can be undone */
  if (flags & SIGTAKE_FIRST) {
    /* woken from a blocking call by the signal, the libc takes it before retrying that call */
    t.interrupted = p->blk_signal ? p->blk_signal : p->in_delivery;
    if (p->in_sigsuspend) t.interrupted = 3; /* any handler ends a sigsuspend */
    p->blk_signal = 0; p->in_delivery = 0;
  }
  u64 d = deliverable(p);
  if ((flags & SIGTAKE_FIRST) && p->sigwait_set) {
    if (p->sig_pending & p->sigwait_set) d = 0; /* the retried rt_sigtimedwait takes it first */
    else if (d) p->sigwait_set = 0;             /* a handler ends the wait: EINTR */
  }
  if (!d) return (flags & SIGTAKE_FIRST) && copy_to_user(uout, &t, sizeof t) ? -EFAULT : 0;
  if (flags & SIGTAKE_FIRST) {
    /* One deadline per process (sleep_until) would be taken over by a timed call inside
     * the handler. The libc holds it while handlers run and gives it back (SIGTAKE_RESUME).
     * The same for the mask a sigsuspend or ppoll swapped out: the handlers still run
     * with the temporary mask, as Linux, and the call's end puts the saved one back. */
    t.deadline = p->sleep_until; t.left_uaddr = p->left_uaddr;
    p->sleep_until = 0; p->left_uaddr = 0;
    if (p->in_sigsuspend) { t.saved_mask = p->sig_saved_mask; t.interrupted |= SIGTAKE_HELD_MASK; p->in_sigsuspend = 0; }
    if (sig_hook_interrupted) sig_hook_interrupted(p);
  }
  int sig = __builtin_ctzll(d) + 1;
  struct k_sigaction *a = &p->sa[sig];
  t.handler = a->handler; t.flags = a->flags; t.oldmask = p->sig_blocked;
  t.signo = sig;
  struct ksig k;
  dequeue(p, sig, &k);
  t.code = k.code; t.pid = (s32)k.w[0]; t.uid = k.w[1]; t.status = (s32)k.w[2];
  if (copy_to_user(uout, &t, sizeof t)) return -EFAULT;
  p->sig_blocked |= a->mask & ~UNBLOCKABLE;
  if (!(a->flags & SA_NODEFER)) p->sig_blocked |= BIT(sig);
  if (a->flags & SA_RESETHAND) { a->handler = 0; a->flags &= ~SA_SIGINFO; }
  return sig;
}

/* May the caller signal q? Linux's rule: root may signal anyone; otherwise the caller's real
 * or effective uid must be the target's real or saved uid; SIGCONT within one session is
 * always allowed. Only with permission enforcement on (vfs_enforce 2). */
static int may_signal(struct proc *q, int sig) {
  if (vfs_enforce < 2) return 1;
  struct fscred *me = &fscred[cur->pid], *t = &fscred[q->pid];
  if (me->euid == 0) return 1;
  if (me->euid == t->uid || me->euid == t->suid || me->uid == t->uid || me->uid == t->suid) return 1;
  return sig == SIGCONT && q->sid == cur->sid;
}
/* kill(2): pid > 0 one process, 0 the caller's group, -1 everyone but init and the caller,
 * < -1 the group -pid. */
long sys_kill2(int pid, int sig) {
  if (sig < 0 || sig > 64) return -EINVAL;
  int me = cur->pid, found = 0, allowed = 0;
  if (pid > 0) {
    if (pid >= NPROC || procs[pid].state != P_RUN) return -ESRCH;
    if (!may_signal(&procs[pid], sig)) return -EPERM;
    if (sig) sig_send(&procs[pid], sig, 0, me, 0);
    return cur->state == P_RUN ? 0 : -ERESTARTSYS; /* it killed itself */
  }
  int grp = pid == 0 ? cur->pgid : -pid;
  for (int i = 1; i < NPROC; i++) {
    struct proc *q = &procs[i];
    if (q->state != P_RUN) continue;
    if (pid == -1 ? (i == 1 || i == me) : q->pgid != grp) continue;
    found = 1;
    if (!may_signal(q, sig)) continue;
    allowed = 1;
    if (sig && i != me) sig_send(q, sig, 0, me, 0);
  }
  if (sig && pid != -1 && cur->state == P_RUN && cur->pgid == grp) sig_send(cur, sig, 0, me, 0); /* the caller last */
  if (!found) return -ESRCH;
  if (!allowed && !(pid != -1 && cur->pgid == grp)) return -EPERM;
  return cur->state == P_RUN ? 0 : -ERESTARTSYS;
}

long sig_pipe(void) {
  sig_send(cur, SIGPIPE, 0x80, cur->pid, 0);
  return cur->state == P_RUN ? -EPIPE : -ERESTARTSYS;
}

/* A child became a zombie: SIGCHLD to its parent (called by proc_exit). */
void sig_child_exited(struct proc *c) {
  struct proc *par = c->ppid > 0 ? &procs[c->ppid] : NULL;
  if (!par || par->state != P_RUN) return;
  int code = c->exit_code >= 256 ? 2 /* CLD_KILLED */ : 1 /* CLD_EXITED */;
  int st = c->exit_code >= 256 ? c->exit_code - 256 : c->exit_code & 0xff;
  sig_send(par, SIGCHLD, code, c->pid, st);
}

/* execve: handlers go back to the default; ignored signals stay ignored; mask and pending stay */
void sig_exec_reset(struct proc *p) {
  for (int s = 1; s < 65; s++)
    if (p->sa[s].handler > 1) { p->sa[s].handler = 0; p->sa[s].flags = 0; p->sa[s].mask = 0; }
  p->in_delivery = p->blk_signal = 0;
  p->sigwait_set = 0; p->left_uaddr = 0;
  p->ss_sp = p->ss_size = 0; p->ss_flags = 0; /* the new program has no alternate stack */
}
/* fork: everything is copied except pending signals and timers */
void sig_fork_copy(struct proc *c, struct proc *p) {
  memcpy(c->sa, p->sa, sizeof c->sa);
  c->sig_blocked = p->sig_blocked;
  c->ss_sp = p->ss_sp; c->ss_size = p->ss_size; c->ss_flags = p->ss_flags; /* the memory is copied too */
}

/* ITIMER_REAL. Checked when the process blocks (its wait is cut short to the deadline) and
 * at the time-slice check of its system calls. A pure compute loop never sees it. */
void alarm_check(double now) {
  struct proc *p = cur;
  if (!p->alarm_at || now < p->alarm_at) return;
  if (p->alarm_ival > 0) { while (p->alarm_at <= now) p->alarm_at += p->alarm_ival; }
  else p->alarm_at = 0;
  sig_send(p, SIGALRM, 0x80, 0, 0);
}
static void ms_to_tv(double ms, s64 *sec, long *usec) {
  if (ms < 0) ms = 0;
  *sec = (s64)(ms / 1000.0);
  *usec = (long)((ms - (double)*sec * 1000.0) * 1000.0);
}
static long sys_getitimer(int which, u32 uval) {
  if (which != 0) return -EINVAL; /* only ITIMER_REAL */
  struct k_itimerval v;
  memset(&v, 0, sizeof v);
  if (cur->alarm_at) ms_to_tv(cur->alarm_at - host_now(), &v.value_sec, &v.value_usec);
  ms_to_tv(cur->alarm_ival, &v.interval_sec, &v.interval_usec);
  return copy_to_user(uval, &v, sizeof v);
}
static long sys_setitimer(int which, u32 unew, u32 uold) {
  if (which != 0) return -EINVAL;
  struct k_itimerval v;
  if (copy_from_user(&v, unew, sizeof v)) return -EFAULT;
  if (v.value_sec < 0 || v.value_usec < 0 || v.value_usec >= 1000000 || v.interval_sec < 0 || v.interval_usec < 0 || v.interval_usec >= 1000000) return -EINVAL;
  if (uold) { long e = sys_getitimer(0, uold); if (e) return e; }
  double val = (double)v.value_sec * 1000.0 + v.value_usec / 1000.0;
  cur->alarm_ival = (double)v.interval_sec * 1000.0 + v.interval_usec / 1000.0;
  cur->alarm_at = val > 0 ? host_now() + val : 0;
  if (!cur->alarm_at) cur->alarm_ival = 0;
  return 0;
}

static long sys_rt_sigaction(int sig, u32 uact, u32 uold, u32 size) {
  if (size != 8) return -EINVAL;
  if (sig <= 0 || sig > 64) return -EINVAL;
  if (uact && (BIT(sig) & UNBLOCKABLE)) return -EINVAL;
  struct k_sigaction a;
  if (uact && copy_from_user(&a, uact, sizeof a)) return -EFAULT;
  if (uold && copy_to_user(uold, &cur->sa[sig], sizeof a)) return -EFAULT;
  if (!uact) return 0;
  a.mask &= ~UNBLOCKABLE;
  cur->sa[sig] = a;
  /* now ignored: a pending one is dropped */
  if (a.handler == 1 || (a.handler == 0 && (BIT(sig) & DFL_IGNORE))) discard(cur, BIT(sig));
  return 0;
}
/* After the mask changed: unblocked signals take their default action now; handlers are
 * run by the libc right after this call (it checks), or at the next call boundary. */
static void after_unblock(struct proc *p) {
  u64 ready = p->sig_pending & ~p->sig_blocked;
  for (int s = 1; ready && s < 65; s++) {
    if (!(ready & BIT(s))) continue;
    ready &= ~BIT(s);
    if (p->sigwait_set & BIT(s)) continue; /* rt_sigtimedwait takes it */
    if (p->sa[s].handler == 1) discard(p, BIT(s)); /* kept while blocked, dropped now */
    else if (p->sa[s].handler == 0) {
      if (BIT(s) & DFL_IGNORE) { discard(p, BIT(s)); continue; }
      discard(p, BIT(s)); /* every default action left (terminate, stop) acts once */
      apply_default(p, s);
      if (p->state != P_RUN) return;
    }
  }
  if (deliverable(p)) sig_kick(p);
}
static long sys_rt_sigprocmask(int how, u32 uset, u32 uold, u32 size) {
  if (size != 8) return -EINVAL;
  u64 set = 0, old = cur->sig_blocked;
  if (uset && copy_from_user(&set, uset, 8)) return -EFAULT;
  if (uset) {
    if (how == 0) cur->sig_blocked |= set;          /* SIG_BLOCK */
    else if (how == 1) cur->sig_blocked &= ~set;    /* SIG_UNBLOCK */
    else if (how == 2) cur->sig_blocked = set;      /* SIG_SETMASK */
    else return -EINVAL;
    cur->sig_blocked &= ~UNBLOCKABLE;
  }
  if (uold && copy_to_user(uold, &old, 8)) { cur->sig_blocked = old; return -EFAULT; }
  after_unblock(cur);
  return cur->state == P_RUN ? 0 : -ERESTARTSYS;
}
/* Waits with the given mask until a handler has run; always fails with EINTR (from the
 * kick at the retry), and the old mask comes back then. */
static long sys_rt_sigsuspend(u32 uset, u32 size) {
  if (size != 8) return -EINVAL;
  if (!cur->in_sigsuspend) {
    u64 set;
    if (copy_from_user(&set, uset, 8)) return -EFAULT;
    long r = sig_mask_begin(set);
    if (r) return r;
  }
  return block_nr(-1);
}

/* rt_sigtimedwait: take a pending signal of the set, or wait for one. The signals stay in
 * the mask while it waits; one of the set that arrives is handed to this call, not to a
 * handler. A handler of another signal ends the wait with EINTR (never restarted, as
 * Linux). Returns the signal number; EAGAIN when the timeout passes. */
static long sys_rt_sigtimedwait(u32 uset, u32 uinfo, u32 uts, u32 size) {
  struct proc *p = cur;
  if (size != 8) return -EINVAL;
  u64 set;
  if (copy_from_user(&set, uset, 8)) return -EFAULT;
  set &= ~UNBLOCKABLE;
  p->sigwait_set = 0;
  double now = host_now(), timeout = -1;
  if (uts) {
    struct timespec ts;
    if (copy_from_user(&ts, uts, sizeof ts)) return -EFAULT;
    if (ts.tv_sec < 0 || ts.tv_nsec < 0 || ts.tv_nsec >= 1000000000) return -EINVAL;
    timeout = (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
  }
  u64 ready = p->sig_pending & set;
  if (ready) {
    p->sleep_until = 0;
    int sig = __builtin_ctzll(ready) + 1;
    if (uinfo && !user_ok(uinfo, sizeof(struct k_siginfo))) return -EFAULT;
    struct ksig k;
    dequeue(p, sig, &k);
    if (uinfo) {
      struct k_siginfo si;
      memset(&si, 0, sizeof si);
      si.signo = sig; si.code = k.code; si.w[0] = k.w[0]; si.w[1] = k.w[1]; si.w[2] = k.w[2];
      if (copy_to_user(uinfo, &si, sizeof si)) return -EFAULT;
    }
    return sig;
  }
  int expired = timeout == 0 || (p->sleep_until != 0 && now >= p->sleep_until);
  if (expired) { p->sleep_until = 0; return -EAGAIN; }
  if (timeout > 0 && p->sleep_until == 0) p->sleep_until = now + timeout;
  p->sigwait_set = set;
  return block_nr(timeout > 0 ? p->sleep_until - now : -1);
}

/* tgkill: to one thread; there is one thread per process, so tid must be tgid. As Linux,
 * the receiver sees si_code SI_TKILL. */
static long sys_tgkill(int tgid, int tid, int sig) {
  if (tgid <= 0 || tid <= 0 || sig < 0 || sig > 64) return -EINVAL;
  if (tgid != tid || tid >= NPROC || procs[tid].state != P_RUN) return -ESRCH;
  if (!may_signal(&procs[tid], sig)) return -EPERM;
  int r = sig ? sig_send(&procs[tid], sig, SI_TKILL, cur->pid, 0) : 0;
  if (cur->state != P_RUN) return -ERESTARTSYS; /* it killed itself */
  return r; /* -EAGAIN: a real-time signal and the receiver's user has its quota full (as Linux: SI_TKILL is not SI_USER) */
}

/* rt_sigqueueinfo, rt_tgsigqueueinfo: send a signal with the caller's siginfo. As Linux, a
 * process may claim a si_code of the kernel (>= 0) or SI_TKILL only towards itself. */
static long sigqueue_to(int pid, int sig, u32 uinfo) {
  if (sig < 0 || sig > 64) return -EINVAL;
  struct k_siginfo si;
  if (copy_from_user(&si, uinfo, 24)) return -EFAULT; /* signo, errno, code and the first three words */
  if ((si.code >= 0 || si.code == SI_TKILL) && pid != cur->pid) return -EPERM; /* checked first, as Linux */
  if (pid <= 0 || pid >= NPROC || procs[pid].state != P_RUN) return -ESRCH;
  if (!may_signal(&procs[pid], sig)) return -EPERM;
  if (!sig) return 0;
  struct ksig k;
  k.code = si.code; k.w[0] = si.w[0]; k.w[1] = si.w[1]; k.w[2] = si.w[2]; k.ktag = 0;
  /* SI_QUEUE (what sigqueue() sends): the kernel writes the sender's pid and real uid, so
   * the libc needs no getpid and getuid. Linux keeps what the caller wrote there. */
  if (si.code == SI_QUEUE) { k.w[0] = (u32)cur->pid; k.w[1] = fscred[cur->pid].uid; }
  long r = sig_send_info(&procs[pid], sig, &k);
  if (r) return r;
  return cur->state == P_RUN ? 0 : -ERESTARTSYS; /* it killed itself */
}

/* sigaltstack: the kernel keeps the stack; the libc switches to it (libc/src/signal.c), since
 * only the program knows where its stack pointer is. Being on the stack (SS_ONSTACK, EPERM)
 * is therefore answered by the libc. */
static long sys_sigaltstack(u32 uss, u32 uold) {
  struct proc *p = cur;
  struct k_stack ss, old;
  old.sp = p->ss_sp; old.size = p->ss_size;
  old.flags = p->ss_size ? (p->ss_flags & (s32)SS_AUTODISARM) : SS_DISABLE;
  if (uss) {
    if (copy_from_user(&ss, uss, sizeof ss)) return -EFAULT;
    u32 mode = (u32)ss.flags & ~SS_AUTODISARM;
    if (mode != 0 && mode != SS_DISABLE && mode != SS_ONSTACK) return -EINVAL;
    if (mode == SS_DISABLE) { ss.sp = ss.size = 0; ss.flags = 0; }
    else {
      if (ss.size < MINSIGSTKSZ) return -ENOMEM; /* as Linux, the address is not checked here */
    }
  }
  if (uold && copy_to_user(uold, &old, sizeof old)) return -EFAULT;
  if (uss) { p->ss_sp = ss.sp; p->ss_size = ss.size; p->ss_flags = ss.flags & (s32)SS_AUTODISARM; }
  return 0;
}

long sys_signal_call(long nr, long a, long b, long c, long d) {
  switch (nr) {
  case SYS_rt_sigtimedwait: return sys_rt_sigtimedwait(a, b, c, d);
  case SYS_rt_sigqueueinfo: return sigqueue_to(a, b, c);
  case SYS_rt_tgsigqueueinfo: return (a <= 0 || b <= 0) ? -EINVAL : a != b ? -ESRCH : sigqueue_to(b, c, d); /* one thread per process */
  case SYS_sigaltstack: return sys_sigaltstack(a, b);
  case SYS_rt_sigaction: return sys_rt_sigaction(a, b, c, d);
  case SYS_rt_sigprocmask: return sys_rt_sigprocmask(a, b, c, d);
  case SYS_rt_sigpending: { /* as Linux: any size up to 8; that many bytes are written */
    if ((u32)b > 8) return -EINVAL;
    u64 m = cur->sig_pending & cur->sig_blocked;
    return copy_to_user(a, &m, b);
  }
  case SYS_rt_sigsuspend: return sys_rt_sigsuspend(a, b);
  case SYS_tgkill: return sys_tgkill(a, b, c);
  case SYS_tkill: return a <= 0 ? -EINVAL : sys_tgkill(a, a, b); /* single-thread semantics: the threads area revises it with a thread model */
  case SYS_sigtake: return sys_sigtake(a, b, c);
  case SYS_setitimer: return sys_setitimer(a, b, c);
  case SYS_getitimer: return sys_getitimer(a, b);
  }
  return -ENOSYS;
}
