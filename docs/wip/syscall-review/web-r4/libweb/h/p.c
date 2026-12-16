#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "web.h"
int main(int argc, char **argv) {
  FILE *f = fopen(argv[1], "rb"); fseek(f,0,2); long n=ftell(f); fseek(f,0,0); char *b=malloc(n+1); fread(b,1,n,f); b[n]=0; fclose(f);
  int fl = argc>2 && !strcmp(argv[2],"noscript") ? HTML_NOSCRIPT : 0;
  double t0 = web_now_ms();
  wdoc *d = html_parse_with(b, (int)n, "file:///t.html", "utf-8", fl);
  double t1 = web_now_ms();
  long live = dom_live;
  fprintf(stderr, "parse %.0f ms nodes %ld\n", t1-t0, live);
  if (getenv("DUMPDOM")) { wbuf o={0}; dom_dump(d->root,&o); fwrite(o.p,1,o.len,stdout); }
  if (!getenv("NOLAYOUT")) {
    style_document(d, 1024, 768); double t2 = web_now_ms();
    wlayout *l = layout_document(d, 1024, 768); double t3 = web_now_ms();
    fprintf(stderr, "style %.0f ms layout %.0f ms\n", t2-t1, t3-t2);
    gfx_surface g; memset(&g,0,sizeof g);
    static unsigned px[1024*768]; g.px = px; g.w=1024; g.h=768; g.stride=1024; g.clip_x1=1024; g.clip_y1=768;
    paint_document(l, &g, 0, 0);
    fprintf(stderr, "paint %.0f ms\n", web_now_ms()-t3);
    layout_free(l);
  }
  style_forget(d); doc_free(d);
  fprintf(stderr, "total %.0f ms\n", web_now_ms()-t0);
  return 0;
}
