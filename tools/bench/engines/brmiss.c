// SPDX-License-Identifier: GPL-2.0-or-later
/* brmiss: run a command and count the branches it executes and the ones the processor
 * predicted wrongly (user space only, all its threads), using the Linux perf counters
 * directly. A native tool for the engine comparison, not part of the system.
 *
 *   cc -O2 -o build-engines/brmiss tools/bench/engines/brmiss.c
 *   build-engines/brmiss command args...          prints "brmiss: branches N misses M" on stderr
 *   build-engines/specwrap ib build-engines/brmiss command args...
 *
 * Run the same program twice with different amounts of work and subtract: what is left is
 * the work's own count (see brmiss.mjs). Needs /proc/sys/kernel/perf_event_paranoid <= 2. */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <linux/perf_event.h>

static int counter(unsigned long long config) {
  struct perf_event_attr a;
  memset(&a, 0, sizeof a);
  a.type = PERF_TYPE_HARDWARE;
  a.size = sizeof a;
  a.config = config;
  a.disabled = 1;
  a.inherit = 1;          /* threads and children too */
  a.enable_on_exec = 1;   /* start counting when the command starts */
  a.exclude_kernel = 1;
  a.exclude_hv = 1;
  return (int)syscall(SYS_perf_event_open, &a, 0, -1, -1, 0);
}
int main(int argc, char **argv) {
  if (argc < 2) { fprintf(stderr, "usage: brmiss command args...\n"); return 2; }
  int b = counter(PERF_COUNT_HW_BRANCH_INSTRUCTIONS), m = counter(PERF_COUNT_HW_BRANCH_MISSES);
  if (b < 0 || m < 0) { perror("brmiss: perf_event_open"); return 126; }
  pid_t pid = fork();
  if (pid == 0) { execvp(argv[1], argv + 1); perror("brmiss: exec"); _exit(127); }
  int st;
  waitpid(pid, &st, 0);
  /* the counters are inherited by the command and all its threads; their totals come
   * back to these two when they end */
  unsigned long long nb = 0, nm = 0;
  if (read(b, &nb, 8) != 8 || read(m, &nm, 8) != 8) perror("brmiss: read");
  fprintf(stderr, "brmiss: branches %llu misses %llu\n", nb, nm);
  return WIFEXITED(st) ? WEXITSTATUS(st) : 1;
}
