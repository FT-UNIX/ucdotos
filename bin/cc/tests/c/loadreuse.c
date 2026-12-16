// SPDX-License-Identifier: GPL-2.0-or-later
/* Reading the same memory twice: a compiler may keep the first value only when nothing
 * can have changed it. Every function here reads through a pointer, changes the memory
 * or the pointer in some way a careless compiler would miss, and reads again. */
#include <stdio.h>
#include <string.h>
#define NI __attribute__((noinline))

struct node { int v; struct node *next; unsigned char tag; short s; };
static int g;
NI static void poke(int *p) { *p += 100; }
NI static void bump_g(void) { g++; }

NI static int twice(const int *p) { return *p + *p; }
NI static int alias_store(int *p, int *q) { int a = *p; *q = a + 1; return a + *p; }
NI static int alias_byte(int *p) { int a = *p; ((char *)p)[1] = 7; return a ^ *p; }
NI static int alias_call(int *p) { int a = *p; poke(p); return a + *p; }
NI static int alias_global(void) { int *p = &g; int a = *p; bump_g(); return a * 1000 + *p; }
NI static int alias_memcpy(int *p, int *q) { int a = *p; memcpy(p, q, sizeof *p); return a + *p * 3; }
NI static int alias_struct(struct node *n, struct node *m) { int a = n->v; *n = *m; return a + n->v * 2; }
NI static int ptr_moves(const int *p) { int a = *p; p++; return a * 10 + *p; }
NI static int ptr_inc(const char *s) { int a = *s; int b = *s++; int c = *s; return a + b * 2 + c * 4; }
NI static int ptr_reassign(struct node *n) { int a = n->v; n = n->next; return a * 10 + n->v; }
NI static int in_if(int *p, int c) { int a = *p; if (c) *p = 5; return a + *p; }
NI static int in_else(int *p, int c) { int a; if (c) a = *p; else { *p = 9; a = 1; } return a + *p; }
NI static int after_if(int *p, int c) { int a = 0; if (c) a = *p; *p += 1; return a + *p; }
NI static int in_loop(int *p, int n) { int s = 0; for (int i = 0; i < n; i++) { s += *p; *p = *p * 3 + 1; } return s + *p; }
NI static int loop_read(const int *p, int *q, int n) { int s = *p; while (n-- > 0) { s += *p; *q += 1; } return s + *p; }
NI static int do_loop(int *p) { int s = 0; do { s += *p; (*p)--; } while (*p > 0); return s; }
NI static int brk(int *p, int n) { int s = 0; for (int i = 0; i < n; i++) { if (*p > 50) break; s += *p; if (i & 1) continue; *p += 20; } return s + *p; }
NI static int sw(int *p, int k) { int a = *p; switch (k) { case 0: *p = 1; /* fall through */ case 1: a += *p; break; case 2: a -= *p; *p = 3; break; default: a = *p * 2; } return a + *p; }
NI static int cond(int *p, int c) { int a = *p; int b = c ? (*p = 4) : *p; return a + b + *p; }
NI static int land(int *p) { return *p > 0 && (*p = *p - 1) > 0 && *p > 0; }
NI static int member(struct node *n) { int a = n->tag; n->tag++; int b = n->tag; n->s = (short)(n->s - 1); return a * 100 + b + n->s + n->s; }
NI static int signs(const void *p) { return *(const signed char *)p + *(const unsigned char *)p * 3 + *(const short *)p * 5 + *(const unsigned short *)p; }
NI static int vol(volatile int *p) { return *p + *p; }
NI static int incr(int *p) { int a = *p; (*p)++; ++*p; *p += 2; return a * 10 + *p; }
NI static int arr2(int (*m)[3], int i) { int a = m[1][2]; m[i][2] = 8; return a + m[1][2]; }
NI static int compare(const char *a, const char *b) { while (*a && *a == *b) { a++; b++; } return (unsigned char)*a - (unsigned char)*b; }
NI static int scan(const char *p) { int n = 0; while (*p == ' ' || *p == '\t') p++; while (*p >= '0' && *p <= '9') { n = n * 10 + (*p - '0'); p++; } return n * 2 + (*p == 'x') + (*p == 'x' || *p == 'y'); }
NI static int vla(int n) { int a[n]; for (int i = 0; i < n; i++) a[i] = i; int *p = a; int x = *p + p[1]; p[1] = 40; return x + p[1] + *p; }
NI static int by_value(struct node n, struct node *m) { int a = n.v; m->v = 77; n.v += 1; return a + n.v; }
NI static int jumps(int *p) { int a = *p; if (a > 3) goto out; *p = 9; a += *p; out: return a + *p; }

int main(void) {
  int x = 5, y = 7, m[2][3] = {{1, 2, 3}, {4, 5, 6}};
  struct node b = {20, 0, 3, -4}, a = {10, &b, 250, 9};
  printf("%d %d %d %d\n", twice(&x), alias_store(&x, &x), alias_store(&x, &y), alias_byte(&y));
  printf("%d %d %d %d\n", alias_call(&x), alias_global(), alias_memcpy(&x, &y), alias_struct(&a, &b));
  a.next = &b; a.v = 10;
  printf("%d %d %d\n", ptr_moves(m[0]), ptr_inc("abc"), ptr_reassign(&a));
  x = 2;
  printf("%d %d %d %d %d\n", in_if(&x, 1), in_if(&x, 0), in_else(&x, 1), in_else(&x, 0), after_if(&x, 1));
  x = 1; y = 0;
  printf("%d %d %d\n", in_loop(&x, 5), loop_read(&y, &y, 4), loop_read(&x, &y, 4));
  x = 4;
  printf("%d ", do_loop(&x));
  x = 3;
  printf("%d\n", brk(&x, 9));
  for (int k = 0; k < 4; k++) { x = 10 + k; printf("%d ", sw(&x, k)); }
  x = 6;
  printf("\n%d %d ", cond(&x, 1), cond(&x, 0));
  x = 3;
  printf("%d %d %d %d\n", land(&x), land(&x), land(&x), x);
  printf("%d %d %d\n", member(&a), a.tag, a.s);
  x = (int)0x8182f384;
  printf("%d %d %d\n", signs(&x), vol(&y), incr(&y));
  printf("%d %d %d %d\n", arr2(m, 1), arr2(m, 0), compare("abc", "abd"), compare("same", "same"));
  printf("%d %d %d %d\n", scan("  42x"), scan("7y"), scan("\t 19"), vla(4));
  printf("%d %d %d %d\n", by_value(a, &a), a.v, jumps(&x), jumps(&y));
  return 0;
}
