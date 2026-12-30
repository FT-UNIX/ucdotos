// SPDX-License-Identifier: GPL-2.0-or-later
/* kobj: creates N kernel objects of one kind and holds them, so that the host can read the
 * kernel heap before, while and after (tools/size/kobj.mjs). A measuring tool of the size
 * study; not part of the system.
 *   kobj pipe|file|pty|sock|sockio|proc|wfile N [BYTES]
 * It prints "KOBJ before", "KOBJ made" and "KOBJ closed" on the console; the host takes a
 * snapshot at each line. */
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <unistd.h>
#include <sys/syscall.h>
#include <sys/wait.h>

static void mark(const char *s) { char b[64]; int n = snprintf(b, sizeof b, "KOBJ %s\n", s); write(2, b, n); }
struct sockaddr_un { unsigned short family; char path[108]; };

#include <time.h>
static double now_ms(void) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return ts.tv_sec * 1e3 + ts.tv_nsec / 1e6; }
static char wbuf[65536];
/* create a file, write `bytes` to it `chunk` at a time, remove it; `count` times */
static __attribute__((noinline)) double wbatch(long bytes, long chunk, int count) {
  double t0 = now_ms();
  for (int i = 0; i < count; i++) {
    int fd = open("/tmp/kobj.w", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return -1;
    for (long done = 0; done < bytes;) { long k = bytes - done < chunk ? bytes - done : chunk; if (write(fd, wbuf, k) != k) return -1; done += k; }
    close(fd);
    unlink("/tmp/kobj.w");
  }
  return now_ms() - t0;
}
/* kobj --json: how long writing a new file takes, for A/B runs of the file growth rule */
static int wbench(void) {
  static const struct { const char *name; long bytes, chunk; int count; } rows[] = {
    {"write_4k_file", 4096, 4096, 2000}, {"write_64k_file", 65536, 4096, 400}, {"write_1m_file", 1 << 20, 4096, 40},
    {"write_5m_file", 5000000, 4096, 8}, {"write_5m_file_64k_chunks", 5000000, 65536, 8}};
  memset(wbuf, 'x', sizeof wbuf);
  printf("{\"results\": [\n");
  for (unsigned i = 0; i < sizeof rows / sizeof rows[0]; i++) {
    double best = 1e30, first = 0;
    for (int b = 0; b < 7; b++) { double ms = wbatch(rows[i].bytes, rows[i].chunk, rows[i].count); if (ms < 0) return 1; if (!b) first = ms; if (ms < best) best = ms; }
    printf("  {\"name\": \"%s\", \"unit\": \"us\", \"value\": %.3f, \"first_batch\": %.3f}%s\n", rows[i].name, best * 1000.0 / rows[i].count, first * 1000.0 / rows[i].count, i + 1 < sizeof rows / sizeof rows[0] ? "," : "");
  }
  printf("]}\n");
  return 0;
}

int main(int argc, char **argv) {
  if (argc > 1 && !strcmp(argv[1], "--json")) return wbench();
  if (argc < 3) { fprintf(stderr, "usage: kobj pipe|file|pty|sock|sockio|proc|wfile N [BYTES]\n"); return 2; }
  const char *what = argv[1];
  int n = atoi(argv[2]);
  long bytes = argc > 3 ? atol(argv[3]) : 0;
  static int fds[64], pids[64];
  static char buf[65536];
  int nf = 0, np = 0;
  memset(buf, 'x', sizeof buf);
  int lfd = -1;
  if (!strncmp(what, "sock", 4)) { /* the listener is not counted: it exists before the first snapshot */
    struct sockaddr_un a = {1, "/tmp/kobj.sock"};
    lfd = __syscall3(SYS_socket, 1, 1, 0);
    if (__syscall3(SYS_bind, lfd, &a, sizeof a) < 0 || __syscall2(SYS_listen, lfd, 16) < 0) { mark("failed bind"); return 1; }
  }
  mark("before");
  for (int i = 0; i < n; i++) {
    if (!strcmp(what, "pipe")) { int p[2]; if (pipe(p) < 0) break; fds[nf++] = p[0]; fds[nf++] = p[1]; }
    else if (!strcmp(what, "file")) { int fd = open("/etc/motd", O_RDONLY); if (fd < 0) break; fds[nf++] = fd; }
    else if (!strcmp(what, "pty")) { int fd = open("/dev/ptmx", O_RDWR); if (fd < 0) break; fds[nf++] = fd; }
    else if (!strncmp(what, "sock", 4)) {
      struct sockaddr_un a = {1, "/tmp/kobj.sock"};
      int c = __syscall3(SYS_socket, 1, 1, 0);
      if (c < 0 || __syscall3(SYS_connect, c, &a, sizeof a) < 0) break;
      int s = __syscall1(SYS_accept, lfd);
      if (s < 0) break;
      fds[nf++] = c; fds[nf++] = s;
      if (!strcmp(what, "sockio")) { /* move BYTES through one direction, 4 KiB at a time */
        for (long done = 0; done < bytes; done += 4096) { if (write(c, buf, 4096) != 4096 || read(s, buf, 4096) != 4096) break; }
      }
    }
    else if (!strcmp(what, "proc")) {
      char *av[] = {"sleep", "100000", NULL};
      int pid = spawn("/bin/sleep", av, NULL, NULL);
      if (pid < 0) break;
      pids[np++] = pid;
    }
    else if (!strcmp(what, "wfile")) {
      char path[32];
      snprintf(path, sizeof path, "/tmp/kobj.%d", i);
      int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
      if (fd < 0) break;
      for (long done = 0; done < bytes;) { long k = bytes - done < 4096 ? bytes - done : 4096; if (write(fd, buf, k) != k) break; done += k; }
      fds[nf++] = fd;
    }
  }
  if (np) sleep(1); /* let the children start and block */
  char m[48];
  snprintf(m, sizeof m, "made %d", !strcmp(what, "proc") ? np : !strcmp(what, "pipe") || !strncmp(what, "sock", 4) ? nf / 2 : nf);
  mark(m);
  for (int i = 0; i < nf; i++) close(fds[i]);
  for (int i = 0; i < np; i++) { kill(pids[i], 9); waitpid(pids[i], NULL, 0); }
  if (!strcmp(what, "wfile")) for (int i = 0; i < n; i++) { char path[32]; snprintf(path, sizeof path, "/tmp/kobj.%d", i); unlink(path); }
  mark("closed");
  return 0;
}
