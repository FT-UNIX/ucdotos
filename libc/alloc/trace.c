// SPDX-License-Identifier: GPL-2.0-or-later
/* Research build only (make MALLOC=trace): today's allocator, with every call recorded.
 * The records stay in this process's own memory, in 1 MiB chunks taken with memory.grow
 * (the allocator sees that as "someone else grew memory" and starts a new region, which
 * changes addresses but not the order or the sizes of the calls, and those are all that
 * is recorded). tools/bench/alloc/record.mjs reads them from outside through the export
 * __alloc_trace, also after the process has exited. Nothing here is linked by default. */
#include <stddef.h>
#define malloc base_malloc
#define free base_free
#define calloc base_calloc
#define realloc base_realloc
#include "../src/malloc.c"
#undef malloc
#undef free
#undef calloc
#undef realloc

/* One record is four words: operation, pointer argument, size, result. */
enum { T_MALLOC = 1, T_FREE, T_REALLOC, T_CALLOC };
#define CHUNK_PAGES 16
#define CHUNK_RECS (((CHUNK_PAGES << 16) - 16) / 16)
struct chunk { struct chunk *next; unsigned n, pad[2]; unsigned rec[CHUNK_RECS][4]; };
static struct { struct chunk *first, *last; unsigned total, lost; } tr;

__attribute__((export_name("__alloc_trace"))) void *__alloc_trace(void) { return &tr; }

static void rec(unsigned op, void *arg, unsigned size, void *res) {
  struct chunk *c = tr.last;
  if (!c || c->n == CHUNK_RECS) {
    unsigned old = __builtin_wasm_memory_grow(0, CHUNK_PAGES);
    if (old == (unsigned)-1) { tr.lost++; return; }
    c = (struct chunk *)(size_t)(old << 16);
    c->next = 0; c->n = 0;
    if (tr.last) tr.last->next = c; else tr.first = c;
    tr.last = c;
  }
  unsigned *r = c->rec[c->n++];
  r[0] = op; r[1] = (unsigned)(size_t)arg; r[2] = size; r[3] = (unsigned)(size_t)res;
  tr.total++;
}
void *malloc(size_t n) { void *p = base_malloc(n); rec(T_MALLOC, 0, n, p); return p; }
void free(void *p) { if (p) rec(T_FREE, p, 0, 0); base_free(p); }
void *calloc(size_t a, size_t b) { void *p = base_calloc(a, b); rec(T_CALLOC, 0, a * b, p); return p; }
void *realloc(void *p, size_t n) { void *q = base_realloc(p, n); rec(T_REALLOC, p, n, q); return q; }
