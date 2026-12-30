// SPDX-License-Identifier: GPL-2.0-or-later
/* whoami: the name of the effective user */
#include <stdio.h>
#include <unistd.h>
#include <pwd.h>
int main(void) {
  struct passwd *p = getpwuid(geteuid());
  if (!p) { fprintf(stderr, "whoami: cannot find name for user ID %u\n", geteuid()); return 1; }
  puts(p->pw_name);
  return 0;
}
