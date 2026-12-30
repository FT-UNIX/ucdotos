// SPDX-License-Identifier: GPL-2.0-or-later
/* wloop N [getppid|pipe|zero]: N million write calls of 64 bytes to /dev/null (no copy in the
 * kernel), or N million getppid calls, or N million times a write of 64 bytes into a pipe and a
 * read of them back (one copy in, one copy out), or N million reads of 64 bytes from /dev/zero
 * (one copy out). A fixed amount of work for instruction counts (tools/bench/spawn/icount-spawn.sh
 * wloop); it times nothing. The calls go straight to the system call, so the loop is the
 * same code whatever the C library of the image looks like. Not part of the system: copy
 * it to bin/ in a private tree. */
#include <stdio.h>
#include <stdlib.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/syscall.h>

__attribute__((noinline)) static long wr(int fd, long n) {
  static char b[64];
  long s = 0;
  for (long i = 0; i < n; i++) s += __syscall3(SYS_write, fd, b, 64);
  return s;
}
__attribute__((noinline)) static long pp(int *p, long n) {
  static char b[64];
  long s = 0;
  for (long i = 0; i < n; i++) { s += __syscall3(SYS_write, p[1], b, 64); s += __syscall3(SYS_read, p[0], b, 64); }
  return s;
}
__attribute__((noinline)) static long zr(int fd, long n) {
  static char b[64];
  long s = 0;
  for (long i = 0; i < n; i++) s += __syscall3(SYS_read, fd, b, 64);
  return s;
}
__attribute__((noinline)) static long gp(long n) {
  long s = 0;
  for (long i = 0; i < n; i++) s += __syscall0(SYS_getppid);
  return s;
}
int main(int argc, char **argv) {
  long m = argc > 1 ? atol(argv[1]) : 1, s = 0;
  int fd = open("/dev/null", O_WRONLY);
  if (fd < 0) { printf("wloop: cannot open /dev/null\n"); return 1; }
  const char *what = argc > 2 ? argv[2] : "write";
  int p[2], zfd = open("/dev/zero", O_RDONLY);
  if (pipe(p) < 0 || zfd < 0) { printf("wloop: no pipe or no /dev/zero\n"); return 1; }
  for (long k = 0; k < m; k++)
    s += what[0] == 'g' ? gp(1000000) : what[0] == 'p' ? pp(p, 1000000) : what[0] == 'z' ? zr(zfd, 1000000) : wr(fd, 1000000);
  printf("wloop %s %ld million: %ld\n", what, m, s);
  return 0;
}
