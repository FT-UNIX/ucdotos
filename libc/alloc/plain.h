// SPDX-License-Identifier: GPL-2.0-or-later
/* The C interface straight on the boundary-tag heap (bt_core.h), with no layer for small blocks. */
void *malloc(size_t n) { return bt_malloc(n); }
void free(void *p) { if (p) bt_free(p); }
void *calloc(size_t a, size_t b) {
  unsigned long long n = (unsigned long long)a * b;
  if (n > MAXREQ) return 0;
  void *p = bt_malloc((size_t)n);
  if (p) memset(p, 0, (size_t)n);
  return p;
}
void *realloc(void *p, size_t n) {
  if (!p) return bt_malloc(n);
  if (!n) { bt_free(p); return 0; }
  return bt_realloc(p, n);
}
void __malloc_walk(void (*fn)(void *, unsigned, void *), void *arg) { bt_walk(fn, arg); }
int __malloc_check(void) { return bt_check(); }
