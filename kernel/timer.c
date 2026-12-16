// SPDX-License-Identifier: GPL-2.0-or-later
/* Kernel timers. The kernel keeps them in a binary min-heap ordered by deadline and asks the
 * host for one timeout, at the earliest deadline; the host calls timer_fire() when it is
 * reached. Nothing here runs inside a system call, so a timer callback can wake any process.
 *
 * The heap is an array of pointers; each timer knows its slot (idx), so a cancel or a move
 * is O(log n), as an insert and taking the earliest. The array grows by doubling and shrinks
 * when it is a quarter full, so a burst of timers gives its memory back. POSIX timers
 * reserve their slot when they are created (timer_reserve), so arming one never fails for
 * lack of memory; the kernel's own timers (network, arenas) are few. */
#include "net.h"

HOST(timer) void host_timer(double ms); /* call timer_fire() in ms (0: next turn); <0 cancels */

/* The longest timeout a host timer holds. setTimeout takes a signed 32-bit count of
 * milliseconds; above it Node waits 1 ms and browsers 0 (then the 4 ms clamp). A later
 * deadline fires early once, timer_fire finds nothing due and asks again. */
#define HOST_MAX_MS 2147483647.0
#define HEAP_MIN 64

/* The first HEAP_MIN slots are static: with few timers the kernel heap is not touched,
 * and after a burst the array goes back to them, so the kernel heap is exactly as before. */
static struct ktimer *heap0[HEAP_MIN];
static struct ktimer **heap = heap0;
static u32 n_heap, cap_heap = HEAP_MIN, reserved;
static double armed_for = -1; /* the deadline the host currently holds, -1 none */
static int firing;

static int heap_resize(u32 cap) {
  struct ktimer **h = cap <= HEAP_MIN ? heap0 : heap == heap0 ? kmalloc(cap * sizeof *h) : krealloc(heap, cap * sizeof *h);
  if (!h) return -1;
  if (h != heap && (h == heap0 || heap == heap0)) { /* moving into or out of the static slots */
    memcpy(h, heap, n_heap * sizeof *h);
    if (heap != heap0) kfree(heap);
  }
  heap = h; cap_heap = cap <= HEAP_MIN ? HEAP_MIN : cap;
  return 0;
}
/* Room for n more timers than are reserved now, or -ENOMEM. timer_unreserve gives it back. */
int timer_reserve(u32 n) {
  u32 want = reserved + n + HEAP_MIN;
  if (want > cap_heap) {
    u32 cap = cap_heap;
    while (cap < want) cap *= 2;
    if (heap_resize(cap)) return -ENOMEM;
  }
  reserved += n;
  return 0;
}
/* Give memory back once the array is under a quarter full (never below HEAP_MIN). */
static void heap_shrink(void) {
  while (cap_heap > HEAP_MIN && n_heap < cap_heap / 4 && reserved + HEAP_MIN <= cap_heap / 2)
    if (heap_resize(cap_heap / 2)) return;
}
void timer_unreserve(u32 n) { reserved = n > reserved ? 0 : reserved - n; heap_shrink(); }

static void put(u32 i, struct ktimer *t) { heap[i] = t; t->idx = i; }
static void sift_up(u32 i) {
  struct ktimer *t = heap[i];
  while (i > 0) {
    u32 p = (i - 1) / 2;
    if (heap[p]->due <= t->due) break;
    put(i, heap[p]);
    i = p;
  }
  put(i, t);
}
static void sift_down(u32 i) {
  struct ktimer *t = heap[i];
  for (;;) {
    u32 c = 2 * i + 1;
    if (c >= n_heap) break;
    if (c + 1 < n_heap && heap[c + 1]->due < heap[c]->due) c++;
    if (heap[c]->due >= t->due) break;
    put(i, heap[c]);
    i = c;
  }
  put(i, t);
}
static void heap_remove(struct ktimer *t) {
  u32 i = t->idx;
  struct ktimer *last = heap[--n_heap];
  if (last != t) {
    put(i, last);
    if (i > 0 && heap[(i - 1) / 2]->due > last->due) sift_up(i); else sift_down(i);
  }
  t->armed = 0;
  heap_shrink();
}

/* Asking the host for a timeout costs a call into JavaScript (clearTimeout and setTimeout,
 * most of the 0.8 us a timer_settime took). When the earliest deadline moved later (a timer
 * pushed back or cancelled), the timeout the host holds is kept: it fires early once,
 * timer_fire finds nothing due and asks for the right time then. */
static void rearm(void) {
  if (firing) return;
  double due = n_heap ? heap[0]->due : -1;
  if (due == armed_for) return;
  if (armed_for >= 0 && (due < 0 || due > armed_for)) return; /* the host will call early: fine */
  armed_for = due;
  double ms = due - host_now();
  if (ms > HOST_MAX_MS) { ms = HOST_MAX_MS; armed_for = host_now() + ms; }
  host_timer(ms > 0 ? ms : 0);
}
void timer_cancel(struct ktimer *t) {
  if (!t->armed) return;
  heap_remove(t);
  rearm();
}
void timer_set(struct ktimer *t, double ms, void (*fn)(void *), void *arg) {
  double due = host_now() + (ms > 0 ? ms : 0);
  t->fn = fn; t->arg = arg;
  if (t->armed) { /* move it */
    double old = t->due;
    t->due = due;
    if (due < old) sift_up(t->idx); else sift_down(t->idx);
    rearm();
    return;
  }
  if (n_heap == cap_heap && heap_resize(cap_heap * 2)) return; /* no memory: not armed (t->armed stays 0) */
  t->due = due; t->armed = 1;
  put(n_heap, t);
  sift_up(n_heap++);
  rearm();
}
EXPORT(timer_fire) void timer_fire(void) {
  armed_for = -1;
  firing = 1;
  /* Run what is due, including timers that callbacks set for "now". Bounded, so a
   * callback that keeps re-arming itself at 0 ms cannot hold the page. One clock read
   * serves until a timer is found not due; then the clock is read once more. */
  double now = host_now();
  for (int n = 0; n_heap && n < 4096; n++) {
    struct ktimer *t = heap[0];
    if (t->due > now && t->due > (now = host_now())) break;
    heap_remove(t);
    t->fn(t->arg);
  }
  firing = 0;
  rearm();
}
