// SPDX-License-Identifier: GPL-2.0-or-later
/* ibcost: what does this processor charge for an indirect branch, with and without the
 * speculation setting Chromium gives its renderer processes? Native Linux x86-64 code, no
 * WebAssembly and no V8: it shows the processor's part of the Chromium against Node gap.
 * Not part of the system.
 *
 *   cc -O2 -fno-plt -o build-engines/ibcost tools/bench/engines/ibcost.c
 *   build-engines/ibcost                          # as Node runs
 *   build-engines/specwrap ib build-engines/ibcost   # as a Chromium renderer runs
 *
 * Each row is ns per iteration, best of 7 batches of 20 million. */
#define _GNU_SOURCE
#include <stdio.h>
#include <string.h>
#include <time.h>

#define N 20000000u
#define NOINLINE __attribute__((noinline))
typedef unsigned int u32;

static double now_ns(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e9 + t.tv_nsec; }

NOINLINE static u32 f0(u32 a, u32 b) { return a + b; }
NOINLINE static u32 f1(u32 a, u32 b) { return a ^ b; }
NOINLINE static u32 f2(u32 a, u32 b) { return a * 3 + b; }
NOINLINE static u32 f3(u32 a, u32 b) { return a - b; }
static u32 (*volatile fns[4])(u32, u32) = {f0, f1, f2, f3};
static volatile u32 vlen = 64;
static unsigned char buf[2][4096];

NOINLINE static u32 k_direct(void) { u32 s = 0; for (u32 i = 0; i < N; i++) s = f0(s, i); return s; }
NOINLINE static u32 k_icall1(void) { u32 s = 0; for (u32 i = 0; i < N; i++) s = fns[0](s, i); return s; }
NOINLINE static u32 k_icall2(void) { u32 s = 0; for (u32 i = 0; i < N; i++) s = fns[i & 1](s, i); return s; }
NOINLINE static u32 k_icall4(void) { u32 s = 0; for (u32 i = 0; i < N; i++) s = fns[i & 3](s, i); return s; }
/* an indirect jump (computed goto), the machine shape of a jump table */
NOINLINE static u32 k_ijmp(u32 mask) {
  static const unsigned char code[16] = {0, 3, 1, 4, 2, 5, 7, 6, 1, 0, 2, 3, 6, 4, 5, 7};
  static void *const lab[8] = {&&l0, &&l1, &&l2, &&l3, &&l4, &&l5, &&l6, &&l7};
  u32 a = 1, b = 2, i = 0;
next:
  if (i >= N) return a + b;
  goto *lab[code[i++ & mask]];
l0: a += b; goto next;
l1: b ^= a; goto next;
l2: a = a * 5 + 1; goto next;
l3: b += 77; goto next;
l4: a ^= a >> 3; goto next;
l5: b -= a; goto next;
l6: a += 3; goto next;
l7: b = b << 1 | b >> 31; goto next;
}
NOINLINE static u32 k_ijmp1(void) { return k_ijmp(0); }
NOINLINE static u32 k_ijmp2(void) { return k_ijmp(1); }
NOINLINE static u32 k_ijmp8(void) { return k_ijmp(15); }
/* a call into the C library through the dynamic linker's table: how V8's own code reaches memmove */
NOINLINE static u32 k_memcpy(void) { for (u32 i = 0; i < N; i++) { memcpy(buf[1], buf[0], vlen); buf[0][i & 63] = (unsigned char)i; } return buf[1][3]; }
/* deep recursion: more return addresses than the processor's return stack holds */
NOINLINE static u32 fib(u32 n) { return n < 2 ? n : fib(n - 1) + fib(n - 2); }
NOINLINE static u32 k_fib(void) { return fib(32); }   /* 7,049,155 calls */

static void row(const char *name, u32 (*fn)(void), double per) {
  double best = 1e30;
  volatile u32 sink = 0;
  for (int r = 0; r < 7; r++) { double t = now_ns(); sink += fn(); t = now_ns() - t; if (t < best) best = t; }
  printf("  %-52s %7.2f\n", name, best / per);
}
int main(void) {
  FILE *f = fopen("/proc/self/status", "r");
  char line[256];
  while (f && fgets(line, sizeof line, f)) if (strstr(line, "SpeculationIndirectBranch")) printf("%s", line);
  if (f) fclose(f);
  printf("ns per iteration, best of 7 batches:\n");
  row("direct call", k_direct, N);
  row("indirect call, always the same target", k_icall1, N);
  row("indirect call, 2 targets in turn", k_icall2, N);
  row("indirect call, 4 targets in turn", k_icall4, N);
  row("indirect jump, always the same target", k_ijmp1, N);
  row("indirect jump, 2 targets in turn", k_ijmp2, N);
  row("indirect jump, 8 targets in a pattern of 16", k_ijmp8, N);
  row("memcpy 64 B in the C library (call through the GOT)", k_memcpy, N);
  row("recursive fib(32), per call", k_fib, 7049155.0);
  return 0;
}
