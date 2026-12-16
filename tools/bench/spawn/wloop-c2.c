// SPDX-License-Identifier: GPL-2.0-or-later
/* wloop N [getppid]: N million write calls of 64 bytes to /dev/null, or N million getppid
 * calls. A fixed amount of work for instruction counts (tools/bench/spawn/icount-spawn.sh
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
__attribute__((noinline)) static long gp(long n) {
  long s = 0;
  for (long i = 0; i < n; i++) s += __syscall0(SYS_getppid);
  return s;
}
int main(int argc, char **argv) {
  long m = argc > 1 ? atol(argv[1]) : 1, s = 0;
  int fd = open("/dev/null", O_WRONLY);
  if (fd < 0) { printf("wloop: cannot open /dev/null\n"); return 1; }
  for (long k = 0; k < m; k++) s += argc > 2 ? gp(1000000) : wr(fd, 1000000);
  printf("wloop %s %ld million: %ld\n", argc > 2 ? "getppid" : "write", m, s);
  return 0;
}
