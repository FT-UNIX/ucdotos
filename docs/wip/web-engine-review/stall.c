/* stall: run FILE with an interrupt hook that asks to stop (2) after DEADLINE ms;
 * prints how long after the deadline js_eval returned. */
#include "js.h"
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }
static double start, deadline_ms; static long calls; static double first_stop = -1;
static int hook(void *c) { (void)c; calls++; double t = now() - start; if (t >= deadline_ms) { if (first_stop < 0) first_stop = t; return 2; } return 0; }
static void pr(void *c, int l, const char *s, size_t n) { (void)c; (void)l; fwrite(s, 1, n, stdout); fputc('\n', stdout); }
int main(int argc, char **argv) {
  if (argc < 2) return 2;
  deadline_ms = argc > 2 ? atof(argv[2]) : 200;
  FILE *f = fopen(argv[1], "rb"); if (!f) return 2;
  static char buf[1 << 20]; size_t n = fread(buf, 1, sizeof buf, f); fclose(f);
  js_rt *rt = js_new(); js_set_interrupt(rt, hook, NULL); js_set_print(rt, pr, NULL);
  jsval r; start = now();
  int e = js_eval(rt, buf, n, argv[1], &r);
  double t = now() - start;
  printf("%s: rc=%d total=%.0fms hookcalls=%ld first_stop=%.0f lag_after_deadline=%.0fms msg=%s\n", argv[1], e, t, calls, first_stop, t - deadline_ms, e < 0 ? js_exception_message(rt) : "");
  js_free(rt);
  return 0;
}
