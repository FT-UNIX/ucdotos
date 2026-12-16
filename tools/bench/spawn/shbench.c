// SPDX-License-Identifier: GPL-2.0-or-later
/* shbench: time the shell. Rows (wall clock, best and median of RUNS, in ms):
 *   sh_loop   /bin/sh -c 'i=0; while [ $i -lt 20000 ]; do i=$((i+1)); done'  (the shell's own work:
 *             parsing, expansion, arithmetic, the test builtin; no process is started)
 *   sh_case   a loop over a case statement with eight patterns (a switch inside the shell)
 *   sh_start  /bin/sh -c :  (start and exit of a shell), per start, best of 20 per run
 * Prints {"results":[...]} as sysbench does. A tool for timing, not part of the system: copy it
 * to bin/ in a private tree. */
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>
#include <sys/wait.h>
static double now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }
static double run(char **argv) {
  int st; double t0 = now_ms();
  int pid = spawn("/bin/sh", argv, 0, 0);
  if (pid <= 0 || waitpid(pid, &st, 0) != pid) return -1;
  return now_ms() - t0;
}
static int cmp(const void *a, const void *b) { double x = *(const double *)a, y = *(const double *)b; return x < y ? -1 : x > y; }
int main(int argc, char **argv) {
  int runs = argc > 1 ? atoi(argv[1]) : 5;
  char *loop[] = {"sh", "-c", "i=0; while [ $i -lt 20000 ]; do i=$((i+1)); done", 0};
  char *cs[] = {"sh", "-c", "i=0; while [ $i -lt 10000 ]; do case $((i % 8)) in 0) a=0;; 1) a=1;; 2) a=2;; 3) a=3;; 4) a=4;; 5) a=5;; 6) a=6;; *) a=7;; esac; i=$((i+1)); done", 0};
  char *st[] = {"sh", "-c", ":", 0};
  double v[3][64];
  if (runs > 64) runs = 64;
  for (int r = 0; r < runs; r++) {
    v[0][r] = run(loop); v[1][r] = run(cs);
    double b = 1e9; for (int k = 0; k < 20; k++) { double x = run(st); if (x < b) b = x; } v[2][r] = b;
  }
  const char *names[] = {"sh_loop", "sh_case", "sh_start"};
  printf("{\"results\": [");
  for (int k = 0; k < 3; k++) {
    qsort(v[k], runs, sizeof v[k][0], cmp);
    printf("%s{\"name\": \"%s\", \"unit\": \"ms\", \"value\": %.3f, \"median\": %.3f}", k ? ", " : "", names[k], v[k][0], v[k][runs / 2]);
  }
  printf("]}\n");
  return 0;
}
