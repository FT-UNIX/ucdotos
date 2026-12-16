// SPDX-License-Identifier: GPL-2.0-or-later
/* Measurement build (make MALLOC=basehooks): today's allocator, unchanged, plus the
 * enumeration functions the benchmark asks every candidate for. __malloc_holes is the
 * fork stream's function, copied from its libc/src/malloc.c. */
#include "../src/malloc.c"
int __malloc_holes(unsigned *out, int cap, unsigned min) {
  int n = 0;
  for (struct blk *b = free_list; b && n < cap; b = b->next_free)
    if (b->size - HDR >= min) { out[2 * n] = (unsigned)(size_t)b + HDR; out[2 * n + 1] = b->size - HDR; n++; }
  return n;
}
