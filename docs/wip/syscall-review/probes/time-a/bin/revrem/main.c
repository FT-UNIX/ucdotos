// review reproducer for PR #83: when is nanosleep's rem measured, and a handler that runs past a time slice
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <time.h>
#include <signal.h>
#include <sys/time.h>
static double now_ms(void) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return ts.tv_sec * 1e3 + ts.tv_nsec / 1e6; }
static double tsd(const struct timespec *t) { return t->tv_sec * 1e3 + t->tv_nsec / 1e6; }
static volatile double h_ms;
static volatile unsigned sink;
static void h_compute(int s) { (void)s; double a = now_ms(); for (unsigned i = 0; i < 400000000u; i++) sink += i; h_ms = now_ms() - a; }
static void h_syscalls(int s) { (void)s; double a = now_ms(); while (now_ms() - a < 100) getppid(); h_ms = now_ms() - a; }
static void run(const char *what, void (*h)(int)) {
  struct sigaction sa; memset(&sa, 0, sizeof sa); sa.sa_handler = h; sigaction(SIGALRM, &sa, 0);
  struct itimerval it = {{0, 0}, {0, 40000}}; setitimer(ITIMER_REAL, &it, 0);
  struct timespec one = {1, 0}, rem = {-1, -1};
  double t0 = now_ms();
  int r = nanosleep(&one, &rem), e = errno;
  printf("%s: handler ran %.0f ms; nanosleep r=%d errno=%d after %.0f ms; rem %.0f ms (Linux: ~%.0f, measured at the interruption)\n",
         what, h_ms, r, r ? e : 0, now_ms() - t0, tsd(&rem), 1000.0 - 40);
}
int main(void) {
  run("compute-only handler", h_compute);
  run("handler making syscalls for 100 ms", h_syscalls);
  return 0;
}
