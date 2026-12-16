// SPDX-License-Identifier: GPL-2.0-or-later
/* Memory calls self-test (kernel/mm.c, libc/src/mman.c): madvise, posix_madvise, mincore,
 * msync, the mlock family, membarrier. Prints ok/FAIL per check, like ktest.
 *   mmtest                      the checks
 *   mmtest bench                nanoseconds per call of the cheapest memory calls
 *   mmtest bench dontneed MIB   MADV_DONTNEED over MIB MiB grown and never touched, then again
 *   mmtest bench fork MIB USED  fork_call with a memory of MIB MiB, USED MiB of it written
 * The two last print "MARK name" lines and pause 300 ms at each, so that a tool outside can
 * read the resident memory of the machine there (docs/syscalls/memory.md section 8). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <time.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <signal.h>

static int fails, checks;
#define CHECK(name, cond) do { checks++; if (cond) printf("  ok    %s\n", name); else { fails++; printf("  FAIL  %s (errno %d: %s)\n", name, errno, strerror(errno)); } } while (0)
/* -1 with this errno */
#define ERR(call, e) (errno = 0, (call) == -1 && errno == (e))

#define PG 65536u
static unsigned mem_end(void) { return __builtin_wasm_memory_size(0) << 16; }
/* a page-aligned window of `pages` pages inside a fresh heap block, filled with `fill` */
static unsigned char *window(unsigned pages, int fill, unsigned char **block) {
  unsigned char *b = malloc((pages + 1) * PG);
  if (!b) return 0;
  memset(b, fill, (pages + 1) * PG);
  *block = b;
  return (unsigned char *)(((unsigned long)b + PG - 1) & ~(unsigned long)(PG - 1));
}
static double now_ns(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e9 + t.tv_nsec; }

static void madvise_checks(void) {
  unsigned char *blk, *w = window(3, 0x5a, &blk);
  int ok;
  CHECK("madvise: a window for the tests", w != 0);
  if (!w) return;
  CHECK("madvise: page size is the 64 KiB wasm page", getpagesize() == (int)PG && sysconf(_SC_PAGESIZE) == (long)PG);
  /* DONTNEED zeroes exactly the advised pages, and only them */
  CHECK("madvise DONTNEED: returns 0", madvise(w + PG, PG, MADV_DONTNEED) == 0);
  ok = 1;
  for (unsigned i = 0; i < PG; i++) if (w[PG + i]) { ok = 0; break; }
  CHECK("madvise DONTNEED: the page reads as zero", ok);
  ok = 1;
  for (unsigned i = 0; i < PG; i++) if (w[i] != 0x5a || w[2 * PG + i] != 0x5a) { ok = 0; break; }
  CHECK("madvise DONTNEED: the pages on either side keep their contents", ok && w[-1] == 0x5a);
  /* a length that is not a whole page is rounded up, as Linux does */
  memset(w, 0x33, 3 * PG);
  CHECK("madvise DONTNEED: a length of 1 covers the whole page", madvise(w, 1, MADV_DONTNEED) == 0 && w[0] == 0 && w[PG - 1] == 0 && w[PG] == 0x33);
  CHECK("madvise DONTNEED_LOCKED: zeroes too", madvise(w + PG, PG, MADV_DONTNEED_LOCKED) == 0 && w[PG] == 0 && w[2 * PG] == 0x33);
  /* FREE and the hints leave the contents alone */
  memset(w, 0x44, 3 * PG);
  ok = madvise(w, 3 * PG, MADV_FREE) == 0;
  int adv[] = {MADV_NORMAL, MADV_RANDOM, MADV_SEQUENTIAL, MADV_WILLNEED, MADV_DONTFORK, MADV_DOFORK, MADV_KEEPONFORK,
               MADV_MERGEABLE, MADV_UNMERGEABLE, MADV_HUGEPAGE, MADV_NOHUGEPAGE, MADV_COLLAPSE, MADV_DONTDUMP, MADV_DODUMP,
               MADV_COLD, MADV_PAGEOUT, MADV_POPULATE_READ, MADV_POPULATE_WRITE};
  for (unsigned i = 0; i < sizeof adv / sizeof *adv; i++) ok &= madvise(w, 3 * PG, adv[i]) == 0;
  CHECK("madvise: FREE and 18 hints succeed", ok);
  CHECK("madvise: FREE and the hints keep the contents", w[0] == 0x44 && w[PG] == 0x44 && w[3 * PG - 1] == 0x44);
  /* errors, in Linux's order: advice, alignment, zero length, mapping */
  CHECK("madvise: unknown advice is EINVAL", ERR(madvise(w, PG, 77), EINVAL));
  CHECK("madvise: unknown advice is EINVAL before an unaligned address", ERR(madvise(w + 1, PG, 77), EINVAL));
  CHECK("madvise: REMOVE (needs a shared mapping) is EINVAL", ERR(madvise(w, PG, MADV_REMOVE), EINVAL));
  CHECK("madvise: WIPEONFORK is EINVAL, as on a kernel without it", ERR(madvise(w, PG, MADV_WIPEONFORK), EINVAL));
  CHECK("madvise: GUARD_INSTALL is EINVAL, as on a kernel without it", ERR(madvise(w, PG, MADV_GUARD_INSTALL), EINVAL));
  CHECK("madvise: HWPOISON is EINVAL", ERR(madvise(w, PG, MADV_HWPOISON), EINVAL));
  CHECK("madvise: an unaligned address is EINVAL", ERR(madvise(w + 4096, PG, MADV_DONTNEED), EINVAL));
  CHECK("madvise: a zero length succeeds and changes nothing", madvise(w, 0, MADV_DONTNEED) == 0 && w[0] == 0x44);
  CHECK("madvise: past the end of memory is ENOMEM", ERR(madvise((void *)(unsigned long)mem_end(), PG, MADV_NORMAL), ENOMEM));
  CHECK("madvise: a range running past the end is ENOMEM", ERR(madvise((void *)(unsigned long)(mem_end() - PG), 2 * PG, MADV_NORMAL), ENOMEM));
  CHECK("madvise: a length that rounds up past 4 GiB is EINVAL", ERR(madvise(w, (size_t)-1, MADV_NORMAL), EINVAL));
  CHECK("madvise: a range that wraps around 4 GiB is EINVAL", ERR(madvise(w, -(size_t)w + PG, MADV_NORMAL), EINVAL));
  /* a range running past the end of memory: the advice applies to the part inside, then
   * ENOMEM, as Linux does at a hole. Two pages grown here belong to this test only (malloc
   * starts a new region when someone else grew memory). */
  unsigned top = __builtin_wasm_memory_grow(0, 2);
  if (top != (unsigned)-1) {
    unsigned char *t = (unsigned char *)(unsigned long)(top << 16);
    if (mem_end() == (top + 2) << 16) {
      memset(t, 0x77, 2 * PG);
      CHECK("madvise DONTNEED past the end: ENOMEM", ERR(madvise(t, 3 * PG, MADV_DONTNEED), ENOMEM));
      CHECK("madvise DONTNEED past the end: the pages inside are zeroed", t[0] == 0 && t[PG] == 0 && t[2 * PG - 1] == 0);
      memset(t, 0x77, 2 * PG);
      CHECK("madvise WILLNEED past the end: ENOMEM, contents kept", ERR(madvise(t, 3 * PG, MADV_WILLNEED), ENOMEM) && t[0] == 0x77);
      unsigned char v3[4] = {9, 9, 9, 9};
      CHECK("mincore past the end: ENOMEM", ERR(mincore(t, 3 * PG, v3), ENOMEM));
      CHECK("mincore past the end: the vector is filled for the pages inside", v3[0] == 1 && v3[1] == 1 && v3[2] == 9);
    } else CHECK("madvise: memory grew in between (rerun)", 0);
  } else CHECK("madvise: two pages to grow for the tests", 0);
  /* posix_madvise: an error number, not errno; DONTNEED keeps the contents (as glibc) */
  CHECK("posix_madvise: DONTNEED returns 0 and keeps the contents", posix_madvise(w, PG, POSIX_MADV_DONTNEED) == 0 && w[0] == 0x44);
  CHECK("posix_madvise: WILLNEED returns 0", posix_madvise(w, PG, POSIX_MADV_WILLNEED) == 0);
  CHECK("posix_madvise: bad advice returns EINVAL", posix_madvise(w, PG, 9) == EINVAL);
  CHECK("posix_madvise: an unaligned address returns EINVAL", posix_madvise(w + 1, PG, POSIX_MADV_NORMAL) == EINVAL);
  free(blk);
}

static void residency_checks(void) {
  unsigned char *blk, *w = window(4, 1, &blk), vec[8];
  if (!w) { CHECK("mincore: a window", 0); return; }
  memset(vec, 9, sizeof vec);
  CHECK("mincore: every page of memory is resident", mincore(w, 4 * PG, vec) == 0 && vec[0] == 1 && vec[3] == 1 && vec[4] == 9);
  memset(vec, 9, sizeof vec);
  CHECK("mincore: a partial page counts as one", mincore(w, PG + 1, vec) == 0 && vec[1] == 1 && vec[2] == 9);
  CHECK("mincore: an unaligned address is EINVAL", ERR(mincore(w + 8, PG, vec), EINVAL));
  CHECK("mincore: past the end of memory is ENOMEM", ERR(mincore((void *)(unsigned long)mem_end(), PG, vec), ENOMEM));
  CHECK("mincore: a vector outside memory is EFAULT", ERR(mincore(w, PG, (unsigned char *)(unsigned long)mem_end()), EFAULT));
  CHECK("mincore: a zero length succeeds", mincore(w, 0, vec) == 0);
  /* a big range: more pages than the kernel's buffer of ones */
  unsigned char *v = malloc(mem_end() / PG + 64); /* this malloc may grow memory: count after it */
  unsigned pages = mem_end() / PG;
  int all = v != 0 && pages < mem_end() / PG + 64;
  if (v) { v[pages - 1] = 7; all = mincore((void *)(unsigned long)PG, mem_end() - PG, v) == 0; for (unsigned i = 0; all && i < pages - 1; i++) all = v[i] == 1; all = all && v[pages - 1] == 7; }
  CHECK("mincore: all of memory above the low page, page by page", all);
  free(v);

  CHECK("msync: MS_SYNC succeeds", msync(w, PG, MS_SYNC) == 0);
  CHECK("msync: MS_ASYNC | MS_INVALIDATE succeeds", msync(w, 2 * PG, MS_ASYNC | MS_INVALIDATE) == 0);
  CHECK("msync: MS_ASYNC with MS_SYNC is EINVAL", ERR(msync(w, PG, MS_ASYNC | MS_SYNC), EINVAL));
  CHECK("msync: an unknown flag is EINVAL", ERR(msync(w, PG, 8), EINVAL));
  CHECK("msync: an unaligned address is EINVAL", ERR(msync(w + 1, PG, MS_SYNC), EINVAL));
  CHECK("msync: past the end of memory is ENOMEM", ERR(msync((void *)(unsigned long)mem_end(), PG, MS_SYNC), ENOMEM));
  CHECK("msync: a zero length succeeds", msync(w, 0, MS_SYNC) == 0);
  CHECK("msync: a length that rounds up to 0 succeeds, as on 32-bit Linux", msync(w, (size_t)-1, MS_SYNC) == 0);
  CHECK("msync: a range that wraps around 4 GiB is ENOMEM", ERR(msync(w, -(size_t)w + PG, MS_SYNC), ENOMEM));

  CHECK("mlock: a range succeeds", mlock(w, 2 * PG) == 0);
  CHECK("mlock: an unaligned start is rounded down, not refused", mlock(w + 100, 10) == 0);
  CHECK("munlock: succeeds", munlock(w, 2 * PG) == 0);
  CHECK("mlock: past the end of memory is ENOMEM", ERR(mlock((void *)(unsigned long)mem_end(), 1), ENOMEM));
  CHECK("mlock: an unaligned start rounded down stays inside memory", mlock((void *)(unsigned long)(mem_end() - 1), 1) == 0);
  CHECK("mlock2: MLOCK_ONFAULT succeeds", mlock2(w, PG, MLOCK_ONFAULT) == 0);
  CHECK("mlock2: an unknown flag is EINVAL", ERR(mlock2(w, PG, 2), EINVAL));
  CHECK("mlockall: MCL_CURRENT | MCL_FUTURE succeeds", mlockall(MCL_CURRENT | MCL_FUTURE) == 0);
  CHECK("mlockall: MCL_CURRENT | MCL_ONFAULT succeeds", mlockall(MCL_CURRENT | MCL_ONFAULT) == 0);
  CHECK("mlockall: no flags is EINVAL", ERR(mlockall(0), EINVAL));
  CHECK("mlockall: MCL_ONFAULT alone is EINVAL", ERR(mlockall(MCL_ONFAULT), EINVAL));
  CHECK("mlockall: an unknown flag is EINVAL", ERR(mlockall(MCL_CURRENT | 8), EINVAL));
  CHECK("munlockall: succeeds", munlockall() == 0);
  CHECK("mlock: a range that wraps around 4 GiB is EINVAL", ERR(mlock(w, -(size_t)w + PG), EINVAL));
  free(blk);
}

/* The lowest page counts as never mapped, as on Linux (mmap_min_addr): ENOMEM, nothing changed. */
static void low_page_checks(void) {
  unsigned char v[4] = {9, 9, 9, 9};
  CHECK("low page: madvise NORMAL at 0 is ENOMEM", ERR(madvise(0, PG, MADV_NORMAL), ENOMEM));
  CHECK("low page: madvise DONTNEED at 0 is ENOMEM", ERR(madvise(0, PG, MADV_DONTNEED), ENOMEM));
  CHECK("low page: madvise WILLNEED over 0 and the next page is ENOMEM", ERR(madvise(0, 2 * PG, MADV_WILLNEED), ENOMEM));
  CHECK("low page: mincore at 0 is ENOMEM, vector untouched", ERR(mincore(0, PG, v), ENOMEM) && v[0] == 9);
  CHECK("low page: msync at 0 is ENOMEM", ERR(msync(0, PG, MS_SYNC), ENOMEM));
  CHECK("low page: mlock at 0 is ENOMEM", ERR(mlock(0, 1), ENOMEM));
  CHECK("low page: munlock at 0 is ENOMEM", ERR(munlock(0, PG), ENOMEM));
  CHECK("low page: the next page is mapped", madvise((void *)(unsigned long)PG, PG, MADV_NORMAL) == 0 && mincore((void *)(unsigned long)PG, PG, v) == 0 && v[0] == 1);
  /* Linux's access_ok: a range past 4 GiB is ENOMEM before the vector is written */
  v[0] = 9;
  CHECK("mincore: a range running past 4 GiB is ENOMEM, vector untouched", ERR(mincore((void *)(unsigned long)PG, 0xffffffffu, v), ENOMEM) && v[0] == 9);
  CHECK("mincore: a vector running past 4 GiB is EFAULT", ERR(mincore((void *)(unsigned long)PG, PG, (unsigned char *)0xffffffffu), EFAULT));
}

static int child_dontneed(void *p) { return madvise(p, PG, MADV_DONTNEED) == 0 && ((unsigned char *)p)[0] == 0 ? 0 : 1; }
static int child_ok(int (*fn)(void *), void *arg) {
  pid_t c = fork_call(fn, arg);
  int st = -1;
  return c > 0 && waitpid(c, &st, 0) == c && WIFEXITED(st) && WEXITSTATUS(st) == 0;
}
static int filled(unsigned char *p, unsigned n, int c) { for (unsigned i = 0; i < n; i++) if (p[i] != c) return 0; return 1; }

/* Locked pages keep their contents: DONTNEED, FREE, COLD and PAGEOUT are EINVAL there, msync
 * MS_INVALIDATE is EBUSY, DONTNEED_LOCKED still zeroes (mm/madvise.c, mm/msync.c). */
static void lock_checks(void) {
  unsigned char *blk, *w = window(4, 0x5a, &blk);
  if (!w) { CHECK("locks: a window", 0); return; }
  CHECK("locks: mlock of the second page", mlock(w + PG, PG) == 0);
  CHECK("locks: DONTNEED on a locked page is EINVAL, contents kept", ERR(madvise(w + PG, PG, MADV_DONTNEED), EINVAL) && filled(w + PG, PG, 0x5a));
  CHECK("locks: DONTNEED over three pages zeroes the one before the lock, then EINVAL",
        ERR(madvise(w, 3 * PG, MADV_DONTNEED), EINVAL) && filled(w, PG, 0) && filled(w + PG, 2 * PG, 0x5a));
  CHECK("locks: FREE on a locked page is EINVAL", ERR(madvise(w + PG, PG, MADV_FREE), EINVAL));
  CHECK("locks: COLD and PAGEOUT on a locked page are EINVAL", ERR(madvise(w + PG, PG, MADV_COLD), EINVAL) && ERR(madvise(w + PG, PG, MADV_PAGEOUT), EINVAL));
  CHECK("locks: WILLNEED on a locked page succeeds", madvise(w + PG, PG, MADV_WILLNEED) == 0);
  CHECK("locks: msync MS_INVALIDATE on a locked page is EBUSY", ERR(msync(w, 2 * PG, MS_INVALIDATE), EBUSY));
  CHECK("locks: msync MS_SYNC on a locked page succeeds", msync(w, 2 * PG, MS_SYNC) == 0);
  CHECK("locks: a fork child does not inherit the lock", child_ok(child_dontneed, w + PG) && filled(w + PG, PG, 0x5a));
  CHECK("locks: DONTNEED_LOCKED zeroes a locked page", madvise(w + PG, PG, MADV_DONTNEED_LOCKED) == 0 && filled(w + PG, PG, 0));
  CHECK("locks: after munlock DONTNEED works", munlock(w + PG, PG) == 0 && (memset(w + PG, 0x5a, PG), madvise(w + PG, PG, MADV_DONTNEED) == 0) && filled(w + PG, PG, 0));
  /* munlock of the middle of a locked range splits it */
  memset(w, 0x5a, 4 * PG);
  CHECK("locks: mlock of three pages, munlock of the middle one", mlock(w, 3 * PG) == 0 && munlock(w + PG, PG) == 0);
  CHECK("locks: the middle page can be dropped, its neighbours cannot",
        madvise(w + PG, PG, MADV_DONTNEED) == 0 && ERR(madvise(w, PG, MADV_DONTNEED), EINVAL) && ERR(madvise(w + 2 * PG, PG, MADV_DONTNEED), EINVAL) && filled(w + 2 * PG, PG, 0x5a));
  CHECK("locks: munlockall drops every lock", munlockall() == 0 && madvise(w, PG, MADV_DONTNEED) == 0 && madvise(w + 2 * PG, PG, MADV_DONTNEED) == 0);
  /* mlockall */
  memset(w, 0x5a, 4 * PG);
  CHECK("locks: mlockall(MCL_CURRENT) locks every page", mlockall(MCL_CURRENT) == 0 && ERR(madvise(w + 3 * PG, PG, MADV_DONTNEED), EINVAL) && filled(w + 3 * PG, PG, 0x5a));
  CHECK("locks: mlock past the end locks the mapped part, then ENOMEM", munlockall() == 0 &&
        ERR(mlock((void *)(unsigned long)(mem_end() - PG), 2 * PG), ENOMEM) && ERR(madvise((void *)(unsigned long)(mem_end() - PG), PG, MADV_FREE), EINVAL));
  munlockall();
  CHECK("locks: mlockall(MCL_FUTURE) leaves the pages there now alone", mlockall(MCL_FUTURE) == 0 && madvise(w, PG, MADV_DONTNEED) == 0);
  unsigned top = __builtin_wasm_memory_grow(0, 1);
  if (top != (unsigned)-1) {
    unsigned char *t = (unsigned char *)(unsigned long)(top << 16);
    t[0] = 1;
    CHECK("locks: mlockall(MCL_FUTURE) locks memory grown afterwards", ERR(madvise(t, PG, MADV_DONTNEED), EINVAL) && t[0] == 1);
    CHECK("locks: munlock of a page grown under MCL_FUTURE", munlock(t, PG) == 0 && madvise(t, PG, MADV_DONTNEED) == 0 && t[0] == 0);
    unsigned top2 = mlockall(MCL_CURRENT) == 0 ? __builtin_wasm_memory_grow(0, 1) : (unsigned)-1;
    unsigned char *t2 = (unsigned char *)(unsigned long)(top2 << 16);
    CHECK("locks: mlockall(MCL_CURRENT) ends MCL_FUTURE", top2 != (unsigned)-1 && (t2[0] = 1, madvise(t2, PG, MADV_DONTNEED) == 0) && t2[0] == 0 &&
          ERR(madvise(t, PG, MADV_DONTNEED), EINVAL));
  } else CHECK("locks: a page to grow for the tests", 0);
  munlockall();
  free(blk);
}

/* A long DONTNEED is split across kernel entries. Bytes are set at the start, the middle and
 * the end of a range that was never touched otherwise; all must read zero afterwards. Then a
 * child sends signals while the call runs: their handler can run only when the call yields,
 * and what it writes into the range during the call must not be left behind. The child's
 * exit status is the longest gap it saw between two of its 1 ms ticks, in ms: how long the
 * call kept the machine. */
static volatile int in_call, hits_during;
static unsigned char *big_base;
static void on_usr1(int s) { (void)s; if (in_call) { hits_during++; big_base[0] = 0x66; big_base[100 * PG] = 0x66; } }
static int ticker(void *arg) {
  pid_t parent = getppid();
  double last = now_ns(), gap = 0;
  for (int i = 0; i < 300; i++) {
    kill(parent, SIGUSR1);
    usleep(1000);
    double t = now_ns();
    if (t - last > gap) gap = t - last;
    last = t;
  }
  (void)arg;
  return gap / 1e6 > 255 ? 255 : (int)(gap / 1e6);
}
static void long_range_checks(void) {
  unsigned pages = 4096; /* 256 MiB: grown, not touched, so it costs little resident memory */
  unsigned top = __builtin_wasm_memory_grow(0, pages);
  if (top == (unsigned)-1) { CHECK("long DONTNEED: 256 MiB to grow", 0); return; }
  unsigned char *b = (unsigned char *)(unsigned long)(top << 16);
  unsigned n = pages * PG;
  b[0] = 1; b[n / 2 + 4095] = 2; b[n - 1] = 3;
  CHECK("long DONTNEED: 256 MiB returns 0", madvise(b, n, MADV_DONTNEED) == 0);
  CHECK("long DONTNEED: the bytes at the start, middle and end are zero", b[0] == 0 && b[n / 2 + 4095] == 0 && b[n - 1] == 0);
  big_base = b;
  b[1] = 1; b[n - 2] = 3;
  struct sigaction sa;
  memset(&sa, 0, sizeof sa);
  sa.sa_handler = on_usr1;
  sa.sa_flags = SA_RESTART;
  sigaction(SIGUSR1, &sa, 0);
  pid_t c = fork_call(ticker, 0);
  usleep(20000); /* the child is ticking */
  in_call = 1;
  double t0 = now_ns();
  int r = madvise(b, n, MADV_DONTNEED);
  double took = (now_ns() - t0) / 1e6;
  in_call = 0;
  int st = 0;
  waitpid(c, &st, 0);
  signal(SIGUSR1, SIG_IGN);
  CHECK("long DONTNEED with signals: returns 0", r == 0);
  CHECK("long DONTNEED with signals: the call yields, so handlers ran during it", hits_during > 0);
  CHECK("long DONTNEED with signals: nothing a handler wrote during the call is left", b[0] == 0 && b[1] == 0 && b[100 * PG] == 0 && b[n - 2] == 0);
  printf("  note  the call took %.1f ms; handlers run during it: %d; longest gap between the child's ticks: %d ms\n", took, hits_during, WIFEXITED(st) ? WEXITSTATUS(st) : -1);
}

static void membarrier_checks(void) {
  CHECK("membarrier QUERY: offers GLOBAL", __syscall3(SYS_membarrier, MEMBARRIER_CMD_QUERY, 0, 0) == MEMBARRIER_CMD_GLOBAL);
  CHECK("membarrier GLOBAL: returns 0", __syscall3(SYS_membarrier, MEMBARRIER_CMD_GLOBAL, 0, 0) == 0);
  CHECK("membarrier: a command not offered is EINVAL", __syscall3(SYS_membarrier, 8, 0, 0) == -EINVAL);
  CHECK("membarrier: flags with QUERY is EINVAL", __syscall3(SYS_membarrier, MEMBARRIER_CMD_QUERY, 1, 0) == -EINVAL);
}

/* the cost of the cheapest call: best of 20 batches, and the first (cold) batch */
static __attribute__((noinline)) double batch_mlock(void *p, int n) {
  double t = now_ns();
  for (int i = 0; i < n; i++) __syscall2(SYS_mlock, p, PG);
  return (now_ns() - t) / n;
}
static __attribute__((noinline)) double batch_dontneed(void *p, int n) {
  double t = now_ns();
  for (int i = 0; i < n; i++) __syscall3(SYS_madvise, p, PG, MADV_DONTNEED);
  return (now_ns() - t) / n;
}
static void mark(const char *m) { printf("MARK %s\n", m); fflush(stdout); usleep(300000); }
static double now_ms(void) { return now_ns() / 1e6; }
static int child_hold(void *arg) { (void)arg; usleep(600000); return 0; }
static int bench_big(int argc, char **argv) {
  if (argc > 3 && !strcmp(argv[2], "dontneed")) {
    unsigned mib = atoi(argv[3]), top = __builtin_wasm_memory_grow(0, mib * 16);
    if (top == (unsigned)-1) return 3;
    unsigned char *b = (unsigned char *)(unsigned long)(top << 16);
    mark("grown");
    double t = now_ms();
    int r = madvise(b, mib << 20, MADV_DONTNEED);
    printf("  DONTNEED %u MiB never touched: %d, %.2f ms\n", mib, r, now_ms() - t);
    mark("after-first");
    t = now_ms();
    r = madvise(b, mib << 20, MADV_DONTNEED);
    printf("  DONTNEED %u MiB again: %d, %.2f ms\n", mib, r, now_ms() - t);
    memset(b, 1, 16 << 20);
    t = now_ms();
    r = madvise(b, 16 << 20, MADV_DONTNEED);
    printf("  DONTNEED 16 MiB written: %d, %.2f ms\n", r, now_ms() - t);
    mark("end");
    return 0;
  }
  if (argc > 4 && !strcmp(argv[2], "fork")) {
    unsigned mib = atoi(argv[3]), used = atoi(argv[4]), have = mem_end() >> 20;
    if (mib > have && __builtin_wasm_memory_grow(0, (mib - have) * 16) == (unsigned)-1) return 3;
    memset((void *)(unsigned long)(mem_end() - (used << 20)), 1, used << 20);
    printf("  memory %u MiB, %u MiB written\n", (unsigned)(mem_end() >> 20), used);
    mark("before");
    double t = now_ms();
    pid_t c = fork_call(child_hold, 0);
    printf("  fork_call: %.2f ms\n", now_ms() - t);
    mark("child");
    waitpid(c, 0, 0);
    mark("end");
    return 0;
  }
  return 2;
}
static void bench(void) {
  unsigned char *blk, *w = window(1, 1, &blk);
  double first = batch_mlock(w, 100000), best = first;
  for (int i = 0; i < 20; i++) { double t = batch_mlock(w, 100000); if (t < best) best = t; }
  printf("  mlock 64 KiB:             %8.1f ns best, %8.1f ns first batch\n", best, first);
  munlockall(); /* a locked page refuses DONTNEED */
  if (madvise(w, PG, MADV_DONTNEED)) { printf("  madvise DONTNEED: errno %d\n", errno); return; }
  first = batch_dontneed(w, 2000); best = first;
  for (int i = 0; i < 20; i++) { double t = batch_dontneed(w, 2000); if (t < best) best = t; }
  printf("  madvise DONTNEED 64 KiB:  %8.1f ns best, %8.1f ns first batch (the page is zero after the first call)\n", best, first);
  memset(w, 1, PG);
  double t = now_ns();
  madvise(w, PG, MADV_DONTNEED);
  printf("  madvise DONTNEED 64 KiB of data, once: %.1f ns\n", now_ns() - t);
}

int main(int argc, char **argv) {
  if (argc > 2 && !strcmp(argv[1], "bench")) return bench_big(argc, argv);
  if (argc > 1 && !strcmp(argv[1], "bench")) { bench(); return 0; }
  madvise_checks();
  residency_checks();
  low_page_checks();
  lock_checks();
  membarrier_checks();
  long_range_checks();
  printf("mmtest: %d checks, %d failed\n", checks, fails);
  return fails ? 1 : 0;
}
