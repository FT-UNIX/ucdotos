// SPDX-License-Identifier: GPL-2.0-or-later
/* Memory calls: madvise, mincore, msync, the mlock family, membarrier.
 *
 * Model (the current design, ARCHITECTURE.md section 6): a process's wasm memory, from
 * 64 KiB up to its current size, is one private anonymous mapping. The lowest page,
 * [0, 64 KiB), counts as never mapped, as on Linux, which keeps its lowest pages unmapped
 * (mmap_min_addr): a call there answers ENOMEM. There is no mmap yet, so nothing else can
 * be mapped. Pages are the size programs are told (getpagesize, libc/src/posix.c): 64 KiB.
 * Every check follows Linux's order and error codes (mm/madvise.c, mm/mincore.c,
 * mm/msync.c, mm/mlock.c, kernel/sched/membarrier.c). docs/syscalls/memory.md has the
 * reasons behind each answer. */
#include "kernel.h"

#define MM_PAGE 65536u
#define MM_LOW MM_PAGE          /* the first mapped address */
#define MM_STEP (1u << 20)      /* a long MADV_DONTNEED looks at the clock after each MiB */
#define MM_LOCKS_MAX 4096       /* locked ranges per process; past it mlock is ENOMEM, as at max_map_count */
#define U32_END 0x100000000ull  /* the end of the 32-bit address space */

static u64 mem_end(void) { return (u64)cur->mem_pages() << 16; }

/* The mapped part of [addr, addr + len) is [*lo, *hi) (empty when *lo == *hi). Returns 1
 * when the range also covers a hole: the low page or the space past the end of memory. */
static int mapped_part(u32 addr, u64 len, u64 *lo, u64 *hi) {
  u64 a = addr, e = a + len, end = mem_end();
  *lo = a < MM_LOW ? MM_LOW : a;
  *hi = e < end ? e : end;
  if (*hi < *lo) *hi = *lo;
  return a < MM_LOW || e > end;
}
/* A length rounded up to whole pages in 32 bits, as Linux does on a 32-bit machine: a
 * length within a page of 4 GiB wraps to 0, and each call reacts to that its own way. */
static u32 page_len(u32 len) { return (len + MM_PAGE - 1) & ~(MM_PAGE - 1); }

/* ---- locked pages ----
 * Nothing is ever swapped out, so a lock changes no page. It is still recorded, because
 * Linux refuses to throw away the contents of a locked page: MADV_DONTNEED, MADV_FREE,
 * MADV_COLD and MADV_PAGEOUT answer EINVAL there, and msync with MS_INVALIDATE EBUSY.
 * The record is a sorted list of page ranges, made with kmalloc, and dropped at exit and
 * exec. A fork child starts without locks (Linux: locks are not inherited). */

/* mlockall(MCL_FUTURE): pages grown since then are locked too. Before the list changes,
 * the pages grown so far are written into it, so that a later munlock or a mlockall
 * without MCL_FUTURE sees them as Linux would (they were "mapped" while it was set). */
static long lk_set(struct proc *p, u32 s, u32 e, int on);
static u32 lk_first(struct proc *p, u32 s, u32 e);
static long lk_grown(struct proc *p) {
  if (!p->mm_future) return 0;
  u32 top = p->mem_pages();
  if (top <= p->mm_future) return 0;
  u32 from = p->mm_future;
  p->mm_future = 0; /* lk_set must not call back here */
  long r = lk_set(p, from, top, 1);
  p->mm_future = r ? from : top;
  return r;
}
/* Lock (on = 1) or unlock pages [s, e). The new list is made beside the old one, so a
 * failure leaves the old one as it was. */
static long lk_set(struct proc *p, u32 s, u32 e, int on) {
  if (s >= e) return 0;
  long r = lk_grown(p);
  if (r) return r;
  u32 n = p->mm_nlk, *o = p->mm_lk, m = 0;
  /* nothing to change (a range locked again, or unlocked while not locked): no new list */
  u32 f = lk_first(p, s, e);
  if (!on && f == e) return 0;
  if (on && f == s) for (u32 i = 0; i < n; i++) if (o[2 * i] <= s && o[2 * i + 1] >= e) return 0;
  u32 *w = kmalloc((n + 1) * 2 * sizeof *w);
  if (!w) return -ENOMEM;
  int put = !on;
#define EMIT(a, b) do { w[2 * m] = (a); w[2 * m + 1] = (b); m++; } while (0)
  for (u32 i = 0; i < n; i++) {
    u32 a = o[2 * i], b = o[2 * i + 1];
    if (on) {
      if (b < s) { EMIT(a, b); continue; }
      if (a > e) { if (!put) { EMIT(s, e); put = 1; } EMIT(a, b); continue; }
      if (a < s) s = a; /* overlapping or touching: merge */
      if (b > e) e = b;
    } else {
      if (b <= s || a >= e) { EMIT(a, b); continue; }
      if (a < s) EMIT(a, s);
      if (b > e) EMIT(e, b);
    }
  }
  if (!put) EMIT(s, e);
#undef EMIT
  if (m > MM_LOCKS_MAX) { kfree(w); return -ENOMEM; }
  kfree(o);
  if (!m) { kfree(w); w = NULL; }
  p->mm_lk = w;
  p->mm_nlk = m;
  return 0;
}
/* The first locked page in [s, e), or e when there is none. */
static u32 lk_first(struct proc *p, u32 s, u32 e) {
  u32 f = e;
  if (p->mm_future && p->mm_future < e) f = p->mm_future > s ? p->mm_future : s;
  for (u32 i = 0; i < p->mm_nlk; i++) {
    u32 a = p->mm_lk[2 * i], b = p->mm_lk[2 * i + 1];
    if (b <= s) continue;
    if (a < f) f = a > s ? a : s;
    break; /* sorted: the first range that ends after s decides */
  }
  return f;
}
void mm_proc_reset(struct proc *p) {
  kfree(p->mm_lk);
  p->mm_lk = NULL;
  p->mm_nlk = p->mm_future = 0;
  p->mm_armed = 0;
}

/* ---- madvise ---- */

/* MADV_DONTNEED on [lo, hi): private anonymous memory must read as zero afterwards. The
 * shim's z() looks at each 4 KiB page and writes zeros only where a byte is not zero, so a
 * page that was never touched stays untouched and costs the browser nothing.
 * A long range is split across kernel entries: when the process's time slice is over, the
 * call yields like a preempted call (-ERESTARTSYS, retried by the libc) and records how far
 * it got. The retry goes on from there, unless a signal handler ran in between (it may
 * have written into the part already done): then it starts again from lo, and does not
 * yield before it has passed the point it had reached and then worked a full time slice
 * more, so it always makes progress, even with a signal at every yield.
 * Nothing else can write to the memory in between: the process is parked, one thread. */
static long dontneed(u32 addr, u32 len_in, int advice, u64 lo, u64 hi) {
  struct proc *p = cur;
  if (!p->zero_range) return -EINVAL; /* a host without the shim's z (the Worker prototype) */
  u64 at = lo, mark = lo;
  double t0 = 0; /* the start of this entry's time slice */
  if (p->mm_armed && p->mm_addr == addr && p->mm_len == len_in && p->mm_adv == (u32)advice &&
      p->mm_at > lo && p->mm_at < hi) {
    if (p->mm_runs == p->sig_runs) at = p->mm_at;
    else mark = p->mm_at;
  }
  p->mm_armed = 0;
  while (at < hi) {
    u32 n = hi - at > MM_STEP ? MM_STEP : (u32)(hi - at);
    long r = p->zero_range((u32)at, n);
    if (r) return r;
    at += n;
    if (at >= hi || at < mark || hi - lo <= MM_STEP) continue;
    double now = host_now();
    if (!t0) {
      /* past the restart point, a full slice from now; otherwise the process's own slice */
      if (!p->slice_start) p->slice_start = now;
      t0 = mark > lo ? now : p->slice_start;
      continue;
    }
    if (now - t0 <= SLICE_MS) continue;
    p->mm_armed = 1;
    p->mm_addr = addr; p->mm_len = len_in; p->mm_adv = advice;
    p->mm_at = (u32)at; p->mm_runs = p->sig_runs;
    r = block_raw(0); /* as a preempted call: one turn of the event loop, then the retry */
    p->sleeping = 0;
    return r;
  }
  return 0;
}

static long sys_madvise(u32 addr, u32 len_in, int advice) {
  int keeps_locked = 0; /* Linux refuses these on a locked page (mm/madvise.c) */
  switch (advice) {
  case MADV_DONTNEED: case MADV_FREE: case MADV_COLD: case MADV_PAGEOUT:
    keeps_locked = 1;
    break;
  case MADV_NORMAL: case MADV_RANDOM: case MADV_SEQUENTIAL: case MADV_WILLNEED:
  case MADV_DONTNEED_LOCKED:
  case MADV_DONTFORK: case MADV_DOFORK: case MADV_KEEPONFORK:
  /* Assumed: these succeed as on a kernel with transparent huge pages and KSM (a kernel
   * without them answers EINVAL). They are hints either way: nothing changes. To reverse,
   * move them to the EINVAL group below. */
  case MADV_MERGEABLE: case MADV_UNMERGEABLE: case MADV_HUGEPAGE: case MADV_NOHUGEPAGE: case MADV_COLLAPSE:
  case MADV_DONTDUMP: case MADV_DODUMP:
  case MADV_POPULATE_READ: case MADV_POPULATE_WRITE:
    break;
  /* Refused the way a kernel without the feature refuses them, so that programs take the
   * fallback they already have for older kernels:
   * REMOVE needs a shared mapping (there are none); WIPEONFORK needs fork to leave the
   * range out of the child's copy (the clone primitive copies all of memory); the guard
   * pages need a fault on access (wasm has none); HWPOISON and SOFT_OFFLINE need
   * CONFIG_MEMORY_FAILURE. */
  default:
    return -EINVAL;
  }
  if (addr & (MM_PAGE - 1)) return -EINVAL;
  u32 len = page_len(len_in);
  if (len_in && !len) return -EINVAL; /* rounded up past 4 GiB */
  if (addr + len < addr) return -EINVAL;
  if (!len) return 0;
  /* Like Linux, the advice applies to the mapped part of the range, and a hole makes the
   * call return ENOMEM afterwards. The range is whole pages, so a 4 KiB length advises a
   * whole 64 KiB page, as on Linux with 64 KiB pages. */
  u64 lo, hi;
  int hole = mapped_part(addr, len, &lo, &hi);
  if (lo == hi) return -ENOMEM;
  /* A locked page stops the walk: the pages before it get the advice, then EINVAL, as
   * Linux's walk does when it reaches a locked mapping. */
  u64 stop = hi;
  if (keeps_locked) stop = (u64)lk_first(cur, (u32)(lo >> 16), (u32)(hi >> 16)) << 16;
  /* DONTNEED: the range reads as zero afterwards (see dontneed). FREE may keep the old
   * contents until the page is written again, so doing nothing is a correct FREE. The
   * rest are hints. */
  if ((advice == MADV_DONTNEED || advice == MADV_DONTNEED_LOCKED) && stop > lo) {
    long r = dontneed(addr, len_in, advice, lo, stop);
    if (r) return r;
  }
  if (stop < hi) return -EINVAL;
  return hole ? -ENOMEM : 0;
}

/* ---- mincore, msync ---- */

static long sys_mincore(u32 addr, u32 len_in, u32 uvec) {
  if (addr & (MM_PAGE - 1)) return -EINVAL;
  /* Linux's access_ok: the range and the vector must lie below the end of the user address
   * space (here 4 GiB). Pages are counted without wrapping. */
  if ((u64)addr + len_in > U32_END) return -ENOMEM;
  u64 pages = ((u64)len_in + MM_PAGE - 1) >> 16;
  if ((u64)uvec + pages > U32_END) return -EFAULT;
  if (!pages) return 0;
  /* Like Linux, the vector is filled page by page while they are mapped; at the first page
   * that is not, the call returns ENOMEM. A range that starts in a hole (the low page, or
   * past the end) is ENOMEM before the vector is touched. */
  u64 lo, hi;
  mapped_part(addr, pages << 16, &lo, &hi);
  if (lo != addr || lo == hi) return -ENOMEM;
  /* Whether the browser has committed a page cannot be seen from here. Every page of the
   * memory can be read without waiting for anything, which is what "resident" promises. */
  static u8 ones[256];
  if (!ones[0]) for (u32 i = 0; i < sizeof ones; i++) ones[i] = 1;
  u64 have = (hi - lo) >> 16;
  for (u64 done = 0; done < have; ) {
    u32 n = have - done > sizeof ones ? sizeof ones : (u32)(have - done);
    if (copy_to_user(uvec + (u32)done, ones, n)) return -EFAULT;
    done += n;
  }
  return have < pages ? -ENOMEM : 0;
}

static long sys_msync(u32 addr, u32 len_in, int flags) {
  if (flags & ~(MS_ASYNC | MS_INVALIDATE | MS_SYNC)) return -EINVAL;
  if (addr & (MM_PAGE - 1)) return -EINVAL;
  if ((flags & MS_ASYNC) && (flags & MS_SYNC)) return -EINVAL;
  u32 len = page_len(len_in);
  if (addr + len < addr) return -ENOMEM;
  if (!len) return 0;
  u64 lo, hi;
  int hole = mapped_part(addr, len, &lo, &hi);
  if (lo == hi) return -ENOMEM;
  if (addr < MM_LOW && flags == MS_ASYNC) return -ENOMEM; /* Linux stops at the first hole for MS_ASYNC alone */
  /* MS_INVALIDATE would throw away the pages' contents: refused on a locked page */
  if ((flags & MS_INVALIDATE) && lk_first(cur, (u32)(lo >> 16), (u32)(hi >> 16)) < (u32)(hi >> 16)) return -EBUSY;
  return hole ? -ENOMEM : 0; /* nothing is backed by a file: there is nothing to write back */
}

/* ---- the mlock family ----
 * mlock rounds the start down to a page instead of refusing it (mm/mlock.c). There is no
 * swap, so a lock keeps nothing in memory that was not there already; it is recorded for
 * madvise and msync (above). RLIMIT_MEMLOCK is not checked: there are no resource limits
 * yet (they belong to the processes area). As on Linux, a range that starts in a hole is
 * ENOMEM with nothing changed, and one that runs into a hole changes the mapped part, then
 * answers ENOMEM. */
static long lock_range(u32 addr, u32 len, int on) {
  u32 l = page_len(len + (addr & (MM_PAGE - 1))), start = addr & ~(MM_PAGE - 1);
  if (start + l < start) return -EINVAL;
  if (!l) return 0;
  u64 lo, hi;
  int hole = mapped_part(start, l, &lo, &hi);
  if (lo != start || lo == hi) return -ENOMEM;
  long r = lk_set(cur, (u32)(lo >> 16), (u32)(hi >> 16), on);
  if (r) return r;
  return hole ? -ENOMEM : 0;
}

static long sys_mlockall(int flags) {
  if (!flags || (flags & ~(MCL_CURRENT | MCL_FUTURE | MCL_ONFAULT)) || flags == MCL_ONFAULT) return -EINVAL;
  struct proc *p = cur;
  long r = lk_grown(p);
  if (r) return r;
  p->mm_future = 0; /* as Linux: each mlockall replaces the MCL_FUTURE setting */
  if (flags & MCL_CURRENT) {
    u32 top = p->mem_pages();
    if ((r = lk_set(p, MM_LOW >> 16, top, 1))) return r;
  }
  if (flags & MCL_FUTURE) p->mm_future = p->mem_pages();
  return 0;
}

static long sys_munlockall(void) {
  mm_proc_reset(cur);
  return 0;
}

/* One thread per process, and processes run one at a time: every running thread has
 * passed a barrier before the call returns. Only the commands that need no registration
 * are offered; QUERY says so. */
static long sys_membarrier(int cmd, unsigned flags, int cpu) {
  if (flags) return -EINVAL;
  if (cmd == MEMBARRIER_CMD_QUERY) return MEMBARRIER_CMD_GLOBAL;
  if (cmd == MEMBARRIER_CMD_GLOBAL) return 0;
  return -EINVAL;
}

long sys_mm_call(long nr, long a, long b, long c, long d) {
  /* A process killed inside its own call runs on until it next waits. It must not record
   * locks after its exit freed them: it stops here (its wait finds it dead). */
  if (cur->state != P_RUN) return -ERESTARTSYS;
  switch (nr) {
  case SYS_madvise: return sys_madvise(a, b, c);
  case SYS_mincore: return sys_mincore(a, b, c);
  case SYS_msync: return sys_msync(a, b, c);
  case SYS_mlock: return lock_range(a, b, 1);
  case SYS_munlock: return lock_range(a, b, 0);
  case SYS_mlock2: return (c & ~MLOCK_ONFAULT) ? -EINVAL : lock_range(a, b, 1);
  case SYS_mlockall: return sys_mlockall(a);
  case SYS_munlockall: return sys_munlockall();
  case SYS_membarrier: return sys_membarrier(a, b, c);
  }
  return -ENOSYS;
}
