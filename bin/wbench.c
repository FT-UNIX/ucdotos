// SPDX-License-Identifier: GPL-2.0-or-later
/* wbench: the cost of growing files and of socket traffic, for the kernel memory variants.
 * Prints {"results":[{name, unit, value}...]} like sysbench --json (best of the repetitions).
 *   grow32m   ms to write a new 32 MiB file in 4 KiB writes (the file block grows all the way)
 *   append64  ns per 64-byte write to a file that grows to 4 MiB
 *   sock64k   ms to send 64 MiB through a new Unix socket connection in 64 KiB writes and read it back
 *   sockconn  us to connect, send 8 bytes each way and close (a connection's whole life), 2000 times
 *   read4k    us per 4 KiB read of an 8 MiB file (sequential, whole file, 8 passes)
 *   read64    ns per 64-byte read of the same file (64 KiB of it, 64 passes)
 *   spawn_big   us to start /bin/apt --version and wait for it (a program above 256 KiB), 50 times
 *   spawn_true  us to start /bin/true and wait for it, 50 times
 * wbench spawn: only spawn_true and spawn_sh (sh -c :); wbench filespawn: the same right after one
 * new 32 MiB file is written and removed (an arena dropped or kept as spare during the starts). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <time.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <spawn.h>
#include <sys/wait.h>
extern char **environ;

static double now_us(void) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return ts.tv_sec * 1e6 + ts.tv_nsec / 1e3; }
static char buf[65536];

static double __attribute__((noinline)) grow32m(void) {
  unlink("/tmp/wb");
  double t0 = now_us();
  int fd = open("/tmp/wb", O_WRONLY | O_CREAT | O_TRUNC, 0644);
  for (int i = 0; i < 8192; i++) write(fd, buf, 4096);
  close(fd);
  double t = now_us() - t0;
  unlink("/tmp/wb");
  return t / 1000;
}
static double __attribute__((noinline)) append64(void) {
  unlink("/tmp/wb");
  int fd = open("/tmp/wb", O_WRONLY | O_CREAT | O_TRUNC, 0644);
  double t0 = now_us();
  for (int i = 0; i < 65536; i++) write(fd, buf, 64);
  double t = now_us() - t0;
  close(fd); unlink("/tmp/wb");
  return t * 1000 / 65536;
}
static int lfd;
static void conn(int *c, int *s) {
  struct sockaddr_un a = {0}; a.sun_family = AF_UNIX; strcpy(a.sun_path, "/tmp/wb.sock");
  *c = socket(AF_UNIX, SOCK_STREAM, 0);
  if (connect(*c, (struct sockaddr *)&a, sizeof a) < 0) { perror("connect"); exit(1); }
  *s = accept(lfd, 0, 0);
}
static double __attribute__((noinline)) sock64k(void) {
  int c, s;
  double t0 = now_us();
  conn(&c, &s);
  for (int i = 0; i < 1024; i++) { /* 64 MiB: write 64 KiB, read it back on the other end */
    long n = 0; while (n < 65536) { long w = write(c, buf + n, 65536 - n); if (w <= 0) exit(2); n += w; }
    n = 0; while (n < 65536) { long r = read(s, buf + n, 65536 - n); if (r <= 0) exit(3); n += r; }
  }
  close(c); close(s);
  return (now_us() - t0) / 1000;
}
static double __attribute__((noinline)) sockconn(void) {
  double t0 = now_us();
  for (int i = 0; i < 2000; i++) {
    int c, s; char b[8] = "abcdefg";
    conn(&c, &s);
    write(c, b, 8); read(s, b, 8); write(s, b, 8); read(c, b, 8);
    close(c); close(s);
  }
  return (now_us() - t0) / 2000;
}
static int rfd;
static double __attribute__((noinline)) read4k(void) {
  double t0 = now_us();
  for (int p = 0; p < 8; p++) { lseek(rfd, 0, SEEK_SET); for (int i = 0; i < 2048; i++) read(rfd, buf, 4096); }
  return (now_us() - t0) / (8 * 2048);
}
static double __attribute__((noinline)) read64(void) {
  double t0 = now_us();
  for (int p = 0; p < 64; p++) { lseek(rfd, 0, SEEK_SET); for (int i = 0; i < 1024; i++) read(rfd, buf, 64); }
  return (now_us() - t0) * 1000 / (64 * 1024);
}
static double spawn50(const char *path, char *arg) {
  posix_spawn_file_actions_t fa; posix_spawn_file_actions_init(&fa);
  posix_spawn_file_actions_addopen(&fa, 1, "/dev/null", O_WRONLY, 0);
  char *argv[] = {(char *)path, arg, NULL};
  double t0 = now_us();
  for (int i = 0; i < 50; i++) { pid_t p; int st; if (posix_spawn(&p, path, &fa, NULL, argv, environ)) exit(4); waitpid(p, &st, 0); }
  posix_spawn_file_actions_destroy(&fa);
  return (now_us() - t0) / 50;
}
static double __attribute__((noinline)) spawn_big(void) { return spawn50("/bin/apt", "--version"); }
static double __attribute__((noinline)) spawn_true(void) { return spawn50("/bin/true", NULL); }
static char *sharg[] = {"/bin/sh", "-c", ":", NULL};
static double __attribute__((noinline)) spawn_sh(void) {
  double t0 = now_us();
  for (int i = 0; i < 50; i++) { pid_t p; int st; if (posix_spawn(&p, "/bin/sh", NULL, NULL, sharg, environ)) exit(4); waitpid(p, &st, 0); }
  return (now_us() - t0) / 50;
}
static double best(double (*f)(void), int reps) {
  double b = 1e300;
  for (int i = 0; i < reps; i++) { double t = f(); if (t < b) b = t; }
  return b;
}
int main(int argc, char **argv) {
  if (argc > 1 && (!strcmp(argv[1], "spawn") || !strcmp(argv[1], "filespawn"))) {
    if (argv[1][0] == 'f') grow32m(); /* writes and removes one 32 MiB file */
    printf("{\"results\":[{\"name\":\"spawn_true\",\"unit\":\"us\",\"value\":%.3f},", best(spawn_true, 5));
    printf("{\"name\":\"spawn_sh\",\"unit\":\"us\",\"value\":%.3f}]}\n", best(spawn_sh, 5));
    return 0;
  }
  unlink("/tmp/wb.sock");
  struct sockaddr_un a = {0}; a.sun_family = AF_UNIX; strcpy(a.sun_path, "/tmp/wb.sock");
  lfd = socket(AF_UNIX, SOCK_STREAM, 0);
  if (bind(lfd, (struct sockaddr *)&a, sizeof a) < 0 || listen(lfd, 4) < 0) { perror("bind"); return 1; }
  { int fd = open("/tmp/wbr", O_WRONLY | O_CREAT | O_TRUNC, 0644); for (int i = 0; i < 128; i++) write(fd, buf, 65536); close(fd); }
  rfd = open("/tmp/wbr", O_RDONLY);
  printf("{\"results\":[");
  printf("{\"name\":\"grow32m\",\"unit\":\"ms\",\"value\":%.3f},", best(grow32m, 5));
  printf("{\"name\":\"append64\",\"unit\":\"ns\",\"value\":%.3f},", best(append64, 5));
  printf("{\"name\":\"sock64k\",\"unit\":\"ms\",\"value\":%.3f},", best(sock64k, 5));
  printf("{\"name\":\"sockconn\",\"unit\":\"us\",\"value\":%.3f},", best(sockconn, 5));
  printf("{\"name\":\"read4k\",\"unit\":\"us\",\"value\":%.3f},", best(read4k, 5));
  printf("{\"name\":\"read64\",\"unit\":\"ns\",\"value\":%.3f},", best(read64, 5));
  printf("{\"name\":\"spawn_big\",\"unit\":\"us\",\"value\":%.3f},", best(spawn_big, 5));
  printf("{\"name\":\"spawn_true\",\"unit\":\"us\",\"value\":%.3f}", best(spawn_true, 5));
  printf("]}\n");
  unlink("/tmp/wb.sock"); close(rfd); unlink("/tmp/wbr");
  return 0;
}
