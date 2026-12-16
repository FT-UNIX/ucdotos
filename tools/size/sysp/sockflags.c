// SPDX-License-Identifier: GPL-2.0-or-later
/* sockflags: the growable socket queue (tools/size/patches/b2-sock-growable-sysp.diff) met
 * through the calls with flags of the system policy layer: send and recv with MSG_PEEK,
 * MSG_DONTWAIT and MSG_WAITALL, sendmsg and recvmsg with several pieces. In the style of
 * ktest. A test tool of the size study; it only builds in a tree that has <sys/socket.h>.
 * Run by tools/size/sockfail.mjs --init=/bin/sockflags on a kernel with the test hook
 * (while "KFAIL on", kernel allocations of 8 KiB or more fail, so a queue stays 4 KiB).
 * Every socket here is a blocking one: what must not wait is asked with MSG_DONTWAIT. */
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/uio.h>

struct sockaddr_un { unsigned short family; char path[108]; };
static struct sockaddr_un addr = {1, "/tmp/sockflags.sock"};
static int checks, fails;
static void check(const char *what, int ok) { checks++; if (!ok) fails++; printf("  %s  %s\n", ok ? "ok  " : "FAIL", what); }
static void mark(const char *s) { write(2, s, strlen(s)); }
static unsigned char pat(unsigned long i) { return (unsigned char)(i * 31 + 7); }
static unsigned char buf[65536], buf2[65536];

static long snd(int fd, unsigned long *pos, long n, int flags) { /* one send of the stream at *pos */
  for (long i = 0; i < n; i++) buf[i] = pat(*pos + i);
  long r = send(fd, buf, n, flags);
  if (r > 0) *pos += r;
  return r < 0 ? -errno : r;
}
static int same(const unsigned char *b, unsigned long pos, long n) { for (long i = 0; i < n; i++) if (b[i] != pat(pos + i)) return 0; return 1; }
/* one recv of up to n bytes, which must give exactly n and match the stream; a peek does not move *pos */
static int rcv(int fd, unsigned long *pos, long n, int flags) {
  long r = recv(fd, buf, n, flags);
  if (r != n || !same(buf, *pos, n)) return 0;
  if (!(flags & MSG_PEEK)) *pos += n;
  return 1;
}
/* sendmsg of three pieces a, b, c taken from the stream; returns the count or -errno */
static long sndmsg3(int fd, unsigned long *pos, long a, long b, long c, int flags) {
  for (long i = 0; i < a + b + c; i++) buf[i] = pat(*pos + i);
  struct iovec v[3] = {{buf, a}, {buf + a, b}, {buf + a + b, c}};
  struct msghdr m = {0};
  m.msg_iov = v; m.msg_iovlen = 3;
  long r = sendmsg(fd, &m, flags);
  if (r > 0) *pos += r;
  return r < 0 ? -errno : r;
}
static int pair(int l, int *c, int *s) {
  *c = socket(AF_UNIX, SOCK_STREAM, 0);
  if (*c < 0 || connect(*c, (struct sockaddr *)&addr, sizeof addr) < 0) return -1;
  *s = accept(l, 0, 0);
  return *s < 0 ? -1 : 0;
}

int main(void) {
  int l = socket(AF_UNIX, SOCK_STREAM, 0), c, s;
  if (bind(l, (struct sockaddr *)&addr, sizeof addr) < 0 || listen(l, 4) < 0) { printf("sockflags: cannot listen\n"); return 1; }
  unsigned long w = 0, r = 0;

  printf("flags on a queue that grows\n");
  check("connect and accept", pair(l, &c, &s) == 0);
  check("send 3000", snd(c, &w, 3000, 0) == 3000);
  check("MSG_PEEK sees the 3000 and leaves them", rcv(s, &r, 3000, MSG_PEEK) && rcv(s, &r, 2000, 0));
  check("send 3000 more: they wrap around the end of the 4 KiB", snd(c, &w, 3000, 0) == 3000);
  check("MSG_PEEK of the 4000 queued bytes reads across the wrap", rcv(s, &r, 4000, MSG_PEEK));
  check("send 6000 with MSG_DONTWAIT: taken whole, the queue grew", snd(c, &w, 6000, MSG_DONTWAIT) == 6000);
  check("MSG_PEEK of all 10000 after the move, in order", rcv(s, &r, 10000, MSG_PEEK));
  check("recv with MSG_WAITALL gives the 10000 queued bytes", rcv(s, &r, 10000, MSG_WAITALL));
  check("recv with MSG_DONTWAIT on the empty queue: EAGAIN", recv(s, buf, 10, MSG_DONTWAIT) == -1 && errno == EAGAIN);
  close(c); close(s);

  w = r = 0;
  check("connect and accept", pair(l, &c, &s) == 0);
  check("sendmsg of 2000 + 3000 + 5000 into a new 4 KiB queue: all 10000 taken (it grew between the pieces)", sndmsg3(c, &w, 2000, 3000, 5000, 0) == 10000);
  {
    struct iovec v[2] = {{buf2, 6000}, {buf2 + 6000, 4000}};
    struct msghdr m = {0};
    m.msg_iov = v; m.msg_iovlen = 2;
    long n = recvmsg(s, &m, 0);
    check("recvmsg into 6000 + 4000 gives the 10000 in order", n == 10000 && same(buf2, r, 10000));
    r += 10000;
  }
  close(c); close(s);

  printf("flags on a queue that cannot grow (large kernel allocations refused)\n");
  w = r = 0;
  check("connect and accept", pair(l, &c, &s) == 0);
  mark("KFAIL on\n");
  check("send 3000", snd(c, &w, 3000, 0) == 3000);
  check("send 5000 with MSG_DONTWAIT: short, 1096 taken", snd(c, &w, 5000, MSG_DONTWAIT) == 1096);
  check("send 100 with MSG_DONTWAIT on the full queue of a blocking socket: EAGAIN", snd(c, &w, 100, MSG_DONTWAIT) == -EAGAIN);
  check("sendmsg of three pieces with MSG_DONTWAIT on the full queue: EAGAIN, nothing taken", sndmsg3(c, &w, 50, 50, 50, MSG_DONTWAIT) == -EAGAIN);
  check("MSG_PEEK shows the 4096 accepted bytes unchanged", rcv(s, &r, 4096, MSG_PEEK));
  check("and recv takes the same 4096, none lost", rcv(s, &r, 4096, 0));
  check("sendmsg of 2000 + 3000 + 5000 into the empty queue: short, 4096 taken (growth failed at the second piece)", sndmsg3(c, &w, 2000, 3000, 5000, 0) == 4096);
  check("those 4096 are the start of the message, in order", rcv(s, &r, 4096, 0));
  check("send 6000 with MSG_DONTWAIT into the empty queue: short, 4096 taken", snd(c, &w, 6000, MSG_DONTWAIT) == 4096);
  check("recv of 1000, then MSG_PEEK of the 3096 left, then recv of them", rcv(s, &r, 1000, 0) && rcv(s, &r, 3096, MSG_PEEK) && rcv(s, &r, 3096, 0));
  mark("KFAIL off\n");
  check("with memory back, sendmsg of 2000 + 3000 + 5000 is taken whole", sndmsg3(c, &w, 2000, 3000, 5000, 0) == 10000);
  check("and comes back in order", rcv(s, &r, 10000, 0));
  printf("sockflags: %d checks, %d failed\n", checks, fails);
  return fails != 0;
}
