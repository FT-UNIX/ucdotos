// SPDX-License-Identifier: GPL-2.0-or-later
/* abench: how good is malloc? Replays allocation workloads against the C library's
 * allocator and reports time and memory, and has a stress test with a shadow model.
 *
 *   abench [--json] [--runs N] [--only NAME,NAME] [FILE.atr ...]    time every workload
 *   abench --mem [--growlog] --only NAME [FILE.atr ...]             memory figures of one workload
 *   abench --stress SEED OPS                                        correctness test
 *   abench --growcost PAGES COUNT [touch]                           cost of one memory.grow
 *   abench --list
 *
 * Workloads are the built-in synthetic ones plus every trace file given, or, with no
 * file argument, every *.atr in /usr/share/alloc. A trace is a recording of the malloc,
 * free, realloc and calloc calls of a real program (tools/bench/alloc/record.mjs writes
 * them; the format is described there). Synthetic workloads are built into the same form,
 * so one replay loop runs everything.
 *
 * Time: the replay loop is a noinline function called --runs times (a wasm engine swaps
 * in optimised code between calls, not inside a running loop); best, median and the cold
 * first run are reported, on the process CPU clock. Blocks left by a run are freed between
 * runs, outside the timed part. All workloads run in one process, one after the other.
 * Memory (--mem): run it once per workload in a fresh process, so the heap starts empty.
 * Builds natively too, to time the host's allocator: cc -O2 bin/abench.c -o abench */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <fcntl.h>
#include <unistd.h>
#include <dirent.h>
#ifndef CLOCK_PROCESS_CPUTIME_ID
#define CLOCK_PROCESS_CPUTIME_ID 2
#endif
#define K __attribute__((noinline))

/* Optional functions of an allocator (weak: today's malloc.c has none of them). */
__attribute__((weak)) int __malloc_holes(unsigned *out, int cap, unsigned min);
__attribute__((weak)) void __malloc_walk(void (*fn)(void *, unsigned, void *), void *arg);
__attribute__((weak)) int __malloc_check(void);
#ifdef __wasm__
extern unsigned char __heap_base;
static unsigned mem_bytes(void) { return (unsigned)__builtin_wasm_memory_size(0) << 16; }
static unsigned heap_lo(void) { return ((unsigned)(size_t)&__heap_base + 15) & ~15u; }
#elif defined(ALLOC_NATIVE)
/* Native 32-bit build against one of our allocators (tools/bench/alloc/native.sh): the
 * allocator is compiled with its functions renamed c_malloc and so on, and its
 * memory.grow is the function below, which hands out a fixed address range. */
#include <sys/mman.h>
#define NATIVE_BASE 0x40000000u
static unsigned native_top, native_max = 0x60000000u;   /* ABENCH_ARENA_MB changes it (valgrind needs less) */
unsigned native_size(void) { return (native_top ? native_top : NATIVE_BASE) >> 16; }
unsigned native_grow(unsigned pages) {
  if (!native_top) {
    if (getenv("ABENCH_ARENA_MB")) native_max = (unsigned)atoi(getenv("ABENCH_ARENA_MB")) << 20;
    if (mmap((void *)NATIVE_BASE, native_max, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED | MAP_NORESERVE, -1, 0) == MAP_FAILED) return (unsigned)-1;
    native_top = NATIVE_BASE;
  }
  if (pages > (NATIVE_BASE + native_max - native_top) >> 16) return (unsigned)-1;
  unsigned old = native_top >> 16;
  native_top += pages << 16;
  return old;
}
void *c_malloc(size_t), *c_calloc(size_t, size_t), *c_realloc(void *, size_t);
void c_free(void *);
#define malloc c_malloc
#define calloc c_calloc
#define realloc c_realloc
#define free c_free
static unsigned mem_bytes(void) { return native_size() << 16; }
static unsigned heap_lo(void) { return NATIVE_BASE + 16; }
#else
static unsigned mem_bytes(void) { return 0; }
static unsigned heap_lo(void) { return 0; }
#endif

static double now_ms(void) {
  struct timespec ts;
  clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &ts);
  return (double)ts.tv_sec * 1e3 + (double)ts.tv_nsec / 1e6;
}

/* ---- the workload in memory: pairs (slot << 2 | op, size) ---- */
enum { OP_MALLOC, OP_FREE, OP_REALLOC, OP_CALLOC };
#define MAXOPS 4000000u
#define MAXSLOTS 2000000u
static unsigned ops[2 * MAXOPS], nops, nslots;
static unsigned char *slots[MAXSLOTS];
static unsigned sizes[MAXSLOTS];     /* generators and --mem: size of the block in each slot */
static unsigned fails;

static void emit(unsigned op, unsigned slot, unsigned size) {
  if (nops >= MAXOPS || slot >= MAXSLOTS) return;
  ops[2 * nops] = slot << 2 | op; ops[2 * nops + 1] = size; nops++;
  if (slot >= nslots) nslots = slot + 1;
}
static unsigned rng;
static unsigned rnd(void) { rng = rng * 1103515245u + 12345u; return rng >> 8; }

/* The row of ubench: 200,000 blocks of 16 to 1039 bytes, a window of 1,000 live. */
static void gen_churn(void) {
  unsigned x = 7;
  for (int i = 0; i < 200000; i++) {
    x = x * 1103515245u + 12345u;
    unsigned slot = (x >> 8) % 1000;
    if (sizes[slot]) emit(OP_FREE, slot, 0);
    sizes[slot] = 16 + ((x >> 16) & 1023);
    emit(OP_MALLOC, slot, sizes[slot]);
  }
}
/* Many small blocks, freed in random order. Three rounds of 30,000 blocks of 8 to 128 bytes. */
static void gen_smallrand(void) {
  enum { N = 30000 };
  rng = 1;
  for (int round = 0; round < 3; round++) {
    for (unsigned i = 0; i < N; i++) emit(OP_MALLOC, i, 8 + rnd() % 121);
    for (unsigned i = 0; i < N; i++) sizes[i] = i;
    for (unsigned i = N - 1; i > 0; i--) { unsigned j = rnd() % (i + 1), t = sizes[i]; sizes[i] = sizes[j]; sizes[j] = t; }
    for (unsigned i = 0; i < N; i++) emit(OP_FREE, sizes[i], 0);
  }
}
/* The same blocks freed in the order they were made (a queue): 300,000 blocks of 32 to
 * 1024 bytes, 5,000 live. The shape of a terminal's scrollback or a pipeline. */
static void gen_fifo(void) {
  enum { W = 5000 };
  rng = 2;
  for (unsigned i = 0; i < 300000; i++) {
    unsigned slot = i % W;
    if (i >= W) emit(OP_FREE, slot, 0);
    emit(OP_MALLOC, slot, 32 + rnd() % 993);
  }
}
/* Buffers that grow by realloc. Eight buffers take turns to grow by 64 to 575 bytes up to
 * about 512 KiB each, with a small block allocated between two steps (64 of those live),
 * so a buffer rarely has free space right after it. Then one buffer doubles from 64 KiB
 * to 8 MiB, the way vi reads a file. */
static void gen_grow(void) {
  enum { NB = 8, W = 64 };
  unsigned len[NB] = {0};
  rng = 3;
  for (unsigned i = 0, done = 0; done < NB; i++) {
    unsigned b = i % NB;
    if (len[b] >= 512 * 1024) continue;
    len[b] += 64 + rnd() % 512;
    emit(OP_REALLOC, b, len[b]);          /* a realloc of an empty slot is a malloc */
    if (len[b] >= 512 * 1024) done++;
    unsigned s = NB + i % W;
    if (sizes[s]) emit(OP_FREE, s, 0);
    sizes[s] = 24 + rnd() % 65;
    emit(OP_MALLOC, s, sizes[s]);
  }
  unsigned big = NB + W;
  emit(OP_MALLOC, big, 65536);
  for (unsigned cap = 131072; cap <= 8u << 20; cap *= 2) { emit(OP_REALLOC, big, cap); emit(OP_MALLOC, big + 1, 40); emit(OP_FREE, big + 1, 0); }
}
/* Mixed sizes with long-lived survivors: 150,000 blocks of 16 bytes to 32 KiB (every
 * power of two as likely as the next). One in twenty is never freed; the others live in
 * a window of 2,000. After 100,000, half of the survivors are freed at random. */
static void gen_survivors(void) {
  enum { W = 2000 };
  unsigned nsurv = 0;
  rng = 4;
  for (unsigned i = 0; i < 150000; i++) {
    unsigned e = 4 + rnd() % 11, size = (1u << e) + rnd() % (1u << e);
    if (rnd() % 20 == 0) { emit(OP_MALLOC, W + nsurv, size); sizes[W + nsurv++] = size; continue; }
    unsigned slot = rnd() % W;
    if (sizes[slot]) emit(OP_FREE, slot, 0);
    sizes[slot] = size;
    emit(OP_MALLOC, slot, size);
    if (i == 100000)
      for (unsigned k = 0; k < nsurv; k++) if (rnd() & 1) { emit(OP_FREE, W + k, 0); sizes[W + k] = 0; }
  }
}
/* Holes that cannot be used: 20,000 blocks of 64 bytes, every second one freed, then
 * 10,000 of 128 bytes, the remaining 64s freed, then 5,000 of 256 bytes. */
static void gen_holes(void) {
  enum { N = 20000 };
  for (unsigned i = 0; i < N; i++) emit(OP_MALLOC, i, 64);
  for (unsigned i = 0; i < N; i += 2) emit(OP_FREE, i, 0);
  for (unsigned i = 0; i < N / 2; i++) emit(OP_MALLOC, N + i, 128);
  for (unsigned i = 1; i < N; i += 2) emit(OP_FREE, i, 0);
  for (unsigned i = 0; i < N / 4; i++) emit(OP_MALLOC, 2 * N + i, 256);
}

struct work { char name[40]; char path[160]; void (*gen)(void); double best, med, first; unsigned n; };
static struct work works[64] = {
  {"s-churn", "", gen_churn, 0, 0, 0, 0},
  {"s-smallrand", "", gen_smallrand, 0, 0, 0, 0},
  {"s-fifo", "", gen_fifo, 0, 0, 0, 0},
  {"s-grow", "", gen_grow, 0, 0, 0, 0},
  {"s-survivors", "", gen_survivors, 0, 0, 0, 0},
  {"s-holes", "", gen_holes, 0, 0, 0, 0},
};
static int nworks = 6;

static void add_file(const char *path) {
  if (nworks >= 64) return;
  struct work *w = &works[nworks];
  const char *base = strrchr(path, '/');
  base = base ? base + 1 : path;
  size_t len = strlen(base);
  if (len < 5 || strcmp(base + len - 4, ".atr")) return;
  snprintf(w->name, sizeof w->name, "t-%.*s", (int)(len - 4 > 36 ? 36 : len - 4), base);
  snprintf(w->path, sizeof w->path, "%s", path);
  w->gen = 0;
  nworks++;
}
static int cmpwork(const void *a, const void *b) { return strcmp(((const struct work *)a)->name, ((const struct work *)b)->name); }

static int load(struct work *w) {
  nops = nslots = 0;
  memset(sizes, 0, sizeof sizes);
  if (w->gen) { w->gen(); memset(sizes, 0, sizeof sizes); return 0; }
  int fd = open(w->path, O_RDONLY);
  if (fd < 0) { fprintf(stderr, "abench: cannot open %s\n", w->path); return -1; }
  unsigned hdr[3];
  if (read(fd, hdr, 12) != 12 || hdr[0] != 0x31525441u || hdr[1] > MAXOPS || hdr[2] > MAXSLOTS) { fprintf(stderr, "abench: %s: not a trace, or too large\n", w->path); close(fd); return -1; }
  size_t want = (size_t)hdr[1] * 8, got = 0;
  while (got < want) { ssize_t r = read(fd, (char *)ops + got, want - got); if (r <= 0) break; got += (size_t)r; }
  close(fd);
  if (got != want) { fprintf(stderr, "abench: %s: short file\n", w->path); return -1; }
  nops = hdr[1]; nslots = hdr[2];
  return 0;
}

/* ---- replay, timed ---- */
K static unsigned replay(const unsigned *op, unsigned n) {
  unsigned acc = 0;
  for (unsigned i = 0; i < n; i++) {
    unsigned w = op[2 * i], size = op[2 * i + 1], s = w >> 2;
    unsigned char *p;
    switch (w & 3) {
    case OP_MALLOC:
      p = malloc(size); slots[s] = p;
      if (!p) fails++; else if (size) { p[0] = (unsigned char)i; p[size - 1] = 1; }
      break;
    case OP_FREE: free(slots[s]); slots[s] = 0; break;
    case OP_REALLOC:
      p = realloc(slots[s], size);
      if (!p) fails++; else { slots[s] = p; acc += p[0]; p[size - 1] = 2; }
      break;
    default:
      p = calloc(1, size); slots[s] = p;
      if (!p) fails++; else if (size) acc += p[size - 1];
    }
  }
  return acc;
}
K static void free_all(void) { for (unsigned i = 0; i < nslots; i++) if (slots[i]) { free(slots[i]); slots[i] = 0; } }
static volatile unsigned sink;
static int cmpd(const void *a, const void *b) { double x = *(const double *)a, y = *(const double *)b; return x < y ? -1 : x > y; }

/* ---- replay with memory figures (--mem) ---- */
#define MAXHOLES 65536
static unsigned holes_buf[2 * MAXHOLES];
static unsigned big_holes(unsigned *count) {
  *count = 0;
  if (!__malloc_holes) return 0;
  int n = __malloc_holes(holes_buf, MAXHOLES, 65536);
  unsigned sum = 0;
  for (int i = 0; i < n; i++) sum += holes_buf[2 * i + 1];
  *count = (unsigned)n;
  return sum;
}
static int growlog;   /* --growlog: with --mem, print every growth of the memory */
static void replay_mem(struct work *wk) {
  unsigned lo = heap_lo(), mem0 = mem_bytes();
  unsigned live = 0, peak_live = 0, heap = mem0 - lo, live_at_grow = 0, max_gap = 0, gap_live = 0, gap_heap = 0, high = 0, blocks = 0, peak_blocks = 0;
  unsigned every = nops / 200 + 1, fb_max = 0, fb_n = 0;   /* free blocks, counted 200 times along the way */
  unsigned grows = 0;                                      /* times the memory size changed between two calls */
  unsigned long long fb_sum = 0;
  for (unsigned i = 0; i < nops; i++) {
    if (__malloc_holes && i % every == every - 1) {
      unsigned c = (unsigned)__malloc_holes(holes_buf, MAXHOLES, 0);
      if (c > fb_max) fb_max = c;
      fb_sum += c; fb_n++;
    }
    unsigned w = ops[2 * i], size = ops[2 * i + 1], s = w >> 2;
    unsigned char *p = 0;
    switch (w & 3) {
    case OP_MALLOC: p = slots[s] = malloc(size); if (p) { live += size; sizes[s] = size; blocks++; } else fails++; break;
    case OP_FREE: free(slots[s]); slots[s] = 0; live -= sizes[s]; sizes[s] = 0; blocks--; break;
    case OP_REALLOC:
      p = realloc(slots[s], size);
      if (p) { if (!slots[s]) blocks++; slots[s] = p; live += size - sizes[s]; sizes[s] = size; } else fails++;
      break;
    default: p = slots[s] = calloc(1, size); if (p) { live += size; sizes[s] = size; blocks++; } else fails++;
    }
    if (p) { if (size) { p[0] = 1; p[size - 1] = 1; } if ((unsigned)(size_t)p + size - lo > high) high = (unsigned)(size_t)p + size - lo; }
    unsigned h = mem_bytes() - lo;
    if (h != heap) { if (growlog) printf("  grow at call %u (%s of %u bytes): heap %u -> %u, live %u\n", i, (w & 3) == OP_REALLOC ? "realloc" : (w & 3) == OP_CALLOC ? "calloc" : "malloc", size, heap, h, live); heap = h; live_at_grow = live; grows++; }
    if (live > peak_live) peak_live = live;
    if (blocks > peak_blocks) peak_blocks = blocks;
    if (heap > live && heap - live > max_gap) { max_gap = heap - live; gap_live = live; gap_heap = heap; }
  }
  double h0 = now_ms();
  unsigned nh1, nh2, holes_end = big_holes(&nh1), live_end = live, blocks_end = blocks;
  double holes_ms = now_ms() - h0;     /* what one enumeration costs at this point (a single cold call) */
  free_all();
  unsigned holes_after = big_holes(&nh2);
  printf("{\"name\": \"%s\", \"ops\": %u, \"slots\": %u, \"fails\": %u, \"start_heap\": %u, \"heap\": %u, \"grown_pages\": %u, \"peak_live\": %u, \"peak_blocks\": %u, "
         "\"live_at_last_grow\": %u, \"high_water\": %u, \"max_gap\": %u, \"gap_live\": %u, \"gap_heap\": %u, \"live_end\": %u, \"blocks_end\": %u, "
         "\"hooks\": %d, \"big_holes_end\": %u, \"big_holes_end_n\": %u, \"big_holes_after_free_all\": %u, \"big_holes_after_n\": %u, \"free_blocks_max\": %u, \"free_blocks_mean\": %u, \"grows\": %u, \"holes_call_ms\": %.3f}\n",
         wk->name, nops, nslots, fails, mem0 - lo, heap, (mem_bytes() - mem0) >> 16, peak_live, peak_blocks, live_at_grow, high, max_gap, gap_live, gap_heap,
         live_end, blocks_end, __malloc_holes ? 1 : 0, holes_end, nh1, holes_after, nh2, fb_max, fb_n ? (unsigned)(fb_sum / fb_n) : 0, grows, holes_ms);
}

/* ---- stress test with a shadow model ---- */
#define NSH 4096
struct sh { unsigned char *p; unsigned size, tag; };
static struct sh sh[NSH];
static unsigned order[NSH], errors, walk_seen, walk_bad, align_or;
static unsigned char pat(unsigned tag, unsigned k) { return (unsigned char)(tag * 31 + k * 7 + (k >> 8)); }
/* large blocks are filled and checked at both ends only, to keep the test fast */
#define EDGE 1024u
static void fill(struct sh *b) {
  for (unsigned k = 0; k < b->size; k++) { if (k == EDGE && b->size > 2 * EDGE) k = b->size - EDGE; b->p[k] = pat(b->tag, k); }
}
static int verify(struct sh *b, unsigned upto) {
  for (unsigned k = 0; k < upto; k++) {
    if (k == EDGE && b->size > 2 * EDGE) { k = b->size - EDGE; if (k >= upto) break; }
    if (b->p[k] != pat(b->tag, k)) return 0;
  }
  return 1;
}
static void bad(const char *what, unsigned a, unsigned b) {
  if (errors++ < 20) printf("  ERROR %s (%u, %u)\n", what, a, b);
}
static int cmpaddr(const void *a, const void *b) {
  unsigned char *x = sh[*(const unsigned *)a].p, *y = sh[*(const unsigned *)b].p;
  return x < y ? -1 : x > y;
}
static unsigned nlive;
static void walk_cb(void *p, unsigned usable, void *arg) {
  (void)arg;
  unsigned lo = 0, hi = nlive;        /* find p among the live blocks of the model */
  while (lo < hi) { unsigned mid = (lo + hi) / 2; if (sh[order[mid]].p < (unsigned char *)p) lo = mid + 1; else hi = mid; }
  if (lo < nlive && sh[order[lo]].p == (unsigned char *)p) { walk_seen++; if (usable < sh[order[lo]].size) walk_bad++; }
}
static unsigned others;                /* blocks in use that the test did not allocate (stdio, argv) */
static void count_cb(void *p, unsigned usable, void *arg) { (void)p; (void)usable; ++*(unsigned *)arg; }
static void audit(unsigned at, int scribble) {
  nlive = 0;
  for (unsigned i = 0; i < NSH; i++) if (sh[i].p) order[nlive++] = i;
  qsort(order, nlive, sizeof order[0], cmpaddr);
  for (unsigned i = 0; i < nlive; i++) {
    struct sh *b = &sh[order[i]];
    if (i + 1 < nlive && b->p + b->size > sh[order[i + 1]].p) bad("two live blocks overlap", at, order[i]);
    if (mem_bytes() && ((unsigned)(size_t)b->p < heap_lo() || (unsigned)(size_t)b->p + b->size > mem_bytes())) bad("block outside the heap", at, order[i]);
  }
  if (__malloc_check) { int e = __malloc_check(); if (e) bad("allocator self check", at, (unsigned)e); }
  if (__malloc_walk) {
    unsigned total = 0;
    walk_seen = walk_bad = 0;
    __malloc_walk(walk_cb, 0);
    __malloc_walk(count_cb, &total);
    if (walk_seen != nlive) bad("walk did not report every live block", walk_seen, nlive);
    if (walk_bad) bad("walk reported a block smaller than requested", at, walk_bad);
    if (total != nlive + others) bad("walk reported blocks nobody holds", total, nlive + others);
  }
  if (__malloc_holes) {
    static const unsigned mins[3] = {0, 64, 65536};
    int n = __malloc_holes(holes_buf, MAXHOLES, mins[at % 3]);
    unsigned j = 0, prev_end = 0;
    for (int i = 0; i < n; i++) {
      unsigned a = holes_buf[2 * i], len = holes_buf[2 * i + 1];
      if (a < prev_end) bad("holes not sorted or overlapping", at, a);
      if (len < mins[at % 3]) bad("hole smaller than asked", at, len);
      prev_end = a + len;
      while (j < nlive && (unsigned)(size_t)sh[order[j]].p + sh[order[j]].size <= a) j++;
      if (j < nlive && (unsigned)(size_t)sh[order[j]].p < a + len) bad("hole overlaps a live block", at, a);
      /* what a migration does to a hole: it does not copy it. Anything the allocator
       * still needed in there is now gone, and the checks that follow will notice. */
      if (scribble) memset((void *)(size_t)a, 0xA5, len);
    }
  }
}
/* Someone else grows the memory (a library with its own pages, the trace recorder): the
 * allocator must leave those pages alone and carry on in a new region after them. */
static unsigned char *foreign[64];
static unsigned nforeign;
static void foreign_grow(void) {
  if (nforeign == 64) return;
#ifdef __wasm__
  unsigned old = (unsigned)__builtin_wasm_memory_grow(0, 1);
#elif defined(ALLOC_NATIVE)
  unsigned old = native_grow(1);
#else
  unsigned old = (unsigned)-1;
#endif
  if (old == (unsigned)-1) return;
  foreign[nforeign] = (unsigned char *)(size_t)(old << 16);
  memset(foreign[nforeign++], 0x5A, 65536);
}
static void foreign_check(void) {
  for (unsigned i = 0; i < nforeign; i++)
    for (unsigned k = 0; k < 65536; k++) if (foreign[i][k] != 0x5A) { bad("the allocator wrote into memory it did not grow", i, k); break; }
}
static unsigned stress_size(void) {
  unsigned r = rnd() % 100;
  if (r < 1) return 0;
  if (r < 55) return 1 + rnd() % 128;
  if (r < 75) return 129 + rnd() % 400;
  if (r < 90) return 257 + rnd() % 4000;
  if (r < 98) return 4096 + rnd() % 61440;
  return 65536 + rnd() % (1u << 20);
}
static int stress(unsigned seed, unsigned count) {
  unsigned tag = 1, live_bytes = 0, peak = 0, moved = 0, inplace = 0;
  rng = seed;
  printf("abench stress: seed %u, %u operations, hooks: holes %s, walk %s, self check %s\n", seed, count,
         __malloc_holes ? "yes" : "no", __malloc_walk ? "yes" : "no", __malloc_check ? "yes" : "no");
  if (__malloc_walk) __malloc_walk(count_cb, &others);
  for (unsigned i = 0; i < count; i++) {
    struct sh *b = &sh[rnd() % NSH];
    unsigned r = rnd() % 100;
    /* phases: the heap fills, drains, and fills again */
    unsigned phase = (i / (count / 6 + 1)) & 1, pfree = phase ? 70 : 35;
    if (live_bytes > (48u << 20)) pfree = 95;
    if (!b->p) {
      unsigned size = stress_size();
      int zero = r < 20;
      if (zero) { unsigned cnt = 1 + rnd() % 3; b->p = calloc(cnt, size); size *= cnt; }
      else b->p = r < 30 ? realloc(0, size) : malloc(size);
      if (!b->p) { bad("allocation failed", i, size); continue; }
      if (zero) for (unsigned k = 0; k < size; k++) if (b->p[k]) { bad("calloc memory not zero", i, k); break; }
      b->size = size; b->tag = tag++;
      align_or |= (unsigned)(size_t)b->p;
      fill(b);
      live_bytes += size;
    } else if (r < pfree) {
      if (!verify(b, b->size)) bad("contents changed before free", i, b->tag);
      free(b->p);
      live_bytes -= b->size;
      b->p = 0;
    } else {
      unsigned size = stress_size(), keep = size < b->size ? size : b->size;
      if (!size) size = 1, keep = b->size ? 1 : 0;
      if (!verify(b, b->size)) bad("contents changed before realloc", i, b->tag);
      unsigned char *q = realloc(b->p, size);
      if (!q) { bad("realloc failed", i, size); continue; }
      if (q == b->p) inplace++; else moved++;
      b->p = q;
      if (!verify(b, keep)) bad("realloc lost contents", i, b->tag);
      live_bytes += size - b->size;
      b->size = size; b->tag = tag++;
      align_or |= (unsigned)(size_t)q;
      fill(b);
    }
    if (live_bytes > peak) peak = live_bytes;
    if (i % 1024 == 1023) audit(i / 1024, 1);
    if (i % 16384 == 16383) foreign_grow();
    /* twice on the way: everything is freed, so emptied slabs and areas go back and their memory is used again */
    if (i == count / 3 || i == count / 3 * 2) {
      for (unsigned k = 0; k < NSH; k++) if (sh[k].p) {
        if (!verify(&sh[k], sh[k].size)) bad("contents changed before the drain", i, sh[k].tag);
        free(sh[k].p); sh[k].p = 0;
      }
      live_bytes = 0;
      audit(i, 1);
    }
  }
  for (unsigned i = 0; i < NSH; i++) if (sh[i].p) {
    if (!verify(&sh[i], sh[i].size)) bad("contents changed at the end", i, sh[i].tag);
    if (i & 1) { void *z = realloc(sh[i].p, 0); if (z) bad("realloc(p, 0) returned a pointer", i, 0); } else free(sh[i].p);
    sh[i].p = 0;
  }
  audit(0, 0);
  foreign_check();
  /* edge cases */
  void *z = malloc(0), *z2 = malloc(0);
  if (!z || z == z2) bad("malloc(0) is not a pointer of its own", 0, 0);
  free(z); free(z2); free(0);
  audit(1, 0);
  unsigned al = align_or & -align_or;
  printf("  peak live %u bytes, memory %u bytes, realloc in place %u, moved %u, every pointer a multiple of %u, %u foreign pages\n", peak, mem_bytes(), inplace, moved, al, nforeign);
  printf("abench stress: %u errors\n", errors);
  /* Sizes that wrap around 32 bits. Asked last and reported apart: an allocator that
   * gets them wrong has a damaged heap afterwards. */
  volatile size_t ca = 0x10000, cb = 0x10001, hs = (size_t)-16;
  void *over = calloc(ca, cb);
  printf("  calloc(65536, 65537): %s\n", over ? "RETURNED A BLOCK (the size wrapped)" : "refused");
  void *huge = malloc(hs);
  printf("  malloc((size_t)-16): %s\n", huge ? "RETURNED A BLOCK (the size wrapped)" : "refused");
  if (!over && !huge) {
    unsigned char *a = malloc(100), *c = malloc(100);
    if (!a || !c || a == c) bad("heap broken after the huge requests", 0, 0);
    free(a); free(c);
    audit(2, 0);
    if (errors) printf("abench stress: %u errors after the huge requests\n", errors);
  }
  return errors ? 1 : 0;
}

/* What one memory.grow costs: COUNT calls of PAGES pages each, in batches of 64 calls. With
 * TOUCH, one byte of every new page is written as well (the first write is what makes the
 * operating system hand out memory). Fresh process per figure: memory only grows. */
K static unsigned grow_batch(unsigned pages, unsigned n, int touch) {
  unsigned ok = 0;
#ifdef __wasm__
  for (unsigned i = 0; i < n; i++) {
    unsigned old = (unsigned)__builtin_wasm_memory_grow(0, pages);
    if (old == (unsigned)-1) break;
    if (touch) for (unsigned p = 0; p < pages; p++) *(volatile unsigned char *)(size_t)((old + p) << 16) = 1;
    ok++;
  }
#else
  (void)pages; (void)n; (void)touch;
#endif
  return ok;
}
static int growcost(unsigned pages, unsigned count, int touch) {
  double t[64];
  unsigned nb = count / 64, done = 0;
  if (nb < 1) nb = 1;
  if (nb > 64) nb = 64;
  for (unsigned b = 0; b < nb; b++) { double t0 = now_ms(); done += grow_batch(pages, 64, touch); t[b] = now_ms() - t0; }
  double first = t[0];
  qsort(t, nb, sizeof t[0], cmpd);
  printf("{\n  \"results\": [\n    {\"name\": \"grow-%u%s\", \"unit\": \"us\", \"value\": %.3f, \"median\": %.3f, \"first_batch\": %.3f, \"calls\": %u, \"memory_bytes\": %u}\n  ]\n}\n",
         pages, touch ? "-touch" : "", t[0] * 1000 / 64, t[nb / 2] * 1000 / 64, first * 1000 / 64, done, mem_bytes());
  return 0;
}

int main(int argc, char **argv) {
  int json = 0, runs = 7, mem = 0, list = 0, nfiles = 0;
  const char *only = NULL;
  for (int i = 1; i < argc; i++) {
    if (!strcmp(argv[i], "--json")) json = 1;
    else if (!strcmp(argv[i], "--mem")) mem = 1;
    else if (!strcmp(argv[i], "--growlog")) growlog = 1;
    else if (!strcmp(argv[i], "--list")) list = 1;
    else if (!strcmp(argv[i], "--runs") && i + 1 < argc) runs = atoi(argv[++i]);
    else if (!strcmp(argv[i], "--only") && i + 1 < argc) only = argv[++i];
    else if (!strcmp(argv[i], "--growcost") && i + 2 < argc) return growcost((unsigned)atoi(argv[i + 1]), (unsigned)atoi(argv[i + 2]), i + 3 < argc && !strcmp(argv[i + 3], "touch"));
    else if (!strcmp(argv[i], "--stress") && i + 2 < argc) return stress((unsigned)strtoul(argv[i + 1], 0, 10), (unsigned)strtoul(argv[i + 2], 0, 10));
    else if (argv[i][0] != '-') { add_file(argv[i]); nfiles++; }
    else { fprintf(stderr, "usage: abench [--json] [--runs N] [--only NAME,NAME] [--mem] [--list] [--stress SEED OPS] [FILE.atr ...]\n"); return 2; }
  }
  if (!nfiles) {
    DIR *d = opendir("/usr/share/alloc");
    struct dirent *e;
    char path[200];
    while (d && (e = readdir(d))) { snprintf(path, sizeof path, "/usr/share/alloc/%s", e->d_name); add_file(path); }
    if (d) closedir(d);
  }
  qsort(works, (size_t)nworks, sizeof works[0], cmpwork);
  if (runs < 1) runs = 1;
  if (runs > 64) runs = 64;
  for (int k = 0; k < nworks; k++) {
    struct work *w = &works[k];
    w->best = -1;
    if (only) {       /* exact names, separated by commas */
      const char *hit = strstr(only, w->name);
      size_t len = strlen(w->name);
      if (!hit || (hit != only && hit[-1] != ',') || (hit[len] && hit[len] != ',')) continue;
    }
    if (list) { printf("%s\n", w->name); continue; }
    if (load(w)) continue;
    w->n = nops;
    if (mem) { replay_mem(w); continue; }
    /* a short workload is replayed several times per run, so a run is long enough to time */
    unsigned reps = nops && nops < 100000 ? 100000 / nops + 1 : 1;
    double t[64];
    for (int r = 0; r < runs; r++) {
      t[r] = 0;
      for (unsigned k = 0; k < reps; k++) {
        double t0 = now_ms();
        sink += replay(ops, nops);
        t[r] += now_ms() - t0;
        free_all();
      }
      t[r] /= reps;
    }
    w->first = t[0];
    qsort(t, (size_t)runs, sizeof t[0], cmpd);
    w->best = t[0];
    w->med = t[runs / 2];
  }
  if (mem || list) return 0;
#ifdef __wasm__
  const char *where = "UC.OS (wasm32)";
#else
  const char *where = "native";
#endif
  if (json) {
    printf("{\n  \"system\": \"%s\",\n  \"method\": \"best of %d replays on the process CPU clock; first = cold first replay\",\n  \"failed_allocations\": %u,\n  \"memory_bytes\": %u,\n  \"results\": [\n", where, runs, fails, mem_bytes());
    int first = 1;
    for (int k = 0; k < nworks; k++) {
      if (works[k].best < 0) continue;
      printf("%s    {\"name\": \"%s\", \"unit\": \"ms\", \"value\": %.3f, \"median\": %.3f, \"first_batch\": %.3f, \"ops\": %u}", first ? "" : ",\n", works[k].name, works[k].best, works[k].med, works[k].first, works[k].n);
      first = 0;
    }
    printf("\n  ]\n}\n");
  } else {
    printf("abench on %s: milliseconds per replay, best and median of %d, and the cold first replay\n", where, runs);
    printf("  %-28s %9s %9s %9s %9s %9s\n", "workload", "ops", "best", "median", "first", "ns/op");
    for (int k = 0; k < nworks; k++)
      if (works[k].best >= 0) printf("  %-28s %9u %9.2f %9.2f %9.2f %9.1f\n", works[k].name, works[k].n, works[k].best, works[k].med, works[k].first, works[k].best * 1e6 / (works[k].n ? works[k].n : 1));
    if (fails) printf("  %u allocations failed\n", fails);
  }
  return 0;
}
