/* review probe: times() and getrusage() around work with no system calls, and limits */
#include <stdio.h>
#include <time.h>
#include <sys/times.h>
#include <sys/resource.h>
#include <sched.h>
#include <unistd.h>
static double mono(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }
static volatile unsigned sink;
static void spin(double ms) { double t = mono(); /* one clock call per 1M iterations */
  for (;;) { for (unsigned i = 0; i < 1000000; i++) sink += i * 2654435761u; if (mono() - t >= ms) break; } }
static void spin_nocall(unsigned long n) { for (unsigned long i = 0; i < n; i++) sink += i * 2654435761u; }
int main(void) {
  struct tms a, b; struct rusage r0, r1;
  /* calibrate */
  double t0 = mono(); spin_nocall(100000000UL); double cal = mono() - t0;
  unsigned long n = (unsigned long)(100000000.0 * 500.0 / cal);
  clock_t c0 = times(&a); getrusage(RUSAGE_SELF, &r0); t0 = mono();
  spin_nocall(n);
  clock_t c1 = times(&b); getrusage(RUSAGE_SELF, &r1); double wall = mono() - t0;
  printf("no-call work: wall %.1f ms, times() ret delta %ld ticks (%ld ms), tms_utime delta %ld ticks, getrusage utime delta %.1f ms\n",
    wall, (long)(c1 - c0), (long)(c1 - c0) * 10, (long)(b.tms_utime - a.tms_utime),
    (r1.ru_utime.tv_sec - r0.ru_utime.tv_sec) * 1e3 + (r1.ru_utime.tv_usec - r0.ru_utime.tv_usec) / 1e3);
  /* work with a clock call every ~1M iterations (no parking for ~512 calls) */
  c0 = times(&a); t0 = mono(); spin(300); c1 = times(&b); wall = mono() - t0;
  printf("work with sparse calls: wall %.1f ms, times() ret delta %ld ms, tms_utime delta %ld ms\n", wall, (long)(c1 - c0) * 10, (long)(b.tms_utime - a.tms_utime) * 10);
  getrusage(RUSAGE_SELF, &r1);
  printf("maxrss %ld KiB nvcsw %ld nivcsw %ld\n", r1.ru_maxrss, r1.ru_nvcsw, r1.ru_nivcsw);
  struct rlimit l;
  const char *nm[] = {"CPU","FSIZE","DATA","STACK","CORE","RSS","NPROC","NOFILE","MEMLOCK","AS"};
  for (int i = 0; i < 10; i++) { getrlimit(i, &l); printf("rlimit %-7s cur %llx max %llx\n", nm[i], l.rlim_cur, l.rlim_max); }
  /* sched_yield cost */
  t0 = mono(); for (int i = 0; i < 100000; i++) sched_yield(); printf("sched_yield %.1f ns\n", (mono() - t0) * 1e4);
  return 0;
}
