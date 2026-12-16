// SPDX-License-Identifier: GPL-2.0-or-later
/* scrollbench: a scrollback modelled two ways (ARENA prototype, follow-up 2).
 * Lines of 80 to 200 bytes are appended to a byte ring of STORE bytes; the oldest lines are
 * dropped when the ring or the line cap (LINES) is full. The index (offset and length per
 * line) is in the program's memory both ways. The bytes are either in malloc memory or in an
 * unnamed file (memfd_create) reached with pwrite and pread.
 *   scrollbench time            one JSON object: ns per appended line and per repaint
 *   scrollbench mem malloc|file print "STAGE started", wait for a line on stdin, fill 100,000 lines, print "STAGE filled", wait for a line on
 *                               stdin, clear, print "STAGE cleared", wait again, exit
 * A repaint is 50 consecutive lines copied out, from a random position. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <time.h>
#define LINES 100000u
#define STORE (16u << 20)
static double now_ms(void) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return ts.tv_sec * 1e3 + ts.tv_nsec / 1e6; }
struct line { unsigned off; unsigned len; };
static struct line *idx;          /* ring of LINES entries */
static unsigned first, count;     /* oldest line, lines held */
static unsigned head;             /* where the next line's bytes go */
static unsigned held;             /* bytes held by the lines */
static char *mem;                 /* malloc mode */
static int fd = -1;               /* file mode */
static char wbuf[4096]; static unsigned wbuf_off, wbuf_n; /* file mode with a write buffer */
static int mode;                  /* 0 malloc, 1 file, one pwrite per line, 2 file, 4 KiB write buffer */
static char src[256], out[50 * 200];
static unsigned rnd = 2463534242u;
static unsigned rnext(void) { rnd ^= rnd << 13; rnd ^= rnd >> 17; rnd ^= rnd << 5; return rnd; }
static void flush(void) { if (wbuf_n) { pwrite(fd, wbuf, wbuf_n, wbuf_off); wbuf_n = 0; } }
static void put(unsigned off, const char *p, unsigned n) {
  if (mode == 0) memcpy(mem + off, p, n);
  else if (mode == 1) pwrite(fd, p, n, off);
  else {
    if (wbuf_n && (off != wbuf_off + wbuf_n || wbuf_n + n > sizeof wbuf)) flush();
    if (!wbuf_n) wbuf_off = off;
    memcpy(wbuf + wbuf_n, p, n); wbuf_n += n;
  }
}
static void append(const char *p, unsigned n) {
  if (head + n > STORE) head = 0; /* a line never wraps: the tail of the ring is skipped */
  /* drop the oldest lines while the cap is reached or their bytes are in the way */
  while (count && (count == LINES || (idx[first].off < head + n && idx[first].off + idx[first].len > head))) {
    held -= idx[first].len; first = (first + 1) % LINES; count--;
  }
  put(head, p, n);
  unsigned k = (first + count) % LINES;
  idx[k].off = head; idx[k].len = n;
  head += n; held += n; count++;
}
/* 50 lines from line number at (0 = oldest). per_line: one copy or pread per line; else the
 * whole span at once (two if it wraps). Returns a checksum so the copy cannot be dropped. */
static unsigned repaint(unsigned at, int per_line) {
  unsigned sum = 0;
  if (mode == 2) flush();
  if (per_line || mode == 0) {
    for (unsigned j = 0; j < 50; j++) {
      struct line *l = &idx[(first + at + j) % LINES];
      if (mode == 0) memcpy(out, mem + l->off, l->len); else pread(fd, out, l->len, l->off);
      sum += (unsigned char)out[0] + (unsigned char)out[l->len - 1];
    }
  } else {
    struct line *a = &idx[(first + at) % LINES], *b = &idx[(first + at + 49) % LINES];
    if (b->off >= a->off) { pread(fd, out, b->off + b->len - a->off, a->off); sum += (unsigned char)out[0]; }
    else for (unsigned j = 0; j < 50; j++) { struct line *l = &idx[(first + at + j) % LINES]; pread(fd, out, l->len, l->off); sum += (unsigned char)out[0]; }
  }
  return sum;
}
static double __attribute__((noinline)) t_append(unsigned n) { double t0 = now_ms(); for (unsigned k = 0; k < n; k++) { unsigned len = 80 + rnext() % 121; src[0] = (char)k; append(src, len); } if (mode == 2) flush(); return (now_ms() - t0) * 1e6 / n; }
static unsigned sink;
static double __attribute__((noinline)) t_repaint(unsigned n, int per_line) { double t0 = now_ms(); for (unsigned k = 0; k < n; k++) sink += repaint(rnext() % (count - 50), per_line); return (now_ms() - t0) * 1e6 / n; }
static void setup(int m) {
  mode = m; first = count = head = held = 0; wbuf_n = 0;
  if (!idx) idx = malloc(LINES * sizeof *idx);
  if (m == 0) mem = malloc(STORE);
  else { fd = memfd_create("scrollback", 0); if (fd < 0) { printf("memfd_create failed\n"); exit(1); } }
}
static void clear(void) {
  first = count = head = held = 0; wbuf_n = 0;
  if (mode == 0) { free(mem); mem = NULL; } /* what a program can do; its memory does not shrink */
  else ftruncate(fd, 0);
}
static void teardown(void) { if (mode == 0) free(mem); else close(fd); mem = NULL; fd = -1; }
static void wait_line(void) { char c; while (read(0, &c, 1) == 1 && c != '\n') ; }
int main(int argc, char **argv) {
  for (unsigned k = 0; k < sizeof src; k++) src[k] = 'a' + k % 26;
  if (argc > 2 && !strcmp(argv[1], "mem")) {
    setup(!strcmp(argv[2], "file"));
    printf("STAGE started\n");
    wait_line();
    for (unsigned k = 0; k < LINES; k++) append(src, 80 + rnext() % 121);
    sink += repaint(1000, 1);
    printf("STAGE filled lines %u bytes %u memory %u\n", count, held, (unsigned)__builtin_wasm_memory_size(0) * 65536u);
    wait_line();
    clear();
    printf("STAGE cleared memory %u\n", (unsigned)__builtin_wasm_memory_size(0) * 65536u);
    wait_line();
    return 0;
  }
  static const char *names[3] = {"malloc", "file", "file_buffered"};
  printf("{");
  for (int m = 0; m < 3; m++) {
    setup(m);
    double a = 1e18, a1 = 0, r = 1e18, r1 = 0, s = 1e18, s1 = 0;
    for (int k = 0; k < 5; k++) { /* 5 x 100,000 lines: the ring is full and dropping from the second batch on */
      double t = t_append(100000); if (!k) a1 = t; if (t < a) a = t;
      t = t_repaint(2000, 1); if (!k) r1 = t; if (t < r) r = t;
      if (m) { t = t_repaint(2000, 0); if (!k) s1 = t; if (t < s) s = t; }
    }
    printf("\"%s_append_ns\": [%.1f, %.1f], \"%s_repaint_ns\": [%.0f, %.0f], ", names[m], a, a1, names[m], r, r1);
    if (m) printf("\"%s_repaint_one_read_ns\": [%.0f, %.0f], ", names[m], s, s1);
    teardown();
  }
  printf("\"lines\": [%u, %u]}\n", LINES, sink & 1);
  return 0;
}
