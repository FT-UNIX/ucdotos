// SPDX-License-Identifier: GPL-2.0-or-later
/* sockbench: how fast bytes move through a kernel socket pair between two processes, for
 * several message sizes. A measuring tool of the size study (what a smaller socket buffer
 * would cost); not part of the system.
 *   sockbench [--json]
 * The parent writes messages of one size, the child reads them with a 64 KiB buffer and
 * answers one byte per message, as a window manager client and the manager do. */
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/syscall.h>
#include <sys/wait.h>

struct sockaddr_un { unsigned short family; char path[108]; };
static double now_ms(void) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return ts.tv_sec * 1e3 + ts.tv_nsec / 1e6; }
static char buf[4 << 20];

static int child(void) {
  struct sockaddr_un a = {1, "/tmp/sockbench.sock"};
  int c = __syscall3(SYS_socket, 1, 1, 0);
  if (c < 0 || __syscall3(SYS_connect, c, &a, sizeof a) < 0) return 1;
  for (;;) { /* each message starts with its length (4 bytes) */
    unsigned len, got = 0;
    long r = read(c, &len, 4);
    if (r != 4) break;
    while (got < len) { r = read(c, buf, len - got < 65536 ? len - got : 65536); if (r <= 0) return 1; got += r; }
    if (write(c, "k", 1) != 1) return 1;
  }
  return 0;
}
static __attribute__((noinline)) double batch(int s, unsigned size, int count) {
  double t0 = now_ms();
  char k;
  for (int i = 0; i < count; i++) {
    if (write(s, &size, 4) != 4 || write(s, buf, size) != (long)size || read(s, &k, 1) != 1) return -1;
  }
  return now_ms() - t0;
}
int main(int argc, char **argv) {
  if (argc > 1 && !strcmp(argv[1], "child")) return child();
  int json = argc > 1 && !strcmp(argv[1], "--json");
  struct sockaddr_un a = {1, "/tmp/sockbench.sock"};
  int l = __syscall3(SYS_socket, 1, 1, 0);
  if (__syscall3(SYS_bind, l, &a, sizeof a) < 0 || __syscall2(SYS_listen, l, 4) < 0) { fprintf(stderr, "sockbench: cannot listen\n"); return 1; }
  char *av[] = {"sockbench", "child", NULL};
  int pid = spawn("/bin/sockbench", av, NULL, NULL);
  int s = __syscall1(SYS_accept, l);
  if (pid < 0 || s < 0) { fprintf(stderr, "sockbench: cannot start\n"); return 1; }
  memset(buf, 'x', sizeof buf);
  static const struct { const char *name; unsigned size; int count; } rows[] = {
    {"msg_24b", 24, 20000}, {"msg_4k", 4096, 10000}, {"msg_64k", 65536, 1500}, {"msg_256k", 262144, 400},
    {"msg_1m", 1 << 20, 100}, {"frame_3m4", 1280 * 660 * 4, 30}};
  if (json) printf("{\"results\": [\n");
  for (unsigned i = 0; i < sizeof rows / sizeof rows[0]; i++) {
    double best = 1e30, first = 0;
    for (int b = 0; b < 7; b++) { double ms = batch(s, rows[i].size, rows[i].count); if (ms < 0) return 1; if (!b) first = ms; if (ms < best) best = ms; }
    double us = best * 1000.0 / rows[i].count, mbs = (double)rows[i].size * rows[i].count / (best / 1000.0) / 1e6;
    if (json) printf("  {\"name\": \"%s\", \"unit\": \"us\", \"value\": %.3f, \"first_batch\": %.3f}%s\n", rows[i].name, us, first * 1000.0 / rows[i].count, i + 1 < sizeof rows / sizeof rows[0] ? "," : "");
    else printf("%-10s %9.2f us per message  %8.1f MB/s  (first batch %.2f us)\n", rows[i].name, us, mbs, first * 1000.0 / rows[i].count);
  }
  if (json) printf("]}\n");
  close(s);
  waitpid(pid, NULL, 0);
  return 0;
}
