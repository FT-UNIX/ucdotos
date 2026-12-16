// SPDX-License-Identifier: GPL-2.0-or-later
/* Conditionals, && and || in every shape a compiler may want to turn into a select or
 * into plain branches: the result must not depend on how it is done. Covers arms that
 * must not be evaluated when not chosen (they would trap or have effects), conditions
 * with side effects that the arms read, every wasm value type, and NaN. */
#include <stdio.h>
#define NI __attribute__((noinline))

static int g = 5, calls;
static int toint(double d) { return d > -1e6 && d < 1e6 ? (int)(d * 4) : 77; }
static struct { int a, b; short s; unsigned char c; } rec = {11, -7, -300, 200};
static int arr[4] = {10, 20, 30, 40};
NI static int bump(int v) { calls++; g += v; return g & 1; }

/* ?: on each type */
NI static int min_i(int a, int b) { return a < b ? a : b; }
NI static unsigned max_u(unsigned a, unsigned b) { return a > b ? a : b; }
NI static long long sel_ll(int c, long long a, long long b) { return c ? a : b; }
NI static float sel_f(float a, float b) { return a < b ? a : b; }
NI static double sel_d(double a, double b) { return a > b ? a + 1.5 : b * 2; }
NI static const char *sel_s(int c) { return c ? "yes" : "no"; }
NI static int clamp(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }
NI static int sel_cast(signed char a, unsigned short b, int c) { return c ? a : b; }
NI static int sel_glob(int c) { return c ? g : rec.b; }
NI static int sel_field(int c) { return c > 0 ? rec.s + 1 : rec.c - 1; }
NI static int sel_addr(int c) { int *p = c ? &rec.a : &g; return *p; }
NI static int sel_not(int a, int b) { return !a ? b : !b; }
NI static _Bool sel_bool(int a, long long b) { return a ? b : a ^ 1; }
/* arms that must stay unevaluated */
NI static int safe_div(int a, int b) { return b ? a / b : -1; }
NI static int safe_mod(int a, int b) { return b != 0 ? a % b : a; }
NI static int safe_idx(unsigned i) { return i < 4 ? arr[i] : -1; }
NI static int safe_ptr(const int *p) { return p ? *p : -2; }
NI static int arm_call(int c) { return c ? bump(1) : bump(2); }
NI static int arm_inc(int c, int x) { int y = c ? x++ : x--; return x * 10 + y; }
/* the condition changes what the arms read */
NI static int cond_inc(int x, int y) { return x++ > 3 ? x : y + x; }
NI static int cond_call(int v) { return bump(v) ? g : -g; }
NI static int cond_assign(int a) { int t = 0; return (t = a * 2) > 4 ? t : t - 100; }
/* if (c) v = e; */
NI static int if_max(int a, int b) { int m = a; if (b > m) m = b; return m; }
NI static int if_else(int a, int b) { int r; if (a < b) r = a - b; else r = b - a; return r; }
NI static int if_self(int v) { if (v > 255) v = 255; if (v < 0) v = 0; return v; }
NI static int if_reads(int v, int k) { if (v > k) v = v - k; if (v == 0) v = k + v; return v; }
NI static long long if_ll(long long v, long long lim) { if (v > lim) v = lim; return v; }
NI static double if_d(double v) { if (v != v) v = 0; if (v < -1) v = -1; return v; }
NI static int if_div(int a, int b) { int r = 0; if (b) r = a / b; return r; }
NI static int if_idx(unsigned i) { int r = -1; if (i < 4) r = arr[i]; return r; }
NI static int if_effect(int c) { int r = 1; if (c) r = bump(3); return r + g; }
NI static int if_condeffect(int x) { int r = 7; if (x++ > 2) r = x; return r + x; }
NI static int if_mem(int c) { int v = 3, *p = &v; if (c) v = 9; return *p; }
/* && and || as values */
NI static int and_v(int a, int b) { return a && b; }
NI static int or_v(int a, int b) { return a || b; }
NI static int and_cmp(int a, int b) { return a > 1 && b < 5; }
NI static int or_ll(long long a, long long b) { return a || b; }
NI static int and_d(double a, double b) { return a && b; }
NI static int and_nan(double a, double b) { return a < b && b == b; }
NI static int or_mix(int a, long long b, float c) { return (a || b) && (c || a); }
NI static int and_effect(int a) { return a && bump(1); }
NI static int or_effect(int a) { return a || bump(2); }
NI static int and_div(int a, int b) { return b != 0 && a / b > 2; }
NI static int and_idx(unsigned i) { return i < 4 && arr[i] > 15; }
NI static int or_idx(unsigned i) { return i >= 4 || arr[i] == 30; }
NI static int and_ptr(const char *p) { return p && *p == 'x'; }
NI static int and_three(int a, int b, int c) { return a && b && c; }
NI static int or_three(int a, int b, int c) { return a || b || c; }
NI static int and_glob(int a) { return a && g > 3 && rec.a == 11; }
NI static int sum_bool(int a, int b) { return (a && b) + (a || b) * 2 + !(a && b) * 4; }
/* && and || as conditions of if and of loops */
NI static int if_and(int a, int b) { if (a > 0 && b > 0) return 1; return 2; }
NI static int if_or(int a, int b) { if (a > 0 || b > 0) return 1; else return 2; }
NI static int if_nest(int a, int b, int c) { if ((a && b) || (!c && a) || !(b || c)) return a ^ 1; else return b ^ 2; }
NI static int if_not(int a, int b) { if (!(a && b)) return 3; if (!(a || !b)) return 4; return 5; }
NI static int if_and_effect(int a) { int r = 0; if (a && bump(1)) r = 1; if (!a || bump(2)) r += 2; return r; }
NI static int if_and_div(int a, int b) { if (b && a / b > 1) return 1; return 0; }
NI static int if_and_idx(unsigned i) { if (i < 4 && arr[i] != 20) return 1; return 0; }
NI static int if_const(int a) { int r = 0; if (a && 1) r |= 1; if (a || 0) r |= 2; if (0 && a) r |= 4; if (1 || a) r |= 8; return r; }
NI static int loop_and(const char *s) { int n = 0; while (*s && *s != ';') { n++; s++; } return n; }
NI static int loop_or(int a, int b) { int n = 0; while (a > 0 || b > 0) { a--; b -= 2; n++; } return n; }
NI static int loop_for(int n) { int s = 0; for (int i = 0; i < n && s < 50; i++) s += i; return s; }
NI static int loop_do(int n) { int s = 0; do { s += n; n--; } while (n > 0 && s < 20); return s; }
NI static int loop_brk(int n) { int s = 0; for (int i = 0; ; i++) { if (i >= n || s > 30) break; if (i & 1 && i != 3) continue; s += i; } return s; }
NI static int cond_and(int a, int b) { return a && b ? a + b : a - b; }
NI static int stmt_and(int a) { int before = calls; a && bump(1); a || bump(1); return calls - before; }
NI static int sw_and(int a, int b) { switch (a && b) { case 0: return 10; case 1: return 11; } return 12; }

int main(void) {
  static const int vals[] = {-3, 0, 1, 2, 4, 7, 300, -2147483647 - 1, 2147483647};
  static const double dv[] = {0.0, -0.0, 1.5, -2.5, 1e300, 0.0 / 0.0};
  enum { NV = sizeof vals / sizeof *vals, ND = sizeof dv / sizeof *dv };
  unsigned h = 0;
#define H(x) (h = h * 31 + (unsigned)(x))
  for (int i = 0; i < NV; i++)
    for (int j = 0; j < NV; j++) {
      int a = vals[i], b = vals[j];
      H(min_i(a, b)); H(max_u((unsigned)a, (unsigned)b)); H(sel_ll(a, b, a * 1048576LL)); H(clamp(a, -1, b));
      H(sel_cast((signed char)a, (unsigned short)b, a & 1)); H(sel_not(a, b)); H(sel_bool(a, b * 4294967296LL));
      if (!(a == -2147483647 - 1 && b == -1)) { H(safe_div(a, b)); H(safe_mod(a, b)); H(and_div(a, b)); H(if_div(a, b)); H(if_and_div(a, b)); }
      H(arm_inc(a, b & 0xffff)); H(cond_inc(a & 0xffff, b & 0xffff)); H(if_max(a, b)); H(if_else(a & 0xffff, b & 0xffff)); H(if_reads(a & 0xffff, b & 0xff));
      H(if_ll(a, b)); H(and_v(a, b)); H(or_v(a, b)); H(and_cmp(a, b)); H(or_ll(a, b * 4294967296LL)); H(or_mix(a, b, (float)(a & 1)));
      H(and_three(a, b, a ^ b)); H(or_three(a, b, a ^ b)); H(sum_bool(a, b)); H(if_and(a, b)); H(if_or(a, b)); H(if_nest(a, b, a & 4));
      H(if_not(a, b)); H(loop_or(a & 15, b & 15)); H(cond_and(a & 0xfff, b & 0xfff)); H(sw_and(a, b));
    }
  printf("pairs %u\n", h);
  for (int i = 0; i < NV; i++) {
    int a = vals[i];
    H(sel_s(a)[0]); H(sel_glob(a)); H(sel_field(a)); H(sel_addr(a)); H(safe_idx((unsigned)a)); H(arm_call(a)); H(cond_call(a & 3));
    H(cond_assign(a & 0xff)); H(if_self(a)); H(if_idx((unsigned)a)); H(if_effect(a)); H(if_condeffect(a & 0xff)); H(if_mem(a));
    H(and_effect(a)); H(or_effect(a)); H(and_idx((unsigned)a)); H(or_idx((unsigned)a)); H(and_glob(a)); H(if_and_effect(a));
    H(if_and_idx((unsigned)a)); H(if_const(a)); H(loop_for(a & 31)); H(loop_do(a & 31)); H(loop_brk(a & 31)); H(stmt_and(a));
  }
  printf("singles %u, g %d, calls %d\n", h, g, calls);
  for (int i = 0; i < ND; i++)
    for (int j = 0; j < ND; j++) {
      double a = dv[i], b = dv[j];
      double d = sel_d(a, b), e = if_d(a);
      float f = sel_f((float)a, (float)b);
      H(toint(d)); H(toint(f)); H(toint(e));
      H(and_d(a, b)); H(and_nan(a, b));
    }
  printf("doubles %u\n", h);
  int x = 3;
  printf("%d %d %d %d %s %s\n", safe_ptr(&x), safe_ptr(0), and_ptr("x"), and_ptr(0), sel_s(1), sel_s(0));
  printf("%d %d %d\n", loop_and("abc;def"), loop_and(""), loop_and("zz"));
  return 0;
}
