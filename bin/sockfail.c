// SPDX-License-Identifier: GPL-2.0-or-later
/* sockfail: checks of the growable socket queue (tools/size/patches/b-sock-growable.diff),
 * in the style of ktest. A test tool of the size study; not part of the system.
 * It needs a kernel built with the test hook (tools/size/patches/test-kmalloc-fail-hook.diff)
 * and is run by tools/size/sockfail.mjs, which switches the hook when this program prints
 * "KFAIL on" and "KFAIL off": while on, every kernel allocation of 8 KiB or more fails, so
 * a queue cannot grow beyond its first 4 KiB.
 * What must hold: the kernel never loses or damages bytes it accepted; a writer whose
 * queue cannot grow gets a short count, EAGAIN, or waits, exactly as with a full queue. */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/syscall.h>
#include <sys/wait.h>

struct sockaddr_un { unsigned short family; char path[108]; };
static struct sockaddr_un addr = {1, "/tmp/sockfail.sock"};
static int checks, fails;
static void check(const char *what, int ok) { checks++; if (!ok) fails++; printf("  %s  %s\n", ok ? "ok  " : "FAIL", what); }
static void mark(const char *s) { write(2, s, strlen(s)); }
static unsigned char pat(unsigned long i) { return (unsigned char)(i * 31 + 7); }
static unsigned char buf[700000];

/* one raw write of n bytes of the stream that continues at *pos; returns the kernel's answer */
static long wr(int fd, unsigned long *pos, long n) {
  for (long i = 0; i < n; i++) buf[i] = pat(*pos + i);
  long r = __syscall3(SYS_write, fd, buf, n);
  if (r > 0) *pos += r;
  return r;
}
/* read exactly n queued bytes and compare them with the stream at *pos; 1 if all match */
static int rd(int fd, unsigned long *pos, long n) {
  long got = 0;
  while (got < n) { long r = __syscall3(SYS_read, fd, buf + got, n - got); if (r <= 0) return 0; got += r; }
  for (long i = 0; i < n; i++) if (buf[i] != pat(*pos + i)) return 0;
  *pos += n;
  return 1;
}
static int writable(int fd) { struct pollfd p = {fd, POLLOUT, 0}; poll(&p, 1, 0); return (p.revents & POLLOUT) != 0; }
static int pair(int l, int *c, int *s) { /* c: connecting end, non-blocking; s: accepted end */
  *c = __syscall3(SYS_socket, 1, 1 | O_NONBLOCK, 0);
  if (*c < 0 || __syscall3(SYS_connect, *c, &addr, sizeof addr) < 0) return -1;
  *s = __syscall1(SYS_accept, l);
  return *s < 0 ? -1 : 0;
}

static int child(void) { /* reads the whole stream until end of file and checks it */
  int c = __syscall3(SYS_socket, 1, 1, 0);
  if (c < 0 || __syscall3(SYS_connect, c, &addr, sizeof addr) < 0) return 2;
  unsigned long pos = 0;
  for (;;) {
    long r = read(c, buf, 3000);
    if (r < 0) return 3;
    if (!r) break;
    for (long i = 0; i < r; i++) if (buf[i] != pat(pos + i)) return 4;
    pos += r;
  }
  return pos == 200000 ? 0 : 5;
}

int main(int argc, char **argv) {
  if (argc > 1 && !strcmp(argv[1], "child")) return child();
  int l = __syscall3(SYS_socket, 1, 1, 0), c, s;
  if (__syscall3(SYS_bind, l, &addr, sizeof addr) < 0 || __syscall2(SYS_listen, l, 4) < 0) { printf("sockfail: cannot listen\n"); return 1; }
  unsigned long w = 0, r = 0;

  printf("growth that succeeds\n");
  check("connect and accept", pair(l, &c, &s) == 0);
  check("3000 bytes fit in the first 4 KiB", wr(c, &w, 3000) == 3000);
  check("2000 read back unchanged", rd(s, &r, 2000));
  check("3000 more wrap around the end of the 4 KiB", wr(c, &w, 3000) == 3000);
  check("6000 more are taken whole: the queue grew", wr(c, &w, 6000) == 6000);
  check("all 10000 queued bytes come back in order (the wrapped ones were moved)", rd(s, &r, 10000));
  check("100000 in one write are taken whole", wr(c, &w, 100000) == 100000);
  check("and come back in order", rd(s, &r, 100000));
  check("a write of 600000 is cut to the 524288 a queue can hold", wr(c, &w, 600000) == 524288);
  check("and comes back in order", rd(s, &r, 524288));
  close(c); close(s);

  printf("growth that fails (large kernel allocations refused)\n");
  w = r = 0;
  check("connect and accept", pair(l, &c, &s) == 0);
  char *av[] = {"sockfail", "child", NULL};
  int pid = spawn("/bin/sockfail", av, NULL, NULL); /* started before the hook: spawn itself needs a large block */
  mark("KFAIL on\n");
  check("3000 bytes fit in the first 4 KiB", wr(c, &w, 3000) == 3000);
  check("5000 more: the queue cannot grow, the write is short by what does not fit (1096 taken)", wr(c, &w, 5000) == 1096);
  check("the next write is refused with EAGAIN, as with a full queue", wr(c, &w, 100) == -EAGAIN);
  check("poll does not report the socket writable", !writable(c));
  check("the 4096 accepted bytes come back in order, none lost", rd(s, &r, 4096));
  check("poll reports it writable again", writable(c));
  check("5000 into the empty queue: 4096 taken", wr(c, &w, 5000) == 4096);
  check("they come back in order", rd(s, &r, 4096));
  /* a writer that waits: the child reads 200000 bytes through a queue that stays 4 KiB */
  int s3 = __syscall1(SYS_accept, l);
  unsigned long w3 = 0;
  long total = 0;
  for (; total < 200000;) { long n = 200000 - total < 50000 ? 200000 - total : 50000; for (long i = 0; i < n; i++) buf[i] = pat(w3 + i); long k = write(s3, buf, n); if (k <= 0) break; total += k; w3 += k; }
  check("a blocking writer gets all 200000 bytes through, waiting for the reader", total == 200000);
  close(s3);
  int st = -1;
  waitpid(pid, &st, 0);
  check("the reader saw exactly those 200000 bytes in order", pid > 0 && st == 0);
  mark("KFAIL off\n");
  check("with memory back, 5000 are taken whole", wr(c, &w, 5000) == 5000);
  check("and come back in order", rd(s, &r, 5000));
  printf("sockfail: %d checks, %d failed\n", checks, fails);
  return fails != 0;
}
