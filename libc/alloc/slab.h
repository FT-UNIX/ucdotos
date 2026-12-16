// SPDX-License-Identifier: GPL-2.0-or-later
/* Size classes for small blocks, on top of the boundary-tag heap (bt_core.h).
 *
 * A request of up to SMALL_MAX bytes is rounded up to a multiple of ALIGN and served from
 * a "slab": 4 KiB cut into slots of that one size. A slot has no header. Slabs live in
 * "areas": blocks of 64 KiB taken from the heap, at addresses that are multiples of
 * 64 KiB, so free() finds the slab of a pointer by clearing its low 12 bits, and knows
 * that a pointer is a slot at all from one bit per 64 KiB page (areamap). A slab whose
 * slots are all free goes back to its area and can serve another size; an area whose
 * slabs are all free goes back to the heap, except that one area with room is kept.
 * Larger requests go to the heap unchanged. */
#define AREA 65536u
#define SLAB 4096u
#ifndef SMALL_MAX
#define SMALL_MAX 256u
#endif
#define NCLASS (SMALL_MAX / ALIGN + 1)
struct slab { struct slab *next, *prev; void *free; unsigned short size, used, fresh, cap; u32 pad[3]; };  /* 32 bytes */
struct area { struct area *next, *prev; struct slab *free; unsigned short fresh, used; };
static struct slab *partial[NCLASS];  /* per class: slabs with a free slot */
static struct area *areas;            /* areas with an unused slab */
static u32 areamap[2048];             /* one bit per 64 KiB page of the address space */
#define MAPBIT(p) (1u << (((u32)(size_t)(p) >> 16) & 31))
#define IS_SLAB(p) (areamap[(u32)(size_t)(p) >> 21] & MAPBIT(p))
#define SLAB_OF(p) ((struct slab *)((size_t)(p) & ~(size_t)(SLAB - 1)))
/* the area's own record sits after the header of its first slab */
#define AREA_OF(s) ((struct area *)(((size_t)(s) & ~(size_t)(AREA - 1)) + sizeof(struct slab)))
#define SLOTS(s) ((unsigned char *)(s) + (((size_t)(s) & (AREA - 1)) ? sizeof(struct slab) : sizeof(struct slab) + sizeof(struct area)))

static struct slab *slab_new(u32 cls) {
  struct area *a = areas;
  if (!a) {
    unsigned char *m = bt_aligned(AREA, AREA);
    if (!m) return 0;
    areamap[(u32)(size_t)m >> 21] |= MAPBIT(m);
    a = AREA_OF(m);
    a->next = a->prev = 0; a->free = 0; a->fresh = 0; a->used = 0;
    areas = a;
  }
  struct slab *s = a->free;
  if (s) a->free = s->next;
  else s = (struct slab *)((unsigned char *)a - sizeof(struct slab) + SLAB * a->fresh++);
  if (++a->used == AREA / SLAB) { areas = a->next; if (areas) areas->prev = 0; }
  s->size = cls * ALIGN; s->used = 0; s->fresh = 0; s->free = 0;
  /* the last word of an area is the header of the block after it */
  s->cap = (u32)((unsigned char *)s + SLAB - 4 - SLOTS(s)) / s->size;
  s->next = s->prev = 0;
  partial[cls] = s;
  return s;
}
static void slab_release(struct slab *s, u32 cls) {
  if (s->prev) s->prev->next = s->next; else partial[cls] = s->next;
  if (s->next) s->next->prev = s->prev;
  struct area *a = AREA_OF(s);
  s->size = 0;
  s->next = a->free; a->free = s;
  if (a->used-- == AREA / SLAB) {          /* it was full: it has room again */
    a->prev = 0; a->next = areas;
    if (areas) areas->prev = a;
    areas = a;
  } else if (!a->used && (a->next || a->prev)) {   /* empty, and not the only area with room */
    if (a->prev) a->prev->next = a->next; else areas = a->next;
    if (a->next) a->next->prev = a->prev;
    unsigned char *m = (unsigned char *)a - sizeof(struct slab);
    areamap[(u32)(size_t)m >> 21] &= ~MAPBIT(m);
    bt_free(m);
  }
}
void *malloc(size_t n) {
  if (n > SMALL_MAX) return bt_malloc(n);
  u32 cls = n ? ((u32)n + ALIGN - 1) / ALIGN : 1;
  struct slab *s = partial[cls];
  if (!s && !(s = slab_new(cls))) return 0;
  void *p = s->free;
  if (p) s->free = *(void **)p;
  else p = SLOTS(s) + s->size * s->fresh++;
  if (++s->used == s->cap) { partial[cls] = s->next; if (s->next) s->next->prev = 0; }
  return p;
}
void free(void *p) {
  if (!p) return;
  if (!IS_SLAB(p)) { bt_free(p); return; }
  struct slab *s = SLAB_OF(p);
  u32 cls = s->size / ALIGN;
  *(void **)p = s->free; s->free = p;
  if (s->used-- == s->cap) {               /* it was full: it has a free slot again */
    s->prev = 0; s->next = partial[cls];
    if (s->next) s->next->prev = s;
    partial[cls] = s;
  } else if (!s->used) slab_release(s, cls);
}
void *calloc(size_t a, size_t b) {
  unsigned long long n = (unsigned long long)a * b;
  if (n > MAXREQ) return 0;
  void *p = malloc((size_t)n);
  if (p) memset(p, 0, (size_t)n);
  return p;
}
void *realloc(void *p, size_t n) {
  if (!p) return malloc(n);
  if (!n) { free(p); return 0; }
  if (!IS_SLAB(p)) return bt_realloc(p, n);
  u32 have = SLAB_OF(p)->size;
  if (n <= have) return p;
  void *q = malloc(n < have * 2 ? have * 2 : n);
  if (!q) return 0;
  memcpy(q, p, have);
  free(p);
  return q;
}

/* ---- enumeration (see bt_core.h): the slots in use inside each area ---- */
struct walk { void (*fn)(void *, unsigned, void *); void *arg; };
static void walk_one(void *p, unsigned usable, void *arg) {
  struct walk *w = arg;
  if (!IS_SLAB(p)) { w->fn(p, usable, w->arg); return; }
  struct area *a = AREA_OF(p);
  for (u32 i = 0; i < a->fresh; i++) {
    struct slab *s = (struct slab *)((unsigned char *)p + i * SLAB);
    if (!s->size) continue;
    u32 isfree[SLAB / ALIGN / 32 + 1] = {0};
    for (void *f = s->free; f; f = *(void **)f) {
      u32 k = (u32)((unsigned char *)f - SLOTS(s)) / s->size;
      isfree[k >> 5] |= 1u << (k & 31);
    }
    for (u32 k = 0; k < s->fresh; k++)
      if (!(isfree[k >> 5] >> (k & 31) & 1)) w->fn(SLOTS(s) + k * s->size, s->size, w->arg);
  }
}
void __malloc_walk(void (*fn)(void *, unsigned, void *), void *arg) {
  struct walk w = {fn, arg};
  bt_walk(walk_one, &w);
}
int __malloc_check(void) { return bt_check(); }
