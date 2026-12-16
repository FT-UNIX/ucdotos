// review probe (not for the tree)
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>
#include <signal.h>
#include <sys/time.h>

static double mono(void) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return ts.tv_sec * 1e3 + ts.tv_nsec / 1e6; }
static volatile int sigs;
static void h(int s) { (void)s; sigs++; }

static void t_sleep(void) {
  static const double req[] = {0.001, 0.1, 0.5, 1.0, 1.5, 2.0, 2.5, 3.0, 5.0, 10.0};
  for (unsigned i = 0; i < sizeof req / sizeof req[0]; i++) {
    struct timespec ts = {0, (long)(req[i] * 1e6)};
    double mn = 1e9, mx = 0, sum = 0; int n = 40;
    for (int k = 0; k < n; k++) { double a = mono(); nanosleep(&ts, 0); double d = mono() - a; sum += d; if (d < mn) mn = d; if (d > mx) mx = d; }
    printf("sleep %.3f ms: mean %.3f min %.3f max %.3f\n", req[i], sum / n, mn, mx);
  }
  /* absolute 1 ms periodic loop */
  struct timespec next; clock_gettime(CLOCK_MONOTONIC, &next);
  double a = mono(); int late = 0;
  for (int k = 0; k < 200; k++) {
    next.tv_nsec += 1000000; if (next.tv_nsec >= 1000000000) { next.tv_nsec -= 1000000000; next.tv_sec++; }
    clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &next, 0);
    struct timespec now; clock_gettime(CLOCK_MONOTONIC, &now);
    if ((now.tv_sec - next.tv_sec) * 1e3 + (now.tv_nsec - next.tv_nsec) / 1e6 > 2) late++;
  }
  printf("abs 1ms loop x200: %.1f ms total (ideal 200), %d iterations >2ms late\n", mono() - a, late);
}
static void t_huge(void) {
  signal(SIGUSR1, h);
  struct sigevent ev; memset(&ev, 0, sizeof ev); ev.sigev_notify = SIGEV_SIGNAL; ev.sigev_signo = SIGUSR1;
  timer_t t; timer_create(CLOCK_MONOTONIC, &ev, &t);
  struct itimerspec v = {{0, 0}, {30 * 86400, 0}}; /* 30 days */
  timer_settime(t, 0, &v, 0);
  struct timespec ts = {1, 0};
  double a = mono(); nanosleep(&ts, 0);
  printf("huge timer armed; slept 1 s in %.1f ms; sigs %d\n", mono() - a, sigs);
}
static void t_none(void) { struct timespec ts = {1, 0}; nanosleep(&ts, 0); printf("baseline: slept 1 s\n"); }
static void t_periodic(void) {
  signal(SIGUSR1, h);
  struct sigevent ev; memset(&ev, 0, sizeof ev); ev.sigev_notify = SIGEV_SIGNAL; ev.sigev_signo = SIGUSR1;
  timer_t t; timer_create(CLOCK_MONOTONIC, &ev, &t);
  static const long per[] = {100000, 1000000, 5000000};
  for (int i = 0; i < 3; i++) {
    sigs = 0;
    struct itimerspec v = {{0, per[i]}, {0, per[i]}};
    timer_settime(t, 0, &v, 0);
    double a = mono();
    while (mono() - a < 1000) pause();
    struct itimerspec z = {{0, 0}, {0, 0}}; timer_settime(t, 0, &z, 0);
    printf("periodic %ld us, handler, pause loop: %d signals in 1 s (ideal %ld)\n", per[i] / 1000, sigs, 1000000000L / per[i] / 1000);
  }
}
static void t_blocked(void) {
  /* N periodic 1 ms timers whose signal is blocked: the back-off cost */
  int n = 256;
  sigset_t m; sigemptyset(&m); sigaddset(&m, SIGUSR1); sigprocmask(SIG_BLOCK, &m, 0);
  struct sigevent ev; memset(&ev, 0, sizeof ev); ev.sigev_notify = SIGEV_SIGNAL; ev.sigev_signo = SIGUSR1;
  for (int i = 0; i < n; i++) { timer_t t; if (timer_create(CLOCK_MONOTONIC, &ev, &t)) { printf("create %d failed\n", i); break; } struct itimerspec v = {{0, 1000000}, {0, 1000000}}; timer_settime(t, 0, &v, 0); }
  struct timespec ts = {2, 0}; nanosleep(&ts, 0);
  printf("256 blocked 1ms timers: slept 2 s\n");
}
static volatile unsigned long spin;
static void t_prof(void) {
  signal(SIGPROF, h);
  struct itimerval v = {{0, 10000}, {0, 10000}}; /* 10 ms */
  setitimer(ITIMER_PROF, &v, 0);
  /* calibrate a call-free loop */
  double a = mono(); for (unsigned long i = 0; i < 20000000; i++) spin++; double per = (mono() - a) / 20000000;
  sigs = 0;
  clock_t c0 = clock(); a = mono();
  unsigned long n = (unsigned long)(500 / per);
  for (unsigned long i = 0; i < n; i++) spin++; /* ~500 ms without a call */
  double w = mono() - a; clock_t c1 = clock();
  int during = sigs;
  getppid(); getppid();
  printf("ITIMER_PROF 10ms, call-free loop %.0f ms wall, clock() %.0f ms: %d SIGPROF during, %d just after the first call\n", w, (c1 - c0) / 1000.0, during, sigs);
  sigs = 0; a = mono();
  while (mono() - a < 500) ; /* loop of clock_gettime calls */
  printf("ITIMER_PROF 10ms, clock_gettime loop 500 ms: %d SIGPROF (ideal 50)\n", sigs);
}
static void t_getres(void) {
  struct timespec r; double a = mono(); clock_getres(CLOCK_MONOTONIC, &r); double d = mono() - a;
  printf("first clock_getres(MONO): %ld ns, took %.3f ms\n", r.tv_nsec, d);
  clock_getres(CLOCK_REALTIME, &r); printf("getres REALTIME %ld ns\n", r.tv_nsec);
}
int main(int argc, char **argv) {
  const char *w = argc > 1 ? argv[1] : "sleep";
  if (!strcmp(w, "sleep")) t_sleep();
  else if (!strcmp(w, "huge")) t_huge();
  else if (!strcmp(w, "none")) t_none();
  else if (!strcmp(w, "sz")) { double ms = atof(argv[2]); struct timespec ts = {0, (long)(ms * 1e6)}; double t0 = mono(); for (int k = 0; k < 100; k++) nanosleep(&ts, 0); printf("sz %.3f: mean %.3f ms\n", ms, (mono() - t0) / 100); }
  else if (!strcmp(w, "periodic")) t_periodic();
  else if (!strcmp(w, "blocked")) t_blocked();
  else if (!strcmp(w, "prof")) t_prof();
  else if (!strcmp(w, "getres")) t_getres();
  return 0;
}
