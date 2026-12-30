// SPDX-License-Identifier: GPL-2.0-or-later
/* vibench: vi's load and edit costs, for the line storage variants. vi reads ex commands from a
 * pipe when it has no terminal. Prints {"results":[...]} like sysbench --json.
 * Time rows (ms, best of the repetitions, from spawn to exit):
 *   load_big     open a 2.6 MB file of 400,000 lines and quit
 *   load_small   open a 2,000-line file and quit
 *   append_100k  append one character to each of 100,000 lines (:%s/$/x/) and quit
 *   longins      grow one line by 64 bytes 400 times (:1s/$/.../) and quit
 * Peak rows (pages of 64 KiB, vi's memory after the commands: a wasm memory never shrinks, so
 * this is its high-water mark): the commands go through a pipe that stays open, and the size
 * is read once vi waits for more input. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <time.h>
#include <spawn.h>
#include <sys/wait.h>
#include <sys/syscall.h>

extern char **environ;
static double now_ms(void) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return ts.tv_sec * 1e3 + ts.tv_nsec / 1e6; }

static void make_file(const char *path, int lines) {
  FILE *f = fopen(path, "w");
  for (int i = 1; i <= lines; i++) fprintf(f, "%d\n", i);
  fclose(f);
}
static char cmds[65536];
static int spawn_vi(const char *file, int in, pid_t *pid) {
  posix_spawn_file_actions_t fa;
  posix_spawn_file_actions_init(&fa);
  posix_spawn_file_actions_adddup2(&fa, in, 0);
  posix_spawn_file_actions_addopen(&fa, 1, "/dev/null", O_WRONLY, 0);
  posix_spawn_file_actions_addopen(&fa, 2, "/dev/null", O_WRONLY, 0);
  char *argv[] = {"vi", (char *)file, NULL};
  int r = posix_spawn(pid, "/bin/vi", &fa, NULL, argv, environ);
  posix_spawn_file_actions_destroy(&fa);
  return r;
}
static double run_timed(const char *file, const char *c) { /* commands from a file, then EOF */
  int fd = open("/tmp/vb_cmds", O_WRONLY | O_CREAT | O_TRUNC, 0644);
  write(fd, c, strlen(c)); close(fd);
  int in = open("/tmp/vb_cmds", O_RDONLY);
  pid_t pid; int st;
  double t0 = now_ms();
  if (spawn_vi(file, in, &pid)) { perror("spawn"); exit(1); }
  close(in);
  waitpid(pid, &st, 0);
  return now_ms() - t0;
}
static unsigned peak(const char *file, const char *c) { /* commands through a pipe kept open */
  int p[2]; pipe(p);
  pid_t pid; int st;
  if (spawn_vi(file, p[0], &pid)) { perror("spawn"); exit(1); }
  close(p[0]);
  write(p[1], c, strlen(c));
  unsigned pages = 0;
  for (int tries = 0; tries < 200000; tries++) {
    struct procinfo pi; int found = 0;
    for (int i = 0; __syscall2(SYS_procinfo, i, &pi) == 0; i++)
      if (pi.pid == pid) { found = 1; if (pi.state == 3) pages = pi.mem_pages; break; }
    if (!found || pages) break;
    usleep(1000);
  }
  write(p[1], "q!\n", 3); close(p[1]);
  waitpid(pid, &st, 0);
  return pages;
}
static double best(const char *file, const char *c, int reps) {
  double b = 1e300;
  for (int i = 0; i < reps; i++) { double t = run_timed(file, c); if (t < b) b = t; }
  return b;
}
int main(void) {
  make_file("/tmp/vb_big", 400000);
  make_file("/tmp/vb_small", 2000);
  make_file("/tmp/vb_100k", 100000);
  char *p = cmds;
  for (int i = 0; i < 400; i++) p += sprintf(p, "1s/$/................................................................/\n");
  strcpy(p, "q!\n");
  static char longins_peak[65536]; memcpy(longins_peak, cmds, p - cmds); longins_peak[p - cmds] = 0;
  printf("{\"results\":[");
  printf("{\"name\":\"load_big\",\"unit\":\"ms\",\"value\":%.3f},", best("/tmp/vb_big", "q!\n", 5));
  printf("{\"name\":\"load_small\",\"unit\":\"ms\",\"value\":%.3f},", best("/tmp/vb_small", "q!\n", 9));
  printf("{\"name\":\"append_100k\",\"unit\":\"ms\",\"value\":%.3f},", best("/tmp/vb_100k", "%s/$/x/\nq!\n", 5));
  printf("{\"name\":\"longins\",\"unit\":\"ms\",\"value\":%.3f},", best("/tmp/vb_small", cmds, 5));
  printf("{\"name\":\"peak_load_big\",\"unit\":\"pages\",\"value\":%u},", peak("/tmp/vb_big", ""));
  printf("{\"name\":\"peak_load_small\",\"unit\":\"pages\",\"value\":%u},", peak("/tmp/vb_small", ""));
  printf("{\"name\":\"peak_append_100k\",\"unit\":\"pages\",\"value\":%u},", peak("/tmp/vb_100k", "%s/$/x/\n"));
  printf("{\"name\":\"peak_longins\",\"unit\":\"pages\",\"value\":%u}", peak("/tmp/vb_small", longins_peak));
  printf("]}\n");
  unlink("/tmp/vb_big"); unlink("/tmp/vb_small"); unlink("/tmp/vb_100k"); unlink("/tmp/vb_cmds");
  return 0;
}
