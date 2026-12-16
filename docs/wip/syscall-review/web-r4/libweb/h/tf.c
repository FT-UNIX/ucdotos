/* parse each NUL-separated document of a file; ASan does the checking; then serialize/dump and free */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "web.h"
int main(int argc, char **argv) {
  FILE *f = fopen(argv[1], "rb"); fseek(f,0,2); long n=ftell(f); fseek(f,0,0); char *b=malloc(n+1); fread(b,1,n,f); b[n]=0; fclose(f);
  long k = 0; int docs = 0;
  while (k < n) {
    long e = k; while (e < n && b[e]) e++;
    if (getenv("TRACE")) fprintf(stderr, "doc %d: %.*s\n", docs, (int)(e-k), b+k);
    for (int fl = 0; fl < 2; fl++) {
      wdoc *d = html_parse_with(b + k, (int)(e - k), "file:///t.html", "utf-8", fl ? HTML_NOSCRIPT : 0);
      wbuf o = {0}; dom_dump(d->root, &o); dom_serialize(d->root, &o, 1);
      /* fragment parse into body, as innerHTML */
      wnode *body = dom_find_tag(d->root, A_body);
      if (body) html_parse_fragment(body, b + k, (int)(e - k));
      wbuf_free(&o);
      doc_free(d);
    }
    docs++; k = e + 1;
  }
  printf("%d docs ok\n", docs);
  return 0;
}
