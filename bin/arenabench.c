// SPDX-License-Identifier: GPL-2.0-or-later
/* arenabench: timings that belong to the ARENA prototype alone. Prints one JSON object.
 *   arenabench [DIR]    (default /tmp)
 * rm_48M_keep_XM_ms: a 48 MiB file, then an X MiB file, then unlink of the first, timed. With
 *   compaction on, that unlink moves the X MiB into another arena and drops the first one.
 * rm_48M_alone_ms: the same unlink with nothing else in the arena (the arena is dropped).
 * cycle_1M_us: create a 1 MiB file in one write, close, unlink; per cycle. With the mode on
 *   and no empty arena kept, every cycle makes an arena and drops it.
 * Each row: best of 3 (cycle: best of 5 batches of 20), and the first. Wall clock. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <time.h>
static double now_ms(void) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return ts.tv_sec * 1e3 + ts.tv_nsec / 1e6; }
static char *blk;
static char a[256], b[256];
static void fill(const char *path, unsigned mb, char seed) {
  int fd = open(path, O_CREAT | O_WRONLY | O_TRUNC, 0644);
  blk[0] = seed;
  for (unsigned k = 0; k < mb; k++) if (write(fd, blk, 1u << 20) != (1 << 20)) { printf("write failed\n"); exit(1); }
  close(fd);
}
static double __attribute__((noinline)) rm_big(unsigned keep_mb) {
  fill(a, 48, 'a');
  if (keep_mb) fill(b, keep_mb, 'b');
  double t0 = now_ms();
  unlink(a);
  double t = now_ms() - t0;
  if (keep_mb) {
    int fd = open(b, O_RDONLY);
    char c[2] = {0, 0};
    if (pread(fd, c, 1, 0) != 1 || c[0] != 'b' || pread(fd, c + 1, 1, ((keep_mb - 1) << 20) + 77) != 1 || c[1] != blk[77]) { printf("kept file damaged\n"); exit(1); }
    close(fd);
    unlink(b);
  }
  return t;
}
static double __attribute__((noinline)) cycle(int n) {
  double t0 = now_ms();
  for (int k = 0; k < n; k++) {
    int fd = open(a, O_CREAT | O_WRONLY | O_TRUNC, 0644);
    if (write(fd, blk, 1u << 20) != (1 << 20)) { printf("write failed\n"); exit(1); }
    close(fd);
    unlink(a);
  }
  return (now_ms() - t0) * 1e3 / n;
}
/* arenabench loop [CYCLES] [MB] [PIECE]: write a file of MB MiB in PIECE-byte writes, close it,
 * unlink it; CYCLES times (default 100, 20, 4096). Per cycle: the write part and the whole. */
static double wr[1000], all[1000];
static void __attribute__((noinline)) one_cycle(int k, unsigned total, unsigned piece) {
  double t0 = now_ms();
  int fd = open(a, O_CREAT | O_WRONLY | O_TRUNC, 0644);
  for (unsigned off = 0; off < total; off += piece) if (write(fd, blk, piece) != (long)piece) { printf("write failed\n"); exit(1); }
  wr[k] = now_ms() - t0;
  close(fd);
  unlink(a);
  all[k] = now_ms() - t0;
}
static int cmp(const void *x, const void *y) { double d = *(const double *)x - *(const double *)y; return d < 0 ? -1 : d > 0; }
static int loop(int n, unsigned mb, unsigned piece) {
  if (n > 1000) n = 1000;
  double t0 = now_ms();
  for (int k = 0; k < n; k++) one_cycle(k, mb << 20, piece);
  double total = now_ms() - t0, first = all[0];
  qsort(wr, n, sizeof *wr, cmp); qsort(all, n, sizeof *all, cmp);
  printf("{\"loop_total_ms\": [%.2f, %.2f], \"cycle_best_ms\": [%.3f, %.3f], \"cycle_median_ms\": [%.3f, %.3f], \"write_best_ms\": [%.3f, %.3f], \"write_median_ms\": [%.3f, %.3f]}\n",
         total, total, all[0], first, all[n / 2], first, wr[0], wr[0], wr[n / 2], wr[n / 2]);
  return 0;
}
/* arenabench small [MB]: small calls on one file of MB MiB (default 20), ns per call, best of 8
 * batches of 200,000 and the first. read_64B_seq, pread_64B (random offsets), read_4k_seq, and
 * rw_64B: pwrite of 64 bytes then pread of the same range (ns for the pair). */
static unsigned ftotal;
static double __attribute__((noinline)) s_seq(int fd, int n, unsigned sz) { char c[4096]; lseek(fd, 0, SEEK_SET); double t0 = now_ms(); for (int i = 0; i < n; i++) if (read(fd, c, sz) != (long)sz) lseek(fd, 0, SEEK_SET); return (now_ms() - t0) * 1e6 / n; }
static double __attribute__((noinline)) s_pread(int fd, int n) { char c[64]; unsigned x = 12345; double t0 = now_ms(); for (int i = 0; i < n; i++) { x = x * 1664525u + 1013904223u; pread(fd, c, 64, (x >> 8) % (ftotal - 64)); } return (now_ms() - t0) * 1e6 / n; }
static double __attribute__((noinline)) s_rw(int fd, int n) { char c[64] = {1}, d[64]; unsigned x = 54321, bad = 0; double t0 = now_ms(); for (int i = 0; i < n; i++) { x = x * 1664525u + 1013904223u; unsigned off = (x >> 8) % (ftotal - 64); c[0] = (char)i; pwrite(fd, c, 64, off); pread(fd, d, 64, off); bad += d[0] != c[0]; } double t = (now_ms() - t0) * 1e6 / n; if (bad) { printf("read back wrong %u times\n", bad); exit(1); } return t; }
static int small(unsigned mb) {
  ftotal = mb << 20;
  fill(a, mb, 's');
  int fd = open(a, O_RDWR);
  double r[4] = {1e18, 1e18, 1e18, 1e18}, f1[4] = {0, 0, 0, 0};
  for (int k = 0; k < 8; k++) {
    double t[4] = {s_seq(fd, 200000, 64), s_pread(fd, 200000), s_seq(fd, 20000, 4096), s_rw(fd, 200000)};
    for (int j = 0; j < 4; j++) { if (!k) f1[j] = t[j]; if (t[j] < r[j]) r[j] = t[j]; }
  }
  close(fd); unlink(a);
  printf("{\"read_64B_seq_ns\": [%.2f, %.2f], \"pread_64B_ns\": [%.2f, %.2f], \"read_4k_seq_ns\": [%.1f, %.1f], \"rw_64B_pair_ns\": [%.2f, %.2f]}\n", r[0], f1[0], r[1], f1[1], r[2], f1[2], r[3], f1[3]);
  return 0;
}
int main(int argc, char **argv) {
  int lp = argc > 1 && !strcmp(argv[1], "loop");
  if (argc > 1 && !strcmp(argv[1], "small")) { snprintf(a, sizeof a, "/tmp/ab-a"); blk = malloc(1u << 20); for (unsigned k = 0; k < (1u << 20); k++) blk[k] = k * 31 + 7; return small(argc > 2 ? atoi(argv[2]) : 20); }
  const char *dir = lp || argc < 2 ? "/tmp" : argv[1];
  snprintf(a, sizeof a, "%s/ab-a", dir); snprintf(b, sizeof b, "%s/ab-b", dir);
  blk = malloc(1u << 20);
  for (unsigned k = 0; k < (1u << 20); k++) blk[k] = k * 31 + 7;
  if (lp) return loop(argc > 2 ? atoi(argv[2]) : 100, argc > 3 ? atoi(argv[3]) : 20, argc > 4 ? atoi(argv[4]) : 4096);
  static const unsigned keep[] = {0, 1, 4, 12};
  printf("{");
  for (int j = 0; j < 4; j++) {
    double best = 1e18, first = 0;
    for (int k = 0; k < 3; k++) { double t = rm_big(keep[j]); if (!k) first = t; if (t < best) best = t; }
    if (keep[j]) printf("\"rm_48M_keep_%uM_ms\": [%.3f, %.3f], ", keep[j], best, first);
    else printf("\"rm_48M_alone_ms\": [%.3f, %.3f], ", best, first);
  }
  double best = 1e18, first = 0;
  for (int k = 0; k < 5; k++) { double t = cycle(20); if (!k) first = t; if (t < best) best = t; }
  printf("\"cycle_1M_us\": [%.1f, %.1f]}\n", best, first);
  return 0;
}
