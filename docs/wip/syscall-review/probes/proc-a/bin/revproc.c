// review probes for PR #82 (not part of the PR)
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <signal.h>
#include <sched.h>
#include <sys/wait.h>
#include <sys/resource.h>
#include <sys/prctl.h>
#include <sys/ioctl.h>
#include <fcntl.h>

static pid_t run(const char *mode) {
  char *av[] = {"revproc", (char *)mode, 0};
  return spawn("/bin/revproc", av, 0, 0);
}
static int exit_of(pid_t c) { int st = -1; return waitpid(c, &st, 0) == c && WIFEXITED(st) ? WEXITSTATUS(st) : -1; }

int main(int argc, char **argv) {
  if (argc > 1 && !strcmp(argv[1], "exit0")) return 0;
  if (argc > 1 && !strcmp(argv[1], "dump")) return prctl(PR_GET_DUMPABLE);
  if (argc > 1 && !strcmp(argv[1], "nice")) {
    struct rlimit r = {RLIM_INFINITY, RLIM_INFINITY};
    if (setrlimit(RLIMIT_NICE, &r)) return 200;
    if (setgid(1000) || setuid(1000)) return 201;
    errno = 0;
    int e = setpriority(PRIO_PROCESS, 0, -5);
    printf("  [1] RLIMIT_NICE=inf, uid 1000, setpriority(-5): %d errno %d (Linux: 0)\n", e, e ? errno : 0);
    return 0;
  }
  if (argc > 1 && !strcmp(argv[1], "pd")) {
    prctl(PR_SET_PDEATHSIG, SIGTERM);
    if (setgid(1000) || setuid(1000)) return 201;
    int s = -1; prctl(PR_GET_PDEATHSIG, &s);
    printf("  [4] pdeathsig after setuid(1000): %d (Linux: 0)\n", s);
    printf("  [4b] dumpable after setuid(1000): %d (Linux: 0 with suid_dumpable=0)\n", prctl(PR_GET_DUMPABLE));
    return 0;
  }
  if (argc > 1 && !strcmp(argv[1], "seteuid")) {
    if (seteuid(1000)) return 201;
    char *av[] = {"revproc", "dump", 0};
    execve("/bin/revproc", av, environ);
    return 202;
  }
  if (argc > 2 && !strcmp(argv[1], "C")) { /* holds a pty master whose foreground group is S's; dies by pdeathsig */
    int m = open("/dev/ptmx", O_RDWR);
    int g = atoi(argv[2]);
    if (m < 0 || ioctl(m, TIOCSPGRP, &g)) { printf("  C: setup failed errno %d\n", errno); return 1; }
    prctl(PR_SET_PDEATHSIG, SIGKILL);
    pause();
    return 0;
  }
  if (argc > 1 && !strcmp(argv[1], "L")) { usleep(1500 * 1000); printf("  [6] L (pid %d): parent now %d\n", getpid(), getppid()); return 0; }
  if (argc > 1 && !strcmp(argv[1], "P")) {
    setpgid(0, 0);
    char sp[16]; snprintf(sp, sizeof sp, "%d", getppid());
    char *av[] = {"revproc", "C", sp, 0};
    pid_t c = spawn("/bin/revproc", av, 0, 0);
    usleep(100 * 1000);
    pid_t z = run("exit0");
    pid_t l = run("L");
    usleep(200 * 1000);
    printf("  [6] P %d: C %d, Z %d (zombie), L %d; S %d; P exits\n", getpid(), c, z, l, getppid());
    return 0;
  }
  if (argc > 1 && !strcmp(argv[1], "S")) {
    setpgid(0, 0);
    prctl(PR_SET_CHILD_SUBREAPER, 1);
    pid_t pp = run("P");
    for (;;) { int st; pid_t w = waitpid(-1, &st, 0); if (w < 0) break; printf("  [6] S reaped %d\n", w); }
    return 0;
  }
  setvbuf(stdout, 0, _IOLBF, 0);
  printf("revproc\n");
  if (argc > 1 && !strcmp(argv[1], "heir")) {
    pid_t s = run("S");
    int st = 0; pid_t w = waitpid(s, &st, 0);
    printf("  [6] S %d ended: w %d signaled %d sig %d\n", s, w, WIFSIGNALED(st), WIFSIGNALED(st) ? WTERMSIG(st) : 0);
    usleep(300 * 1000);
    for (int i = 2; i < 20; i++) { errno = 0; int g = getpgid(i); if (g >= 0) printf("  [6] pid %d exists, pgid %d\n", i, g); }
    pid_t n = run("L"); /* takes the lowest free slot: maybe S's */
    printf("  [6] new process %d (S was %d)\n", n, s);
    usleep(2500 * 1000);
    while ((w = waitpid(-1, &st, WNOHANG)) > 0) printf("  [6] init reaped %d\n", w);
    for (int i = 2; i < 20; i++) { errno = 0; int g = getpgid(i); if (g >= 0) printf("  [6] after: pid %d exists, pgid %d\n", i, g); }
    return 0;
  }
  exit_of(run("nice"));
  /* [2] waitid WSTOPPED|WNOHANG with only a zombie child */
  pid_t c = run("exit0");
  usleep(200 * 1000);
  siginfo_t si; memset(&si, 0x55, sizeof si);
  errno = 0;
  int r = waitid(P_ALL, 0, &si, WSTOPPED | WNOHANG);
  printf("  [2] waitid(P_ALL, WSTOPPED|WNOHANG), only a zombie child: %d errno %d (Linux: -1 ECHILD)\n", r, r ? errno : 0);
  waitpid(c, 0, 0);
  /* [3] sched_setscheduler return value when the old policy is not SCHED_OTHER */
  struct sched_param sp = {5};
  int a = sched_setscheduler(0, SCHED_FIFO, &sp);
  int b = sched_setscheduler(0, SCHED_RR, &sp);
  sp.sched_priority = 0;
  int d = sched_setscheduler(0, SCHED_OTHER, &sp);
  printf("  [3] sched_setscheduler returns %d, %d, %d (glibc/Linux: 0 0 0)\n", a, b, d);
  exit_of(run("pd"));
  printf("  [5] dumpable after seteuid(1000)+exec (uid 0, euid 1000): %d (Linux: 0)\n", exit_of(run("seteuid")));
  printf("revproc: done\n");
  return 0;
}
