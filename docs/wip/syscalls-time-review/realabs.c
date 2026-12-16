// probe (not for the tree): an absolute CLOCK_REALTIME sleep and timer, 5 s ahead, while the
// host's Date.now jumps forward 10 s after 0.5 s (realjump.mjs)
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <signal.h>
static double mono(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }
static volatile int got;
static void h(int s) { (void)s; got++; }
int main(int argc, char **argv) {
  int timer = argc > 1 && !strcmp(argv[1], "timer");
  if (!timer) {
  struct timespec rt; clock_gettime(CLOCK_REALTIME, &rt); rt.tv_sec += 5;
  double a = mono();
  int r = clock_nanosleep(CLOCK_REALTIME, TIMER_ABSTIME, &rt, 0);
  printf("realabs sleep: r=%d after %.0f ms\n", r, mono() - a);
  return 0;
  }
  struct timespec rt; double a;
  signal(SIGUSR1, h);
  struct sigevent ev; memset(&ev, 0, sizeof ev); ev.sigev_notify = SIGEV_SIGNAL; ev.sigev_signo = SIGUSR1;
  timer_t t; timer_create(CLOCK_REALTIME, &ev, &t);
  clock_gettime(CLOCK_REALTIME, &rt); rt.tv_sec += 5;
  struct itimerspec v = {{0, 0}, rt};
  sigset_t none; sigemptyset(&none);
  a = mono();
  timer_settime(t, TIMER_ABSTIME, &v, 0);
  while (!got && mono() - a < 8000) sigsuspend(&none);
  printf("realabs timer: fired=%d after %.0f ms\n", got, mono() - a);
  return 0;
}
