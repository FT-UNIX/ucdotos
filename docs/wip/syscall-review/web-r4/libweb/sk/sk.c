#include <stdio.h>
#include <string.h>
#include <stdlib.h>
static char **sites; static int nsites;
int url_split(const char *url, char *scheme, int ns, char *host, int nh, int *port, const char **path) {
  const char *p = url, *c = strchr(url, ':');
  scheme[0] = host[0] = 0; *port = 0; *path = url;
  if (!c) return -1;
  for (const char *q = url; q < c; q++) if (!((*q | 32) >= 'a' && (*q | 32) <= 'z') && !(q > url && (*q == '+' || *q == '-' || *q == '.' || (*q >= '0' && *q <= '9')))) return -1;
  int n = (int)(c - url);
  if (n >= ns) n = ns - 1;
  for (int i = 0; i < n; i++) scheme[i] = (char)(url[i] | 32);
  scheme[n] = 0;
  p = c + 1;
  if (p[0] == '/' && p[1] == '/') {
    p += 2;
    const char *h = p;
    while (*p && *p != '/' && *p != '?' && *p != '#') p++;
    const char *at = NULL;
    for (const char *q = h; q < p; q++) if (*q == '@') at = q;
    if (at) h = at + 1;
    const char *colon = NULL;
    for (const char *q = h; q < p; q++) if (*q == ':') colon = q;
    const char *he = colon ? colon : p;
    int hl = (int)(he - h);
    if (hl >= nh) hl = nh - 1;
    for (int i = 0; i < hl; i++) host[i] = (char)(h[i] >= 'A' && h[i] <= 'Z' ? h[i] + 32 : h[i]);
    host[hl] = 0;
    if (colon) *port = atoi(colon + 1);
  }
  *path = p;
  return 0;
}

static void site_key(const char *url, char *out, int n) {
  char scheme[16], host[256]; int port; const char *path;
  if (!url || url_split(url, scheme, sizeof scheme, host, sizeof host, &port, &path) < 0) { snprintf(out, (size_t)n, "file:"); return; }
  if (!strcmp(scheme, "http") || !strcmp(scheme, "https")) {
    for (char *h = host; *h; h++) if (*h >= 'A' && *h <= 'Z') *h = (char)(*h + 32);
    int def = !strcmp(scheme, "https") ? 443 : 80;
    if (port && port != def) snprintf(out, (size_t)n, "%s:%d", host, port); else snprintf(out, (size_t)n, "%s", host);
  } else snprintf(out, (size_t)n, "%s:", scheme);
}
static int site_listed(const char *key) { for (int i = 0; i < nsites; i++) if (!strcmp(sites[i], key)) return i; return -1; }

int main(int c,char**v){ char k[300]; for(int i=1;i<c;i++){ site_key(v[i],k,sizeof k); printf("%-40s -> [%s]\n",v[i],k);} }
