// SPDX-License-Identifier: GPL-2.0-or-later
/* id [-u | -g | -G] [-n] [-r] [user]: user and group ids, as POSIX describes */
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <pwd.h>
#include <grp.h>
static const char *uname_of(unsigned u) { struct passwd *p = getpwuid(u); return p ? p->pw_name : NULL; }
static const char *gname_of(unsigned g) { struct group *r = getgrgid(g); return r ? r->gr_name : NULL; }
static void put(unsigned id, const char *name, int names) {
  if (names && name) fputs(name, stdout); else printf("%u", id);
}
int main(int argc, char **argv) {
  int mode = 0, names = 0, real = 0, i = 1;
  for (; i < argc && argv[i][0] == '-' && argv[i][1]; i++)
    for (const char *o = argv[i] + 1; *o; o++) {
      if (*o == 'u' || *o == 'g' || *o == 'G') mode = *o;
      else if (*o == 'n') names = 1;
      else if (*o == 'r') real = 1;
      else { fprintf(stderr, "usage: id [-u | -g | -G] [-n] [-r] [user]\n"); return 1; }
    }
  unsigned uid, euid, gid, egid, groups[16];
  int ng;
  if (i < argc) { /* someone else: from the user database */
    struct passwd *p = getpwnam(argv[i]);
    if (!p) { fprintf(stderr, "id: '%s': no such user\n", argv[i]); return 1; }
    uid = euid = p->pw_uid; gid = egid = p->pw_gid;
    ng = 16;
    if (getgrouplist(p->pw_name, p->pw_gid, groups, &ng) < 0) ng = 16;
  } else {
    uid = getuid(); euid = geteuid(); gid = getgid(); egid = getegid();
    ng = getgroups(16, groups);
    if (ng < 0) ng = 0;
  }
  if (mode == 'u') { put(real ? uid : euid, uname_of(real ? uid : euid), names); putchar('\n'); return 0; }
  if (mode == 'g') { put(real ? gid : egid, gname_of(real ? gid : egid), names); putchar('\n'); return 0; }
  if (mode == 'G') {
    put(egid, gname_of(egid), names);
    for (int k = 0; k < ng; k++) if (groups[k] != egid) { putchar(' '); put(groups[k], gname_of(groups[k]), names); }
    putchar('\n');
    return 0;
  }
  const char *n;
  printf("uid=%u", uid); if ((n = uname_of(uid))) printf("(%s)", n);
  printf(" gid=%u", gid); if ((n = gname_of(gid))) printf("(%s)", n);
  if (euid != uid) { printf(" euid=%u", euid); if ((n = uname_of(euid))) printf("(%s)", n); }
  if (egid != gid) { printf(" egid=%u", egid); if ((n = gname_of(egid))) printf("(%s)", n); }
  if (ng > 0) {
    printf(" groups=");
    for (int k = 0; k < ng; k++) { printf("%s%u", k ? "," : "", groups[k]); if ((n = gname_of(groups[k]))) printf("(%s)", n); }
  }
  putchar('\n');
  return 0;
}
