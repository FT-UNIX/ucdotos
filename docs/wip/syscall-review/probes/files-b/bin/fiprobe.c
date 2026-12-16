/* Review probe (not part of the PR): arena files with the in-kernel copies, copy speed,
 * kernel memory taken by pipes and socketpairs. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <time.h>
#include <sys/stat.h>
#include <sys/sendfile.h>
#include <sys/socket.h>
#define D "/tmp/fp"
static char buf[1 << 16];
static unsigned char pat(unsigned i) { return (unsigned char)(i * 7 + (i >> 9) * 13 + 1); }
static double now_ms(void) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return ts.tv_sec * 1e3 + ts.tv_nsec / 1e6; }
static void make_big(const char *p, long n) {
  int fd = open(p, O_WRONLY | O_CREAT | O_TRUNC, 0644);
  for (long i = 0; i < n; i += sizeof buf) {
    long k = n - i < (long)sizeof buf ? n - i : (long)sizeof buf;
    for (long j = 0; j < k; j++) buf[j] = pat(i + j);
    write(fd, buf, k);
  }
  close(fd);
}
static long bad_bytes(const char *p, long n) {
  int fd = open(p, O_RDONLY);
  if (fd < 0) return -1;
  long at = 0, r, bad = 0;
  while ((r = read(fd, buf, sizeof buf)) > 0) { for (long j = 0; j < r; j++) if ((unsigned char)buf[j] != pat(at + j)) bad++; at += r; }
  close(fd);
  return at == n ? bad : -2 - at;
}
static long kmem_kb(void) {
  char b[4096];
  int fd = open("/proc/meminfo", O_RDONLY);
  int n = read(fd, b, sizeof b - 1);
  close(fd);
  if (n <= 0) return -1;
  b[n] = 0;
  char *k = strstr(b, "KernelMemory:");
  if (!k) { k = strstr(b, "MemTotal"); }
  return k ? atol(k + 13) : -1;
}
static void showmem(const char *what) {
  char b[4096];
  int fd = open("/proc/meminfo", O_RDONLY);
  int n = read(fd, b, sizeof b - 1);
  close(fd);
  b[n > 0 ? n : 0] = 0;
  printf("--- meminfo %s\n%s", what, b);
}
static int in, out, pp[2];
static long CH, BIG;
static void op(void) { in = open(D "/src", O_RDONLY); out = open(D "/dst", O_WRONLY | O_CREAT | O_TRUNC, 0644); }
static long cl(long t) { close(in); close(out); return t; }
static long c_rw(void) { static char *b; if (!b) b = malloc(1 << 20); op(); long r, t = 0; while ((r = read(in, b, CH)) > 0) t += write(out, b, r); return cl(t); }
static long c_sf(void) { op(); long r, t = 0; while ((r = sendfile(out, in, 0, CH)) > 0) t += r; return cl(t); }
static long c_cfr(void) { op(); long r, t = 0; while ((r = copy_file_range(in, 0, out, 0, CH, 0)) > 0) t += r; return cl(t); }
static long c_spl(void) { op(); long r, t = 0; while ((r = splice(in, 0, pp[1], 0, CH, 0)) > 0) { if (splice(pp[0], 0, out, 0, r, 0) != r) return -1; t += r; } return cl(t); }
static void bench(long big) {
  BIG = big;
  make_big(D "/src", BIG);
  pipe(pp);
  struct { const char *n; long (*f)(void); } rows[] = {{"read+write", c_rw}, {"sendfile", c_sf}, {"copy_file_range", c_cfr}, {"splice via pipe", c_spl}};
  long sz[] = {65536, 1 << 20};
  for (int z = 0; z < 2; z++) {
    CH = sz[z];
    fcntl(pp[0], F_SETPIPE_SZ, CH);
    for (int i = 0; i < 4; i++) {
      double best = 1e18;
      long t = 0;
      for (int k = 0; k < 9; k++) { double t0 = now_ms(); t = rows[i].f(); double d = now_ms() - t0; if (d < best) best = d; }
      long bad = bad_bytes(D "/dst", BIG);
      printf("bench %ld KiB file, %4ld KiB/call  %-16s %7.2f ms %6.0f MB/s  moved %ld  wrong bytes %ld\n", BIG >> 10, CH >> 10, rows[i].n, best, BIG / 1e3 / best, t, bad);
    }
  }
  close(pp[0]); close(pp[1]);
}
static void memprobe(void) {
  long k0 = kmem_kb();
  int s[64][2], n = 0;
  for (; n < 30; n++) if (socketpair(AF_UNIX, SOCK_STREAM, 0, s[n])) break;
  long k1 = kmem_kb();
  printf("mem: %d socketpairs: KernelMemory %ld -> %ld kB\n", n, k0, k1);
  for (int i = 0; i < n; i++) { close(s[i][0]); close(s[i][1]); }
  long k2 = kmem_kb();
  int p[64], m = 0;
  for (; m < 60; m++) { int q[2]; if (pipe(q)) break; close(q[0]); p[m] = q[1]; if (fcntl(q[1], F_SETPIPE_SZ, 1 << 20) < 0) { printf("setpipe failed errno %d\n", errno); break; } }
  long k3 = kmem_kb();
  printf("mem: after closing them %ld kB; %d pipes of 1 MiB (one end kept): %ld kB\n", k2, m, k3);
  for (int i = 0; i < m; i++) close(p[i]);
  printf("mem: after closing the pipes %ld kB\n", kmem_kb());
}
static void fallo(void) {
  long k0 = kmem_kb();
  int fd = open(D "/fa", O_RDWR | O_CREAT | O_TRUNC, 0644);
  int r = posix_fallocate(fd, 0, 64 << 20);
  struct stat st; fstat(fd, &st);
  printf("fallocate 64 MiB: r %d size %ld blocks %ld; KernelMemory %ld -> %ld kB\n", r, (long)st.st_size, (long)st.st_blocks, k0, kmem_kb());
  showmem("after fallocate");
  close(fd); unlink(D "/fa");
  showmem("after unlink");
}
int main(int argc, char **argv) {
  mkdir("/tmp", 01777);
  mkdir(D, 0755);
  const char *m = argc > 1 ? argv[1] : "all";
  showmem("start");
  if (!strcmp(m, "all") || !strcmp(m, "small")) bench(128 << 10);
  if (!strcmp(m, "all") || !strcmp(m, "bench")) bench(8 << 20);
  if (!strcmp(m, "all") || !strcmp(m, "mem")) memprobe();
  if (!strcmp(m, "all") || !strcmp(m, "fa")) fallo();
  printf("fiprobe done\n");
  return 0;
}
