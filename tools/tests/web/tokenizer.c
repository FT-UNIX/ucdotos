// SPDX-License-Identifier: GPL-2.0-or-later
/* The tokenizer of libweb/html.c on its own, for the html5lib tokenizer tests
 * (tools/tests/web/tokenizer.py drives it; see run.sh).
 * stdin: cases "STATE LASTTAG LEN\n" then LEN bytes. STATE is data, plaintext, rcdata,
 * rawtext, script or cdata, with "+xml" for XML coercion (the xmlViolation tests);
 * LASTTAG is "-" for none. stdout: one token per line, fields in hex, "--" after each case. */
#include <stdio.h>
#include "../../../libweb/html.c"
static void hex(const char *s, int n) { putchar(' '); if (!n) putchar('-'); for (int i = 0; i < n; i++) printf("%02x", (unsigned char)s[i]); }
int main(void) {
  char st[32], last[64]; int len;
  while (scanf("%31s %63s %d", st, last, &len) == 3) {
    getchar();
    char *buf = malloc((size_t)len + 1);
    if (fread(buf, 1, (size_t)len, stdin) != (size_t)len) return 2;
    tokenizer z = {0};
    z.s = z.p = buf; z.e = buf + len;
    char *plus = strstr(st, "+xml");
    if (plus) { z.xml = 1; *plus = 0; }
    z.state = !strcmp(st, "rcdata") ? TS_RCDATA : !strcmp(st, "rawtext") ? TS_RAWTEXT : !strcmp(st, "script") ? TS_SCRIPT : !strcmp(st, "plaintext") ? TS_PLAINTEXT : TS_DATA;
    z.foreign = !strcmp(st, "cdata");
    if (strcmp(last, "-")) { z.last_name = last; z.last_len = (int)strlen(last); }
    for (;;) {
      next_token(&z);
      token *t = &z.t;
      if (t->type == TK_EOF) break;
      switch (t->type) {
      case TK_TEXT: printf("C"); hex(t->text.p, t->text.len); break;
      case TK_COMMENT: printf("M"); hex(t->text.p, t->text.len); break;
      case TK_PI: printf("P"); hex(t->name, t->namelen); hex(t->text.p, t->text.len); break;
      case TK_END: printf("E"); hex(t->name, t->namelen); break;
      case TK_START:
        printf("S"); hex(t->name, t->namelen); printf(" %d", t->self_closing);
        for (int i = 0; i < t->nattrs; i++) { const char *a = web_atom_str(t->attrs[i].name); hex(a, (int)strlen(a)); hex(t->attrs[i].value, (int)strlen(t->attrs[i].value)); }
        break;
      case TK_DOCTYPE:
        printf("D %d %d %d %d", t->name != NULL, t->has_public, t->has_system, !t->force_quirks);
        hex(t->name ? t->name : "", t->namelen);
        hex(t->public_id ? t->public_id : "", t->public_id ? (int)strlen(t->public_id) : 0);
        hex(t->system_id ? t->system_id : "", t->system_id ? (int)strlen(t->system_id) : 0);
        break;
      }
      putchar('\n');
    }
    puts("--");
    tok_reset(&z.t); free(z.t.attrs); wbuf_free(&z.t.text);
    free(buf);
  }
  return 0;
}
