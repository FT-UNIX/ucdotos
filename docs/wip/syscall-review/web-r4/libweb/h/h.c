#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "web.h"
static void print(void *ctx, int level, const char *s, int n) { (void)ctx; fprintf(stderr, "js[%d]: %.*s\n", level, n, s); }
static wlayout *lay; static wdoc *cur_doc;
static wlayout *layout_cb(void *ctx) {
  (void)ctx;
  if (cur_doc->style_dirty || cur_doc->layout_dirty || !lay) { style_document(cur_doc, 800, 600); layout_free(lay); lay=NULL; style_sweep(cur_doc); lay = layout_document(cur_doc, 800, 600); cur_doc->layout_dirty = 0; }
  return lay;
}
int main(int argc, char **argv) {
  FILE *f = fopen(argv[1], "rb"); fseek(f,0,2); long n=ftell(f); fseek(f,0,0); char *b=malloc(n+1); fread(b,1,n,f); b[n]=0; fclose(f);
  double t0 = web_now_ms();
  wdoc *d = html_parse_with(b, (int)n, argc>2?argv[2]:"file:///t.html", "utf-8", (argc>3 && !strcmp(argv[3],"noscript"))?HTML_NOSCRIPT:0);
  fprintf(stderr, "parse %.0f ms\n", web_now_ms()-t0);
  cur_doc = d;
  script_init(d, print, NULL, 800, 600);
  script_set_layout_hook(d, layout_cb, NULL);
  script_run_pending(d);
  script_fire(d, "DOMContentLoaded"); script_fire(d, "load");
  fprintf(stderr, "scripts %.0f ms\n", web_now_ms()-t0);
  for (int k = 0; k < 3; k++) script_timers(d, web_now_ms() + 50);
  layout_cb(NULL);
  fprintf(stderr, "layout %.0f ms\n", web_now_ms()-t0);
  gfx_surface g; memset(&g,0,sizeof g);
  static unsigned px[800*600]; g.px = px; g.w=800; g.h=600; g.stride=800; g.clip_x1=800; g.clip_y1=600;
  paint_document(lay, &g, 0, 0);
  fprintf(stderr, "paint %.0f ms\n", web_now_ms()-t0);
  char *nav = script_take_navigation(d); if (nav) fprintf(stderr, "nav: %s\n", nav);
  if (getenv("DUMPDOM")) { wbuf o={0}; dom_dump(d->root,&o); fwrite(o.p,1,o.len,stdout); }
  layout_free(lay); style_forget(d); doc_free(d);
  return 0;
}
