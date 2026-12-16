// SPDX-License-Identifier: GPL-2.0-or-later
/* sfibench: the worst case for a check in front of every memory access. Tight loops that do
 * almost nothing but load and store, on data that fits the processor's cache. Prototype only
 * (boot/sfi.mjs), not for main. Same method as ubench: each kernel is a noinline function
 * called several times; the first run is the cold one, the best run the optimised one.
 * Usage: sfibench [--runs N]      prints one JSON object */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifndef CLOCK_PROCESS_CPUTIME_ID
#define CLOCK_PROCESS_CPUTIME_ID 2
#endif
static double now_ms(void) {
  struct timespec ts;
  clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &ts);
  return (double)ts.tv_sec * 1e3 + (double)ts.tv_nsec / 1e6;
}
#define K __attribute__((noinline))
#define N 65536
#define PASSES 256
static unsigned a[N], b[N];
static unsigned char ca[N * 4], cb[N * 4];
static volatile unsigned vn = N, vpasses = PASSES;
struct node { struct node *next; unsigned v; };
#define NODES 4096
static struct node nodes[NODES];

K static unsigned k_load(void) { /* sum 256 KiB of words, 256 times */
  unsigned n = vn, s = 0;
  for (unsigned p = vpasses; p; p--) for (unsigned i = 0; i < n; i++) s += a[i];
  return s;
}
K static unsigned k_store(void) { /* write 256 KiB of words, 256 times */
  unsigned n = vn, x = 1;
  for (unsigned p = vpasses; p; p--) for (unsigned i = 0; i < n; i++) { b[i] = x; x += 3; }
  return b[n / 2];
}
K static unsigned k_loadstore(void) { /* b[i] += a[i] */
  unsigned n = vn;
  for (unsigned p = vpasses; p; p--) for (unsigned i = 0; i < n; i++) b[i] += a[i];
  return b[n / 2];
}
K static unsigned k_bytes(void) { /* one byte load, one byte store per turn */
  unsigned n = vn * 4;
  for (unsigned p = vpasses / 4; p; p--) for (unsigned i = 0; i < n; i++) cb[i] = ca[i] ^ 0x5a;
  return cb[n / 2];
}
K static unsigned k_chase(void) { /* follow a ring of 4,096 nodes: each load waits for the one before */
  struct node *p = nodes;
  unsigned s = 0;
  for (unsigned i = vn * vpasses; i; i--) { s += p->v; p = p->next; }
  return s;
}
K static unsigned k_stack(unsigned n) { /* calls with a frame in memory */
  volatile unsigned f[4];
  f[0] = n;
  if (n < 2) return n;
  f[1] = k_stack(n - 1);
  f[2] = k_stack(n - 2);
  return f[1] + f[2];
}
K static unsigned k_calls(void) { return k_stack(32); }

static volatile unsigned sink;
int main(int argc, char **argv) {
  int runs = 9;
  for (int i = 1; i < argc; i++) if (!strcmp(argv[i], "--runs") && i + 1 < argc) runs = atoi(argv[++i]);
  unsigned x = 7;
  for (int i = 0; i < N; i++) { x = x * 1103515245u + 12345u; a[i] = x; }
  for (int i = 0; i < N * 4; i++) ca[i] = (unsigned char)i;
  for (int i = 0; i < NODES; i++) { nodes[i].next = &nodes[(i * 61 + 17) % NODES]; nodes[i].v = i; } /* 61 is odd: one ring */
  struct { const char *name; unsigned (*fn)(void); } ks[] = {
    {"load", k_load}, {"store", k_store}, {"loadstore", k_loadstore}, {"bytes", k_bytes}, {"chase", k_chase}, {"calls", k_calls}};
  printf("{");
  for (unsigned k = 0; k < sizeof ks / sizeof ks[0]; k++) {
    double best = 1e30, first = 0;
    for (int r = 0; r < runs; r++) {
      double t0 = now_ms();
      sink = ks[k].fn();
      double t = now_ms() - t0;
      if (r == 0) first = t;
      if (t < best) best = t;
    }
    printf("%s\"%s\":{\"best\":%.3f,\"first\":%.3f}", k ? "," : "", ks[k].name, best, first);
    fflush(stdout);
  }
  printf("}\n");
  return 0;
}
