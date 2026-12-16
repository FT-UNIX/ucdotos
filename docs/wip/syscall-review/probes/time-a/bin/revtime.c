// review reproducers for PR #83 (not part of the PR)
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <time.h>
#include <signal.h>
#include <sys/time.h>

static double now_ms(void) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return ts.tv_sec * 1e3 + ts.tv_nsec / 1e6; }
static double tsd(const struct timespec *t) { return t->tv_sec * 1e3 + t->tv_nsec / 1e6; }
static void arm_alarm_ms(int ms) { struct itimerval it = {{0, 0}, {ms / 1000, (ms % 1000) * 1000}}; setitimer(ITIMER_REAL, &it, 0); }
static void on(int sig, void (*h)(int)) { struct sigaction sa; memset(&sa, 0, sizeof sa); sa.sa_handler = h; sigaction(sig, &sa, 0); }

static void h_nested(int s) { (void)s; struct timespec d = {0, 10000000}; nanosleep(&d, 0); }
static void h_busy(int s) { (void)s; double t = now_ms(); while (now_ms() - t < 300) getppid(); }
static void h_nop(int s) { (void)s; }

int main(void) {
  struct timespec rem, one = {1, 0};
  int r, e;
  double t0;

  /* T1: a handler's own nanosleep wipes the interrupted nanosleep's rem */
  on(SIGALRM, h_nested);
  arm_alarm_ms(40);
  rem.tv_sec = -1; rem.tv_nsec = -1;
  t0 = now_ms();
  r = nanosleep(&one, &rem); e = errno;
  printf("T1 nested: r=%d errno=%d after %.0f ms, rem = %lld s %ld ns (expect ~950 ms)\n", r, e, now_ms() - t0, (long long)rem.tv_sec, rem.tv_nsec);
  arm_alarm_ms(40);
  t0 = now_ms();
  unsigned left = sleep(3);
  printf("T1b nested: sleep(3) cut at 40 ms by a handler that sleeps 10 ms returned %u (expect 3)\n", left);

  /* T2: rem counted from the interruption or after the handler ran? */
  on(SIGALRM, h_busy);
  arm_alarm_ms(40);
  rem.tv_sec = -1;
  t0 = now_ms();
  r = nanosleep(&one, &rem);
  printf("T2 busy handler 300 ms: r=%d after %.0f ms, rem = %.0f ms (Linux: ~960)\n", r, now_ms() - t0, tsd(&rem));

  /* T4: huge timer values */
  on(SIGALRM, h_nop);
  timer_t id;
  struct sigevent ev; memset(&ev, 0, sizeof ev); ev.sigev_notify = SIGEV_SIGNAL; ev.sigev_signo = SIGUSR1;
  on(SIGUSR1, h_nop);
  r = timer_create(CLOCK_MONOTONIC, &ev, &id);
  struct itimerspec v = {{0x7fffffffffffffffLL, 999999999}, {0x7fffffffffffffffLL, 999999999}}, g;
  r = timer_settime(id, 0, &v, 0); e = errno;
  memset(&g, 0, sizeof g);
  int r2 = timer_gettime(id, &g);
  printf("T4 huge: settime %d (errno %d) gettime %d value %lld.%09ld interval %lld.%09ld\n", r, e, r2, (long long)g.it_value.tv_sec, g.it_value.tv_nsec, (long long)g.it_interval.tv_sec, g.it_interval.tv_nsec);
  struct itimerspec ab = {{0, 0}, {0x7fffffffffffffffLL, 0}};
  r = timer_settime(id, TIMER_ABSTIME, &ab, 0);
  timer_gettime(id, &g);
  printf("T4b abs huge: settime %d value %lld.%09ld\n", r, (long long)g.it_value.tv_sec, g.it_value.tv_nsec);
  timer_delete(id);
  /* huge nanosleep cut by a signal: rem */
  arm_alarm_ms(30);
  struct timespec big = {0x7fffffffffffffffLL, 0};
  rem.tv_sec = -1;
  r = nanosleep(&big, &rem); e = errno;
  printf("T4c nanosleep(LLONG_MAX s): r=%d errno=%d rem %lld.%09ld\n", r, e, (long long)rem.tv_sec, rem.tv_nsec);
  struct itimerval iv = {{0x7fffffffffffffffLL, 0}, {0x7fffffffffffffffLL, 0}}, ig;
  r = setitimer(ITIMER_PROF, &iv, 0); getitimer(ITIMER_PROF, &ig);
  printf("T4d ITIMER_PROF huge: %d value %lld.%06ld interval %lld\n", r, (long long)ig.it_value.tv_sec, (long)ig.it_value.tv_usec, (long long)ig.it_interval.tv_sec);
  memset(&iv, 0, sizeof iv); setitimer(ITIMER_PROF, &iv, 0);

  /* T5: limits and id reuse */
  int n = 0; timer_t ids[300];
  ev.sigev_notify = SIGEV_NONE;
  while (n < 300 && timer_create(CLOCK_MONOTONIC, &ev, &ids[n]) == 0) n++;
  e = errno;
  timer_delete(ids[5]);
  timer_t again; timer_create(CLOCK_MONOTONIC, &ev, &again);
  printf("T5 created %d (errno %d at the end); after deleting id %d, new id %d\n", n, e, ids[5], again);
  for (int i = 0; i < n; i++) timer_delete(ids[i]);
  timer_delete(again);
  printf("T5b timer_gettime(-1)=%d timer_delete(123456)=%d\n", timer_gettime(-1, &g), timer_delete(123456));

  /* T6: 30-day timer: the host's setTimeout cannot hold it; then idle 3 s */
  ev.sigev_notify = SIGEV_SIGNAL;
  timer_create(CLOCK_MONOTONIC, &ev, &id);
  struct itimerspec d30 = {{0, 0}, {30L * 86400, 0}};
#ifdef SHORT
  d30.it_value.tv_sec = 20L * 86400;
#endif
  timer_settime(id, 0, &d30, 0);
  struct timespec three = {3, 0};
  nanosleep(&three, 0);
  printf("T6 done\n");
  return 0;
}
