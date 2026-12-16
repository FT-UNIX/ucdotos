#include "web.h"
#ifndef WITH_FONTS
wfont *font_get(int f, int w, int i, float px) { (void)f; (void)w; (void)i; (void)px; return NULL; }
wfont *font_for(wstyle *s) { (void)s; return NULL; }
float font_width(wfont *f, const char *s, int n, float a, float b) { (void)f; (void)s; (void)a; (void)b; return n * 8.0f; }
float font_draw(gfx_surface *g, wfont *f, float x, float y, const char *s, int n, unsigned c, float a, float b) { (void)g; (void)f; (void)y; (void)s; (void)c; (void)a; (void)b; return x + n * 8.0f; }
int font_family_from_list(const char *l) { (void)l; return 0; }
#endif
