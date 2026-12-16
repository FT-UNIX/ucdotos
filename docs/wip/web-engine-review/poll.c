/* poll: runs each case of a file in a fresh runtime with an interrupt hook
 * that stops the script after STOP_MS of wall time, and reports the longest
 * gap between two calls of the hook. A native loop that never polls shows
 * up as a long gap (or as a case that never stops).
 *   poll FILE   lines "name<TAB>code"; lines starting with # are skipped */
#include "js.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <signal.h>
#include <unistd.h>
static const char *cur;
static void on_alarm(int sig) { (void)sig; printf("HANG %s: no stop after 20 s\n", cur); fflush(stdout); _exit(3); }

static double now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }
static double t0, last, maxgap, maxgcgap; static long calls; static double stop_ms = 400; static int gc_seen;
/* a gap that holds a collection is counted apart: the collector does not stop half way */
static void gc_hook(void *ctx) { (void)ctx; gc_seen = 1; }

static int hook(void *ctx) {
  (void)ctx;
  double t = now_ms();
  if (gc_seen) { if (t - last > maxgcgap) maxgcgap = t - last; }
  else if (t - last > maxgap) maxgap = t - last;
  gc_seen = 0;
  last = t; calls++;
  return t - t0 > stop_ms ? 2 : 0;
}
static void print_hook(void *ctx, int level, const char *s, size_t n) { (void)ctx; (void)level; fwrite(s, 1, n, stdout); fputc('\n', stdout); }

int main(int argc, char **argv) {
  if (argc < 2) return 2;
  if (getenv("STOP_MS")) stop_ms = atof(getenv("STOP_MS"));
  FILE *f = fopen(argv[1], "r");
  if (!f) return 2;
  static char line[1 << 16];
  int bad = 0, idx = 0, only = argc > 2 ? atoi(argv[2]) : 0;
  while (fgets(line, sizeof line, f)) {
    size_t n = strlen(line);
    while (n && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = 0;
    if (!n || line[0] == '#') continue;
    char *tab = strchr(line, '\t');
    if (!tab) continue;
    *tab = 0;
    const char *code = tab + 1;
    if (only && ++idx != only) continue;
    cur = line; signal(SIGALRM, on_alarm); alarm(20);
    js_rt *rt = js_new();
    js_set_print(rt, print_hook, NULL);
    js_set_interrupt(rt, hook, NULL);
    js_set_gc_hook(rt, gc_hook, NULL);
    t0 = last = now_ms(); maxgap = maxgcgap = 0; calls = 0; gc_seen = 0;
    jsval r;
    int e = js_eval(rt, code, strlen(code), "poll.js", &r);
    double total = now_ms() - t0;
    { double g = now_ms() - last; if (gc_seen) { if (g > maxgcgap) maxgcgap = g; } else if (g > maxgap) maxgap = g; }
    const char *msg = e < 0 ? js_exception_message(rt) : "finished";
    int ok = maxgap < 100 && (e < 0 ? strstr(msg, "interrupted") != NULL : 1);
    if (!ok) bad++;
    printf("%-4s %-28s total %7.0f ms  max gap %7.1f ms (with a collection %7.1f)  polls %6ld  %s\n", ok ? "ok" : "SLOW", line, total, maxgap, maxgcgap, calls, e < 0 ? msg : "finished");
    fflush(stdout);
    if (e < 0) js_exception(rt);
    js_free(rt);
    alarm(0);
  }
  fclose(f);
  printf("poll: %d slow\n", bad);
  return bad != 0;
}
