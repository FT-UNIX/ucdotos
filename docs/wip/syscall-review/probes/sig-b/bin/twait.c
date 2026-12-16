// review probe: wall time of short sigtimedwait / ppoll / nanosleep timeouts, tkill EAGAIN, alt-stack state
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <time.h>
#include <poll.h>
#include <signal.h>
#include <unistd.h>
#include <sys/syscall.h>
static double now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }
static void timed(const char *name, double ms, int kind) {
  sigset_t s; sigemptyset(&s); sigaddset(&s, SIGRTMIN + 5); sigprocmask(SIG_BLOCK, &s, 0);
  struct timespec ts = {0, (long)(ms * 1e6)};
  double best = 1e9, sum = 0; int n = 20;
  for (int i = 0; i < n; i++) {
    double t0 = now_ms();
    if (kind == 0) sigtimedwait(&s, 0, &ts);
    else if (kind == 1) { struct timespec t2 = ts; __syscall5(SYS_ppoll, 0, 0, &t2, 0, 8); }
    else nanosleep(&ts, 0);
    double d = now_ms() - t0; sum += d; if (d < best) best = d;
  }
  printf("%-14s %6.3f ms: best %7.3f avg %7.3f ms\n", name, ms, best, sum / n);
}
#include <sys/time.h>
static int ppoll_in_handler;
static void on_alrm(int s) { (void)s; if (ppoll_in_handler) { sigset_t e; sigemptyset(&e); struct timespec t = {0, 1000000}; __syscall5(SYS_ppoll, 0, 0, &t, &e, 8); } }
static void nested_mask_probe(int use_ppoll) {
  struct sigaction sa; memset(&sa, 0, sizeof sa); sa.sa_handler = on_alrm; sigaction(SIGALRM, &sa, 0);
  sigset_t m0, e, after; sigemptyset(&m0); sigaddset(&m0, SIGALRM); sigprocmask(SIG_SETMASK, &m0, 0);
  ppoll_in_handler = use_ppoll;
  struct itimerval it = {{0, 0}, {0, 10000}}; setitimer(ITIMER_REAL, &it, 0);
  sigemptyset(&e); int r = sigsuspend(&e); int er = errno;
  sigprocmask(SIG_BLOCK, 0, &after);
  printf("sigsuspend, handler %s ppoll(mask): r=%d errno=%d, SIGALRM blocked after: %d (want 1)\n", use_ppoll ? "calls" : "without", r, er, sigismember(&after, SIGALRM));
  sigemptyset(&e); sigprocmask(SIG_SETMASK, &e, 0);
}
static void on_usr(int s) { (void)s; }
static void sleep_probe(void) {
  struct sigaction sa; memset(&sa, 0, sizeof sa); sa.sa_handler = on_alrm; sa.sa_flags = SA_RESTART; sigaction(SIGALRM, &sa, 0);
  ppoll_in_handler = 0;
  struct itimerval it = {{0, 0}, {0, 200000}}; setitimer(ITIMER_REAL, &it, 0);
  double t0 = now_ms(); unsigned left = sleep(2);
  printf("sleep(2) cut by an SA_RESTART handler at 200 ms: returned %u after %.0f ms (Linux: 2 after ~200 ms)\n", left, now_ms() - t0);
  struct timespec req = {1, 0}, rem = {77, 77};
  it.it_value.tv_usec = 100000; setitimer(ITIMER_REAL, &it, 0);
  int r = nanosleep(&req, &rem);
  printf("nanosleep(1 s) cut at 100 ms: r=%d errno=%d rem={%lld,%ld} (Linux: ~0.9 s)\n", r, errno, (long long)rem.tv_sec, rem.tv_nsec);
  (void)on_usr;
}
int main(void) {
  nested_mask_probe(0);
  nested_mask_probe(1);
  sleep_probe();
  double v[] = {0.1, 1.0, 1.5, 2.5, 5.0};
  for (int i = 0; i < 5; i++) timed("sigtimedwait", v[i], 0);
  for (int i = 0; i < 5; i++) timed("ppoll", v[i], 1);
  for (int i = 0; i < 5; i++) timed("nanosleep", v[i], 2);
  /* tkill of a blocked RT signal once the uid quota is full */
  sigset_t s; sigemptyset(&s); sigaddset(&s, SIGRTMIN); sigaddset(&s, SIGRTMIN + 1); sigprocmask(SIG_BLOCK, &s, 0);
  union sigval sv; sv.sival_int = 7; int q = 0;
  while (sigqueue(getpid(), SIGRTMIN, sv) == 0) q++;
  printf("queued %d before %s\n", q, strerror(errno));
  long r = __syscall2(SYS_tkill, getpid(), SIGRTMIN + 1);
  printf("tkill(self, RTMIN+1) with quota full: %ld (Linux: -EAGAIN=%d)\n", r, -EAGAIN);
  sigset_t p; sigpending(&p);
  printf("RTMIN+1 pending after tkill: %d\n", sigismember(&p, SIGRTMIN + 1));
  return 0;
}
