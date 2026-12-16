// SPDX-License-Identifier: GPL-2.0-or-later
/* web: a web browser for UC.OS, on libweb.
 *
 *   web [--no-scripts] [URL|FILE]  open a window (default: the start page);
 *                                  --no-scripts: no page of this window runs scripts
 *   web --dump-dom URL             print the DOM tree (html5lib test format)
 *   web --dump-css URL             print the page's style sheets as parsed
 *   web --dump-layout URL [WxH]    print the box tree with positions
 *
 * Keys: Ctrl+L or F6 the address bar (selected; Ctrl+A selects all, Ctrl+U clears to
 * the start), Enter go, Backspace back (Alt+Left back and Alt+Right forward too, when
 * the window manager passes them on: today it keeps them for window focus), Ctrl+R reload
 * (F5 reloads all of UC.OS: the page leaves it to the host browser), arrows, Page
 * Up/Down, Space, Home and End scroll, Tab moves between links and fields, Escape
 * leaves a field, Ctrl+Shift+C copies the selection, Ctrl+Shift+V pastes, Ctrl+Shift+S
 * turns scripts on or off for the site shown (also the icon at the right of the toolbar;
 * the default for all sites is in ~/.config/web/web.uconf). */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "web.h"
#include "ui.h"
#include "theme.h"
#include "clip.h"
#include "uconf.h"
#include <sys/stat.h>

#define HOME "file:///usr/share/web/start.html"
#define BAR_H 34
#define STATUS_H 20
#define SCRIPTS_ICON_W 30   /* the scripts icon at the right end of the toolbar */

static ui_window *win;
static ui_theme th;
static ttf_font ui_font;
static unsigned char *ui_font_data;
static ttf_cache *ui_cache;
static ttf_metrics ui_met;

static wdoc *doc;
static wlayout *lay;
static float scroll_y;
static char status[512];
static char addr[2048];
static int addr_len, addr_caret, addr_focus;
static int addr_all;   /* the whole address is selected: the next character or Backspace replaces it */
static int loading;
static char **hist; static int nhist, hpos = -1;
static float hist_scroll[256];
static wnode *hover_link;
static int dirty_paint = 1;
/* the open drop-down list of a <select> (see "drop-down lists") */
#define DD_MAX 512
static struct {
  wnode *sel;                 /* the open select, NULL when closed */
  wnode *item[DD_MAX];        /* options, or optgroups (headers) */
  int n, hover, top, visible;
  float x, y, w, ih;          /* screen position of the list, item height */
} dd;
/* the mouse: a press starts a possible selection; moving makes it one, releasing without moving is a click */
static int btn_down, selecting;
static float press_x, press_y;
static double last_click_ms;
static float last_click_x, last_click_y;

/* ------------------------------------------------------------- loading */
static void console_print(void *ctx, int level, const char *s, int n) {
  (void)ctx;
  fprintf(level >= 2 ? stderr : stdout, "%s%.*s\n", level >= 2 ? "console.error: " : level == 1 ? "console.warn: " : "", n, s);
}
static void add_sheet(wdoc *d, wsheet *sh, int at) {
  d->sheets = realloc(d->sheets, sizeof *d->sheets * (size_t)(d->nsheets + 1));
  if (at < 0 || at > d->nsheets) at = d->nsheets;
  memmove(d->sheets + at + 1, d->sheets + at, sizeof *d->sheets * (size_t)(d->nsheets - at));
  d->sheets[at] = sh;
  d->nsheets++;
}
/* A sheet and the sheets it @imports (before it, as the cascade wants). */
static void load_sheet_text(wdoc *d, const char *text, int len, const char *url, int depth) {
  wsheet *sh = css_parse(text, len, url);
  if (depth < 4)
    for (int i = 0; i < sh->nrules; i++) {
      if (sh->rules[i].type != CR_IMPORT || !sh->rules[i].prelude) continue;
      char *u = url_resolve(url ? url : (d->url ? d->url : ""), sh->rules[i].prelude);
      wresp r;
      if (net_fetch_for(d->url, u, &r) == 0 && r.status >= 200 && r.status < 300 && r.body) load_sheet_text(d, r.body, r.len, r.url, depth + 1);
      net_resp_free(&r);
      free(u);
    }
  add_sheet(d, sh, -1);
}
static int is_stylesheet_link(const wnode *n) {
  const char *rel = dom_attr(n, A_rel);
  if (!rel || !dom_attr(n, A_href)) return 0;
  /* "stylesheet" as a word of rel, and not an alternate */
  const char *p = rel;
  int sheet = 0, alt = 0;
  while (*p) {
    while (*p == ' ') p++;
    const char *s = p;
    while (*p && *p != ' ') p++;
    if (p - s == 10 && wstrnieq(s, "stylesheet", 10)) sheet = 1;
    if (p - s == 9 && wstrnieq(s, "alternate", 9)) alt = 1;
  }
  const char *media = dom_attr(n, A_media);
  if (media && (strstr(media, "print") && !strstr(media, "screen") && !strstr(media, "all"))) return 0;
  return sheet && !alt;
}
static void collect_sheets(wdoc *d, wnode *n) {
  for (wnode *c = n->first; c; c = dom_next(c, n)) {   /* iterative: pages nest deep */
    if (c->type != N_ELEM) continue;
    if (c->ns == NS_HTML && c->tag == A_style) {
      const char *media = dom_attr(c, A_media);
      if (!(media && strstr(media, "print") && !strstr(media, "screen"))) {
        wbuf t = {0};
        dom_text_content(c, &t);
        load_sheet_text(d, t.p ? t.p : "", t.len, d->url, 0);
        wbuf_free(&t);
      }
    } else if (c->ns == NS_HTML && c->tag == A_link && is_stylesheet_link(c)) {
      char *u = doc_resolve_url(d, dom_attr(c, A_href));
      wresp r;
      snprintf(status, sizeof status, "Loading %s", u);
      if (net_fetch_for(d->url, u, &r) == 0 && r.status >= 200 && r.status < 300 && r.body) load_sheet_text(d, r.body, r.len, r.url, 0);
      else fprintf(stderr, "web: style sheet %s: %s\n", u, r.error ? r.error : "not found");
      net_resp_free(&r);
      free(u);
    }
  }
}
static void init_forms(wnode *n) {
  for (wnode *c = n->first; c; c = dom_next(c, n)) {   /* iterative: pages nest deep */
    if (c->type != N_ELEM) continue;
    if (c->tag == A_input) {
      const char *t = dom_attr(c, A_type);
      if (t && (wstrieq(t, "checkbox") || wstrieq(t, "radio")) && dom_attr(c, A_checked)) c->state |= ST_CHECKED;
    }
  }
}
static wdoc *error_page(const char *url, const char *why) {
  wbuf b = {0};
  wbuf_puts(&b, "<!DOCTYPE html><title>Cannot open page</title><style>body{font-family:sans-serif;margin:48px;color:#333}"
                "h1{font-size:22px} code{background:#eee;padding:2px 4px;border-radius:3px}</style><h1>This page cannot be opened</h1><p><code>");
  for (const char *p = url; *p; p++) { if (*p == '<') wbuf_puts(&b, "&lt;"); else if (*p == '&') wbuf_puts(&b, "&amp;"); else wbuf_putc(&b, *p); }
  wbuf_puts(&b, "</code></p><p>");
  for (const char *p = why; *p; p++) { if (*p == '<') wbuf_puts(&b, "&lt;"); else if (*p == '&') wbuf_puts(&b, "&amp;"); else wbuf_putc(&b, *p); }
  wbuf_puts(&b, "</p>");
  if (!url_is_local(url))   /* the network note is only for addresses on the network */
    wbuf_puts(&b, "<p>In a browser tab, UC.OS reaches web sites through its router, only for sites that allow cross-origin reads. "
                  "See <code>man web</code>.</p>");
  wdoc *d = html_parse(b.p, b.len, url, "utf-8");
  wbuf_free(&b);
  return d;
}
static int text_type(const char *ct) { return !ct || !strncmp(ct, "text/plain", 10) || !strncmp(ct, "text/css", 8) || !strncmp(ct, "text/javascript", 15) || !strncmp(ct, "application/json", 16) || !strncmp(ct, "application/javascript", 22); }
/* Fetch and parse, styles in; scripts run by the caller. */
/* ---------------------------------------------------------- scripts on or off
 * The owner's design (2026-12-04): a global default plus site exceptions. The default is
 * set in ~/.config/web/web.uconf ([scripts] default = on|off; on when missing). The toolbar
 * icon and Ctrl+Shift+S add the current site to the exceptions or take it out; web keeps
 * them in ~/.config/web/sites, one site per line, so the user's comments in web.uconf are
 * never rewritten. A site is the host with its port for http and https, and "file:" for
 * every local page. "web --no-scripts" turns scripts off for every page of that window,
 * whatever the exceptions say. Changing it reloads the page. */
static int scripts_default = 1, no_scripts_flag;
static char **sites; static int nsites;
static char sites_path[256];
static int hexval(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }
static void site_key(const char *url, char *out, int n) {
  char scheme[16], host[256]; int port; const char *path;
  if (!url || url_split(url, scheme, sizeof scheme, host, sizeof host, &port, &path) < 0) { snprintf(out, (size_t)n, "file:"); return; }
  if (!strcmp(scheme, "http") || !strcmp(scheme, "https")) {
    /* one name per host: %XX decoded, lower case, no trailing dot ("evil.com." and
     * "evil.com%2e" are the same site as "evil.com") */
    char *w = host;
    for (const char *r = host; *r; r++) {
      int hi, lo;
      if (*r == '%' && (hi = hexval(r[1])) >= 0 && (lo = hexval(r[2])) >= 0) { *w++ = (char)(hi * 16 + lo); r += 2; }
      else *w++ = *r;
    }
    *w = 0;
    for (char *h = host; *h; h++) if (*h >= 'A' && *h <= 'Z') *h = (char)(*h + 32);
    size_t hl = strlen(host);
    while (hl && host[hl - 1] == '.') host[--hl] = 0;
    int def = !strcmp(scheme, "https") ? 443 : 80;
    if (port && port != def) snprintf(out, (size_t)n, "%s:%d", host, port); else snprintf(out, (size_t)n, "%s", host);
  } else snprintf(out, (size_t)n, "%s:", scheme);
}
static int site_listed(const char *key) { for (int i = 0; i < nsites; i++) if (!strcmp(sites[i], key)) return i; return -1; }
static int scripts_for(const char *url) {
  if (no_scripts_flag) return 0;
  char k[300]; site_key(url, k, sizeof k);
  return site_listed(k) >= 0 ? !scripts_default : scripts_default;
}
/* The sites file: one site per line, leading and trailing blanks ignored, lines starting
 * with # are comments. Read again before every change, so two windows do not undo each
 * other, and written whole to a new file that then replaces the old one. */
static void sites_read(void) {
  for (int i = 0; i < nsites; i++) free(sites[i]);
  nsites = 0;
  unsigned n = 0;
  char *t = (char *)ui_read_file(sites_path, &n);
  for (char *p = t, *e = t ? t + n : NULL; p && p < e;) {
    char *nl = memchr(p, '\n', (size_t)(e - p)); if (!nl) nl = e;
    char *a = p, *b = nl;
    while (a < b && (*a == ' ' || *a == '\t')) a++;
    while (b > a && (b[-1] == ' ' || b[-1] == '\t' || b[-1] == '\r')) b--;
    if (b > a && *a != '#') { char **v = realloc(sites, sizeof *v * (size_t)(nsites + 1)); if (!v) abort(); sites = v; sites[nsites++] = wstrndup(a, (int)(b - a)); }
    p = nl + 1;
  }
  free(t);
}
static void scripts_config(void) {
  const char *home = getenv("HOME");
  char path[256];
  snprintf(path, sizeof path, "%s/.config/web/web.uconf", home ? home : "/home/user");
  uconf c;
  uconf_load(&c, path);   /* a missing file: the defaults */
  scripts_default = uconf_bool(&c, "scripts.default", 1);
  uconf_free(&c);
  snprintf(sites_path, sizeof sites_path, "%s/.config/web/sites", home ? home : "/home/user");
  sites_read();
}
/* Add key to the sites file (add 1) or take it out (add 0). The file is read again first,
 * and every line that is not this site is written back as it was, comments included. */
static void sites_change(const char *key, int add) {
  const char *home = getenv("HOME");
  char dir[256], tmp[300];
  snprintf(dir, sizeof dir, "%s/.config/web", home ? home : "/home/user");
  mkdir(dir, 0755);
  snprintf(tmp, sizeof tmp, "%s.new", sites_path);
  unsigned n = 0;
  char *t = (char *)ui_read_file(sites_path, &n);
  FILE *f = fopen(tmp, "w");
  if (!f) { free(t); snprintf(status, sizeof status, "Could not save %s", sites_path); dirty_paint = 1; return; }
  if (!t) fprintf(f, "# Sites where scripts are the other way from the default in web.uconf ([scripts] default).\n# Written by web (the icon in the toolbar, or Ctrl+Shift+S). One site per line.\n");
  int found = 0;
  for (char *p = t, *e = t ? t + n : NULL; p && p < e;) {
    char *nl = memchr(p, '\n', (size_t)(e - p)); if (!nl) nl = e;
    char *a = p, *b = nl;
    while (a < b && (*a == ' ' || *a == '\t')) a++;
    while (b > a && (b[-1] == ' ' || b[-1] == '\t' || b[-1] == '\r')) b--;
    int same = b > a && *a != '#' && (size_t)(b - a) == strlen(key) && !memcmp(a, key, (size_t)(b - a));
    /* other lines stay as written; this site's line stays once when adding, goes when removing */
    if (!same || (add && !found)) { fwrite(p, 1, (size_t)(nl - p), f); fputc('\n', f); }
    if (same) found = 1;
    p = nl + 1;
  }
  if (add && !found) fprintf(f, "%s\n", key);
  free(t);
  int bad = fclose(f) != 0;
  if (bad || rename(tmp, sites_path) < 0) { snprintf(status, sizeof status, "Could not save %s", sites_path); dirty_paint = 1; }
  sites_read();
}
static void navigate(const char *url, int push);
static int view_h(void);
static void toggle_site_scripts(void) {
  if (!doc || !doc->url) return;
  char k[300]; site_key(doc->url, k, sizeof k);
  sites_read();   /* another window may have changed it */
  sites_change(k, site_listed(k) < 0);
  char *u = wstrndup(doc->url, (int)strlen(doc->url));
  float keep = scroll_y;
  navigate(u, 0);
  free(u);
  scroll_y = keep;
  if (lay && scroll_y > lay->height - view_h()) scroll_y = lay->height - view_h();
  if (scroll_y < 0) scroll_y = 0;
  if (no_scripts_flag) snprintf(status, sizeof status, "Scripts are off for this window (web --no-scripts)");
  else snprintf(status, sizeof status, "Scripts %s for %s", scripts_for(doc ? doc->url : NULL) ? "on" : "off", !strcmp(k, "file:") ? "local files" : k);   /* the site's name as people read it */
  dirty_paint = 1;
}
static wdoc *load(const char *url) {
  wresp r;
  int ok = net_fetch(url, &r) == 0;
  wdoc *d;
  if (!ok || !r.body) d = error_page(url, r.error ? r.error : "Nothing came back.");
  else if (r.status >= 400 && r.len < 64) { char why[96]; snprintf(why, sizeof why, "The server answered %d.%s%s", r.status, r.error ? " " : "", r.error ? r.error : ""); d = error_page(url, why); }
  else if (r.content_type && !strncmp(r.content_type, "image/", 6)) {
    /* a picture opened by itself: a page with that picture */
    wbuf b = {0};
    wbuf_puts(&b, "<!DOCTYPE html><body style=\"margin:0\"><img src=\"");
    for (const char *p = r.url ? r.url : url; *p; p++) { if (*p == '"') wbuf_puts(&b, "&quot;"); else if (*p == '&') wbuf_puts(&b, "&amp;"); else if (*p == '<') wbuf_puts(&b, "&lt;"); else wbuf_putc(&b, *p); }
    wbuf_puts(&b, "\">");
    d = html_parse(b.p, b.len, r.url ? r.url : url, "utf-8");
    wbuf_free(&b);
  } else if (r.content_type && text_type(r.content_type) && strncmp(r.content_type, "text/html", 9)) {
    /* plain text: shown in a <pre> */
    wbuf b = {0};
    wbuf_puts(&b, "<!DOCTYPE html><pre style=\"white-space:pre-wrap\">");
    for (int i = 0; i < r.len; i++) { char c = r.body[i]; if (c == '<') wbuf_puts(&b, "&lt;"); else if (c == '&') wbuf_puts(&b, "&amp;"); else wbuf_putc(&b, c); }
    d = html_parse(b.p, b.len, r.url, "utf-8");
    wbuf_free(&b);
  } else d = html_parse_with(r.body, r.len, r.url ? r.url : url, r.charset, scripts_for(r.url ? r.url : url) ? 0 : HTML_NOSCRIPT);
  net_resp_free(&r);
  collect_sheets(d, d->root);
  init_forms(d->root);
  doc_load_images(d);
  return d;
}

/* ------------------------------------------------------------ drawing */
static int view_w(void) { return win ? ui_width(win) : 1024; }
static int view_h(void) { return win ? ui_height(win) - BAR_H - STATUS_H : 768; }
static void dd_open(wnode *sel);
/* A script can free nodes (a removed subtree nothing refers to any more;
 * doc->gen counts it). The old layout (its boxes point at nodes and at their
 * computed styles), the hovered link and the open drop-down list may then
 * point at freed memory, so they are dropped, unread, before anything uses
 * them. Called after every entry into script. */
static unsigned seen_gen;
static unsigned doc_serial;   /* counts the documents freed: a hold taken in an older one is gone with it */
static void forget_freed(void) {
  if (!doc || doc->gen == seen_gen) return;
  seen_gen = doc->gen;
  hover_link = NULL;
  dd.sel = NULL;
  layout_free(lay); lay = NULL;   /* frees boxes only; the text selection goes with it */
  doc->layout_dirty = 1;
  dirty_paint = 1;
}
static int dispatch(wdoc *d, wnode *t, const char *type, float x, float y, int button, int key, unsigned cp, int mods) {
  int r = script_dispatch(d, t, type, x, y, button, key, cp, mods);
  forget_freed();
  return r;
}
static void relayout(void) {
  if (!doc) return;
  forget_freed();
  wnode *open_sel = dd.sel;   /* an open list is placed again after layout */
  int open_hover = dd.hover, open_top = dd.top;
  dd.sel = NULL;
  float vw = (float)view_w(), vh = (float)view_h();
  if (doc->style_dirty || !lay) style_document(doc, vw, vh);
  /* a text selection is kept as text positions across the new layout */
  wnode *sa = NULL, *sb = NULL; int sao = 0, sbo = 0;
  int had_sel = layout_sel_save(lay, &sa, &sao, &sb, &sbo);
  layout_free(lay); lay = NULL;
  style_sweep(doc);   /* no layout exists now: the styles no element uses can go */
  lay = layout_document(doc, vw, vh);
  if (had_sel) layout_sel_restore(lay, sa, sao, sb, sbo);
  doc->layout_dirty = 0;
  if (scroll_y > lay->height - vh) scroll_y = lay->height - vh;
  if (scroll_y < 0) scroll_y = 0;
  if (open_sel && open_sel->parent) { dd_open(open_sel); if (dd.sel) { dd.hover = open_hover; dd.top = open_top; } }
  dirty_paint = 1;
}
static void ui_text(gfx_surface *s, int x, int base, const char *t, int n, unsigned c) { if (ui_cache) gfx_text(s, ui_cache, x, base, t, n, c); }
/* ---------------------------------------------------------- drop-down lists */
/* A <select> opens a list of its options under itself (above when there is
 * no room below), drawn over the page. Optgroup labels are headers. */
static int dd_is_option(int i) { return dd.item[i]->tag == A_option && !dom_attr(dd.item[i], A_disabled); }
static wfont *dd_font(void) { return font_get(FF_SANS, 400, 0, 13.333f * style_zoom()); }
static void dd_close(void) { dd.sel = NULL; dirty_paint = 1; }
static int dd_selected_index(void) {
  int first = -1;
  for (int i = 0; i < dd.n; i++) if (dd.item[i]->tag == A_option) { if (first < 0) first = i; if (dom_attr(dd.item[i], A_selected)) return i; }
  return first;
}
static void dd_scroll_to(int i) {
  if (i < dd.top) dd.top = i;
  if (i >= dd.top + dd.visible) dd.top = i - dd.visible + 1;
  if (dd.top < 0) dd.top = 0;
}
static void dd_open(wnode *sel) {
  float r[4];
  if (!lay || !layout_node_rect(lay, sel, r)) return;
  dd.sel = sel; dd.n = 0; dd.top = 0;
  for (wnode *o = sel->first; o && dd.n < DD_MAX; o = o->next) {
    if (o->type != N_ELEM) continue;
    if (o->tag == A_option) dd.item[dd.n++] = o;
    else if (o->tag == A_optgroup) {
      dd.item[dd.n++] = o;
      for (wnode *x = o->first; x && dd.n < DD_MAX; x = x->next) if (x->type == N_ELEM && x->tag == A_option) dd.item[dd.n++] = x;
    }
  }
  if (!dd.n) { dd.sel = NULL; return; }
  wfont *f = dd_font();
  dd.ih = (f ? f->ascent + f->descent : 16) + 8;
  float wmax = r[2];
  for (int i = 0; i < dd.n; i++) {
    wbuf t = {0};
    if (dd.item[i]->tag == A_optgroup) { const char *l = dom_attr(dd.item[i], atom("label", 5)); wbuf_puts(&t, l ? l : ""); }
    else dom_text_content(dd.item[i], &t);
    float w = font_width(f, t.p ? t.p : "", t.len, 0, 0) + (dd.item[i]->tag == A_option && dd.item[i]->parent->tag == A_optgroup ? 34 : 22);
    if (w > wmax) wmax = w;
    wbuf_free(&t);
  }
  float vh = (float)view_h();
  float below = vh - (r[1] + r[3] - scroll_y), above = r[1] - scroll_y;
  int fit = (int)((below > above ? below : above) / dd.ih) - 1;
  dd.visible = dd.n < fit ? dd.n : fit < 3 ? 3 : fit;
  if (dd.visible > 14) dd.visible = 14;
  if (dd.visible > dd.n) dd.visible = dd.n;
  float h = dd.visible * dd.ih + 2;
  dd.x = r[0]; dd.w = wmax;
  if (dd.x + dd.w > view_w() - 2) dd.x = view_w() - 2 - dd.w;
  if (dd.x < 0) dd.x = 0;
  dd.y = below >= h || below >= above ? r[1] + r[3] - scroll_y : r[1] - scroll_y - h;
  dd.hover = dd_selected_index();
  dd_scroll_to(dd.hover);
  dirty_paint = 1;
}
static void dd_pick(int i) {
  if (!dd.sel || i < 0 || i >= dd.n || !dd_is_option(i)) return;
  wnode *sel = dd.sel;
  int changed = !dom_attr(dd.item[i], A_selected);
  for (int k = 0; k < dd.n; k++) if (dd.item[k]->tag == A_option) dom_remove_attr(dd.item[k], A_selected);
  dom_set_attr(dd.item[i], A_selected, "", 0);
  dd_close();
  if (changed) {   /* the input handler may remove the list: it is held until both events are sent */
    int h = script_hold(doc, sel);
    dispatch(doc, sel, "input", 0, 0, 0, 0, 0, 0); dispatch(doc, sel, "change", 0, 0, 0, 0, 0, 0);
    script_release(doc, h);
  }
  doc->layout_dirty = 1;
}
static int dd_item_at(float px, float py) {
  if (px < dd.x || px >= dd.x + dd.w || py < dd.y + 1 || py >= dd.y + 1 + dd.visible * dd.ih) return -1;
  return dd.top + (int)((py - dd.y - 1) / dd.ih);
}
static void dd_move(int dir) {
  int i = dd.hover;
  for (int k = 0; k < dd.n; k++) {
    i += dir;
    if (i < 0 || i >= dd.n) return;
    if (dd_is_option(i)) { dd.hover = i; dd_scroll_to(i); dirty_paint = 1; return; }
  }
}
static void dd_draw(gfx_surface *page) {
  if (!dd.sel) return;
  wfont *f = dd_font();
  int x = (int)dd.x, y = (int)dd.y, w = (int)dd.w, h = (int)(dd.visible * dd.ih + 2);
  gfx_round_rect_fill(page, x + 1, y + 3, w, h, 4, GFX_RGBA(0, 0, 0, 50));   /* a soft shadow */
  gfx_fill_rect(page, x, y, w, h, GFX_RGB(255, 255, 255));
  gfx_round_rect_stroke(page, x, y, w, h, 0, 1, GFX_RGB(118, 118, 118));
  int sel = dd_selected_index();
  for (int k = 0; k < dd.visible && dd.top + k < dd.n; k++) {
    int i = dd.top + k;
    wnode *it = dd.item[i];
    float iy = dd.y + 1 + k * dd.ih;
    int header = it->tag == A_optgroup, disabled = !header && !dd_is_option(i);
    unsigned fg = disabled ? GFX_RGB(150, 150, 150) : GFX_RGB(20, 20, 20);
    if (i == dd.hover && !header && !disabled) { gfx_fill_rect(page, x + 1, (int)iy, w - 2, (int)dd.ih, GFX_RGB(16, 108, 220)); fg = GFX_RGB(255, 255, 255); }
    wbuf t = {0};
    if (header) { const char *l = dom_attr(it, atom("label", 5)); wbuf_puts(&t, l ? l : ""); }
    else dom_text_content(it, &t);
    float tx = dd.x + (header ? 6 : it->parent->tag == A_optgroup ? 22 : 10);
    float base = iy + (dd.ih - (f ? f->ascent + f->descent : 14)) / 2 + (f ? f->ascent : 11);
    wfont *tf = header ? font_get(FF_SANS, 700, 0, 13.333f * style_zoom()) : f;
    if (tf) font_draw(page, tf, tx, base, t.p ? t.p : "", t.len, fg, 0, 0);
    if (i == sel && !header) { gfx_fill_rect(page, x + 3, (int)(iy + dd.ih / 2) - 2, 3, 4, fg); }
    wbuf_free(&t);
  }
  if (dd.n > dd.visible) {   /* where the visible part sits in the whole list */
    int bh = h * dd.visible / dd.n; if (bh < 12) bh = 12;
    int by = y + (h - bh) * dd.top / (dd.n - dd.visible);
    gfx_round_rect_fill(page, x + w - 5, by, 3, bh, 1, GFX_RGBA(0, 0, 0, 90));
  }
}

static void draw(void) {
  if (!win) return;
  int w = ui_width(win), h = ui_height(win);
  gfx_surface s;
  gfx_init(&s, ui_pixels(win), w, h, w);
  /* the page */
  gfx_surface page;
  gfx_sub(&page, &s, 0, BAR_H, w, h - BAR_H - STATUS_H);
  if (lay) paint_document(lay, &page, 0, scroll_y);
  if (lay) dd_draw(&page);
  else gfx_clear(&page, GFX_RGB(255, 255, 255));
  /* the bar */
  gfx_fill_rect(&s, 0, 0, w, BAR_H, th.panel ? th.panel : th.bg);
  gfx_fill_rect(&s, 0, BAR_H - 1, w, 1, th.border_normal);
  int pad = 8;
  int field_x = pad + 64, field_w = w - field_x - pad - SCRIPTS_ICON_W;
  /* back and forward */
  unsigned dim = th.dim, fg = th.fg;
  float my = BAR_H / 2.0f;
  unsigned bc = hpos > 0 ? fg : dim, fc = hpos + 1 < nhist ? fg : dim;
  /* back and forward arrows, and reload (a circle with a gap and a tip) */
  for (int k = 0; k < 2; k++) {
    float ax = pad + 4 + k * 22.0f, dir = k ? 1 : -1, cx0 = ax + 6;
    unsigned c = k ? fc : bc;
    gfx_line_aa(&s, cx0 - 6 * dir, my, cx0 + 6 * dir, my, c);
    gfx_line_aa(&s, cx0 + 6 * dir, my, cx0 + 1 * dir, my - 5, c);
    gfx_line_aa(&s, cx0 + 6 * dir, my, cx0 + 1 * dir, my + 5, c);
  }
  {
    float rx = pad + 54.0f, r = 6;
    for (int a = 40; a < 330; a += 6) {
      float t0 = a * 0.0174533f, t1 = (a + 6) * 0.0174533f;
      gfx_line_aa(&s, rx + r * cosf(t0), my - r * sinf(t0), rx + r * cosf(t1), my - r * sinf(t1), loading ? dim : fg);
    }
    float tx = rx + r * cosf(40 * 0.0174533f), ty = my - r * sinf(40 * 0.0174533f);
    gfx_line_aa(&s, tx, ty, tx - 4, ty - 1, fg);
    gfx_line_aa(&s, tx, ty, tx + 1, ty - 4, fg);
  }
  gfx_round_rect_fill(&s, field_x, 5, field_w, BAR_H - 10, th.radius > 6 ? 6 : th.radius, th.bg);
  if (addr_focus) gfx_round_rect_stroke(&s, field_x, 5, field_w, BAR_H - 10, th.radius > 6 ? 6 : th.radius, 1, th.accent);
  gfx_surface field;
  gfx_sub(&field, &s, field_x + 8, 5, field_w - 16, BAR_H - 10);
  int base = (BAR_H - 10) / 2 + ui_met.ascent / 2 - 1;
  int tw = ui_cache ? gfx_text_width(ui_cache, addr, addr_caret) : 0;
  int off = tw > field_w - 24 ? tw - (field_w - 24) : 0;
  if (ui_cache) gfx_text(&field, ui_cache, -off, base, addr, addr_len, fg);
  if (addr_focus && addr_all && addr_len && ui_cache) {   /* selected: drawn on the accent colour */
    int aw = gfx_text_width(ui_cache, addr, addr_len);
    gfx_fill_rect(&field, -off, base - ui_met.ascent, aw, ui_met.ascent + ui_met.descent, th.accent);
    gfx_text(&field, ui_cache, -off, base, addr, addr_len, th.bg);
  }
  if (addr_focus) gfx_fill_rect(&field, tw - off, base - ui_met.ascent, 1, ui_met.ascent + ui_met.descent, th.accent);
  int js_on = !doc || !doc->noscript;
  if (!js_on && ui_cache && !addr_focus) {   /* the badge: scripts are off for the page shown */
    static const char badge[] = "scripts off";
    int bw = gfx_text_width(ui_cache, badge, (int)sizeof badge - 1) + 12, bx = field_w - 16 - bw;
    if (bx > tw - off + 12) {
      gfx_round_rect_fill(&field, bx, 3, bw, BAR_H - 16, 4, th.dim);
      gfx_text(&field, ui_cache, bx + 6, base, badge, (int)sizeof badge - 1, th.bg);
    }
  }
  {   /* the toolbar icon: a script page, crossed out when scripts are off for this site */
    float ix = (float)(field_x + field_w + 10), iy = 9;
    unsigned c = js_on ? fg : dim;
    gfx_line_aa(&s, ix, iy, ix + 11, iy, c); gfx_line_aa(&s, ix + 11, iy, ix + 15, iy + 4, c);
    gfx_line_aa(&s, ix + 15, iy + 4, ix + 15, iy + 16, c); gfx_line_aa(&s, ix + 15, iy + 16, ix, iy + 16, c);
    gfx_line_aa(&s, ix, iy + 16, ix, iy, c);
    gfx_line_aa(&s, ix + 4, iy + 6, ix + 2, iy + 8, c); gfx_line_aa(&s, ix + 2, iy + 8, ix + 4, iy + 10, c);
    gfx_line_aa(&s, ix + 11, iy + 6, ix + 13, iy + 8, c); gfx_line_aa(&s, ix + 13, iy + 8, ix + 11, iy + 10, c);
    if (!js_on) gfx_line_aa(&s, ix - 2, iy + 18, ix + 17, iy - 2, th.accent);
  }
  /* the status line */
  gfx_fill_rect(&s, 0, h - STATUS_H, w, STATUS_H, th.panel ? th.panel : th.bg);
  const char *st = hover_link ? dom_attr(hover_link, A_href) : status;
  char resolved[1024];
  if (hover_link && doc && st) { char *u = doc_resolve_url(doc, st); snprintf(resolved, sizeof resolved, "%s", u); free(u); st = resolved; }
  if (st && *st) ui_text(&s, pad, h - STATUS_H / 2 + ui_met.ascent / 2 - 2, st, -1, dim);
  if (lay && lay->height > view_h()) {
    /* a scroll indicator */
    float vh = (float)view_h();
    int bh = (int)(vh * vh / lay->height); if (bh < 20) bh = 20;
    int by = BAR_H + (int)((vh - bh) * scroll_y / (lay->height - vh));
    gfx_round_rect_fill(&s, w - 6, by, 4, bh, 2, GFX_RGBA(0, 0, 0, 90));
  }
  ui_present(win, 0, 0, w, h);
  dirty_paint = 0;
}
static void set_title(void) {
  if (!win) return;
  char t[256];
  snprintf(t, sizeof t, "%s", doc && doc->title && *doc->title ? doc->title : doc && doc->url ? doc->url : "web");
  ui_set_title(win, t);
}

/* ---------------------------------------------------------- navigation */
static void scroll_by(float d);
static wlayout *layout_hook(void *ctx) {
  (void)ctx;
  forget_freed();
  if (doc && (doc->style_dirty || doc->layout_dirty || !lay)) relayout();
  return lay;
}
static void navigate(const char *url, int push);
/* Where the page itself wants to go (a link, a form, a script). A page from the web is
 * not taken to a local file; the address bar and the history go through navigate(). */
static void page_navigate(const char *url) {
  if (doc && !net_allowed(doc->url, url)) { snprintf(status, sizeof status, "Not opened: a page from the web may not open local files"); dirty_paint = 1; return; }
  navigate(url, 1);
}
static void go_history(int delta);
/* What scripts asked for: a navigation or a scroll. */
static void script_requests(void) {
  if (!doc) return;
  float y = script_take_scroll(doc);
  if (y >= 0 && lay) { scroll_y = y; if (scroll_y > lay->height - view_h()) scroll_y = lay->height - view_h(); if (scroll_y < 0) scroll_y = 0; dirty_paint = 1; }
  char *nav = script_take_navigation(doc);
  if (!nav) return;
  if (!strcmp(nav, "reload:")) { if (hpos >= 0) { char *u = wstrndup(hist[hpos], (int)strlen(hist[hpos])); navigate(u, 0); free(u); } }
  else if (!strcmp(nav, "back:")) go_history(-1);
  else if (!strcmp(nav, "forward:")) go_history(1);
  else {
    /* the same page with another fragment: just scroll */
    const char *h = strchr(nav, '#');
    if (h && doc->url && !strncmp(nav, doc->url, (size_t)(h - nav)) && (strlen(doc->url) == (size_t)(h - nav) || doc->url[h - nav] == '#')) {
      wnode *t = h[1] ? dom_by_id(doc->root, atom(h + 1, (int)strlen(h + 1))) : NULL;
      float r[4];
      if (t && lay && layout_node_rect(lay, t, r)) { scroll_y = r[1]; scroll_by(0); }
      snprintf(addr, sizeof addr, "%s", nav); addr_len = addr_caret = (int)strlen(addr);
    } else page_navigate(nav);
  }
  free(nav);
}
/* While libweb works (a page load, a script, a timer), the window's events are looked at
 * now and then (libweb asks through web_stop_hook). A close request stops the work at once
 * and ends the program. During a load, Escape stops the load, a resize is kept for after
 * it and other keys and clicks are dropped; at other times every other event is kept, in
 * order, for the main loop (next_event), so a busy script loses no input. */
static void load_ui_theme(void);
static int stop_load, quit_asked, resize_asked;
static ui_event held[256];
static int held_first, held_n;
static int stop_hook(void) {
  ui_event e;
  int r;
  while (!quit_asked && !(loading && stop_load) && (r = ui_wait_event(win, &e, 0)) != 0) {
    if (r < 0 || e.type == UI_EV_CLOSE) { quit_asked = 1; stop_load = 1; }
    else if (loading) {
      if (e.type == UI_EV_KEY_DOWN && e.key == 1) stop_load = 1;
      else if (e.type == UI_EV_RESIZE) resize_asked = 1;
    } else {
      int cap = (int)(sizeof held / sizeof held[0]);
      ui_event *last = held_n ? &held[(held_first + held_n - 1) % cap] : NULL;
      if (e.type == UI_EV_MOUSE_MOVE && last && last->type == UI_EV_MOUSE_MOVE) *last = e;   /* only where the pointer ended up matters */
      else if (held_n < cap) held[(held_first + held_n++) % cap] = e;
      else if (e.type != UI_EV_MOUSE_MOVE) {   /* full: a pointer move makes room for a click or a key */
        for (int k = 0; k < held_n; k++) {
          ui_event *m = &held[(held_first + k) % cap];
          if (m->type == UI_EV_MOUSE_MOVE) {
            for (int q = k; q < held_n - 1; q++) held[(held_first + q) % cap] = held[(held_first + q + 1) % cap];
            held[(held_first + held_n - 1) % cap] = e;
            break;
          }
        }
      }
    }
  }
  return quit_asked || (loading && stop_load);
}
/* the next event: one kept by stop_hook first, else from the window manager */
static int next_event(ui_event *ev, int timeout) {
  if (held_n) { *ev = held[held_first]; held_first = (held_first + 1) % (int)(sizeof held / sizeof held[0]); held_n--; return 1; }
  return ui_wait_event(win, ev, timeout);
}
static void navigate(const char *url, int push) {
  dd.sel = NULL;
  loading = 1;
  stop_load = 0;
  snprintf(status, sizeof status, "Loading %s", url);
  draw();
  if (doc) { if (hpos >= 0 && hpos < 256) hist_scroll[hpos] = scroll_y; }
  layout_free(lay); lay = NULL;
  style_forget(doc);
  doc_serial++;
  doc_free(doc);
  hover_link = NULL;
  doc = load(url);
  scroll_y = 0;
  if (push) {
    for (int i = hpos + 1; i < nhist; i++) free(hist[i]);
    nhist = hpos + 1;
    hist = realloc(hist, sizeof *hist * (size_t)(nhist + 1));
    hist[nhist++] = wstrndup(doc->url ? doc->url : url, (int)strlen(doc->url ? doc->url : url));
    hpos = nhist - 1;
  }
  snprintf(addr, sizeof addr, "%s", doc->url ? doc->url : url);
  addr_len = addr_caret = (int)strlen(addr);
  script_init(doc, console_print, NULL, (float)view_w(), (float)view_h());
  script_set_layout_hook(doc, layout_hook, NULL);
  seen_gen = doc->gen;
  script_run_pending(doc);
  script_fire(doc, "DOMContentLoaded");
  relayout();
  script_fire(doc, "load");
  forget_freed();
  if (doc->style_dirty || doc->layout_dirty || !lay) relayout();
  /* a fragment: scroll to the element with that id */
  const char *hash = strchr(addr, '#');
  if (hash && hash[1] && lay) {
    wnode *t = dom_by_id(doc->root, atom(hash + 1, (int)strlen(hash + 1)));
    float r[4];
    if (t && layout_node_rect(lay, t, r)) { scroll_y = r[1]; if (scroll_y > lay->height - view_h()) scroll_y = lay->height - view_h(); if (scroll_y < 0) scroll_y = 0; }
  }
  loading = 0;
  if (resize_asked) { resize_asked = 0; load_ui_theme(); doc->style_dirty = 1; relayout(); }
  status[0] = 0;
  set_title();
  dirty_paint = 1;
}
static void go_history(int delta) {
  int np = hpos + delta;
  if (np < 0 || np >= nhist) return;
  if (hpos >= 0 && hpos < 256) hist_scroll[hpos] = scroll_y;
  hpos = np;
  char *u = wstrndup(hist[hpos], (int)strlen(hist[hpos]));
  navigate(u, 0);
  if (hpos < 256) { scroll_y = hist_scroll[hpos]; if (lay && scroll_y > lay->height - view_h()) scroll_y = lay->height - view_h(); if (scroll_y < 0) scroll_y = 0; }
  free(u);
}
static char *address_to_url(const char *a) {
  while (*a == ' ') a++;
  if (strstr(a, "://") || !strncmp(a, "data:", 5) || !strncmp(a, "about:", 6)) return wstrndup(a, (int)strlen(a));
  if (a[0] == '/' || a[0] == '.' || a[0] == '~') {
    if (a[0] == '/') { wbuf b = {0}; wbuf_puts(&b, "file://"); wbuf_puts(&b, a); return wbuf_take(&b); }
    char cwd[512]; if (!getcwd(cwd, sizeof cwd)) strcpy(cwd, "/");
    wbuf b = {0}; wbuf_printf(&b, "file://%s/%s", cwd, a); return wbuf_take(&b);
  }
  if (!access(a, R_OK)) { char cwd[512]; if (!getcwd(cwd, sizeof cwd)) strcpy(cwd, "/"); wbuf b = {0}; wbuf_printf(&b, "file://%s/%s", cwd, a); return wbuf_take(&b); }
  wbuf b = {0};
  wbuf_printf(&b, "http://%s", a);
  return wbuf_take(&b);
}

/* ------------------------------------------------------------- input */
static wnode *link_of(wnode *n) {
  for (; n; n = n->parent) if (n->type == N_ELEM && (n->tag == A_a || n->tag == A_area) && dom_attr(n, A_href)) return n;
  return NULL;
}
static wnode *form_of(wnode *n) { for (; n; n = n->parent) if (n->type == N_ELEM && n->tag == A_form) return n; return NULL; }
static int is_text_field(const wnode *n) {
  if (!n || n->type != N_ELEM) return 0;
  if (n->tag == A_textarea) return 1;
  if (n->tag != A_input) return 0;
  const char *t = dom_attr(n, A_type);
  return !t || wstrieq(t, "text") || wstrieq(t, "search") || wstrieq(t, "email") || wstrieq(t, "url") || wstrieq(t, "password") ||
         wstrieq(t, "number") || wstrieq(t, "tel");
}
static void url_encode(wbuf *b, const char *s) {
  for (; *s; s++) {
    unsigned char c = (unsigned char)*s;
    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~') wbuf_putc(b, c);
    else if (c == ' ') wbuf_putc(b, '+');
    else wbuf_printf(b, "%%%02X", c);
  }
}
static void collect_fields(wnode *n, wbuf *q) {
  for (wnode *c = n->first; c; c = dom_next(c, n)) {   /* iterative: pages nest deep */
    if (c->type != N_ELEM) continue;
    const char *name = dom_attr(c, A_name);
    if (name && !dom_attr(c, A_disabled)) {
      const char *v = NULL;
      wbuf t = {0};
      if (c->tag == A_input) {
        const char *ty = dom_attr(c, A_type);
        if (ty && (wstrieq(ty, "checkbox") || wstrieq(ty, "radio"))) { if (c->state & ST_CHECKED) v = dom_attr(c, A_value) ? dom_attr(c, A_value) : "on"; }
        else if (!(ty && (wstrieq(ty, "submit") || wstrieq(ty, "button") || wstrieq(ty, "reset") || wstrieq(ty, "image")))) v = c->form_value ? c->form_value : dom_attr(c, A_value) ? dom_attr(c, A_value) : "";
      } else if (c->tag == A_textarea) { if (c->form_value) v = c->form_value; else { dom_text_content(c, &t); v = t.p ? t.p : ""; } }
      else if (c->tag == A_select) {
        for (wnode *o = c->first; o; o = o->next) if (o->type == N_ELEM && o->tag == A_option && (dom_attr(o, A_selected) || !v)) { v = dom_attr(o, A_value); if (!v) { wbuf_free(&t); dom_text_content(o, &t); v = t.p ? t.p : ""; } }
      }
      if (v) { if (q->len) wbuf_putc(q, '&'); url_encode(q, name); wbuf_putc(q, '='); url_encode(q, v); }
      wbuf_free(&t);
    }
  }
}
static void submit(wnode *form) {
  if (!form || !doc) return;
  if (dispatch(doc, form, "submit", 0, 0, 0, 0, 0, 0)) return;   /* a script handled it */
  wbuf q = {0};
  collect_fields(form, &q);
  const char *action = dom_attr(form, A_action);
  char *base = doc_resolve_url(doc, action && *action ? action : (doc->url ? doc->url : ""));
  char *qm = strchr(base, '?'); if (qm) *qm = 0;
  wbuf u = {0};
  wbuf_printf(&u, "%s?%s", base, q.p ? q.p : "");
  free(base); wbuf_free(&q);
  char *url = wbuf_take(&u);
  page_navigate(url);
  free(url);
}
static void set_focus(wnode *n) {
  if (!doc) return;
  if (doc->focus == n) return;
  /* the blur handler may remove n: it is held, and a node no longer in the page gets no focus */
  int h = script_hold(doc, n);
  if (doc->focus) { doc->focus->state &= (unsigned char)~ST_FOCUS; dispatch(doc, doc->focus, "blur", 0, 0, 0, 0, 0, 0); }
  if (n && !(n->state & ST_CONNECTED)) n = NULL;
  if (doc->focus && doc->focus != n) doc->focus->state &= (unsigned char)~ST_FOCUS;   /* a handler focused something else */
  doc->focus = n;
  if (n) {
    n->state |= ST_FOCUS;
    if (is_text_field(n) && !n->form_value) {
      wbuf t = {0};
      if (n->tag == A_textarea) dom_text_content(n, &t);
      else { const char *v = dom_attr(n, A_value); if (v) wbuf_puts(&t, v); }
      n->form_value = wbuf_take(&t);
    }
    dispatch(doc, n, "focus", 0, 0, 0, 0, 0, 0);
  }
  script_release(doc, h);
  doc->style_dirty = 1;
  dirty_paint = 1;
}
static void click_node(wnode *t, float dx, float dy, int button);
/* The node under the pointer is held for the whole click: its handlers may take it, or
 * the field around it, out of the page. A click that leaves the page frees the document
 * and every hold with it. */
static void click(float px, float py, int button) {
  if (!lay || !doc) return;
  float dx = px, dy = py + scroll_y;
  wnode *t = layout_hit_node(lay, dx, dy);
  unsigned serial = doc_serial;
  int h = script_hold(doc, t);
  click_node(t, dx, dy, button);
  if (doc && serial == doc_serial) script_release(doc, h);
}
static void click_node(wnode *t, float dx, float dy, int button) {
  if (button == 1) {   /* middle click on a link: open it here (no tabs) */
    wnode *l = link_of(t);
    if (l) { char *u = doc_resolve_url(doc, dom_attr(l, A_href)); page_navigate(u); free(u); }
    return;
  }
  if (!t) { set_focus(NULL); return; }
  int prevented = dispatch(doc, t, "click", dx, dy, button, 0, 0, 0);
  if (doc->style_dirty || doc->layout_dirty) relayout();
  if (prevented) { dirty_paint = 1; return; }
  /* default actions */
  wnode *focusable = NULL;
  for (wnode *n = t; n; n = n->parent) if (n->type == N_ELEM && (is_text_field(n) || n->tag == A_select || n->tag == A_button || (n->tag == A_input))) { focusable = n; break; }
  script_hold(doc, focusable);   /* let go with t, in click() */
  if (focusable && focusable->tag == A_input) {
    const char *ty = dom_attr(focusable, A_type);
    if (ty && wstrieq(ty, "checkbox")) { focusable->state ^= ST_CHECKED; dispatch(doc, focusable, "change", 0, 0, 0, 0, 0, 0); doc->style_dirty = 1; }
    else if (ty && wstrieq(ty, "radio")) {
      const char *nm = dom_attr(focusable, A_name);
      wnode *scope = form_of(focusable); if (!scope) scope = doc->root;
      /* uncheck the others of the group */
      wnode *stack[256]; int sp = 0; stack[sp++] = scope;
      while (sp) { wnode *n = stack[--sp]; for (wnode *c = n->first; c; c = c->next) { if (c->type != N_ELEM) continue; if (c->tag == A_input && nm && dom_attr(c, A_name) && !strcmp(dom_attr(c, A_name), nm)) c->state &= (unsigned char)~ST_CHECKED; if (sp < 256) stack[sp++] = c; } }
      focusable->state |= ST_CHECKED;
      dispatch(doc, focusable, "change", 0, 0, 0, 0, 0, 0);
      doc->style_dirty = 1;
    } else if (ty && (wstrieq(ty, "submit") || wstrieq(ty, "image"))) { submit(form_of(focusable)); return; }
  }
  if (focusable && focusable->tag == A_button) {
    const char *ty = dom_attr(focusable, A_type);
    if (!ty || wstrieq(ty, "submit")) { wnode *f = form_of(focusable); if (f) { submit(f); return; } }
  }
  if (focusable && focusable->tag == A_select && !dom_attr(focusable, A_disabled)) {
    set_focus(focusable);
    dd_open(focusable);
    return;
  }
  set_focus(focusable && (is_text_field(focusable) || focusable->tag == A_select || focusable->tag == A_button || focusable->tag == A_input) ? focusable : NULL);
  /* a summary toggles its details */
  for (wnode *n = t; n; n = n->parent)
    if (n->type == N_ELEM && n->tag == A_summary && n->parent && n->parent->type == N_ELEM && n->parent->tag == A_details) {
      wnode *det = n->parent;
      if (dom_attr(det, A_open)) dom_remove_attr(det, A_open); else dom_set_attr(det, A_open, "", 0);
      { int hd = script_hold(doc, det); dispatch(doc, det, "toggle", 0, 0, 0, 0, 0, 0); script_release(doc, hd); }
      dirty_paint = 1;
      return;
    }
  wnode *l = link_of(t);
  if (l) {
    const char *href = dom_attr(l, A_href);
    if (!strncmp(href, "javascript:", 11)) return;
    if (href[0] == '#') {
      /* a link inside the page */
      wnode *target = href[1] ? dom_by_id(doc->root, atom(href + 1, (int)strlen(href + 1))) : NULL;
      float r[4];
      if (!href[1]) scroll_y = 0;
      else if (target && lay && layout_node_rect(lay, target, r)) scroll_y = r[1];
      if (lay && scroll_y > lay->height - view_h()) scroll_y = lay->height - view_h();
      if (scroll_y < 0) scroll_y = 0;
      dirty_paint = 1;
      return;
    }
    char *u = doc_resolve_url(doc, href);
    page_navigate(u);
    free(u);
    return;
  }
  dirty_paint = 1;
}
static void hover(float px, float py) {
  if (!lay || !doc) return;
  wnode *t = py >= 0 && py < view_h() ? layout_hit_node(lay, px, py + scroll_y) : NULL;
  wnode *l = link_of(t);
  if (l != hover_link) { hover_link = l; dirty_paint = 1; }
  if (t != doc->hover) {
    for (wnode *n = doc->hover; n; n = n->parent) n->state &= (unsigned char)~ST_HOVER;
    doc->hover = t;
    for (wnode *n = t; n; n = n->parent) n->state |= ST_HOVER;
    if (style_has_dynamic_rules()) { doc->style_dirty = 1; dirty_paint = 1; }
    if (t) dispatch(doc, t, "mouseover", px, py + scroll_y, 0, 0, 0, 0);
  }
}
static void scroll_by(float d) {
  if (!lay) return;
  float max = lay->height - view_h();
  scroll_y += d;
  if (scroll_y > max) scroll_y = max;
  if (scroll_y < 0) scroll_y = 0;
  dirty_paint = 1;
}
/* text into the address at the caret (a paste): control characters become spaces */
static void addr_insert(const char *t, size_t n) {
  if (addr_all) { addr_len = addr_caret = 0; addr_all = 0; }
  for (size_t i = 0; i < n && addr_len + 1 < (int)sizeof addr - 1; i++) {
    char c = (unsigned char)t[i] < 32 ? ' ' : t[i];
    memmove(addr + addr_caret + 1, addr + addr_caret, (size_t)(addr_len - addr_caret));
    addr[addr_caret++] = c; addr_len++;
  }
  addr[addr_len] = 0;
  dirty_paint = 1;
}
static void edit_field(wnode *f, int key, unsigned cp);
/* text into a form field (a paste), as if typed: one input event for the whole text;
 * a one-line field takes the first line only */
static void field_paste(wnode *f, const char *t, size_t n) {
  if (f->tag != A_textarea) { const char *nl = memchr(t, '\n', n); if (nl) n = (size_t)(nl - t); }
  if (!f->form_value) f->form_value = calloc(1, 1);
  wbuf b = {0};
  wbuf_puts(&b, f->form_value);
  wbuf_put(&b, t, (int)n);
  free(f->form_value);
  f->form_value = wbuf_take(&b);
  dispatch(doc, f, "input", 0, 0, 0, 0, 0, 0);
  doc->layout_dirty = 1;
  dirty_paint = 1;
}
static void edit_field(wnode *f, int key, unsigned cp) {
  if (!f->form_value) f->form_value = calloc(1, 1);
  int n = (int)strlen(f->form_value);
  if (cp) {
    if (cp == '\n' && f->tag != A_textarea) return;
    wbuf b = {0};
    wbuf_put(&b, f->form_value, n);
    wbuf_utf8(&b, cp);
    free(f->form_value);
    f->form_value = wbuf_take(&b);
  } else if (key == 14 && n) {   /* Backspace */
    int k = n - 1;
    while (k > 0 && ((unsigned char)f->form_value[k] & 0xC0) == 0x80) k--;
    f->form_value[k] = 0;
  } else return;
  dispatch(doc, f, "input", 0, 0, 0, 0, 0, 0);
  doc->layout_dirty = 1;
  dirty_paint = 1;
}
/* Tab and Shift+Tab: the next link or form field, in document order. */
static int focusable(const wnode *n) {
  if (n->type != N_ELEM || !n->style || n->style->display == D_NONE || n->style->visibility) return 0;
  if ((n->tag == A_a || n->tag == A_area) && dom_attr(n, A_href)) return 1;
  if (n->tag == A_input) { const char *t = dom_attr(n, A_type); return !(t && wstrieq(t, "hidden")) && !dom_attr(n, A_disabled); }
  return (n->tag == A_button || n->tag == A_select || n->tag == A_textarea) && !dom_attr(n, A_disabled);
}
static wnode *next_node(wnode *n) {
  if (n->first) return n->first;
  while (n && !n->next) n = n->parent;
  return n ? n->next : NULL;
}
static void scroll_into_view(wnode *n) {
  float r[4];
  if (!lay || !layout_node_rect(lay, n, r)) return;
  float vh = (float)view_h();
  if (r[1] < scroll_y) scroll_y = r[1] - 16;
  else if (r[1] + r[3] > scroll_y + vh) scroll_y = r[1] + r[3] - vh + 16;
  if (scroll_y > lay->height - vh) scroll_y = lay->height - vh;
  if (scroll_y < 0) scroll_y = 0;
}
static void tab(int back) {
  if (!doc) return;
  wnode *list[4096]; int n = 0, cur = -1;
  for (wnode *x = doc->root; x && n < 4096; x = next_node(x)) if (focusable(x)) { if (x == doc->focus) cur = n; list[n++] = x; }
  if (!n) return;
  int k = cur < 0 ? (back ? n - 1 : 0) : (cur + (back ? n - 1 : 1)) % n;
  set_focus(list[k]);   /* its handlers may remove the element */
  if (doc->focus) scroll_into_view(doc->focus);
  dirty_paint = 1;
}
static void set_zoom_step(int dir) {
  static const float steps[] = { 0.5f, 0.67f, 0.75f, 0.8f, 0.9f, 1.0f, 1.1f, 1.25f, 1.5f, 1.75f, 2.0f, 2.5f, 3.0f };
  int ns = (int)(sizeof steps / sizeof *steps), k = 5;
  float z = style_zoom();
  for (int i = 0; i < ns; i++) if (steps[i] <= z + 0.001f) k = i;
  k = dir > 0 ? (k + 1 < ns ? k + 1 : k) : dir < 0 ? (k > 0 ? k - 1 : 0) : 5;
  float frac = lay && lay->height > 0 ? scroll_y / lay->height : 0;
  style_set_zoom(steps[k]);
  if (doc) { doc->style_dirty = 1; relayout(); }
  if (lay) { scroll_y = frac * lay->height; scroll_by(0); }
  snprintf(status, sizeof status, "Zoom %d%%", (int)(steps[k] * 100 + 0.5f));
  dirty_paint = 1;
}
static void key_down(int key, int mods, unsigned cp) {
  int ctrl = mods & UI_CTRL, alt = mods & UI_ALT;
  if (dd.sel) {   /* an open drop-down list takes the keys */
    if (key == 1 || key == 15) dd_close();                                  /* Escape, Tab */
    else if (key == 28 || key == 96 || key == 57) dd_pick(dd.hover);        /* Enter, Space */
    else if (key == 103) dd_move(-1);
    else if (key == 108) dd_move(1);
    else if (key == 104) { for (int k = 0; k < dd.visible - 1; k++) dd_move(-1); }
    else if (key == 109) { for (int k = 0; k < dd.visible - 1; k++) dd_move(1); }
    else if (key == 102) { dd.hover = -1; dd_move(1); }
    else if (key == 107) { dd.hover = dd.n; dd_move(-1); }
    return;
  }
  if (doc && doc->focus && doc->focus->tag == A_select && !(ctrl)) {
    wnode *sel = doc->focus;
    if (key == 57 || key == 28 || key == 96 || (alt && key == 108)) { dd_open(sel); return; }
    if ((key == 103 || key == 108) && !alt) {   /* Up and Down change the choice without opening */
      dd_open(sel);
      if (dd.sel) { dd_move(key == 103 ? -1 : 1); dd_pick(dd.hover); }
      return;
    }
  }
  if (ctrl && (mods & UI_SHIFT) && key == 46 && lay) {   /* Ctrl+Shift+C: copy the selection to the clipboard (clipd) */
    int n;
    char *t = layout_selection_text(lay, &n);
    if (t && n) { int r = clip_put(t, (size_t)n); snprintf(status, sizeof status, r ? "Copy failed" : "Copied %d bytes", n); dirty_paint = 1; }
    free(t);
    return;
  }
  if (ctrl && (mods & UI_SHIFT) && key == 31) { toggle_site_scripts(); return; }   /* Ctrl+Shift+S: scripts for this site */
  if ((ctrl && key == 38) || key == 64) { addr_focus = 1; addr_all = 1; addr_caret = addr_len; dirty_paint = 1; return; }   /* Ctrl+L, F6: the address, selected */
  if (ctrl && (mods & UI_SHIFT) && key == 47) {   /* Ctrl+Shift+V: paste the clipboard (clipd) into the address or the field */
    char *t = NULL; size_t n = 0;
    if (clip_get(0, &t, &n) == 0 && t) {
      if (addr_focus) addr_insert(t, n);
      else if (doc && doc->focus && is_text_field(doc->focus)) field_paste(doc->focus, t, n);
    }
    free(t);
    return;
  }
  if (key == 63 || (ctrl && key == 19)) { if (hpos >= 0) { char *u = wstrndup(hist[hpos], (int)strlen(hist[hpos])); navigate(u, 0); free(u); } return; }   /* F5, Ctrl+R */
  if (alt && key == 105) { go_history(-1); return; }
  if (alt && key == 106) { go_history(1); return; }
  if (addr_focus) {
    if (ctrl && key == 30) { addr_all = 1; addr_caret = addr_len; dirty_paint = 1; return; }   /* Ctrl+A: select all */
    if (ctrl && key == 22) {   /* Ctrl+U: delete from the start to the caret */
      if (addr_all) addr_len = addr_caret = 0;
      else { memmove(addr, addr + addr_caret, (size_t)(addr_len - addr_caret)); addr_len -= addr_caret; addr_caret = 0; }
      addr_all = 0; addr[addr_len] = 0; dirty_paint = 1; return;
    }
    if (addr_all && (key == 14 || key == 111 || (cp >= 32 && !ctrl))) { addr_len = addr_caret = 0; addr[0] = 0; addr_all = 0; if (key == 14 || key == 111) { dirty_paint = 1; return; } }
    if (key == 102 || key == 107 || key == 105 || key == 106) addr_all = 0;   /* a caret move ends the selection */
    if (key == 28 || key == 96) { addr[addr_len] = 0; char *u = address_to_url(addr); addr_focus = 0; navigate(u, 1); free(u); return; }
    if (key == 1) { addr_focus = 0; snprintf(addr, sizeof addr, "%s", doc && doc->url ? doc->url : ""); addr_len = addr_caret = (int)strlen(addr); dirty_paint = 1; return; }
    if (key == 14 && addr_caret > 0) {
      int k = addr_caret - 1;
      while (k > 0 && ((unsigned char)addr[k] & 0xC0) == 0x80) k--;
      memmove(addr + k, addr + addr_caret, (size_t)(addr_len - addr_caret));
      addr_len -= addr_caret - k; addr_caret = k;
    } else if (key == 105 && addr_caret > 0) { addr_caret--; while (addr_caret > 0 && ((unsigned char)addr[addr_caret] & 0xC0) == 0x80) addr_caret--; }
    else if (key == 106 && addr_caret < addr_len) { addr_caret++; while (addr_caret < addr_len && ((unsigned char)addr[addr_caret] & 0xC0) == 0x80) addr_caret++; }
    else if (key == 102) addr_caret = 0;
    else if (key == 107) addr_caret = addr_len;
    else if (cp >= 32 && addr_len + 4 < (int)sizeof addr - 1) {
      wbuf b = {0}; wbuf_utf8(&b, cp);
      memmove(addr + addr_caret + b.len, addr + addr_caret, (size_t)(addr_len - addr_caret));
      memcpy(addr + addr_caret, b.p, (size_t)b.len);
      addr_len += b.len; addr_caret += b.len;
      wbuf_free(&b);
    }
    addr[addr_len] = 0;
    dirty_paint = 1;
    return;
  }
  if (key == 15 && !(mods & (UI_CTRL | UI_ALT))) { tab(mods & UI_SHIFT); return; }   /* Tab */
  if ((key == 28 || key == 96) && doc && doc->focus && !is_text_field(doc->focus)) {
    /* Enter on a focused link or button: as a click on it */
    float r[4];
    if (lay && layout_node_rect(lay, doc->focus, r)) { click(r[0] + 1, r[1] + 1 - scroll_y, 0); return; }
  }
  if (doc && doc->focus && is_text_field(doc->focus)) {
    wnode *f = doc->focus;
    if (key == 1) { set_focus(NULL); return; }
    if (key == 28 && f->tag == A_textarea) { edit_field(f, 0, '\n'); return; }
    if (key == 14) { edit_field(f, 14, 0); return; }
    int enter = (key == 28 || key == 96) && f->tag != A_textarea;
    if (!enter && cp < 32) return;
    /* the keydown handler may remove the field: it is held, and a field that left the page gets nothing more */
    unsigned serial = doc_serial;
    int h = script_hold(doc, f);
    int stopped = dispatch(doc, f, "keydown", 0, 0, 0, key, enter ? 0 : cp, mods);
    if (!stopped && (f->state & ST_CONNECTED)) { if (enter) submit(form_of(f)); else edit_field(f, 0, cp); }
    if (doc && serial == doc_serial) script_release(doc, h);
    return;
  }
  if (doc && dispatch(doc, doc->focus ? doc->focus : doc->root, "keydown", 0, 0, 0, key, cp, mods)) { if (doc->style_dirty || doc->layout_dirty) relayout(); dirty_paint = 1; return; }
  float line = 40, page = (float)view_h() - 40;
  switch (key) {
  case 103: scroll_by(-line); break;
  case 108: scroll_by(line); break;
  case 104: scroll_by(-page); break;
  case 109: scroll_by(page); break;
  case 57: scroll_by((mods & UI_SHIFT) ? -page : page); break;
  case 102: scroll_by(-1e9f); break;
  case 107: scroll_by(1e9f); break;
  case 14: go_history(-1); break;
  }
}

/* ------------------------------------------------------------- main */
static void load_ui_theme(void) {
  ui_theme_load(&th, NULL);
  if (ui_cache) ttf_cache_free(ui_cache);
  ui_cache = NULL;
  free(ui_font_data);
  unsigned n;
  ui_font_data = ui_read_file(th.font, &n);
  if (ui_font_data && ttf_open(&ui_font, ui_font_data, n) == 0) {
    int px = th.font_size > 15 ? 15 : th.font_size;
    ui_cache = ttf_cache_new(&ui_font, (float)px, 256);
    ttf_metrics_px(&ui_font, (float)px, &ui_met);
  }
}
static int dump(const char *mode, const char *arg, const char *size) {
  char *url = address_to_url(arg);
  wdoc *d = load(url);
  free(url);
  wbuf o = {0};
  int w = 1024, h = 768;
  if (size) sscanf(size, "%dx%d", &w, &h);
  if (!strcmp(mode, "--dump-dom")) dom_dump(d->root, &o);
  else if (!strcmp(mode, "--dump-css")) for (int i = 0; i < d->nsheets; i++) { wbuf_printf(&o, "/* sheet %d: %s */\n", i + 1, d->sheets[i]->url ? d->sheets[i]->url : "inline"); css_dump(d->sheets[i], &o); }
  else {
    script_init(d, console_print, NULL, (float)w, (float)h);
    script_run_pending(d);
    script_fire(d, "DOMContentLoaded");
    script_fire(d, "load");
    /* run timers that are already due (setTimeout 0 and the like), a few rounds */
    for (int i = 0; i < 8; i++) { int t = script_timers(d, web_now_ms()); if (t != 0) break; }
    style_document(d, (float)w, (float)h);
    wlayout *l = layout_document(d, (float)w, (float)h);
    layout_dump(l, &o);
    layout_free(l);
  }
  fwrite(o.p ? o.p : "", 1, (size_t)o.len, stdout);
  wbuf_free(&o);
  doc_free(d);
  return 0;
}

/* --bench URL [WxH] [N]: time each stage N times (the first run is cold) */
static int bench(const char *arg, const char *size, int runs) {
  int w = 1024, h = 768;
  if (size) sscanf(size, "%dx%d", &w, &h);
  char *url = address_to_url(arg);
  wresp r;
  if (net_fetch(url, &r) < 0 || !r.body) { fprintf(stderr, "web: %s: %s\n", url, r.error ? r.error : "cannot read"); return 1; }
  unsigned *px = malloc(sizeof *px * (size_t)w * (size_t)h);
  gfx_surface g;
  gfx_init(&g, px, w, h, w);
  double best[5] = { 1e9, 1e9, 1e9, 1e9, 1e9 }, first[5] = {0};
  long nodes = 0, boxes = 0;
  for (int k = 0; k < runs; k++) {
    double t0 = web_now_ms();
    wdoc *d = html_parse(r.body, r.len, r.url, r.charset);
    double t1 = web_now_ms();
    collect_sheets(d, d->root);
    double t2 = web_now_ms();
    style_document(d, (float)w, (float)h);
    double t3 = web_now_ms();
    wlayout *l = layout_document(d, (float)w, (float)h);
    double t4 = web_now_ms();
    paint_document(l, &g, 0, 0);
    double t5 = web_now_ms();
    double v[5] = { t1 - t0, t2 - t1, t3 - t2, t4 - t3, t5 - t4 };
    for (int i = 0; i < 5; i++) { if (!k) first[i] = v[i]; if (v[i] < best[i]) best[i] = v[i]; }
    if (!k) {
      wnode *stack[4096]; int sp = 0; stack[sp++] = d->root;
      while (sp) { wnode *n = stack[--sp]; nodes++; for (wnode *c = n->first; c; c = c->next) if (sp < 4096) stack[sp++] = c; }
      wbox *bs[4096]; int bp = 0; if (l->root) bs[bp++] = l->root;
      while (bp) { wbox *b = bs[--bp]; boxes++; for (wbox *c = b->first; c; c = c->next) if (bp < 4096) bs[bp++] = c; }
      printf("%s: %d bytes, %ld nodes, %ld boxes, document %gx%g px\n", url, r.len, nodes, boxes, (double)w, (double)l->height);
    }
    layout_free(l);
    style_forget(d);
    doc_free(d);
  }
  static const char *names[5] = { "parse HTML", "style sheets", "cascade", "layout", "paint (one screen)" };
  printf("%-20s %10s %10s\n", "stage", "first ms", "best ms");
  double tf = 0, tb = 0;
  for (int i = 0; i < 5; i++) { printf("%-20s %10.2f %10.2f\n", names[i], first[i], best[i]); tf += first[i]; tb += best[i]; }
  printf("%-20s %10.2f %10.2f   (%d runs)\n", "total", tf, tb, runs);
  net_resp_free(&r);
  free(url); free(px);
  return 0;
}

int main(int argc, char **argv) {
  if (argc > 1 && !strcmp(argv[1], "--no-scripts")) { no_scripts_flag = 1; argc--; argv++; }
  scripts_config();   /* the dump modes follow the same settings as a window */
  if (argc >= 3 && !strcmp(argv[1], "--bench")) return bench(argv[2], argc > 3 ? argv[3] : NULL, argc > 4 ? atoi(argv[4]) : 5);
  if (argc >= 3 && !strncmp(argv[1], "--dump-", 7)) return dump(argv[1], argv[2], argc > 3 ? argv[3] : NULL);
  const char *start = argc > 1 ? argv[1] : HOME;
  load_ui_theme();
  win = ui_open("web", "web", 1024, 720, UI_NORMAL);
  if (!win) { fprintf(stderr, "web: no window manager (try web --dump-layout URL)\n"); return 1; }
  web_stop_hook = stop_hook;   /* from here on a close request reaches libweb's long work */
  char *u = address_to_url(start);
  int started = 0;
  double timers_at = 0;
  ui_event ev;
  for (;;) {
    /* what the window manager sent comes first: a page whose timers are always due
     * must not keep a close request or a key waiting behind them */
    int r = next_event(&ev, 0);
    /* and a stream of events (the pointer moving) must not keep the timers waiting either */
    if (r > 0 && doc && web_now_ms() - timers_at > 50) {
      script_timers(doc, web_now_ms()); forget_freed(); timers_at = web_now_ms();
      if (doc && !lay) relayout();   /* the event in hand (a click) needs the boxes */
    }
    if (r == 0) {
      int timeout = -1;
      if (doc) { int t = script_timers(doc, web_now_ms()); forget_freed(); timers_at = web_now_ms(); if (t >= 0) timeout = t; }
      if (dirty_paint || (doc && (doc->style_dirty || doc->layout_dirty))) timeout = 0;
      r = next_event(&ev, timeout);
    }
    if (r < 0 || quit_asked) break;
    if (r > 0) switch (ev.type) {
    case UI_EV_RESIZE:
      load_ui_theme();
      if (!started) { started = 1; navigate(u, 1); }
      else if (doc) { doc->style_dirty = 1; relayout(); }
      dirty_paint = 1;
      break;
    case UI_EV_CLOSE: goto out;
    case UI_EV_WHEEL:
      if (dd.sel) {
        float px = (float)ev.x, py = (float)(ev.y - BAR_H);
        if (px >= dd.x && px < dd.x + dd.w && py >= dd.y && py < dd.y + dd.visible * dd.ih + 2) {
          dd.top -= ev.wheel * 3;
          if (dd.top > dd.n - dd.visible) dd.top = dd.n - dd.visible;
          if (dd.top < 0) dd.top = 0;
          dirty_paint = 1;
          break;
        }
        dd_close();
      }
      scroll_by(-ev.wheel * 60.0f);
      break;
    case UI_EV_MOUSE_MOVE:
      if (dd.sel) {
        int i = dd_item_at((float)ev.x, (float)(ev.y - BAR_H));
        if (i >= 0 && dd_is_option(i) && i != dd.hover) { dd.hover = i; dirty_paint = 1; }
        break;
      }
      hover((float)ev.x, (float)(ev.y - BAR_H));
      if (btn_down && lay) {
        float dx = (float)ev.x - press_x, dy = (float)(ev.y - BAR_H) - press_y;
        if (!selecting && dx * dx + dy * dy > 16) {
          int f, o;
          if (layout_text_pos(lay, press_x, press_y + scroll_y, &f, &o)) { lay->sel_a = lay->sel_b = f; lay->sel_ao = lay->sel_bo = o; selecting = 1; }
        }
        if (selecting) {
          int f, o;
          if (layout_text_pos(lay, (float)ev.x, (float)(ev.y - BAR_H) + scroll_y, &f, &o)) { lay->sel_b = f; lay->sel_bo = o; dirty_paint = 1; }
          /* dragging past the edges scrolls */
          if (ev.y - BAR_H > view_h() - 10) scroll_by(20); else if (ev.y < BAR_H + 10) scroll_by(-20);
        }
      }
      break;
    case UI_EV_MOUSE_UP:
      if (btn_down && ev.button == 0) {
        btn_down = 0;
        if (!selecting && ev.y >= BAR_H && ev.y < ui_height(win) - STATUS_H) {
          double now = web_now_ms();
          float px = (float)ev.x, py = (float)(ev.y - BAR_H);
          int dbl = now - last_click_ms < 400 && fabsf(px - last_click_x) < 4 && fabsf(py - last_click_y) < 4;
          last_click_ms = now; last_click_x = px; last_click_y = py;
          if (lay) lay->sel_a = -1;
          /* every click is a click; the second of a quick pair is also a double click */
          click(px, py, 0);
          if (dbl && doc && lay) {
            wnode *t = layout_hit_node(lay, px, py + scroll_y);
            if (t) dispatch(doc, t, "dblclick", px, py + scroll_y, 0, 0, 0, 0);
            /* a double click on plain text selects the word (not on buttons, links or fields) */
            int plain = t != NULL;
            for (wnode *n = t; n && plain; n = n->parent)
              if (n->type == N_ELEM && (n->tag == A_button || n->tag == A_a || n->tag == A_input || n->tag == A_select || n->tag == A_textarea || n->tag == A_label || n->tag == A_summary)) plain = 0;
            int f, o;
            if (plain && lay && layout_text_pos(lay, px, py + scroll_y, &f, &o)) { layout_select_word(lay, f, o); dirty_paint = 1; }
            last_click_ms = 0;   /* a third quick click starts a new pair */
          }
        }
        selecting = 0;
      }
      break;
    case UI_EV_MOUSE_DOWN:
      if (dd.sel) {   /* a click on an item picks it; anywhere else closes the list */
        int i = dd_item_at((float)ev.x, (float)(ev.y - BAR_H));
        if (i >= 0) dd_pick(i); else dd_close();
        break;
      }
      if (ev.y < BAR_H) {
        int field_x = 8 + 64;
        if (ev.x >= ui_width(win) - 8 - SCRIPTS_ICON_W) toggle_site_scripts();
        else if (ev.x >= field_x) { if (!addr_focus) addr_all = 1; addr_focus = 1; addr_caret = addr_len; }   /* the first click selects the address, as browsers do */
        else if (ev.x < 8 + 20) go_history(-1);
        else if (ev.x < 8 + 42) go_history(1);
        else if (hpos >= 0) { char *h = wstrndup(hist[hpos], (int)strlen(hist[hpos])); navigate(h, 0); free(h); }
        dirty_paint = 1;
      } else if (ev.y < ui_height(win) - STATUS_H) {
        addr_focus = 0;
        if (ev.button == 0) { btn_down = 1; selecting = 0; press_x = (float)ev.x; press_y = (float)(ev.y - BAR_H); if (lay && lay->sel_a >= 0) { lay->sel_a = -1; dirty_paint = 1; } }
        else click((float)ev.x, (float)(ev.y - BAR_H), ev.button);
      }
      break;
    case UI_EV_KEY_DOWN: {
      /* a key with a character comes again as UI_EV_TEXT; handle the character there */
      if (ev.key == 14 || ev.key == 15 || ev.key == 28 || ev.key == 96 || ev.key == 1 || ev.key >= 59 || (ev.mods & (UI_CTRL | UI_ALT)))
        key_down(ev.key, ev.mods, 0);
      else if (!(addr_focus || (doc && doc->focus && is_text_field(doc->focus)))) {
        if (ev.key == 57) key_down(57, ev.mods, 0);
        else key_down(ev.key, ev.mods, 0);
      }
      break;
    }
    case UI_EV_TEXT:
      if (addr_focus || (doc && doc->focus && is_text_field(doc->focus))) key_down(0, 0, ev.codepoint);
      break;
    case UI_EV_FOCUS: case UI_EV_BLUR: dirty_paint = 1; break;
    case UI_EV_ZOOM: set_zoom_step(ev.wheel); break;
    }
    script_requests();
    if (doc && (doc->style_dirty || doc->layout_dirty)) relayout();
    if (dirty_paint) draw();
  }
out:
  free(u);
  ui_close(win);
  return 0;
}
