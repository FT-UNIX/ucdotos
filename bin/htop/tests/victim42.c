// SPDX-License-Identifier: GPL-2.0-or-later
/* A process for htop's native test to find and kill: sleeps argv[1] seconds.
 * Its name (victim42) is what the test looks for in htop's Command column. */
#include <stdlib.h>
#include <unistd.h>

int main(int argc, char **argv) {
  unsigned left = argc > 1 ? (unsigned)atoi(argv[1]) : 1000;
  while (left) left = sleep(left);
  return 0;
}
