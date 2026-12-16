// SPDX-License-Identifier: GPL-2.0-or-later
/* fontcmp.c - prototype check: a font opened by file descriptor (outlines read per glyph)
 * must give what the same font gives when the whole file is in memory.
 *
 *   cc -O2 -Ilibgfx -o build-font/native/fontcmp tools/fontcmp.c libgfx/ttf.c libgfx/ttf_fd.c -lm
 *   fontcmp cmp FONT PX...       every code point, every glyph, both ways, byte for byte
 *   fontcmp hash FONT PX...      a hash of every whole-file render (also builds against the
 *                                unchanged ttf.c with -DPRISTINE, to compare with main)
 *   fontcmp edge FONT SCRATCH    removed, cut and rewritten files while the font is open
 *   fontcmp fuzz FONT SCRATCH N SEED   damaged copies: both ways must agree
 */
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "ttf.h"

static unsigned char *slurp(const char *p, unsigned *n) {
  FILE *f = fopen(p, "rb");
  if (!f) { perror(p); exit(2); }
  fseek(f, 0, SEEK_END); *n = (unsigned)ftell(f); fseek(f, 0, SEEK_SET);
  unsigned char *b = malloc(*n + 1);
  if (fread(b, 1, *n, f) != *n) exit(2);
  fclose(f);
  return b;
}
static unsigned long long fnv(unsigned long long h, const void *p, size_t n) {
  const unsigned char *b = p;
  for (size_t i = 0; i < n; i++) { h ^= b[i]; h *= 1099511628211ull; }
  return h;
}
static unsigned long long hash_glyph(unsigned long long h, int err, const ttf_glyph *g) {
  int v[6] = {err, g->w, g->h, g->left, g->top, g->advance};
  h = fnv(h, v, sizeof v);
  if (g->cov) h = fnv(h, g->cov, (size_t)g->w * g->h);
  return h;
}

static int cmd_hash(int argc, char **argv) {
  unsigned n;
  unsigned char *d = slurp(argv[0], &n);
  ttf_font f;
  if (ttf_open(&f, d, n)) { fprintf(stderr, "cannot open\n"); return 1; }
  for (int s = 1; s < argc; s++) {
    float px = (float)atof(argv[s]);
    unsigned long long h = 1469598103934665603ull;
    for (int g = 0; g < f.num_glyphs; g++) {
      ttf_glyph r;
      int e = ttf_render(&f, g, px, &r);
      h = hash_glyph(h, e, &r);
      ttf_glyph_free(&r);
    }
    ttf_cache *c = ttf_cache_new(&f, px, 64);
    for (unsigned cp = 0x2500; cp <= 0x1FBFF; cp++) {
      if (!ttf_is_cell_glyph(cp) || !ttf_glyph_index(&f, cp)) continue;
      const ttf_glyph *r = ttf_cache_get(c, cp);
      h = hash_glyph(h, 0, r);
    }
    ttf_cache_free(c);
    printf("%s %g px: %d glyphs, hash %016llx\n", argv[0], px, f.num_glyphs, h);
  }
  return 0;
}

#ifndef PRISTINE
static int same(int ea, const ttf_glyph *a, int eb, const ttf_glyph *b) {
  return ea == eb && a->w == b->w && a->h == b->h && a->left == b->left && a->top == b->top && a->advance == b->advance &&
         !a->cov == !b->cov && (!a->cov || !memcmp(a->cov, b->cov, (size_t)a->w * a->h));
}

static int cmd_cmp(int argc, char **argv) {
  unsigned n;
  unsigned char *d = slurp(argv[0], &n);
  ttf_font a, b;
  int ra = ttf_open(&a, d, n), rb = ttf_open_fd(&b, open(argv[0], O_RDONLY));
  if (ra || rb) { fprintf(stderr, "open: whole %d, fd %d\n", ra, rb); return 1; }
  long bad = 0;
#define SAME(x) if (a.x != b.x) { printf("field " #x " differs\n"); bad++; }
  SAME(glyf_len) SAME(loca_len) SAME(hmtx_len) SAME(cmap_sub_len) SAME(cmap_format) SAME(units_per_em) SAME(num_glyphs)
  SAME(loca_long) SAME(num_hmetrics) SAME(ascender) SAME(descender) SAME(line_gap) SAME(x_min) SAME(y_min) SAME(x_max) SAME(y_max) SAME(advance_m)
  long mapped = 0;
  for (unsigned cp = 0; cp <= 0x10ffff; cp++) {
    int ga = ttf_glyph_index(&a, cp), gb = ttf_glyph_index(&b, cp);
    if (ga) mapped++;
    if (ga != gb) { if (bad < 10) printf("U+%04X maps to %d and %d\n", cp, ga, gb); bad++; }
  }
  for (int g = 0; g < a.num_glyphs; g++) if (ttf_glyph_advance_units(&a, g) != ttf_glyph_advance_units(&b, g)) bad++;
  printf("%s: %d glyphs, %ld code points mapped, tables kept in memory %u bytes of %u\n", argv[0], a.num_glyphs, mapped, b.len, n);
  for (int s = 1; s < argc; s++) {
    float px = (float)atof(argv[s]);
    ttf_metrics ma, mb;
    ttf_metrics_px(&a, px, &ma); ttf_metrics_px(&b, px, &mb);
    if (memcmp(&ma, &mb, sizeof ma)) { printf("metrics differ at %g px\n", px); bad++; }
    long pixels = 0, empty = 0, errs = 0, cells = 0, before = bad;
    ttf_io_stats s0 = ttf_stats;
    for (int g = 0; g < a.num_glyphs; g++) {
      ttf_glyph x, y;
      int ea = ttf_render(&a, g, px, &x), eb = ttf_render(&b, g, px, &y);
      if (!same(ea, &x, eb, &y)) { if (bad < 10) printf("glyph %d differs at %g px (errors %d, %d)\n", g, px, ea, eb); bad++; }
      if (ea) errs++; else if (!x.cov) empty++;
      pixels += (long)x.w * x.h;
      ttf_glyph_free(&x); ttf_glyph_free(&y);
    }
    ttf_io_stats s1 = ttf_stats;
    /* the cache's stretched form of the glyphs that tile the grid */
    ttf_cache *ca = ttf_cache_new(&a, px, 64), *cb = ttf_cache_new(&b, px, 64);
    for (unsigned cp = 0x2500; cp <= 0x1FBFF; cp++) {
      if (!ttf_is_cell_glyph(cp) || !ttf_glyph_index(&a, cp)) continue;
      const ttf_glyph *x = ttf_cache_get(ca, cp), *y = ttf_cache_get(cb, cp);
      cells++;
      if (!same(0, x, 0, y)) { if (bad < 10) printf("cell U+%04X differs at %g px\n", cp, px); bad++; }
    }
    ttf_cache_free(ca); ttf_cache_free(cb);
    printf("  %g px: %d glyphs (%ld empty, %ld errors) and %ld cell glyphs compared, %ld pixels, %ld differences; %u reads, %u bytes (%u reads more than glyphs with an outline: components)\n",
           px, a.num_glyphs, empty, errs, cells, pixels, bad - before, (s1.glyph_reads - s0.glyph_reads) / 1, s1.glyph_bytes - s0.glyph_bytes,
           (s1.glyph_reads - s0.glyph_reads) - (unsigned)(a.num_glyphs - empty - errs));
  }
  /* shape of the font: simple, composite, empty; the largest outline */
  {
    long simple = 0, comp = 0, none = 0; unsigned maxlen = 0;
    for (int g = 0; g < a.num_glyphs; g++) {
      unsigned o0, o1;
      const unsigned char *l = d + a.loca;
      if (a.loca_long) { o0 = (unsigned)l[g*4]<<24 | l[g*4+1]<<16 | l[g*4+2]<<8 | l[g*4+3]; o1 = (unsigned)l[g*4+4]<<24 | l[g*4+5]<<16 | l[g*4+6]<<8 | l[g*4+7]; }
      else { o0 = (l[g*2]<<8 | l[g*2+1]) * 2u; o1 = (l[g*2+2]<<8 | l[g*2+3]) * 2u; }
      if (o1 <= o0) { none++; continue; }
      if (o1 - o0 > maxlen) maxlen = o1 - o0;
      if (d[a.glyf + o0] & 0x80) comp++; else simple++;
    }
    printf("  outlines: %ld simple, %ld composite, %ld without an outline; largest %u bytes; mean %.0f bytes\n", simple, comp, none, maxlen,
           (double)a.glyf_len / (double)(simple + comp));
  }
  ttf_close(&b);
  printf("%s: %ld differences\n", argv[0], bad);
  return bad != 0;
}

static void copy_file(const char *from, const char *to, long cut) {
  unsigned n;
  unsigned char *d = slurp(from, &n);
  FILE *f = fopen(to, "wb");
  if (!f) { perror(to); exit(2); }
  fwrite(d, 1, cut >= 0 && (unsigned)cut < n ? (unsigned)cut : n, f);
  fclose(f);
  free(d);
}

static int cmd_edge(int argc, char **argv) {
  (void)argc;
  const char *font = argv[0], *tmp = argv[1];
  int fails = 0;
  ttf_font f;
  ttf_glyph g;
  /* 1. the file is removed while the font is open */
  copy_file(font, tmp, -1);
  if (ttf_open_file(&f, tmp)) { printf("cannot open the copy\n"); return 1; }
  int gi = ttf_glyph_index(&f, 'A');
  unlink(tmp);
  int r = ttf_render(&f, gi, 16, &g);
  printf("removed while open: render 'A' = %d, %dx%d (expected 0 and a bitmap)\n", r, g.w, g.h);
  if (r != 0 || !g.cov) fails++;
  ttf_glyph_free(&g);
  ttf_close(&f);
  /* 2. the file is cut to nothing while the font is open */
  copy_file(font, tmp, -1);
  if (ttf_open_file(&f, tmp)) return 1;
  if (truncate(tmp, 0)) perror("truncate");
  r = ttf_render(&f, gi, 16, &g);
  printf("cut to 0 bytes while open: render 'A' = %d (expected %d, TTF_ERR_GLYPH), bitmap %s\n", r, TTF_ERR_GLYPH, g.cov ? "yes" : "none");
  if (r != TTF_ERR_GLYPH || g.cov) fails++;
  ttf_cache *c = ttf_cache_new(&f, 16, 32);
  const ttf_glyph *cg = ttf_cache_get(c, 'A');
  ttf_metrics m; ttf_metrics_px(&f, 16, &m);
  printf("  through the cache: empty glyph with advance %d (cell %d)\n", cg->advance, m.advance);
  if (cg->cov || cg->advance != m.advance) fails++;
  ttf_cache_free(c);
  ttf_close(&f);
  /* 3. the file is replaced by random bytes of the same size while the font is open */
  copy_file(font, tmp, -1);
  if (ttf_open_file(&f, tmp)) return 1;
  {
    unsigned n; unsigned char *d = slurp(tmp, &n);
    srand(7);
    for (unsigned i = 0; i < n; i++) d[i] = (unsigned char)rand();
    FILE *o = fopen(tmp, "r+b"); fwrite(d, 1, n, o); fclose(o); free(d);
  }
  int ok = 0, err = 0;
  for (int i = 0; i < f.num_glyphs; i++) { if (ttf_render(&f, i, 16, &g) == 0) ok++; else err++; ttf_glyph_free(&g); }
  printf("rewritten with random bytes while open: %d glyphs rendered something, %d gave an error, no fault\n", ok, err);
  ttf_close(&f);
  /* 4. a file too short to be a font, a missing file, a file cut inside glyf before opening */
  copy_file(font, tmp, 8);
  r = ttf_open_file(&f, tmp);
  printf("8-byte file: open = %d\n", r); if (r == 0) fails++;
  unlink(tmp);
  r = ttf_open_file(&f, tmp);
  printf("missing file: open = %d\n", r); if (r == 0) fails++;
  {
    unsigned n; unsigned char *d = slurp(font, &n); free(d);
    copy_file(font, tmp, (long)n - 1000);
    r = ttf_open_file(&f, tmp);
    unsigned n2; unsigned char *d2 = slurp(tmp, &n2);
    ttf_font w; int rw = ttf_open(&w, d2, n2);
    printf("file cut 1000 bytes short before opening: open by fd = %d, whole = %d\n", r, rw);
    if (r != rw) fails++;
    if (r == 0) ttf_close(&f);
    free(d2);
  }
  unlink(tmp);
  printf("edge cases: %d unexpected\n", fails);
  return fails != 0;
}

static int cmd_fuzz(int argc, char **argv) {
  (void)argc;
  const char *font = argv[0], *tmp = argv[1];
  int rounds = atoi(argv[2]);
  unsigned seed = (unsigned)atoi(argv[3]), n;
  unsigned char *orig = slurp(font, &n), *d = malloc(n);
  long opened = 0, open_diff = 0, glyph_diff = 0, glyphs = 0;
  srand(seed);
  for (int k = 0; k < rounds; k++) {
    memcpy(d, orig, n);
    int hits = 1 + rand() % 24;
    /* half of the damage lands in the first 64 KiB (directory and small tables), the rest anywhere */
    for (int i = 0; i < hits; i++) { unsigned at = (rand() & 1) ? (unsigned)rand() % (n < 65536 ? n : 65536) : (unsigned)(((unsigned long long)rand() * rand()) % n); d[at] = (unsigned char)rand(); }
    FILE *o = fopen(tmp, "wb"); fwrite(d, 1, n, o); fclose(o);
    ttf_font a, b;
    int ra = ttf_open(&a, d, n), rb = ttf_open_fd(&b, open(tmp, O_RDONLY));
    if ((ra == 0) != (rb == 0)) { open_diff++; if (open_diff <= 5) printf("round %d: open gives %d whole, %d by fd\n", k, ra, rb); if (rb == 0) ttf_close(&b); continue; }
    if (ra) continue;
    opened++;
    int step = a.num_glyphs / 400 + 1;
    if (a.num_glyphs != b.num_glyphs) { open_diff++; ttf_close(&b); continue; }
    for (int g = 0; g < a.num_glyphs; g += step) {
      ttf_glyph x, y;
      int ea = ttf_render(&a, g, 16, &x), eb = ttf_render(&b, g, 16, &y);
      glyphs++;
      if (!same(ea, &x, eb, &y)) { glyph_diff++; if (glyph_diff <= 5) printf("round %d glyph %d: errors %d and %d\n", k, g, ea, eb); }
      ttf_glyph_free(&x); ttf_glyph_free(&y);
    }
    for (unsigned cp = 32; cp < 0x3000; cp += 7) if (ttf_glyph_index(&a, cp) != ttf_glyph_index(&b, cp)) { glyph_diff++; break; }
    ttf_close(&b);
  }
  unlink(tmp);
  printf("%s: %d damaged copies, %ld opened both ways, %ld disagreed at open, %ld glyphs compared, %ld differences\n", font, rounds, opened, open_diff, glyphs, glyph_diff);
  return 0;
}
#endif

int main(int argc, char **argv) {
  if (argc >= 4 && !strcmp(argv[1], "hash")) return cmd_hash(argc - 2, argv + 2);
#ifndef PRISTINE
  if (argc >= 4 && !strcmp(argv[1], "cmp")) return cmd_cmp(argc - 2, argv + 2);
  if (argc == 4 && !strcmp(argv[1], "edge")) return cmd_edge(argc - 2, argv + 2);
  if (argc == 6 && !strcmp(argv[1], "fuzz")) return cmd_fuzz(argc - 2, argv + 2);
#endif
  fprintf(stderr, "usage: fontcmp cmp|hash FONT PX... | edge FONT SCRATCH | fuzz FONT SCRATCH N SEED\n");
  return 2;
}
