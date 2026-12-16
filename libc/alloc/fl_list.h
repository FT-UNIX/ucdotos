// SPDX-License-Identifier: GPL-2.0-or-later
/* Index of free blocks, simplest form: one doubly linked list, newest first, first fit.
 * free() no longer walks anything. malloc() still walks until a block is large enough. */
#include "bt_core.h"
static struct fb *fl_head;
static void fl_insert(struct fb *b, u32 size) {
  (void)size;
  b->prev = 0; b->next = fl_head;
  if (fl_head) fl_head->prev = b;
  fl_head = b;
}
static void fl_remove(struct fb *b, u32 size) {
  (void)size;
  if (b->prev) b->prev->next = b->next; else fl_head = b->next;
  if (b->next) b->next->prev = b->prev;
}
static struct fb *fl_find(u32 need) {
  for (struct fb *b = fl_head; b; b = b->next) if (SIZE(b) >= need) return b;
  return 0;
}
static int fl_check(u32 *count) {
  struct fb *prev = 0;
  for (struct fb *b = fl_head; b; prev = b, b = b->next) {
    if ((b->head & USED) || b->prev != prev) return 8;
    ++*count;
  }
  return 0;
}
