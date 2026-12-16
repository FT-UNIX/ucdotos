// SPDX-License-Identifier: GPL-2.0-or-later
/* Checks a subset font against the font it was cut from, with the real rasterizer:
 * every code point the subset maps must give the same metrics and the same pixels.
 *   cc -O2 -Ilibgfx -o build-tmp/subcheck tools/size/subcheck.c libgfx/ttf.c -lm
 *   build-tmp/subcheck FULL.ttf SUBSET.ttf [px ...]                                  */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ttf.h"

static unsigned char *slurp(const char *p, unsigned *n) {
  FILE *f = fopen(p, "rb");
  if (!f) { perror(p); exit(2); }
  fseek(f, 0, SEEK_END); *n = (unsigned)ftell(f); fseek(f, 0, SEEK_SET);
  unsigned char *b = malloc(*n);
  if (fread(b, 1, *n, f) != *n) exit(2);
  fclose(f);
  return b;
}
int main(int argc, char **argv) {
  if (argc < 3) return 2;
  unsigned na, nb;
  unsigned char *a = slurp(argv[1], &na), *b = slurp(argv[2], &nb);
  ttf_font fa, fb;
  if (ttf_open(&fa, a, na) || ttf_open(&fb, b, nb)) { fprintf(stderr, "cannot open\n"); return 1; }
  float sizes[8] = {16}; int ns = 1;
  if (argc > 3) { ns = 0; for (int i = 3; i < argc && ns < 8; i++) sizes[ns++] = (float)atof(argv[i]); }
  long mapped = 0, bad = 0, pixels = 0;
  for (int s = 0; s < ns; s++) {
    ttf_metrics ma, mb;
    ttf_metrics_px(&fa, sizes[s], &ma); ttf_metrics_px(&fb, sizes[s], &mb);
    if (memcmp(&ma, &mb, sizeof ma)) { printf("font metrics differ at %g px\n", sizes[s]); bad++; }
    for (unsigned cp = 0; cp <= 0x10ffff; cp++) {
      int gb = ttf_glyph_index(&fb, cp);
      if (!gb) continue;
      int ga = ttf_glyph_index(&fa, cp);
      ttf_glyph ra, rb;
      int ea = ttf_render(&fa, ga, sizes[s], &ra), eb = ttf_render(&fb, gb, sizes[s], &rb);
      mapped++;
      if (!ga || ea != eb || ra.w != rb.w || ra.h != rb.h || ra.left != rb.left || ra.top != rb.top || ra.advance != rb.advance ||
          (ra.cov && memcmp(ra.cov, rb.cov, (size_t)ra.w * ra.h))) { if (bad < 10) printf("U+%04X differs at %g px\n", cp, sizes[s]); bad++; }
      pixels += (long)ra.w * ra.h;
      ttf_glyph_free(&ra); ttf_glyph_free(&rb);
    }
  }
  printf("%s against %s: %ld glyph renders compared (%d sizes), %ld pixels, %ld differences\n", argv[2], argv[1], mapped, ns, pixels, bad);
  return bad != 0;
}
