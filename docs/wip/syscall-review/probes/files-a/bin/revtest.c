// Reviewer probes for PR 84 (not for merging).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <sys/sendfile.h>

#define D "/tmp/rev"
static unsigned char pat(unsigned i) { return (unsigned char)(i * 7 + (i >> 9) * 13 + 1); }
static char buf[1 << 16];
static void make_pat(const char *p, long n, int base) {
  int fd = open(p, O_WRONLY | O_CREAT | O_TRUNC, 0644);
  for (long i = 0; i < n; i += sizeof buf) {
    long k = n - i < (long)sizeof buf ? n - i : (long)sizeof buf;
    for (long j = 0; j < k; j++) buf[j] = pat(base + i + j);
    write(fd, buf, k);
  }
  close(fd);
}
/* first mismatch of p[from..from+n) against pat(base+..), -1 if equal, -2 short */
static long cmp(const char *p, long from, long n, long base) {
  int fd = open(p, O_RDONLY);
  if (fd < 0) return -3;
  lseek(fd, from, SEEK_SET);
  long at = 0, r;
  while (at < n && (r = read(fd, buf, n - at < (long)sizeof buf ? n - at : (long)sizeof buf)) > 0) {
    for (long j = 0; j < r; j++) if ((unsigned char)buf[j] != pat(base + at + j)) { close(fd); return at + j; }
    at += r;
  }
  close(fd);
  return at == n ? -1 : -2;
}
static void hex(const char *p, long from) {
  int fd = open(p, O_RDONLY); unsigned char b[32];
  lseek(fd, from, SEEK_SET); int r = read(fd, b, 32); close(fd);
  printf("    bytes at %ld:", from); for (int i = 0; i < r; i++) printf(" %02x", b[i]); printf("\n    expected:   "); for (int i = 0; i < 16; i++) printf(" %02x", pat(from + i)); printf("\n");
}

static void arena_src(void) {
  printf("== arena source (1 MiB file) ==\n");
  make_pat(D "/big", 1 << 20, 0);
  printf("  plain read of big ok: %ld\n", cmp(D "/big", 0, 1 << 20, 0));
  int in = open(D "/big", O_RDONLY), out = open(D "/o1", O_WRONLY | O_CREAT | O_TRUNC, 0644);
  loff_t oi = 0;
  long r = copy_file_range(in, &oi, out, 0, 65536, 0);
  close(out);
  printf("  copy_file_range off 0 len 64K: r=%ld errno=%d  mismatch at %ld\n", r, r < 0 ? errno : 0, cmp(D "/o1", 0, 65536, 0));
  hex(D "/o1", 0);
  out = open(D "/o2", O_WRONLY | O_CREAT | O_TRUNC, 0644);
  off_t so = 700000;
  r = sendfile(out, in, &so, 65536);
  close(out);
  printf("  sendfile off 700000 len 64K: r=%ld errno=%d  mismatch at %ld\n", r, r < 0 ? errno : 0, cmp(D "/o2", 0, 65536, 700000));
  /* file -> pipe (reg_read of an arena file on a kernel address) */
  int p[2]; pipe(p);
  static char guard[65536];
  memset(guard, 0x5a, sizeof guard);
  loff_t o3 = 0;
  r = splice(in, &o3, p[1], 0, 4096, 0);
  printf("  splice file->pipe off 0 len 4096: r=%ld errno=%d\n", r, r < 0 ? errno : 0);
  if (r > 0) {
    long n = read(p[0], buf, r), bad = -1;
    for (long j = 0; j < n; j++) if ((unsigned char)buf[j] != pat(j)) { bad = j; break; }
    printf("    pipe got %ld bytes, first mismatch %ld\n", n, bad);
  }
  close(p[0]); close(p[1]); close(in);
}
static void arena_dst(void) {
  printf("== arena destination ==\n");
  make_pat(D "/small", 8192, 0);
  make_pat(D "/dst", 1 << 20, 0); /* in arenas */
  int in = open(D "/small", O_RDONLY), out = open(D "/dst", O_WRONLY);
  loff_t oi = 0, oo = 500000;
  long r = copy_file_range(in, &oi, out, &oo, 8192, 0);
  close(out);
  printf("  copy_file_range small->big at 500000: r=%ld errno=%d mismatch at %ld\n", r, r < 0 ? errno : 0, cmp(D "/dst", 500000, 8192, 0));
  hex(D "/dst", 500000);
  /* pipe -> big file */
  int p[2]; pipe(p);
  for (int j = 0; j < 4096; j++) buf[j] = pat(j);
  write(p[1], buf, 4096);
  out = open(D "/dst", O_WRONLY);
  loff_t o2 = 600000;
  r = splice(p[0], 0, out, &o2, 4096, 0);
  close(out); close(p[0]); close(p[1]);
  printf("  splice pipe->big at 600000: r=%ld errno=%d mismatch at %ld\n", r, r < 0 ? errno : 0, cmp(D "/dst", 600000, 4096, 0));
  hex(D "/dst", 600000);
  /* growth past the threshold: 200 KiB file sent twice into a new file */
  make_pat(D "/mid", 200 * 1024, 0);
  in = open(D "/mid", O_RDONLY); out = open(D "/grow", O_WRONLY | O_CREAT | O_TRUNC, 0644);
  off_t s1 = 0; long a = sendfile(out, in, &s1, 200 * 1024);
  s1 = 0; long b = sendfile(out, in, &s1, 200 * 1024);
  close(in); close(out);
  printf("  sendfile 200K twice: %ld %ld errno=%d; second half mismatch at %ld\n", a, b, errno, cmp(D "/grow", 200 * 1024, 200 * 1024, 0));
  hex(D "/grow", 200 * 1024);
}
static void arena_oob(void) {
  printf("== arena source, offset far past the chunk table ==\n");
  make_pat(D "/huge", 48 << 20, 0);
  int in = open(D "/huge", O_RDONLY), out = open(D "/o4", O_WRONLY | O_CREAT | O_TRUNC, 0644);
  off_t so = (48 << 20) - 65536;
  fflush(stdout);
  long r = sendfile(out, in, &so, 65536);
  close(out);
  printf("  sendfile at 48 MiB-64K: r=%ld errno=%d mismatch at %ld\n", r, r < 0 ? errno : 0, cmp(D "/o4", 0, 65536, (48 << 20) - 65536));
}
static void fifo_hup(void) {
  printf("== FIFO POLLHUP ==\n");
  unlink(D "/ff");
  mkfifo(D "/ff", 0644);
  pid_t c = fork();
  if (!c) { int w = open(D "/ff", O_WRONLY); write(w, "x", 1); usleep(100000); close(w); _exit(0); }
  int fd = open(D "/ff", O_RDONLY); /* waits for the writer */
  char x; long n = read(fd, &x, 1);
  waitpid(c, 0, 0);
  struct pollfd pf = {fd, POLLIN, 0};
  int pr = poll(&pf, 1, 500);
  long e = read(fd, &x, 1);
  printf("  blocking reader: read %ld; after writer closed poll=%d revents=%#x (want POLLHUP 0x10); read=%ld\n", n, pr, pf.revents, e);
  close(fd);
  /* writer already there when the reader opens */
  c = fork();
  if (!c) { int w = open(D "/ff", O_WRONLY); write(w, "y", 1); usleep(300000); close(w); _exit(0); }
  usleep(100000);
  int w2 = open(D "/ff", O_WRONLY | O_NONBLOCK); /* there is no reader yet: ENXIO expected unless the child waits */
  if (w2 >= 0) close(w2);
  fd = open(D "/ff", O_RDONLY);
  n = read(fd, &x, 1);
  waitpid(c, 0, 0);
  pf.revents = 0;
  pr = poll(&pf, 1, 500);
  printf("  reader after writer: read %ld; poll=%d revents=%#x\n", n, pr, pf.revents);
  close(fd);
}
static void same_pipe(void) {
  printf("== sendfile from a pipe to itself ==\n");
  int p[2]; pipe(p);
  write(p[1], "abc", 3);
  long r = sendfile(p[1], p[0], 0, 3);
  printf("  r=%ld errno=%d (Linux: EINVAL)\n", r, r < 0 ? errno : 0);
  close(p[0]); close(p[1]);
}
#include <sys/ioctl.h>
#include <termios.h>
static void tty_stale(void) {
  printf("== stale terminal session (pid reuse) ==\n");
  int m = open("/dev/ptmx", O_RDWR);
  if (m < 0) { printf("  no ptmx\n"); return; }
  char *sp = ptsname(m); char spath[32]; strcpy(spath, sp);
  int pr[2]; pipe(pr);
  pid_t c1 = fork();
  if (!c1) { setsid(); int s = open(spath, O_RDWR); pid_t me = getpid(); int r = ioctl(s, TIOCSPGRP, &me); write(pr[1], &r, 4); _exit(0); }
  int r1; read(pr[0], &r1, 4);
  waitpid(c1, 0, 0);
  printf("  first session leader pid %d set the foreground (r=%d), exited and was reaped\n", c1, r1);
  pid_t c2 = -1;
  for (int k = 0; k < 300; k++) {
    pid_t c = fork();
    if (!c) {
      if (getpid() != c1) _exit(0);
      setsid(); /* a new, unrelated session that happens to get the same number */
      pause();
      _exit(7);
    }
    if (c == c1) { c2 = c; break; }
    waitpid(c, 0, 0);
  }
  if (c2 < 0) { printf("  pid %d never came back\n", c1); close(m); return; }
  usleep(200000);
  printf("  pid %d reused by a new session leader (unrelated to the terminal); closing the master\n", c2);
  close(m);
  usleep(200000);
  int st = 0;
  pid_t w = waitpid(c2, &st, WNOHANG);
  if (w == c2 && WIFSIGNALED(st)) printf("  BUG: unrelated session leader killed by signal %d (SIGHUP=1)\n", WTERMSIG(st));
  else { printf("  unrelated process still alive (w=%d)\n", w); kill(c2, SIGKILL); waitpid(c2, 0, 0); }
}
int main(int argc, char **argv) {
  mkdir("/tmp", 01777);
  mkdir(D, 0755);
  const char *w = argc > 1 ? argv[1] : "all";
  if (!strcmp(w, "all") || !strcmp(w, "src")) arena_src();
  if (!strcmp(w, "all") || !strcmp(w, "dst")) arena_dst();
  if (!strcmp(w, "all") || !strcmp(w, "fifo")) fifo_hup();
  if (!strcmp(w, "all") || !strcmp(w, "same")) same_pipe();
  if (!strcmp(w, "oob")) arena_oob();
  if (!strcmp(w, "all") || !strcmp(w, "tty")) tty_stale();
  printf("revtest done\n");
  return 0;
}
