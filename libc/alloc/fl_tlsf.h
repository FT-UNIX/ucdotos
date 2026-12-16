// SPDX-License-Identifier: GPL-2.0-or-later
/* Index of free blocks in two levels (the idea known as TLSF, written here from the idea):
 * a list per size range, and bitmaps that say which lists are not empty. The first level
 * is the power of two of the size, the second splits each power of two into 16 ranges.
 * Below LIN bytes every size has a list of its own. Finding a block that is large enough
 * is two bit scans: no list is ever walked, in malloc or in free. */
#include <stddef.h>
#ifndef ALIGN
#define ALIGN 16u
#endif
#define SLB 4u
#define SLN (1u << SLB)
#define LIN (ALIGN << SLB)                       /* 256 with 16-byte alignment */
#define LINLOG (ALIGN == 16 ? 8u : 7u)
#define FLN (32 - LINLOG + 1)
#include "bt_core.h"
/* A search takes the first block of a list whose every block is large enough, so it starts
 * from the list of the size rounded up to the next range boundary. */
static u32 fl_round(u32 need) {
  if (need < LIN) return need;
  u32 f = 31 - __builtin_clz(need);
  return (need + (1u << (f - SLB)) - 1) & ~((1u << (f - SLB)) - 1);
}
static struct fb *bins[FLN][SLN];
static u32 flmap, slmap[FLN];
static u32 bin_of(u32 size, u32 *sl) {
  if (size < LIN) { *sl = size / ALIGN; return 0; }
  u32 f = 31 - __builtin_clz(size);
  *sl = (size >> (f - SLB)) - SLN;
  return f - LINLOG + 1;
}
static void fl_insert(struct fb *b, u32 size) {
  u32 sl, fl = bin_of(size, &sl);
  struct fb *h = bins[fl][sl];
  b->prev = 0; b->next = h;
  if (h) h->prev = b;
  bins[fl][sl] = b;
  if (!h) { flmap |= 1u << fl; slmap[fl] |= 1u << sl; }
}
static void fl_remove(struct fb *b, u32 size) {
  if (b->next) b->next->prev = b->prev;
  if (b->prev) { b->prev->next = b->next; return; }
  u32 sl, fl = bin_of(size, &sl);
  if (!(bins[fl][sl] = b->next) && !(slmap[fl] &= ~(1u << sl))) flmap &= ~(1u << fl);
}
static struct fb *fl_find(u32 need) {
  u32 sl, fl;
  if (need >= LIN) {    /* the list this size itself falls in may hold a fit (a buffer of the same size that was just freed): look at its first few blocks */
    fl = bin_of(need, &sl);
    int k = 0;
    for (struct fb *b = bins[fl][sl]; b && k < 8; b = b->next, k++) if (SIZE(b) >= need) return b;
  }
  fl = bin_of(fl_round(need), &sl);
  u32 m = slmap[fl] & (~0u << sl);
  if (!m) {
    u32 fm = flmap & (~0u << (fl + 1));
    if (!fm) return 0;
    fl = __builtin_ctz(fm);
    m = slmap[fl];
  }
  return bins[fl][__builtin_ctz(m)];
}
static int fl_check(u32 *count) {
  for (u32 fl = 0; fl < FLN; fl++)
    for (u32 sl = 0; sl < SLN; sl++) {
      struct fb *prev = 0, *b = bins[fl][sl];
      if (!b != !(slmap[fl] >> sl & 1)) return 9;
      for (; b; prev = b, b = b->next) {
        u32 s2, f2 = bin_of(SIZE(b), &s2);
        if ((b->head & USED) || b->prev != prev || f2 != fl || s2 != sl) return 8;
        ++*count;
      }
    }
  for (u32 fl = 0; fl < FLN; fl++) if (!slmap[fl] != !(flmap >> fl & 1)) return 10;
  return 0;
}
