// SPDX-License-Identifier: GPL-2.0-or-later
/* Allocator candidates, shared part: a heap of blocks with boundary tags. Measurement
 * code (tools/bench/alloc/README): nothing here is linked unless make gets MALLOC=NAME.
 *
 * A block starts with one word: its size, plus two flag bits. USED: this block is in use.
 * PUSED: the block before this one is in use. A free block also ends with its size (the
 * "footer"), so the block after it can find its start. free() therefore reaches both
 * neighbours without searching, and merging is a constant number of steps.
 *
 *   used:  [size|flags] payload ...
 *   free:  [size|flags] [next] [prev] ... [size]
 *
 * The cost per used block is 4 bytes. The payload is aligned to ALIGN (16 by default; 8
 * also works). Memory comes from memory.grow in "regions". A region starts with one word
 * that links to the next region and ends with an end mark (a used block of size 0). When
 * memory.grow returns the page right after the last region, the region is extended and
 * the end mark becomes the header of the new space; otherwise (someone else grew the
 * memory in between) a new region starts.
 *
 * The file that includes this one supplies the index of free blocks:
 *   fl_insert(b, size), fl_remove(b, size), fl_find(need) -> a free block of at least
 *   need bytes or 0 (it may miss one that exists), and fl_check() for the self check. */
#include <stddef.h>
#include <string.h>
extern unsigned char __heap_base;
typedef unsigned u32;
#ifndef ALIGN
#define ALIGN 16u
#endif
#define USED 1u
#define PUSED 2u
#define MINBLK 16u          /* header, two links, footer */
#ifndef GROW_PAGES
#define GROW_PAGES 4u       /* memory grows by at least this many 64 KiB pages, as today */
#endif
#define MAXREQ 0x7ffeffffu  /* larger requests fail; keeps every size sum inside 32 bits */
struct fb { u32 head; struct fb *next, *prev; };
#define SIZE(b) ((b)->head & ~3u)
#define AT(p, off) ((struct fb *)((unsigned char *)(p) + (off)))
#define FOOT(b, size) (*(u32 *)((unsigned char *)(b) + (size) - 4))

static void fl_insert(struct fb *b, u32 size);
static void fl_remove(struct fb *b, u32 size);
static struct fb *fl_find(u32 need);

static unsigned char *region_first, *region_last, *heap_end;
/* The free block that ends at the top of the heap, if there is one. It is kept out of the
 * index and has no footer: it is used only when no other free block fits, and cutting a
 * block off it costs no index work. */
static struct fb *top;

static void unlink_free(struct fb *b, u32 size) { if (b == top) top = 0; else fl_remove(b, size); }
/* b is in no index and the block before it is in use: make it a free block */
static void mkfree(struct fb *b, u32 size) {
  b->head = size | PUSED;
  AT(b, size)->head &= ~PUSED;
  if ((unsigned char *)b + size + 4 == heap_end) { top = b; return; }
  FOOT(b, size) = size;
  fl_insert(b, size);
}
/* b is in no index: merge it with its free neighbours and make the result free */
static void release(struct fb *b, u32 size) {
  struct fb *n = AT(b, size);
  if (!(n->head & USED)) { u32 ns = SIZE(n); unlink_free(n, ns); size += ns; }
  if (!(b->head & PUSED)) {       /* never the top block: only the end mark comes after that one */
    u32 ps = *(u32 *)((unsigned char *)b - 4);
    b = AT(b, -(int)ps);
    fl_remove(b, ps);
    size += ps;
  }
  mkfree(b, size);
}
/* Get memory so that the top block has at least `need` bytes. Returns 0 when memory
 * cannot grow. When someone else grew the memory in between, the new region can still be
 * too small: callers look again and call again. */
static int grow(u32 need) {
  u32 have = top ? SIZE(top) : 0;
  u32 pages = ((have < need ? need - have : need) + 16 + 65535) >> 16;
  if (pages < GROW_PAGES) pages = GROW_PAGES;
  if (__builtin_wasm_memory_size(0) + pages > 65535) return 0;   /* never reach 4 GiB: addresses would wrap */
  u32 old = __builtin_wasm_memory_grow(0, pages);
  if (old == (u32)-1) return 0;
  unsigned char *lo = (unsigned char *)(size_t)(old << 16), *hi = lo + (pages << 16);
  struct fb *b;
  if (lo == heap_end) b = top ? top : AT(lo, -4);   /* the top block grows, or the end mark becomes a header */
  else {
    if (top) { FOOT(top, SIZE(top)) = SIZE(top); fl_insert(top, SIZE(top)); }   /* an ordinary free block from now on */
    if (!heap_end) lo = (unsigned char *)(((size_t)&__heap_base + 15) & ~15u);
    *(unsigned char **)lo = 0;
    if (region_last) *(unsigned char **)region_last = lo; else region_first = lo;
    region_last = lo;
    b = AT(lo, 12);
  }
  heap_end = hi;
  AT(hi, -4)->head = USED;
  mkfree(b, (u32)(hi - 4 - (unsigned char *)b));
  return 1;
}
static u32 blksize(size_t n) {
  u32 need = ((u32)n + 4 + ALIGN - 1) & ~(ALIGN - 1);
  return need < MINBLK ? MINBLK : need;
}
/* b is free and at least `need` bytes: use its first `need` bytes */
static void *take(struct fb *b, u32 need) {
  u32 size = SIZE(b);
  unlink_free(b, size);
  if (size - need >= MINBLK) {
    b->head = need | USED | PUSED;
    mkfree(AT(b, need), size - need);
  } else {
    b->head |= USED;
    AT(b, size)->head |= PUSED;
  }
  return (unsigned char *)b + 4;
}
static void *bt_malloc(size_t n) {
  if (n > MAXREQ) return 0;
  u32 need = blksize(n);
  for (;;) {
    struct fb *b = fl_find(need);
    if (!b && top && SIZE(top) >= need) b = top;
    if (b) return take(b, need);
    if (!grow(need)) return 0;
  }
}
static void bt_free(void *p) {
  struct fb *b = AT(p, -4);
  release(b, SIZE(b));
}
static void *bt_realloc(void *p, size_t n) {
  if (n > MAXREQ) return 0;
  struct fb *b = AT(p, -4);
  u32 size = SIZE(b), need = blksize(n);
  if (need > size) {
    struct fb *nx = AT(b, size);
    u32 avail = size + ((nx->head & USED) ? 0 : SIZE(nx));
    /* the block, or the free block after it, ends at the top of the heap: grow the heap, not a copy */
    if (avail < need && (unsigned char *)b + avail + 4 == heap_end && grow(need - size))
      avail = size + SIZE(nx);
    if (avail < need) {       /* move; at least double, so appending in small steps stays cheap (as before) */
      size_t have = size - 4;
      void *q = bt_malloc(n < have * 2 ? have * 2 : n);
      if (!q) return 0;
      memcpy(q, p, have);
      bt_free(p);
      return q;
    }
    unlink_free(nx, SIZE(nx));
    size = avail;
    b->head = size | USED | (b->head & PUSED);
    AT(b, size)->head |= PUSED;
  }
  if (size - need >= MINBLK) {      /* give the tail back */
    b->head = need | USED | (b->head & PUSED);
    AT(b, need)->head = PUSED;
    release(AT(b, need), size - need);
  }
  return p;
}
#ifdef BT_NEED_ALIGNED
/* A block of `need` bytes whose payload address is a multiple of `align` (a power of two,
 * at least 16). With need = align the blocks tile: the next one starts where this ends. */
static void *bt_aligned(u32 align, u32 need) {
  for (;;) {
    for (int pass = 0; pass < 3; pass++) {
      struct fb *b = pass == 0 ? fl_find(need) : pass == 1 ? fl_find(need + align + MINBLK) : top;
      if (!b) continue;
      u32 size = SIZE(b);
      struct fb *a = AT((((size_t)b + 4 + align - 1) & ~(size_t)(align - 1)), -4);
      if (a != b && (u32)((unsigned char *)a - (unsigned char *)b) < MINBLK) a = AT(a, align);
      u32 front = (unsigned char *)a - (unsigned char *)b;
      if (front > size || size - front < need) continue;
      unlink_free(b, size);
      u32 tail = size - front - need;
      if (tail < MINBLK) { need += tail; tail = 0; }
      if (front) { mkfree(b, front); a->head = need | USED; }
      else a->head = need | USED | PUSED;
      if (tail) mkfree(AT(a, need), tail);
      else AT(a, need)->head |= PUSED;
      return (unsigned char *)a + 4;
    }
    if (!grow(need + align + MINBLK)) return 0;
  }
}
#endif

/* ---- enumeration, for migration and for tests. Not linked into a program that does not call them. ---- */

/* Same contract as the fork stream's version: the free blocks whose contents are at least
 * `min` bytes, as address-sorted (start, length) pairs of the bytes nobody needs (the
 * header, the two links and the footer of a free block stay live). At most cap pairs. */
int __malloc_holes(unsigned *out, int cap, unsigned min) {
  int n = 0;
  for (unsigned char *r = region_first; r; r = *(unsigned char **)r)
    for (struct fb *b = AT(r, 12); SIZE(b); b = AT(b, SIZE(b)))
      if (!(b->head & USED) && SIZE(b) > MINBLK && SIZE(b) - MINBLK >= min && n < cap) {
        out[2 * n] = (u32)(size_t)b + 12; out[2 * n + 1] = SIZE(b) - MINBLK; n++;
      }
  return n;
}
/* Call fn(payload, usable bytes, arg) for every block in use, in address order. */
static void bt_walk(void (*fn)(void *, unsigned, void *), void *arg) {
  for (unsigned char *r = region_first; r; r = *(unsigned char **)r)
    for (struct fb *b = AT(r, 12); SIZE(b); b = AT(b, SIZE(b)))
      if (b->head & USED) fn((unsigned char *)b + 4, SIZE(b) - 4, arg);
}
static int fl_check(u32 *count);
/* Self check: returns 0 when every invariant holds, else the number of the first one broken. */
static int bt_check(void) {
  u32 nfree = 0, infl = 0;
  for (unsigned char *r = region_first; r; r = *(unsigned char **)r) {
    int pused = 1;
    struct fb *b = AT(r, 12);
    for (; SIZE(b); b = AT(b, SIZE(b))) {
      if (SIZE(b) < MINBLK || SIZE(b) % ALIGN || ((size_t)b + 4) % ALIGN) return 1;
      if (!!(b->head & PUSED) != pused) return 2;
      if (!(b->head & USED)) {
        if (!pused) return 3;                          /* two free blocks side by side */
        if (b != top && FOOT(b, SIZE(b)) != SIZE(b)) return 4;
        if (((unsigned char *)b + SIZE(b) + 4 == heap_end) != (b == top)) return 11;
        nfree++;
      }
      pused = b->head & USED;
    }
    if (!(b->head & USED) || !!(b->head & PUSED) != pused) return 5;
    if (!*(unsigned char **)r && (unsigned char *)b + 4 != heap_end) return 6;
  }
  int e = fl_check(&infl);
  if (e) return e;
  return nfree == infl + (top != 0) ? 0 : 7;
}
