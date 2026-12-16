// SPDX-License-Identifier: GPL-2.0-or-later
/* ccbench: the same kernels (kernels.c) built by several code generators, in one program.
 *
 * Every variant of a kernel is called in turn inside each run, so all of them see the
 * same machine load: this is an A/B with the alternation inside one process. The order
 * of the variants rotates from run to run. Reported per kernel and variant: the best
 * run, the median, and the first run (cold: the engine's baseline code).
 * Every variant must return the same checksum, or the program says so and exits 1.
 *
 * This file is always built by clang -O2, whatever built the kernels.
 * Build: -DVARIANTS="Y(o2) Y(o0) Y(cc)" (the first one is the reference for ratios).
 * Usage: ccbench [--json] [--runs N] [--only NAME,NAME] */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "kernels.h"
#ifndef CLOCK_PROCESS_CPUTIME_ID
#define CLOCK_PROCESS_CPUTIME_ID 2
#endif
#ifndef VARIANTS
#error "define VARIANTS, for example -DVARIANTS=\"Y(o2) Y(cc)\""
#endif

#define DECL(k, what, v) unsigned v##_##k(void);
#define Y(v) KERNELS(DECL, v)
VARIANTS
#undef Y

typedef unsigned (*kfn)(void);
#define NAME(k, what, a) #k,
#define WHAT(k, what, a) what,
#define REF(k, what, v) v##_##k,
static const char *const knames[] = {KERNELS(NAME, 0)};
static const char *const kwhat[] = {KERNELS(WHAT, 0)};
#define NK (int)(sizeof knames / sizeof knames[0])
#define Y(v) #v,
static const char *const vnames[] = {VARIANTS};
#undef Y
#define NV (int)(sizeof vnames / sizeof vnames[0])
#define Y(v) {KERNELS(REF, v)},
static const kfn fns[][sizeof knames / sizeof knames[0]] = {VARIANTS};
#undef Y

#define MAXRUNS 64
static double now_ms(void) {
  struct timespec ts;
  clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &ts);
  return (double)ts.tv_sec * 1e3 + (double)ts.tv_nsec / 1e6;
}
static int cmpd(const void *a, const void *b) { double x = *(const double *)a, y = *(const double *)b; return x < y ? -1 : x > y; }

int main(int argc, char **argv) {
  int json = 0, runs = 9, bad = 0;
  const char *only = NULL;
  for (int i = 1; i < argc; i++) {
    if (!strcmp(argv[i], "--json")) json = 1;
    else if (!strcmp(argv[i], "--runs") && i + 1 < argc) runs = atoi(argv[++i]);
    else if (!strcmp(argv[i], "--only") && i + 1 < argc) only = argv[++i];
    else { fprintf(stderr, "usage: ccbench [--json] [--runs N] [--only NAME,NAME]\n"); return 2; }
  }
  if (runs < 2) runs = 2;
  if (runs > MAXRUNS) runs = MAXRUNS;
  static double t[32][MAXRUNS], best[32][32], med[32][32], first[32][32];
  static unsigned sum[32];
  if (json) printf("{\n  \"system\": \"ccbench\",\n  \"method\": \"variants alternate inside each run; best and median of %d runs on the process CPU clock; first_batch = cold first run\",\n  \"results\": [\n", runs);
  else {
    printf("ccbench: ms per run, %d runs, variants alternating inside each run. Ratios are to %s.\n", runs, vnames[0]);
    printf("%-9s", "kernel");
    for (int v = 0; v < NV; v++) printf(" | %6.6s best    med  first", vnames[v]);
    printf(" |");
    for (int v = 1; v < NV; v++) printf(" %6.6s", vnames[v]);
    printf("\n");
  }
  int printed = 0;
  for (int k = 0; k < NK; k++) {
    if (only) {
      const char *f = strstr(only, knames[k]);
      size_t l = strlen(knames[k]);
      if (!f || (f != only && f[-1] != ',') || (f[l] && f[l] != ',')) continue;
    }
    for (int r = 0; r < runs; r++)
      for (int j = 0; j < NV; j++) {
        int v = (j + r) % NV;
        double t0 = now_ms();
        unsigned res = fns[v][k]();
        t[v][r] = now_ms() - t0;
        if (j == 0) sum[k] = res;
        else if (res != sum[k]) {
          fprintf(stderr, "ccbench: %s: %s returned %u, another variant %u\n", knames[k], vnames[v], res, sum[k]);
          bad = 1;
        }
      }
    for (int v = 0; v < NV; v++) {
      first[k][v] = t[v][0];
      qsort(t[v], runs, sizeof t[v][0], cmpd);
      best[k][v] = t[v][0];
      med[k][v] = t[v][runs / 2];
    }
    if (json) {
      for (int v = 0; v < NV; v++)
        printf("%s    {\"name\": \"%s.%s\", \"unit\": \"ms\", \"value\": %.3f, \"median\": %.3f, \"first_batch\": %.3f, \"sum\": %u}",
               printed++ ? ",\n" : "", knames[k], vnames[v], best[k][v], med[k][v], first[k][v], sum[k]);
    } else {
      printf("%-9s", knames[k]);
      for (int v = 0; v < NV; v++) printf(" | %11.2f %6.2f %6.2f", best[k][v], med[k][v], first[k][v]);
      printf(" |");
      for (int v = 1; v < NV; v++) printf(" %6.2f", best[k][v] / best[k][0]);
      printf("  %s\n", kwhat[k]);
    }
  }
  if (json) printf("\n  ]\n}\n");
  if (bad) { fprintf(stderr, "ccbench: CHECKSUMS DIFFER\n"); return 1; }
  return 0;
}
