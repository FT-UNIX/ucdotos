// SPDX-License-Identifier: GPL-2.0-or-later
/* Review reproducers for PR #81. Run: node tools/run.mjs --build=build-g --init=/bin/sigrev */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <time.h>
#include <signal.h>
#include <poll.h>
#include <sys/wait.h>
#include <sys/syscall.h>

static int fails;
#define CHECK(name, cond) do { if (cond) printf("  ok    %s\n", name); else { fails++; printf("  FAIL  %s\n", name); } } while (0)
static double now_ms(void) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return ts.tv_sec * 1e3 + ts.tv_nsec / 1e6; }
static sigset_t one(int s) { sigset_t m; sigemptyset(&m); sigaddset(&m, s); return m; }
static sigset_t cur_mask(void) { sigset_t m; sigprocmask(SIG_BLOCK, 0, &m); return m; }
static volatile int hits[65];
static void on_sig(int s) { hits[s]++; }
static void on_usr1_raise(int s) { hits[s]++; kill(getpid(), SIGUSR2); }
static void install(int sig, void (*h)(int), int flags) { struct sigaction sa; memset(&sa, 0, sizeof sa); sa.sa_handler = h; sa.sa_flags = flags; sigaction(sig, &sa, 0); }
static pid_t spawn_kill(int sig, const char *us) {
  char p[16], s[16];
  snprintf(p, sizeof p, "%d", getpid()); snprintf(s, sizeof s, "%d", sig);
  char *av[] = {"sigrev", "child-kill", p, s, (char *)us, 0};
  return spawn("/bin/sigrev", av, 0, 0);
}
static void reap(pid_t c) { int st; while (waitpid(c, &st, 0) < 0 && errno == EINTR) {} }

/* 1: sigwaitinfo cut short by another signal's handler leaves sigwait_set behind */
static void t_sigwait_set_leak(void) {
  printf("1. sigwait_set after sigwaitinfo EINTR\n");
  install(SIGUSR1, on_sig, 0); install(SIGUSR2, on_sig, 0);
  sigset_t b = one(SIGUSR1); sigprocmask(SIG_BLOCK, &b, 0);
  pid_t c = spawn_kill(SIGUSR2, "50000");
  sigset_t w = one(SIGUSR1);
  siginfo_t si;
  int r = sigwaitinfo(&w, &si);
  CHECK("sigwaitinfo ends with EINTR", r == -1 && errno == EINTR && hits[SIGUSR2] == 1);
  reap(c);
  sigprocmask(SIG_UNBLOCK, &b, 0);
  kill(getpid(), SIGUSR1);
  for (int i = 0; i < 5; i++) getppid();
  usleep(1000);
  CHECK("SIGUSR1 handler runs after unblock + raise", hits[SIGUSR1] == 1);
  install(SIGUSR1, SIG_DFL, 0); install(SIGUSR2, SIG_DFL, 0);
  sigprocmask(SIG_SETMASK, &(sigset_t){0}, 0);
}

/* 2: a signal raised inside a handler that runs during sigsuspend */
static void t_sigsuspend_nested(void) {
  printf("2. nested delivery inside a sigsuspend handler\n");
  memset((void *)hits, 0, sizeof hits);
  install(SIGUSR1, on_usr1_raise, SA_RESTART); install(SIGUSR2, on_sig, SA_RESTART);
  sigset_t b; sigemptyset(&b); sigaddset(&b, SIGUSR1); sigaddset(&b, SIGUSR2);
  sigprocmask(SIG_SETMASK, &b, 0);
  pid_t c = spawn_kill(SIGUSR1, "20000");
  sigset_t e; sigemptyset(&e);
  int r = sigsuspend(&e);
  int en = errno;
  sigset_t after = cur_mask();
  CHECK("sigsuspend returns EINTR", r == -1 && en == EINTR);
  CHECK("both handlers ran", hits[SIGUSR1] == 1 && hits[SIGUSR2] == 1);
  printf("     mask after sigsuspend: %#llx (want %#llx)\n", (unsigned long long)after, (unsigned long long)b);
  CHECK("mask after sigsuspend is the one before", after == b);
  reap(c);
  install(SIGUSR1, SIG_DFL, 0); install(SIGUSR2, SIG_DFL, 0);
  sigprocmask(SIG_SETMASK, &(sigset_t){0}, 0);
}

/* 3: same with ppoll and a mask */
static void t_ppoll_nested(void) {
  printf("3. nested delivery inside a ppoll(mask) handler\n");
  memset((void *)hits, 0, sizeof hits);
  install(SIGUSR1, on_usr1_raise, SA_RESTART); install(SIGUSR2, on_sig, SA_RESTART);
  sigset_t b; sigemptyset(&b); sigaddset(&b, SIGUSR1); sigaddset(&b, SIGUSR2);
  sigprocmask(SIG_SETMASK, &b, 0);
  pid_t c = spawn_kill(SIGUSR1, "20000");
  sigset_t e = 0;
  struct timespec ts = {2, 0};
  long r = __syscall5(SYS_ppoll, 0, 0, &ts, &e, 8);
  int en = r < 0 ? (int)-r : 0;
  if (r < 0) r = -1;
  sigset_t after = cur_mask();
  CHECK("ppoll returns EINTR", r == -1 && en == EINTR);
  printf("     mask after ppoll: %#llx (want %#llx)\n", (unsigned long long)after, (unsigned long long)b);
  CHECK("mask after ppoll is the one before", after == b);
  reap(c);
  install(SIGUSR1, SIG_DFL, 0); install(SIGUSR2, SIG_DFL, 0);
  sigprocmask(SIG_SETMASK, &(sigset_t){0}, 0);
}

/* 4: sleep() with an SA_RESTART handler (signal()) */
static void t_sleep_restart(void) {
  printf("4. sleep(1) with an SA_RESTART SIGUSR1 handler, signal at 20 ms\n");
  memset((void *)hits, 0, sizeof hits);
  signal(SIGUSR1, on_sig);
  pid_t c = spawn_kill(SIGUSR1, "20000");
  double t0 = now_ms();
  unsigned left = sleep(1);
  double el = now_ms() - t0;
  printf("     slept %.0f ms, sleep returned %u\n", el, left);
  CHECK("sleep returns the unslept time or sleeps it all", el >= 990 || left > 0);
  struct timespec req = {1, 0}, rem = {77, 0};
  c = spawn_kill(SIGUSR1, "20000");
  int r = nanosleep(&req, &rem);
  printf("     nanosleep -> %d errno %d rem %lld.%09ld\n", r, errno, (long long)rem.tv_sec, rem.tv_nsec);
  CHECK("nanosleep EINTR writes rem", r == 0 || (rem.tv_sec == 0 && rem.tv_nsec > 0));
  reap(c);
  signal(SIGUSR1, SIG_DFL);
}

int main(int argc, char **argv) {
  if (argc > 4 && !strcmp(argv[1], "child-kill")) { usleep(atoi(argv[4])); return kill(atoi(argv[2]), atoi(argv[3])) ? 1 : 0; }
  int only = argc > 1 ? atoi(argv[1]) : 0;
  printf("argc %d\n", argc);
  if (!only || only == 4) t_sleep_restart();
  if (!only || only == 3) t_ppoll_nested();
  if (!only || only == 2) t_sigsuspend_nested();
  if (!only || only == 1) t_sigwait_set_leak();
  printf("sigrev: %d failed\n", fails);
  return fails ? 1 : 0;
}
