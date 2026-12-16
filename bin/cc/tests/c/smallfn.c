// SPDX-License-Identifier: GPL-2.0-or-later
/* Small functions that a compiler may expand where they are called: arguments with
 * side effects must be evaluated once and in order, parameters changed inside the
 * function must not change the caller's variables, recursion and noinline must work. */
#include <stdio.h>

static int g;
static int next(void) { return ++g; }
static int twice(int x) { return x + x; }
static int sq(int x) { return x * x; }
static int imin(int a, int b) { return a < b ? a : b; }
static int clamp(int v, int lo, int hi) { return imin(hi, v < lo ? lo : v); }
static int bump(int x) { return (x += 2, x * 3); }
static int assign(int x) { return (x = x * 3, x + 1); }
static unsigned char narrow(int x) { return (unsigned char)x; }
static long long wide(int a, long long b) { return a * b; }
static double half(double d) { return d / 2; }
static float fadd(float a, char b) { return a + b; }
static const char *pick(int c) { return c ? "one" : "zero"; }
static int deref(const int *p, int i) { return p[i] + *p; }
static int callnext(int x) { return x * 100 + next(); }
static int order(int a, int b, int c) { return a * 100 + b * 10 + c; }
static int fact(int n) { return n < 2 ? 1 : n * fact(n - 1); }
static int even(int n);
static int odd(int n) { return n == 0 ? 0 : even(n - 1); }
static int even(int n) { return n == 0 ? 1 : odd(n - 1); }
static int same_name(int g) { return g + 1; }
__attribute__((noinline)) static int keep(int x) { return x - 1; }
static int through(int (*f)(int), int x) { return f(x) + twice(x); }
static int nested(int x) { return twice(sq(twice(x)) + imin(x, 3)); }
static int unused_arg(int a, int b) { return a; }
static _Bool truth(int x) { return x; }
static int sh(int x, int n) { return x << n | (unsigned)x >> (32 - n); }

int main(void) {
  int a = 5, arr[3] = {7, 8, 9};
  printf("%d %d %d %d\n", twice(a), sq(a + 1), imin(a, 3), clamp(a * 9, -4, 12));
  printf("%d %d %d\n", bump(a), assign(a), a);
  printf("%d %lld %g %g %s %s\n", narrow(300 + a), wide(a, 1LL << 33), half(a), (double)fadd(1.5f, (char)a), pick(a), pick(0));
  printf("%d %d\n", deref(arr, 2), deref(arr + 1, 1));
  g = 0;
  int t1 = twice(next()), t2 = sq(next());
  printf("%d %d %d\n", t1, t2, g);
  t1 = callnext(next());
  printf("%d %d\n", t1, g);
  t1 = order(next(), 2, 3);
  t2 = unused_arg(1, next());
  printf("%d %d %d\n", t1, t2, g);
  t1 = imin(next(), 100);
  printf("%d %d\n", t1, g);
  printf("%d %d %d %d\n", fact(6), odd(7), even(7), same_name(41));
  printf("%d %d %d %d\n", keep(a), through(twice, a), through(keep, a), nested(a));
  printf("%d %d %d %d\n", truth(256), truth(0), sh(a, 3), twice(twice(twice(twice(twice(a))))));
  int s = 0;
  for (int i = 0; i < 10; i++) s += clamp(sq(i) - 20, twice(i) - 10, imin(i, 6) * 5);
  printf("%d\n", s);
  return 0;
}
