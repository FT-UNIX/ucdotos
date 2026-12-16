// SPDX-License-Identifier: GPL-2.0-or-later
/* extbench: timing for the EXT prototype. Prints one JSON object.
 *   extbench [FILE] [MB]    (default /tmp/extbench.dat, 20)
 * Rows: a new file written front to back (grow), the same file written again in place (rewrite)
 * and read, in 64 KiB and 4 KiB calls, in MB/s; 64-byte pread, pwrite and sequential read on
 * the same file, in ns per call; `cat FILE > /dev/null` in ms. Each row: best of REPS batches,
 * and the first one. Wall clock (CLOCK_MONOTONIC). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <time.h>
#define REPS 5
static double now_ms(void) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return ts.tv_sec * 1e3 + ts.tv_nsec / 1e6; }
static char blk[65536];
static unsigned total;
static const char *path;
static double __attribute__((noinline)) seq_write(int fd, unsigned piece) {
  double t0 = now_ms();
  for (unsigned off = 0; off < total; off += piece) if (write(fd, blk, piece) != (long)piece) { printf("write failed\n"); exit(1); }
  return now_ms() - t0;
}
static double __attribute__((noinline)) seq_read(int fd, unsigned piece) {
  double t0 = now_ms();
  unsigned got = 0; long n;
  while ((n = read(fd, blk, piece)) > 0) got += n;
  double t = now_ms() - t0;
  if (got != total) { printf("read %u of %u\n", got, total); exit(1); }
  return t;
}
static double __attribute__((noinline)) small_pread(int fd, int n) { char b[64]; unsigned x = 12345; double t0 = now_ms(); for (int i = 0; i < n; i++) { x = x * 1664525u + 1013904223u; pread(fd, b, 64, (x >> 8) % (total - 64)); } return (now_ms() - t0) * 1e6 / n; }
static double __attribute__((noinline)) small_pwrite(int fd, int n) { char b[64] = {1}; unsigned x = 54321; double t0 = now_ms(); for (int i = 0; i < n; i++) { x = x * 1664525u + 1013904223u; pwrite(fd, b, 64, (x >> 8) % (total - 64)); } return (now_ms() - t0) * 1e6 / n; }
static double __attribute__((noinline)) small_read(int fd, int n) { char b[64]; lseek(fd, 0, SEEK_SET); double t0 = now_ms(); for (int i = 0; i < n; i++) read(fd, b, 64); return (now_ms() - t0) * 1e6 / n; }
static void row(const char *name, double best, double first, int last) { printf("\"%s\": [%.3f, %.3f]%s", name, best, first, last ? "" : ", "); }
int main(int argc, char **argv) {
  if (argc > 3 && !strcmp(argv[1], "trunc")) { /* extbench trunc FILE MB: set the size of FILE (made if missing) */
    int fd = open(argv[2], O_CREAT | O_RDWR, 0644);
    if (fd < 0 || ftruncate(fd, (off_t)atoi(argv[3]) << 20)) { printf("trunc failed\n"); return 1; }
    return 0;
  }
  path = argc > 1 ? argv[1] : "/tmp/extbench.dat";
  total = (argc > 2 ? atoi(argv[2]) : 20) << 20;
  for (unsigned k = 0; k < sizeof blk; k++) blk[k] = k * 31 + 7;
  double mb = total / 1048576.0;
  printf("{");
  for (int p = 0; p < 2; p++) {
    unsigned piece = p ? 4096 : 65536;
    double g = 1e18, g1 = 0, w = 1e18, w1 = 0, r = 1e18, r1 = 0;
    for (int k = 0; k < REPS; k++) {
      unlink(path);
      int fd = open(path, O_CREAT | O_RDWR | O_TRUNC, 0644);
      double t = seq_write(fd, piece); if (!k) g1 = t; if (t < g) g = t;
      lseek(fd, 0, SEEK_SET);
      t = seq_write(fd, piece); if (!k) w1 = t; if (t < w) w = t;
      lseek(fd, 0, SEEK_SET);
      t = seq_read(fd, piece); if (!k) r1 = t; if (t < r) r = t;
      close(fd);
    }
    char nm[64];
    snprintf(nm, sizeof nm, "grow_%uk_MBps", piece >> 10); row(nm, mb * 1e3 / g, mb * 1e3 / g1, 0);
    snprintf(nm, sizeof nm, "rewrite_%uk_MBps", piece >> 10); row(nm, mb * 1e3 / w, mb * 1e3 / w1, 0);
    snprintf(nm, sizeof nm, "read_%uk_MBps", piece >> 10); row(nm, mb * 1e3 / r, mb * 1e3 / r1, 0);
  }
  int fd = open(path, O_RDWR);
  int n = 200000;
  double a = 1e18, a1 = 0, b = 1e18, b1 = 0, c = 1e18, c1 = 0;
  for (int k = 0; k < REPS + 3; k++) {
    double t = small_pread(fd, n); if (!k) a1 = t; if (t < a) a = t;
    t = small_pwrite(fd, n); if (!k) b1 = t; if (t < b) b = t;
    t = small_read(fd, n); if (!k) c1 = t; if (t < c) c = t;
  }
  close(fd);
  row("pread_64B_ns", a, a1, 0); row("pwrite_64B_ns", b, b1, 0); row("read_64B_seq_ns", c, c1, 0);
  char cmd[400];
  snprintf(cmd, sizeof cmd, "cat %s > /dev/null", path);
  double best = 1e18, first = 0;
  for (int k = 0; k < REPS; k++) { double t0 = now_ms(); if (system(cmd)) { printf("cat failed\n"); return 1; } double t = now_ms() - t0; if (!k) first = t; if (t < best) best = t; }
  row("cat_devnull_ms", best, first, 1);
  printf("}\n");
  unlink(path);
  return 0;
}
