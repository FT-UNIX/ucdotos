// re-review probes for PR #82 fixes (not part of the PR)
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <signal.h>
#include <fcntl.h>
#include <sys/wait.h>
#include <sys/resource.h>
#include <sys/prctl.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/syscall.h>

struct r64 { unsigned long long cur, max; };
static long pl(int res, struct r64 *nw, struct r64 *old) { return __syscall4(SYS_prlimit64, 0, res, nw, old); }
static pid_t run(const char *mode, const char *arg) {
  char *av[] = {"rv82x", (char *)mode, (char *)arg, 0};
  return spawn("/bin/rv82x", av, 0, 0);
}
static int exit_of(pid_t c) { int st = -1; return waitpid(c, &st, 0) == c ? (WIFEXITED(st) ? WEXITSTATUS(st) : 1000 + WTERMSIG(st)) : -1; }

static const char *cname[] = {"setreuid(1000,-1) ruid only", "setresuid(-1,-1,-1)", "setfsuid(1000)",
  "setegid(1000)", "setfsgid(1000)", "setgroups", "setresgid(1000,-1,-1) rgid only", "setuid(0) no change"};
static int cred_child(int k) {
  prctl(PR_SET_PDEATHSIG, SIGTERM);
  prctl(PR_SET_DUMPABLE, 1);
  long r = 0;
  switch (k) {
  case 0: r = setreuid(1000, -1); break;
  case 1: r = setresuid(-1, -1, -1); break;
  case 2: r = __syscall1(SYS_setfsuid, 1000); break;
  case 3: r = setegid(1000); break;
  case 4: r = __syscall1(SYS_setfsgid, 1000); break;
  case 5: { gid_t g[1] = {5}; r = setgroups(1, g); break; }
  case 6: r = setresgid(1000, -1, -1); break;
  case 7: r = setuid(0); break;
  }
  int s = -1; prctl(PR_GET_PDEATHSIG, &s);
  printf("  creds %-32s r %ld: pdeathsig %d dumpable %d\n", cname[k], r, s, prctl(PR_GET_DUMPABLE));
  return 0;
}
static void creds(void) {
  for (int k = 0; k < 8; k++) { char a[4]; snprintf(a, sizeof a, "%d", k); exit_of(run("cred", a)); }
}

static void limits(void) {
  struct r64 o, n;
  unsigned long long vals[][2] = {
    {5ull << 30, ~0ull}, {0xffffffffull, ~0ull}, {0xfffffffeull, 0xffffffffull}, {3ull << 30, ~0ull},
    {1ull << 32, (1ull << 32) + 1}, {(1ull << 33), (1ull << 32)} /* cur > max in 64 bits */, {~0ull - 1, ~0ull}};
  for (int k = 0; k < 7; k++) {
    n.cur = vals[k][0]; n.max = vals[k][1];
    long r = pl(RLIMIT_FSIZE, &n, 0);
    o.cur = o.max = 0x1234;
    pl(RLIMIT_FSIZE, 0, &o);
    printf("  prlimit64 FSIZE set {%llx,%llx}: %ld -> {%llx,%llx}\n", n.cur, n.max, r, o.cur, o.max);
  }
  n.cur = 10; n.max = (1ull << 32) + 5;
  printf("  prlimit64 NOFILE max 2^32+5: %ld (Linux 64-bit: -EPERM)\n", pl(RLIMIT_NOFILE, &n, 0));
  /* raw 32-bit getrlimit/setrlimit */
  unsigned rl[2] = {0xfffffffe, 0xffffffff};
  long r = __syscall2(SYS_setrlimit, RLIMIT_FSIZE, rl);
  unsigned g[2] = {0, 0};
  __syscall2(SYS_getrlimit, RLIMIT_FSIZE, g);
  pl(RLIMIT_FSIZE, 0, &o);
  printf("  raw setrlimit {fffffffe,ffffffff}: %ld -> raw {%x,%x} prlimit64 {%llx,%llx}\n", r, g[0], g[1], o.cur, o.max);
  /* stack */
  pl(RLIMIT_STACK, 0, &o);
  printf("  STACK now {%llx,%llx}\n", o.cur, o.max);
}

static int stack_child(void) {
  struct r64 n = {256 << 10, 512 << 10};
  long r = pl(RLIMIT_STACK, &n, 0);
  setgid(1000); setuid(1000);
  char *av[] = {"rv82x", "stk", 0};
  printf("  set STACK {256K,512K}: %ld; uid %d exec:\n", r, getuid());
  execve("/bin/rv82x", av, environ);
  return 9;
}
static void stackexec(void) { exit_of(run("stkset", 0)); }

static void waits(void) {
  pid_t z = run("exit0", 0);
  pid_t s = run("sleep", 0);
  usleep(200 * 1000);
  kill(s, SIGSTOP);
  usleep(100 * 1000);
  siginfo_t si;
  memset(&si, 0, sizeof si); errno = 0;
  int r = waitid(P_PID, z, &si, WSTOPPED | WCONTINUED | WNOHANG);
  printf("  waitid(P_PID zombie, WSTOPPED|WCONTINUED|WNOHANG): %d errno %d (Linux -1 ECHILD)\n", r, r ? errno : 0);
  memset(&si, 0, sizeof si); errno = 0;
  r = waitid(P_ALL, 0, &si, WCONTINUED | WNOHANG);
  printf("  waitid(P_ALL, WCONTINUED|WNOHANG) zombie+stopped: %d errno %d pid %d (Linux 0, pid 0)\n", r, r ? errno : 0, si.si_pid);
  memset(&si, 0, sizeof si); errno = 0;
  r = waitid(P_ALL, 0, &si, WSTOPPED | WCONTINUED | WNOHANG);
  printf("  waitid(P_ALL, WSTOPPED|WCONTINUED|WNOHANG): %d pid %d code %d (Linux 0, stopped pid %d, code 5)\n", r, si.si_pid, si.si_code, s);
  kill(s, SIGCONT);
  usleep(100 * 1000);
  memset(&si, 0, sizeof si);
  r = waitid(P_ALL, 0, &si, WCONTINUED | WNOHANG);
  printf("  waitid(WCONTINUED|WNOHANG) after SIGCONT: %d pid %d code %d (Linux code 6)\n", r, si.si_pid, si.si_code);
  int st;
  printf("  wait4 zombie: %d (want %d)\n", waitpid(z, &st, 0), z);
  kill(s, SIGKILL);
  waitpid(s, &st, 0);
}

/* heir variants: S subreaper -> P -> {C (pdeathsig KILL, ptmx with fg pgrp G), members of G}; P exits */
static int child_mode(int argc, char **argv) {
  const char *m = argv[1];
  if (!strcmp(m, "exit0")) return 0;
  if (!strcmp(m, "cred")) return cred_child(atoi(argv[2]));
  if (!strcmp(m, "stkset")) return stack_child();
  if (!strcmp(m, "sleep")) { for (;;) pause(); }
  if (!strcmp(m, "stk")) { struct r64 o; pl(RLIMIT_STACK, 0, &o); printf("  after exec as uid %d: STACK {%llx,%llx}\n", getuid(), o.cur, o.max); return 0; }
  if (!strcmp(m, "C")) {
    int fd = open("/dev/ptmx", O_RDWR);
    int g = atoi(argv[2]);
    if (fd < 0 || ioctl(fd, TIOCSPGRP, &g)) { printf("  C: setup failed errno %d\n", errno); return 1; }
    prctl(PR_SET_PDEATHSIG, SIGKILL);
    pause();
    return 0;
  }
  if (!strcmp(m, "Cchain")) { /* pdeathsig KILL, with a child G that also has pdeathsig KILL */
    prctl(PR_SET_PDEATHSIG, SIGKILL);
    run("G", 0);
    pause();
    return 0;
  }
  if (!strcmp(m, "G")) { prctl(PR_SET_PDEATHSIG, SIGKILL); pause(); return 0; }
  if (!strcmp(m, "member")) { setpgid(0, atoi(argv[2])); pause(); return 0; }
  if (!strcmp(m, "Psib")) { /* sibling variant: the hangup kills a sibling group, not S */
    setpgid(0, 0);
    pid_t l = run("sleep", 0);
    setpgid(l, l);
    char gs[16]; snprintf(gs, sizeof gs, "%d", l);
    pid_t l2 = run("member", gs);
    usleep(100 * 1000);
    pid_t c = run("C", gs);
    pid_t z = run("exit0", 0);
    usleep(200 * 1000);
    printf("  P %d: siblings L %d L2 %d in group %d, C %d, Z %d; P exits\n", getpid(), l, l2, l, c, z);
    return 0;
  }
  if (!strcmp(m, "Pchain")) {
    setpgid(0, 0);
    pid_t c = run("Cchain", 0);
    pid_t z = run("exit0", 0);
    usleep(300 * 1000);
    printf("  P %d: C %d (has child G), Z %d; P exits\n", getpid(), c, z);
    return 0;
  }
  if (!strcmp(m, "S")) {
    prctl(PR_SET_CHILD_SUBREAPER, 1);
    run(argv[2], 0);
    int n = 0;
    for (;;) { int st; pid_t w = waitpid(-1, &st, 0); if (w < 0) break; n++; printf("  S reaped %d (%s %d)\n", w, WIFSIGNALED(st) ? "sig" : "exit", WIFSIGNALED(st) ? WTERMSIG(st) : WEXITSTATUS(st)); }
    printf("  S reaped %d in all, errno %d\n", n, errno);
    return 0;
  }
  return -1;
}

static void heirs(void) {
  printf(" sibling variant:\n");
  exit_of(run("S", "Psib"));
  printf(" chain variant:\n");
  exit_of(run("S", "Pchain"));
  usleep(300 * 1000);
  for (int i = 2; i < 30; i++) if (getpgid(i) >= 0) printf("  left: pid %d\n", i);
}

/* mutated and truncated wasm: the kernel parses each at spawn */
static void fuzz(int n) {
  int fd = open("/bin/rv82x", O_RDONLY);
  struct stat sb; fstat(fd, &sb);
  unsigned char *b = malloc(sb.st_size), *m = malloc(sb.st_size);
  read(fd, b, sb.st_size); close(fd);
  unsigned seed = 12345, alive = 0;
  int sz0 = 4096 < sb.st_size ? 4096 : sb.st_size;
  for (int k = 0; k < n; k++) {
    memcpy(m, b, sb.st_size);
    long len = sb.st_size;
    seed = seed * 1103515245 + 12345;
    int kind = (seed >> 16) % 3;
    if (kind == 0) { seed = seed * 1103515245 + 12345; len = 8 + (seed >> 8) % (sz0 - 8); }
    else for (int j = 0; j < 4; j++) { seed = seed * 1103515245 + 12345; int at = 8 + (seed >> 8) % (sz0 - 8); seed = seed * 1103515245 + 12345; m[at] = kind == 1 ? (seed >> 16) : 0xff; }
    int o = open("/tmp/rvm.wasm", O_WRONLY | O_CREAT | O_TRUNC, 0755);
    write(o, m, len); close(o);
    char *av[] = {"rvm", "exit0", 0};
    pid_t c = spawn("/tmp/rvm.wasm", av, 0, 0);
    if (c > 0) { int st; waitpid(c, &st, 0); }
    alive++;
  }
  printf("  fuzz: %u spawns of mutated wasm, kernel alive (getpid %d)\n", alive, getpid());
}

int main(int argc, char **argv) {
  if (argc > 1) { int r = child_mode(argc, argv); if (r >= 0) return r; }
  setvbuf(stdout, 0, _IOLBF, 0);
  printf("rv82x\n");
  if (argc > 1 && !strcmp(argv[1], "fuzz")) { fuzz(argc > 2 ? atoi(argv[2]) : 300); return 0; }
  creds();
  limits();
  stackexec();
  waits();
  heirs();
  printf("rv82x: done\n");
  return 0;
}
