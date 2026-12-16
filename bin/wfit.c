// SPDX-License-Identifier: GPL-2.0-or-later
/* wfit: micro rows for the WASM-fit audit (opt session copy only, not for the tree).
 * Prints "row value unit" lines. "wfit echo" is the ping-pong partner. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <signal.h>
#include <sys/syscall.h>

static double now_us(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e6 + t.tv_nsec / 1e3; }
extern char **environ;

static pid_t run(const char *path, char *const *argv, int in, int out) {
  posix_spawn_file_actions_t fa; posix_spawn_file_actions_init(&fa);
  if (in >= 0) posix_spawn_file_actions_adddup2(&fa, in, 0);
  if (out >= 0) posix_spawn_file_actions_adddup2(&fa, out, 1);
  pid_t p; int r = posix_spawn(&p, path, &fa, NULL, argv, environ);
  posix_spawn_file_actions_destroy(&fa);
  return r ? -1 : p;
}

static void spawnrow(const char *row, const char *path, int n) {
  char *argv[] = { (char *)path, NULL };
  double t0 = now_us();
  for (int i = 0; i < n; i++) { pid_t p = run(path, argv, -1, -1); if (p < 0) { printf("%s failed\n", row); return; } waitpid(p, NULL, 0); }
  printf("%s %.1f us\n", row, (now_us() - t0) / n);
}

int main(int argc, char **argv) {
  if (argc > 3 && !strcmp(argv[1], "stall")) {
    /* compute about MS ms between two cheap calls, COUNT times: how long the tab is held depends on the kernel's slice check */
    double ms = atof(argv[2]); int count = atoi(argv[3]); volatile unsigned long k = 0;
    unsigned long n = 100000; double t = now_us(); for (unsigned long i = 0; i < n; i++) k += i * i; t = now_us() - t;
    unsigned long per = (unsigned long)(n * (ms * 1000) / (t > 1 ? t : 1));
    double t0 = now_us(); for (int c = 0; c < count; c++) { for (unsigned long i = 0; i < per; i++) k += i * i; getppid(); }
    printf("stall_run %.0f ms for %d x %.1f ms\n", (now_us() - t0) / 1000, count, ms); return 0;
  }
  if (argc > 1 && !strcmp(argv[1], "echo")) { char c; while (read(0, &c, 1) == 1) write(1, &c, 1); return 0; }
  setvbuf(stdout, NULL, _IONBF, 0);
  double t0, d;
  struct timespec one = {0, 1};
  t0 = now_us(); for (int i = 0; i < 500; i++) nanosleep(&one, NULL); printf("sleep_1ns %.1f us\n", (now_us() - t0) / 500);
  t0 = now_us(); for (int i = 0; i < 200; i++) usleep(100); printf("usleep_100 %.1f us\n", (now_us() - t0) / 200);
  t0 = now_us(); for (int i = 0; i < 100; i++) usleep(1000); printf("usleep_1000 %.1f us\n", (now_us() - t0) / 100);
  t0 = now_us(); for (int i = 0; i < 100000; i++) __syscall0(SYS_sched_yield); printf("sched_yield %.1f ns\n", (now_us() - t0) / 100);
  t0 = now_us(); for (int i = 0; i < 1000000; i++) getppid(); printf("getppid %.1f ns\n", (now_us() - t0) / 1000);
  d = 1e9; { double a = now_us(); for (int i = 0; i < 200000; i++) { double b = now_us(); if (b > a && b - a < d) d = b - a; a = b; } } printf("clock_step %.2f us\n", d);
  { int a[2], b[2]; pipe(a); pipe(b); char *av[] = { "/bin/wfit", "echo", NULL };
    pid_t p = run("/bin/wfit", av, a[0], b[1]); close(a[0]); close(b[1]);
    char c = 'x'; for (int i = 0; i < 50; i++) { write(a[1], &c, 1); read(b[0], &c, 1); }
    t0 = now_us(); for (int i = 0; i < 2000; i++) { write(a[1], &c, 1); read(b[0], &c, 1); }
    printf("pipe_rtt %.1f us\n", (now_us() - t0) / 2000); kill(p, SIGKILL); waitpid(p, NULL, 0); close(a[1]); close(b[0]); }
  { int in = open("/bin/true", O_RDONLY), out = open("/tmp/true", O_WRONLY | O_CREAT | O_TRUNC, 0755); char buf[8192]; ssize_t n;
    while ((n = read(in, buf, sizeof buf)) > 0) write(out, buf, n); close(in); close(out); }
  spawnrow("spawn_true_image", "/bin/true", 5); spawnrow("spawn_true_image", "/bin/true", 200);
  spawnrow("spawn_true_tmp", "/tmp/true", 5); spawnrow("spawn_true_tmp", "/tmp/true", 200);
  { int pp[2]; pipe(pp); char *av[] = { "/bin/seq", "100000", NULL }; t0 = now_us();
    pid_t p = run("/bin/seq", av, -1, pp[1]); close(pp[1]); static char buf[65536]; long tot = 0, reads = 0; ssize_t n;
    while ((n = read(pp[0], buf, sizeof buf)) > 0) { tot += n; reads++; } waitpid(p, NULL, 0);
    printf("seq100k_pipe %.1f ms\nseq100k_reads %ld n\nseq100k_bytes %ld n\n", (now_us() - t0) / 1000, reads, tot); close(pp[0]); }
  { int nul = open("/dev/null", O_WRONLY); char *av[] = { "/bin/seq", "100000", NULL }; t0 = now_us();
    pid_t p = run("/bin/seq", av, -1, nul); waitpid(p, NULL, 0); printf("seq100k_null %.1f ms\n", (now_us() - t0) / 1000); close(nul); }
  { static char s[4096]; memset(s, 'a', 4095); volatile size_t k = 0; t0 = now_us(); for (int i = 0; i < 20000; i++) k += strlen(s); printf("strlen_4k %.2f us\n", (now_us() - t0) / 20000);
    t0 = now_us(); for (int i = 0; i < 20000; i++) k += (size_t)memchr(s, 'b', 4096); printf("memchr_4k %.2f us\n", (now_us() - t0) / 20000); }
  { t0 = now_us(); void *p[256] = {0}; unsigned r = 1; for (int i = 0; i < 200000; i++) { r = r * 1103515245 + 12345; int j = (r >> 8) & 255; free(p[j]); p[j] = malloc(16 + ((r >> 16) & 1023)); }
    printf("malloc_churn %.1f ns\n", (now_us() - t0) / 200); }
  printf("wfit done\n");
  return 0;
}
