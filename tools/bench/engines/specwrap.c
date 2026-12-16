// SPDX-License-Identifier: GPL-2.0-or-later
/* specwrap: run a command with the processor's indirect branch speculation set the way
 * Chromium sets it for its renderer processes on Linux, so that Node can be measured
 * under the same condition. A native Linux tool for the engine comparison, not part of
 * the system.
 *
 *   cc -O2 -o build-engines/specwrap tools/bench/engines/specwrap.c
 *   build-engines/specwrap [ib|ssb|both|show] command args...
 *
 * ib:   prctl(PR_SET_SPECULATION_CTRL, PR_SPEC_INDIRECT_BRANCH, PR_SPEC_FORCE_DISABLE)
 *       /proc/PID/status then says "SpeculationIndirectBranch: conditional force disabled",
 *       which is what a Chromium 158 renderer shows on this machine.
 * ssb:  the same for PR_SPEC_STORE_BYPASS (a renderer here does NOT have this; for contrast).
 * show: change nothing, print the current state and run the command.
 * The setting is inherited by the command and its children. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/prctl.h>
#include <linux/prctl.h>

static void show(const char *when) {
  FILE *f = fopen("/proc/self/status", "r");
  char line[256];
  if (!f) return;
  while (fgets(line, sizeof line, f))
    if (strstr(line, "Speculation")) fprintf(stderr, "specwrap %s: %s", when, line);
  fclose(f);
}

int main(int argc, char **argv) {
  if (argc < 3) { fprintf(stderr, "usage: specwrap ib|ssb|both|show command args...\n"); return 2; }
  const char *mode = argv[1];
  int verbose = getenv("SPECWRAP_VERBOSE") != 0;
  if (!strcmp(mode, "ib") || !strcmp(mode, "both"))
    if (prctl(PR_SET_SPECULATION_CTRL, PR_SPEC_INDIRECT_BRANCH, PR_SPEC_FORCE_DISABLE, 0, 0)) perror("specwrap: indirect branch");
  if (!strcmp(mode, "ssb") || !strcmp(mode, "both"))
    if (prctl(PR_SET_SPECULATION_CTRL, PR_SPEC_STORE_BYPASS, PR_SPEC_FORCE_DISABLE, 0, 0)) perror("specwrap: store bypass");
  if (verbose || !strcmp(mode, "show")) show(mode);
  execvp(argv[2], argv + 2);
  perror("specwrap: exec");
  return 127;
}
