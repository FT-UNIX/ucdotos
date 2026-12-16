// SPDX-License-Identifier: GPL-2.0-or-later
/* The html5lib tree-construction tests (.dat files, now kept in
 * web-platform-tests: html/syntax/parsing/resources) against libweb's parser.
 *   html5lib FILE.dat...       one line per file, then the total
 *   V=1 html5lib FILE.dat      every failure with input, expected and got
 * Tests marked #script-off run with the scripting flag off (html_parse_with,
 * wdoc.noscript); the others with it on. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "web.h"

static char *slurp(const char *path, long *n) {
  FILE *f = fopen(path, "rb");
  if (!f) return NULL;
  fseek(f, 0, SEEK_END); *n = ftell(f); fseek(f, 0, SEEK_SET);
  char *p = malloc(*n + 1);
  fread(p, 1, *n, f); p[*n] = 0;
  fclose(f);
  return p;
}

/* strstr with an end: three of the files have NUL bytes in their inputs. */
static char *find(char *p, char *end, const char *what) {
  size_t n = strlen(what);
  for (; p && (size_t)(end - p) >= n; p++) {
    p = memchr(p, what[0], (size_t)(end - p) - n + 1);
    if (!p) return NULL;
    if (!memcmp(p, what, n)) return p;
  }
  return NULL;
}

int main(int argc, char **argv) {
  int pass = 0, fail = 0, skip = 0, verbose = getenv("V") != NULL;
  for (int a = 1; a < argc; a++) {
    long n;
    char *s = slurp(argv[a], &n);
    if (!s) continue;
    char *p = s, *end = s + n;
    int fpass = 0, ffail = 0;
    /* A test starts at a "#data" line. Its input runs to the "#errors" line
     * (and may be empty). The expected tree runs from the "#document" line to
     * the next test or to a trailer such as "#description". */
    while (p && p < end) {
      if (end - p < 6 || memcmp(p, "#data\n", 6)) { p = find(p, end, "\n#data\n"); if (p) p++; continue; }
      p += 6;
      char *data = p, *data_end = end - p >= 8 && !memcmp(p, "#errors\n", 8) ? p : find(p, end, "\n#errors\n");
      if (!data_end) break;
      int dlen = (int)(data_end - data);
      char *next = find(data_end, end, "\n#data\n");
      char *test_end = next ? next + 1 : end;
      char *doc = find(data_end, test_end, "\n#document\n");
      char *frag = find(data_end, test_end, "\n#document-fragment\n");
      int script_off = find(data_end, test_end, "\n#script-off\n") != NULL;
      p = test_end;
      if (!doc) { skip++; if (verbose) { printf("SKIP %s (no #document)\n--- input\n", argv[a]); fwrite(data, 1, (size_t)dlen, stdout); printf("\n\n"); }; continue; }
      char *exp = doc + 11;
      char *trailer = find(exp, test_end, "\n#");   /* "#description" and the like follow the tree */
      int elen = (int)((trailer ? trailer : test_end) - exp);
      while (elen > 0 && exp[elen - 1] == '\n') elen--;
      char *ctx = NULL;
      if (frag && frag < doc) { char *ce = memchr(frag + 20, '\n', (size_t)(test_end - (frag + 20))); ctx = strndup(frag + 20, ce - (frag + 20)); }
      wbuf out = {0};
      if (ctx) {
        wdoc *d = calloc(1, sizeof *d);
        d->root = dom_new(d, N_DOC);
        d->noscript = script_off;
        int ns = NS_HTML; const char *name = ctx;
        if (!strncmp(ctx, "svg ", 4)) { ns = NS_SVG; name = ctx + 4; }
        else if (!strncmp(ctx, "math ", 5)) { ns = NS_MATHML; name = ctx + 5; }
        wnode *c = dom_element(d, atom(name, strlen(name)), ns);
        dom_append(d->root, c);
        html_parse_fragment(c, data, dlen);
        dom_dump(c, &out);
        doc_free(d);
      } else {
        wdoc *d = html_parse_with(data, dlen, NULL, "utf-8", script_off ? HTML_NOSCRIPT : 0);
        dom_dump(d->root, &out);
        doc_free(d);
      }
      int olen = out.len;
      while (olen > 0 && out.p[olen - 1] == '\n') olen--;
      if (olen == elen && !memcmp(out.p, exp, elen)) { pass++; fpass++; }
      else {
        fail++; ffail++;
        if (verbose) { printf("FAIL %s%s%s\n--- input\n", argv[a], ctx ? " fragment " : "", ctx ? ctx : ""); fwrite(data, 1, (size_t)dlen, stdout); printf("\n--- expected\n"); fwrite(exp, 1, (size_t)elen, stdout); printf("\n--- got\n"); fwrite(out.p ? out.p : "", 1, (size_t)olen, stdout); printf("\n\n"); }
      }
      wbuf_free(&out);
      free(ctx);
    }
    if (!verbose || getenv("F")) printf("%-40s %4d pass %4d fail\n", strrchr(argv[a], '/') ? strrchr(argv[a], '/') + 1 : argv[a], fpass, ffail);
    free(s);
  }
  printf("total: %d passed, %d failed, %d skipped\n", pass, fail, skip);
  return fail != 0;
}
