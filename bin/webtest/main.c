// SPDX-License-Identifier: GPL-2.0-or-later
/* webtest: checks for libweb, run inside UC.OS.
 *   node tools/run.mjs --build=B --init=/bin/webtest
 * Parsing (trees and serialization), the cascade (specificity, !important,
 * inheritance, var(), calc(), @media, presentational attributes), layout
 * (sizes that do not depend on font metrics), images, and page scripts
 * with the DOM. Prints one line per failure and a summary. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include "web.h"

static int checks, fails;
#define CHECK(name, cond) do { checks++; if (!(cond)) { fails++; printf("  FAIL  %s\n", name); } } while (0)

static wdoc *doc_from(const char *html) {
  wdoc *d = html_parse(html, (int)strlen(html), "file:///test.html", "utf-8");
  /* the <style> elements, in order */
  wnode *stack[256]; int sp = 0; stack[sp++] = d->root;
  while (sp) {
    wnode *n = stack[--sp];
    for (wnode *c = n->last; c; c = c->prev) if (sp < 256) stack[sp++] = c;
    if (n->type == N_ELEM && n->tag == A_style) {
      wbuf t = {0}; dom_text_content(n, &t);
      d->sheets = realloc(d->sheets, sizeof *d->sheets * (size_t)(d->nsheets + 1));
      d->sheets[d->nsheets++] = css_parse(t.p ? t.p : "", t.len, NULL);
      wbuf_free(&t);
    }
  }
  return d;
}
static void done(wdoc *d) { style_forget(d); doc_free(d); }
static wnode *by_id(wdoc *d, const char *id) { return dom_by_id(d->root, atom(id, (int)strlen(id))); }
static int tree_is(const char *html, const char *expected) {
  wdoc *d = html_parse(html, (int)strlen(html), NULL, "utf-8");
  wbuf o = {0};
  dom_dump(d->root, &o);
  int ok = o.p && !strcmp(o.p, expected);
  if (!ok) printf("    got:\n%s    expected:\n%s", o.p ? o.p : "", expected);
  wbuf_free(&o);
  doc_free(d);
  return ok;
}
static int computed(wdoc *d, const char *id, int prop, const char *want) {
  wnode *e = by_id(d, id);
  if (!e) { printf("    no #%s\n", id); return 0; }
  wbuf v = {0};
  style_value_string(e, prop, &v);
  int ok = v.p && !strcmp(v.p, want);
  if (!ok) printf("    #%s %s: got \"%s\", expected \"%s\"\n", id, web_atom_str(prop), v.p ? v.p : "", want);
  wbuf_free(&v);
  return ok;
}
static int near(float a, float b) { return fabsf(a - b) < 0.51f; }
static int rect(wlayout *l, wdoc *d, const char *id, float x, float y, float w, float h) {
  float r[4];
  wnode *e = by_id(d, id);
  if (!e || !layout_node_rect(l, e, r)) { printf("    #%s has no box\n", id); return 0; }
  int ok = (x < 0 || near(r[0], x)) && (y < 0 || near(r[1], y)) && (w < 0 || near(r[2], w)) && (h < 0 || near(r[3], h));
  if (!ok) printf("    #%s: got %g,%g %gx%g, expected %g,%g %gx%g\n", id, (double)r[0], (double)r[1], (double)r[2], (double)r[3], (double)x, (double)y, (double)w, (double)h);
  return ok;
}

static void parsing(void) {
  printf("parsing\n");
  CHECK("implied html, head and body", tree_is("hi", "| <html>\n|   <head>\n|   <body>\n|     \"hi\"\n"));
  CHECK("misnested formatting (adoption agency)", tree_is("<b>1<i>2</b>3</i>",
        "| <html>\n|   <head>\n|   <body>\n|     <b>\n|       \"1\"\n|       <i>\n|         \"2\"\n|     <i>\n|       \"3\"\n"));
  CHECK("a p closed by a block", tree_is("<p>a<div>b</div>",
        "| <html>\n|   <head>\n|   <body>\n|     <p>\n|       \"a\"\n|     <div>\n|       \"b\"\n"));
  CHECK("table text is fostered before the table", tree_is("<table>x<tr><td>y</table>",
        "| <html>\n|   <head>\n|   <body>\n|     \"x\"\n|     <table>\n|       <tbody>\n|         <tr>\n|           <td>\n|             \"y\"\n"));
  CHECK("rows between white space share one tbody", tree_is("<table><tr><td>1</td></tr>\n<tr><td>2</td></tr></table>",
        "| <html>\n|   <head>\n|   <body>\n|     <table>\n|       <tbody>\n|         <tr>\n|           <td>\n|             \"1\"\n|         \"\n\"\n|         <tr>\n|           <td>\n|             \"2\"\n"));
  CHECK("character references", tree_is("&lt;&amp;&copy;&#x41;&#66;&xyzzy;",
        "| <html>\n|   <head>\n|   <body>\n|     \"<&\xc2\xa9" "AB&xyzzy;\"\n"));
  /* the standard's trap: &not is a legacy name, so "&notit;" is "\xc2\xacit;" in text */
  CHECK("legacy names without a semicolon", tree_is("&notit;", "| <html>\n|   <head>\n|   <body>\n|     \"\xc2\xacit;\"\n"));
  CHECK("raw text in script", tree_is("<script>a<b>c</script>",
        "| <html>\n|   <head>\n|     <script>\n|       \"a<b>c\"\n|   <body>\n"));
  CHECK("svg keeps its namespace and case", tree_is("<svg viewbox=\"0 0 1 1\"><foreignobject/></svg>",
        "| <html>\n|   <head>\n|   <body>\n|     <svg svg>\n|       viewBox=\"0 0 1 1\"\n|       <svg foreignObject>\n"));
  wdoc *d = html_parse("<p class=x>a &amp; b<br>c</p>", 30, NULL, "utf-8");
  wbuf o = {0};
  dom_serialize(dom_find_tag(d->root, A_p), &o, 0);
  CHECK("serialization escapes and keeps void elements", o.p && !strcmp(o.p, "<p class=\"x\">a &amp; b<br>c</p>"));
  wbuf_free(&o);
  doc_free(d);
  int n;
  char *u = html_decode("caf\xe9", 4, "windows-1252", &n);
  CHECK("windows-1252 decoding", !strcmp(u, "caf\xc3\xa9"));
  free(u);
  u = html_decode("<meta charset=iso-8859-1>\xe9", 26, NULL, &n);
  CHECK("<meta charset> is honoured", strstr(u, "\xc3\xa9") != NULL);
  free(u);
}

static void cascade(void) {
  printf("cascade\n");
  wdoc *d = doc_from("<!DOCTYPE html><style>"
    "p { color: red } .c { color: green } #i { color: blue } p.c { color: orange }"
    ".imp { color: rgb(1, 2, 3) !important } #imp { color: black }"
    ":root { --main: #102030; --pad: 7px } .v { color: var(--main); margin-top: var(--pad); background-color: var(--missing, yellow) }"
    ".calc { margin-left: calc(10px + 2em) ; font-size: 10px }"
    "@media (max-width: 100px) { .m { color: red } } @media (min-width: 100px) { .m { color: lime } }"
    "span { display: block } span.none { display: none }"
    ".parent { color: purple; font-size: 20px } .child { font-size: 1.5em }"
    "li:first-child { color: teal } li:nth-child(2n) { color: navy } li:last-child:not(.x) { color: maroon }"
    "a[href^='http'] { color: fuchsia } h1 + p { color: silver } h1 ~ p.sib { color: gray }"
    "</style>"
    "<p id=t1>x</p><p id=t2 class=c>x</p><p id=i class=c>x</p><div id=imp class=imp>x</div>"
    "<p id=v class=v>x</p><p id=calc class=calc>x</p><p id=m class=m>x</p>"
    "<span id=s1>x</span><span id=s2 class=none>x</span>"
    "<div class=parent id=par><b id=inh>x</b><p class=child id=ch>x</p></div>"
    "<ul><li id=l1>a<li id=l2>b<li id=l3>c</ul><a id=ext href='http://x'>x</a>"
    "<h1>x</h1><p id=adj>x</p><p id=sib class=sib>x</p>"
    "<font id=font color=red>x</font><p id=inline style='color: #abc'>x</p><div id=al align=center>x</div>");
  style_document(d, 800, 600);
  CHECK("type selector", computed(d, "t1", A_color, "rgb(255, 0, 0)"));
  CHECK("compound beats class", computed(d, "t2", A_color, "rgb(255, 165, 0)"));
  CHECK("id beats classes", computed(d, "i", A_color, "rgb(0, 0, 255)"));
  CHECK("!important beats an id", computed(d, "imp", A_color, "rgb(1, 2, 3)"));
  CHECK("var() from :root", computed(d, "v", A_color, "rgb(16, 32, 48)"));
  CHECK("var() in a length", computed(d, "v", A_margin_top, "7px"));
  CHECK("var() fallback", computed(d, "v", A_background_color, "rgb(255, 255, 0)"));
  CHECK("calc() with em", computed(d, "calc", A_margin_left, "30px"));
  CHECK("@media picks by viewport width", computed(d, "m", A_color, "rgb(0, 255, 0)"));
  CHECK("display", computed(d, "s1", A_display, "block") && computed(d, "s2", A_display, "none"));
  CHECK("inheritance", computed(d, "inh", A_color, "rgb(128, 0, 128)"));
  CHECK("em is relative to the parent's font size", computed(d, "ch", A_font_size, "30px"));
  CHECK(":first-child, :nth-child(2n), :last-child:not()", computed(d, "l1", A_color, "rgb(0, 128, 128)") && computed(d, "l2", A_color, "rgb(0, 0, 128)") && computed(d, "l3", A_color, "rgb(128, 0, 0)"));
  CHECK("attribute prefix selector", computed(d, "ext", A_color, "rgb(255, 0, 255)"));
  CHECK("adjacent and general sibling combinators", computed(d, "adj", A_color, "rgb(192, 192, 192)") && computed(d, "sib", A_color, "rgb(128, 128, 128)"));
  CHECK("<font color> is a presentational hint", computed(d, "font", A_color, "rgb(255, 0, 0)"));
  CHECK("style attribute", computed(d, "inline", A_color, "rgb(170, 187, 204)"));
  CHECK("align=center", computed(d, "al", A_text_align, "center"));
  CHECK("default style sheet: h1 is bold", ({ wnode *h = dom_find_tag(d->root, A_h1); wbuf v = {0}; style_value_string(h, A_font_weight, &v); int ok = v.p && !strcmp(v.p, "700"); wbuf_free(&v); ok; }));
  done(d);
  /* colours */
  ctoken *t; unsigned c;
  int n = css_tokenize("hsl(120, 100%, 25%)", 19, &t);
  CHECK("hsl() colours", css_parse_color(t, n - 1, &c, 0) && c == GFX_RGB(0, 128, 0));
  css_free_tokens(t, n);
  n = css_tokenize("#11223380", 9, &t);
  CHECK("#rrggbbaa colours", css_parse_color(t, n - 1, &c, 0) && c == GFX_RGBA(0x11, 0x22, 0x33, 0x80));
  css_free_tokens(t, n);
  csel *s;
  n = css_parse_selectors("a b, c > d + e ~ f, :is(.x, #y)", 31, &s);
  CHECK("selector list parses", n == 3);
  if (n > 0) css_free_selectors(s, n);
  CHECK("a bad selector list is refused", css_parse_selectors("a, b[", 5, &s) < 0);
}

static void layouts(void) {
  printf("layout\n");
  wdoc *d = doc_from("<!DOCTYPE html><style>"
    "body { margin: 0 } .b { height: 10px } #a { width: 200px; margin: 0 auto; height: 20px }"
    "#m1 { margin-bottom: 30px; height: 10px } #m2 { margin-top: 20px; height: 10px }"
    "#f { float: left; width: 50px; height: 50px } #after { overflow: hidden; height: 10px }"
    "#flex { display: flex; width: 300px; height: 40px } #f1 { width: 50px } #f2 { flex: 1 } #f3 { width: 50px }"
    "#pad { box-sizing: border-box; width: 100px; padding: 10px; border: 5px solid; height: 30px }"
    "#rel { position: relative; height: 50px } #abs { position: absolute; right: 10px; bottom: 5px; width: 20px; height: 20px }"
    "#pct { width: 50%; height: 10px } #col { display: flex; flex-direction: column; width: 100px }"
    "#col > div { height: 15px } #grid { display: grid; grid-template-columns: 100px 1fr; width: 400px } #grid > div { height: 10px }"
    "</style>"
    "<div id=a></div><div id=m1></div><div id=m2></div>"
    "<div id=f></div><div id=after></div><div style='clear: both'></div>"
    "<div id=flex><div id=f1></div><div id=f2></div><div id=f3></div></div>"
    "<div id=pad></div><div id=rel><div id=abs></div></div><div id=pct></div>"
    "<div id=col><div id=c1></div><div id=c2></div></div>"
    "<div id=grid><div id=g1></div><div id=g2></div><div id=g3></div></div>");
  style_document(d, 800, 600);
  wlayout *l = layout_document(d, 800, 600);
  CHECK("auto margins centre a block", rect(l, d, "a", 300, 0, 200, 20));
  CHECK("sibling margins collapse to the larger", rect(l, d, "m2", 0, 20 + 10 + 30, 800, 10));
  CHECK("a float is placed left", rect(l, d, "f", 0, 70, 50, 50));
  CHECK("a new formatting context avoids the float", rect(l, d, "after", 50, 70, 750, 10));
  CHECK("flex: 1 takes the free space", rect(l, d, "f2", 50, -1, 200, 40));
  CHECK("flex items stretch", rect(l, d, "f3", 250, -1, 50, 40));
  CHECK("box-sizing: border-box", rect(l, d, "pad", 0, -1, 100, 30));
  CHECK("absolute: right and bottom", ({ float r[4]; wnode *rel = by_id(d, "rel"); layout_node_rect(l, rel, r); rect(l, d, "abs", r[0] + r[2] - 30, r[1] + r[3] - 25, 20, 20); }));
  CHECK("percentage width", rect(l, d, "pct", 0, -1, 400, 10));
  CHECK("flex column stacks", ({ float r[4]; layout_node_rect(l, by_id(d, "c1"), r); rect(l, d, "c2", -1, r[1] + 15, 100, 15); }));
  CHECK("grid columns: px and fr", rect(l, d, "g2", 100, -1, 300, 10) && ({ float r[4]; layout_node_rect(l, by_id(d, "g1"), r); rect(l, d, "g3", 0, r[1] + 10, 100, 10); }));
  layout_free(l);
  done(d);
  /* a table: two columns of fixed width */
  d = doc_from("<!DOCTYPE html><style>body{margin:0} table{border-spacing:0} td{padding:0; height:10px}</style>"
               "<table><tr><td id=t1 style='width:100px'></td><td id=t2 style='width:50px'></td></tr><tr><td id=t3 colspan=2></td></tr></table>");
  style_document(d, 800, 600);
  l = layout_document(d, 800, 600);
  CHECK("table columns", rect(l, d, "t1", 0, 0, 100, 10) && rect(l, d, "t2", 100, 0, 50, 10));
  CHECK("colspan spans both columns", rect(l, d, "t3", 0, 10, 150, 10));
  layout_free(l);
  done(d);
}

static void images(void) {
  printf("images\n");
  /* a 2x1 PNG: one red pixel, one half-transparent green pixel */
  static const unsigned char png[] = {
    0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00,
    0x02, 0x00, 0x00, 0x00, 0x01, 0x08, 0x06, 0x00, 0x00, 0x00, 0xf4, 0x22, 0x7f, 0x8a, 0x00, 0x00, 0x00, 0x11, 0x49,
    0x44, 0x41, 0x54, 0x78, 0x9c, 0x63, 0xf8, 0xcf, 0xc0, 0xf0, 0x9f, 0xe1, 0x3f, 0x43, 0x03, 0x00, 0x10, 0x79, 0x03,
    0x7e, 0x21, 0xc0, 0xfd, 0x8d, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4e, 0x44, 0xae, 0x42, 0x60, 0x82 };
  unsigned *px; int w, h;
  int ok = image_decode_png(png, sizeof png, &px, &w, &h) == 0;
  CHECK("a PNG decodes", ok && w == 2 && h == 1);
  if (ok) { CHECK("its pixels", px[0] == GFX_RGBA(255, 0, 0, 255) && GFX_G(px[1]) == 255 && GFX_A(px[1]) == 128); free(px); }
  CHECK("a broken PNG is refused", image_decode_png(png, 54, &px, &w, &h) < 0);
  wresp r;
  CHECK("data: URLs", net_fetch("data:text/plain;base64,aGVsbG8=", &r) == 0 && r.len == 5 && !memcmp(r.body, "hello", 5));
  net_resp_free(&r);
  char *u = url_resolve("http://a.b/c/d/e.html?q#f", "../x/./y.css");
  CHECK("relative URLs", !strcmp(u, "http://a.b/c/x/y.css"));
  free(u);
  u = url_resolve("http://a.b/c/d", "//other.org/p");
  CHECK("scheme-relative URLs", !strcmp(u, "http://other.org/p"));
  free(u);
}

static char printed[4096];
static void capture(void *ctx, int level, const char *s, int n) {
  (void)ctx;
  size_t at = strlen(printed);
  snprintf(printed + at, sizeof printed - at, "%d:%.*s\n", level, n, s);
}
static void scripts(void) {
  printf("scripts\n");
  wdoc *d = doc_from("<!DOCTYPE html><div id=box class=a>old</div><ul id=list></ul><button id=btn>b</button><p id=out></p>"
    "<script>"
    "const box = document.getElementById('box');"
    "box.textContent = 'new'; box.classList.add('b'); box.classList.remove('a');"
    "box.setAttribute('data-x', '5');"
    "const ul = document.querySelector('#list');"
    "for (let i = 0; i < 3; i++) { const li = document.createElement('li'); li.textContent = 'item ' + i; ul.appendChild(li); }"
    "ul.firstElementChild.remove();"
    "let clicks = 0; document.getElementById('btn').addEventListener('click', (e) => { clicks++; e.preventDefault(); });"
    "document.body.addEventListener('click', () => { document.getElementById('out').textContent = 'bubbled ' + clicks; });"
    "document.getElementById('out').innerHTML = '<b>bold</b> and <i>italic</i>';"
    "box.style.color = 'red'; box.style.marginTop = '12px';"
    "console.log('ready', document.querySelectorAll('li').length, box.dataset.x, typeof window.setTimeout);"
    "setTimeout(() => { document.title = 'timer ran'; }, 0);"
    "Promise.resolve().then(() => console.log('microtask'));"
    "</script>");
  printed[0] = 0;
  script_init(d, capture, NULL, 800, 600);
  script_run_pending(d);
  wnode *box = by_id(d, "box");
  wbuf t = {0};
  dom_text_content(box, &t);
  CHECK("textContent", t.p && !strcmp(t.p, "new"));
  wbuf_free(&t);
  CHECK("classList", dom_has_class(box, atom("b", 1)) && !dom_has_class(box, atom("a", 1)));
  CHECK("setAttribute", dom_attr(box, atom("data-x", 6)) && !strcmp(dom_attr(box, atom("data-x", 6)), "5"));
  wnode *ul = by_id(d, "list");
  int lis = 0; for (wnode *c = ul->first; c; c = c->next) if (c->type == N_ELEM) lis++;
  CHECK("createElement, appendChild, remove", lis == 2);
  CHECK("console.log reaches the host", strstr(printed, "0:ready 2 5 function") != NULL);
  CHECK("Promise jobs run after the script", strstr(printed, "0:microtask") != NULL);
  wnode *out = by_id(d, "out");
  CHECK("innerHTML parses", out->first && out->first->type == N_ELEM && out->first->tag == A_b);
  CHECK("style properties write the style attribute", dom_attr(box, A_style) && strstr(dom_attr(box, A_style), "color: red") && strstr(dom_attr(box, A_style), "margin-top: 12px"));
  int prevented = script_dispatch(d, by_id(d, "btn"), "click", 0, 0, 0, 0, 0, 0);
  CHECK("a listener gets the click and can prevent the default", prevented);
  t.len = 0; dom_text_content(out, &t);
  CHECK("the event bubbles to body", t.p && !strcmp(t.p, "bubbled 1"));
  wbuf_free(&t);
  script_timers(d, web_now_ms() + 1);
  CHECK("setTimeout runs and can set the title", d->title && !strcmp(d->title, "timer ran"));
  CHECK("no error was printed", !strstr(printed, "2:"));
  if (strstr(printed, "2:")) printf("    %s", printed);
  done(d);
}

/* :nth-* and *-of-type against a count done in JavaScript, with random
 * inserts and removals between the queries (the engine caches sibling
 * positions, so a stale cache would show up here). */
static void selectors(void) {
  printf("selectors\n");
  wdoc *d = doc_from("<!DOCTYPE html><div id=p></div><script>"
    "var p = document.getElementById('p'), tags = ['a', 'b', 'i'], seed = 7, bad = '';"
    "function rnd(n) { seed = (seed * 1103515245 + 12345) % 2147483648; return seed % n; }"
    "for (var i = 0; i < 40; i++) p.appendChild(document.createElement(tags[rnd(3)]));"
    "var sels = [[1, 0], [2, 0], [2, 1], [3, 2], [-1, 4], [0, 5], [-2, 7]];"
    "for (var round = 0; round < 20 && !bad; round++) {"
    "  for (var k = 0; k < 3; k++) {"
    "    var kids = p.children; var x = kids[rnd(kids.length)];"
    "    if (rnd(2)) x.remove(); else p.insertBefore(document.createElement(tags[rnd(3)]), kids[rnd(kids.length)] || null);"
    "    if (rnd(4) == 0) p.insertBefore(document.createTextNode('t'), p.firstChild);"
    "  }"
    "  var kids = Array.prototype.slice.call(p.children), n = kids.length;"
    "  for (var j = 0; j < n && !bad; j++) {"
    "    var e = kids[j], t = e.tagName, bt = 0, at = 0;"
    "    for (var q = 0; q < n; q++) if (kids[q].tagName == t) { if (q < j) bt++; else if (q > j) at++; }"
    "    var idx = { 'nth-child': j + 1, 'nth-last-child': n - j, 'nth-of-type': bt + 1, 'nth-last-of-type': at + 1 };"
    "    for (var f in idx) for (var s = 0; s < sels.length; s++) {"
    "      var A = sels[s][0], B = sels[s][1], v = idx[f] - B;"
    "      var want = A == 0 ? v == 0 : v / A >= 0 && v % A == 0;"
    "      var got = e.matches(':' + f + '(' + A + 'n' + (B < 0 ? '' : '+') + B + ')');"
    "      if (got != want) bad = f + '(' + A + 'n+' + B + ') on child ' + j + ' of ' + n;"
    "    }"
    "    var fo = e.matches(':first-of-type'), lo = e.matches(':last-of-type'), oo = e.matches(':only-of-type');"
    "    if (fo != (bt == 0) || lo != (at == 0) || oo != (bt == 0 && at == 0)) bad = 'of-type on child ' + j;"
    "  }"
    "}"
    "document.title = bad || 'ok';"
    "</script>");
  printed[0] = 0;
  script_init(d, capture, NULL, 800, 600);
  script_run_pending(d);
  CHECK(":nth-* and *-of-type agree with counting, across inserts and removals", d->title && !strcmp(d->title, "ok"));
  if (!d->title || strcmp(d->title, "ok")) printf("    %s %s\n", d->title ? d->title : "(no title)", printed);
  done(d);
}

/* Defects found in review: each check fails, hangs or trips a sanitizer without its fix. */
static wdoc *run_page(const char *url, const char *html) {
  wdoc *d = html_parse(html, (int)strlen(html), url, "utf-8");
  printed[0] = 0;
  script_init(d, capture, NULL, 800, 600);
  script_run_pending(d);
  return d;
}
static int title_is(wdoc *d, const char *want) { return d->title && !strcmp(d->title, want); }
static int always_stop(void) { return 1; }
/* Limits of the parser (html.c: PARSE_DEPTH, AFE_MAX, PARSE_MAX_NODES), the
 * cascade and layout, and stopping them (web_poll_stop). */
static int limits_calls;
static int stop_now(void) { limits_calls++; return 1; }
static int tree_depth(wnode *root) {   /* the deepest node, counting root's children as 1 */
  int depth = 0, best = 0;
  for (wnode *x = root;;) {
    if (x->first) { x = x->first; if (++depth > best) best = depth; continue; }
    while (x != root && !x->next) { x = x->parent; depth--; }
    if (x == root) break;
    x = x->next;
  }
  return best;
}
static int count_tag(wnode *root, int tag) {
  int n = 0;
  for (wnode *x = root; x; x = dom_next(x, root)) n += x->type == N_ELEM && x->tag == tag;
  return n;
}
static void parse_limits(void) {
  printf("parse limits\n");
  wbuf h = {0};
  /* "<p>" and N times "<b id=K>x</p><p>": each <p> gets a copy of every <b> before it */
  wbuf_puts(&h, "<p>");
  for (int i = 1; i <= 5; i++) wbuf_printf(&h, "<b id=%d>x</p><p>", i);
  CHECK("copies of formatting elements: the tree Chrome and Firefox make",
        tree_is(h.p, "#document\n| <html>\n|   <head>\n|   <body>\n|     <p>\n|       <b>\n|         id=\"1\"\n|         \"x\"\n"
                     "|     <p>\n|       <b>\n|         id=\"1\"\n|         <b>\n|           id=\"2\"\n|           \"x\"\n"
                     "|     <p>\n|       <b>\n|         id=\"1\"\n|         <b>\n|           id=\"2\"\n|           <b>\n|             id=\"3\"\n|             \"x\"\n"
                     "|     <p>\n|       <b>\n|         id=\"1\"\n|         <b>\n|           id=\"2\"\n|           <b>\n|             id=\"3\"\n|             <b>\n|               id=\"4\"\n|               \"x\"\n"
                     "|     <p>\n|       <b>\n|         id=\"1\"\n|         <b>\n|           id=\"2\"\n|           <b>\n|             id=\"3\"\n|             <b>\n|               id=\"4\"\n|               <b>\n|                 id=\"5\"\n|                 \"x\"\n"
                     "|     <p>\n"));
  h.len = 0;
  wbuf_puts(&h, "<p>");
  for (int i = 1; i <= 600; i++) wbuf_printf(&h, "<b id=%d>x</p><p>", i);
  wdoc *d = html_parse(h.p, h.len, NULL, "utf-8");
  wnode *body = dom_find_tag(d->root, A_body), *last = body ? body->last : NULL;
  if (last) last = last->prev;   /* the <p> that holds <b id=600> */
  CHECK("a <p> gets copies of the last 512 formatting elements at most", last && count_tag(last, A_b) == 512 + 1);
  CHECK("the parser nests elements 513 deep at most, as Blink and Gecko do", tree_depth(d->root) <= 514);
  doc_free(d);

  h.len = 0;
  for (int i = 0; i < 2000; i++) wbuf_puts(&h, "<div>");
  wbuf_puts(&h, "<span id=deep>x</span>");
  d = doc_from(h.p);
  style_document(d, 800, 600);
  wlayout *l = layout_document(d, 800, 600);
  float box[4];
  CHECK("text under 2,000 open <div> is styled and laid out", by_id(d, "deep") && by_id(d, "deep")->style && layout_node_rect(l, by_id(d, "deep"), box));
  layout_free(l);
  done(d);

  h.len = 0;
  wbuf_puts(&h, "<p>");
  for (int i = 1; i <= 2600; i++) wbuf_printf(&h, "<b id=%d>x</p><p>", i);
  size_t live = dom_live;
  double t0 = web_now_ms();
  d = html_parse(h.p, h.len, NULL, "utf-8");
  double t = web_now_ms() - t0;
  size_t made = dom_live - live;
  CHECK("a page past the node budget is cut there", made > 1000000 && made < 1100000 && dom_find_tag(d->root, A_body));
  printf("    (2,600 copies of copies: %zu nodes, %.0f ms)\n", made, t);
  doc_free(d);

  h.len = 0;
  wbuf_puts(&h, "<b><span><div>");
  for (int i = 0; i < 20000; i++) wbuf_printf(&h, "<i id=%d>", i);
  for (int i = 0; i < 20000; i++) wbuf_puts(&h, "</b>");
  t0 = web_now_ms();
  d = html_parse(h.p, h.len, NULL, "utf-8");
  t = web_now_ms() - t0;
  CHECK("20,000 <i id=K> then as many </b> parse in under 3 s", t < 3000 && dom_find_tag(d->root, A_div));
  printf("    (%.0f ms)\n", t);
  doc_free(d);

  h.len = 0;
  wbuf_puts(&h, "<style>");
  for (int i = 0; i < 3000; i++) wbuf_printf(&h, "#v{--p%d:%dpx}", i, i);
  wbuf_puts(&h, "#v{margin-left:var(--p2999)}</style><div id=v>x</div>");
  d = doc_from(h.p);
  style_document(d, 800, 600);
  CHECK("3,000 custom properties on one element", computed(d, "v", A_margin_left, "2999px"));
  done(d);

  /* a close request during a long parse, cascade and layout */
  h.len = 0;
  for (int i = 0; i < 200000; i++) wbuf_puts(&h, "<p>x");
  int (*old)(void) = web_stop_hook;
  web_stop_hook = stop_now;
  limits_calls = 0;
  live = dom_live;
  t0 = web_now_ms();
  d = html_parse(h.p, h.len, NULL, "utf-8");
  t = web_now_ms() - t0;
  made = dom_live - live;
  web_stop_hook = old;
  CHECK("a parse asked to stop ends within 100 ms, with a document", limits_calls > 0 && t < 100 && made < 400000 && dom_find_tag(d->root, A_body));
  printf("    (%.0f ms, %zu nodes of about 400,000)\n", t, made);
  doc_free(d);
  h.len = 0;
  for (int i = 0; i < 50000; i++) wbuf_puts(&h, "<p>x");
  d = html_parse(h.p, h.len, NULL, "utf-8");
  web_stop_hook = stop_now;
  t0 = web_now_ms();
  style_document(d, 800, 600);
  l = layout_document(d, 800, 600);
  t = web_now_ms() - t0;
  web_stop_hook = old;
  CHECK("style and layout asked to stop end within 100 ms and ask for another pass", t < 100 && d->style_dirty && l);
  printf("    (%.0f ms)\n", t);
  layout_free(l);
  style_document(d, 800, 600);
  l = layout_document(d, 800, 600);
  CHECK("the pass after a stop is whole", !d->style_dirty && l && l->height > 100000);
  layout_free(l);
  done(d);
  wbuf_free(&h);
}

static void review(void) {
  printf("review\n");
  wdoc *d = run_page("file:///t.html", "<body><p id=a>a</p><p id=b>b</p><script>"
    "var b = document.body, a = b.firstChild; b.prepend(a); a.before(a); a.after(a); b.insertBefore(a, a);"
    "var n = 0; for (var c = b.firstChild; c && n < 99; c = c.nextSibling) n++;"
    "document.title = n + ' ' + (b.firstChild === a) + ' ' + (a.nextSibling.id);</script>");
  CHECK("a node put before or after itself stays where it is", title_is(d, "3 true b"));
  done(d);

  d = run_page("http://web.test/page.html", "<script>var r = __fetch('file:///etc/passwd'), l = __fetch('file:///');"
    "document.title = r.status + ' ' + r.body.length + ' ' + l.status + ' ' + l.body.length;</script>");
  CHECK("a page from the web reads no local file and no folder", title_is(d, "0 0 0 0"));
  done(d);
  {
    /* a local file that is not a script, named as one: its error text must not reach the page */
    char sd[64], sn[128], page[900];
    snprintf(sd, sizeof sd, "/tmp/webtest-s%d", (int)getpid());
    snprintf(sn, sizeof sn, "%s/token", sd);
    mkdir(sd, 0700);
    int sf = open(sn, O_CREAT | O_WRONLY | O_TRUNC, 0600);
    if (sf >= 0) { if (write(sf, "sekret_Token_0123\n", 18) < 0) {} close(sf); }
    snprintf(page, sizeof page, "<script>var seen = [];"
      "[ReferenceError, SyntaxError, Error].forEach(function (C) { ['name', 'message', 'toString'].forEach(function (k) {"
      "  Object.defineProperty(C.prototype, k, { get: function () { seen.push(String(Object.getOwnPropertyDescriptor(this, 'message') && Object.getOwnPropertyDescriptor(this, 'message').value)); return 'x'; }, configurable: true }); }); });"
      "window.onerror = function (m) { seen.push(String(m)); };</script>"
      "<script src=\"file://%s\"></script><script>document.title = 'seen ' + seen.join('|');</script>", sn);
    d = run_page("file:///home/user/page.html", page);
    CHECK("a local file run as a script gives the page no error text", title_is(d, "seen "));
    done(d);
    /* a function from a local script file throws later, called by the page: still muted */
    sf = open(sn, O_CREAT | O_WRONLY | O_TRUNC, 0600);
    if (sf >= 0) { static const char js[] = "function boom() { throw new Error('sekret_Token_0123'); }\n"; if (write(sf, js, sizeof js - 1) < 0) {} close(sf); }
    snprintf(page, sizeof page, "<script>var seen = [];"
      "['name', 'message'].forEach(function (k) { Object.defineProperty(Error.prototype, k, { get: function () {"
      "  var d = Object.getOwnPropertyDescriptor(this, 'message'); seen.push(String(d && d.value)); return 'x'; }, configurable: true }); });"
      "</script><script src=\"file://%s\"></script><script>boom();</script><script>document.title = 'seen ' + seen.join('|');</script>", sn);
    d = run_page("file:///home/user/page.html", page);
    CHECK("an error thrown later by a function from a local script file is muted too", title_is(d, "seen "));
    done(d);
    unlink(sn); rmdir(sd);
  }
  d = run_page("file:///home/user/page.html", "<script>var r = __fetch('file:///etc/passwd'), s = __fetch('other.txt'), l = __fetch('file:///home/user/');"
    "document.title = r.status + ' ' + r.body.length + ' ' + s.status + ' ' + l.status + ' ' + l.body.length;</script>");
  CHECK("a script of a local page reads no local file either", title_is(d, "0 0 0 0 0"));
  done(d);
  {
    wresp q;
    CHECK("a read of a local file is refused for every page, a load only for pages from the web",
          net_read_for("file:///a.html", "file:///etc/passwd", &q) < 0 && q.error && !q.body);
    net_resp_free(&q);
    CHECK("the browser itself reads a file address with a query and a fragment",
          net_read_for(NULL, "file:///etc/passwd?a=1#top", &q) == 0 && q.status == 200 && q.len > 0);
    net_resp_free(&q);
  }
  CHECK("local files are for local pages and for the browser itself",
        !net_allowed("http://a.test/", "file:///etc/passwd") && !net_allowed("https://a.test/", "/etc/passwd") &&
        !net_allowed("data:text/html,x", "file:///etc/passwd") && net_allowed("file:///a.html", "file:///b.css") &&
        net_allowed(NULL, "file:///b.css") && net_allowed("http://a.test/", "http://b.test/x") && net_allowed("http://a.test/", "data:,x"));
  wresp r;
  CHECK("about:blank is the empty page", net_fetch("about:blank", &r) == 0 && r.status == 200 && r.len == 0 && r.body);
  net_resp_free(&r);

  d = run_page("file:///t.html", "<body><div id=a><span id=t>x</span></div><script>"
    "var t = document.getElementById('t');"
    "t.addEventListener('click', function () { var a = t.parentNode; document.body.appendChild(t); a.remove(); a = null;"
    "  var g; for (var i = 0; i < 400000; i++) g = {x: i, y: [i]}; });"
    "t.click(); document.title = 'done';</script>");
  CHECK("an ancestor dropped by a handler lives until the event is over", title_is(d, "done"));
  done(d);

  d = doc_from("<!DOCTYPE html><table id=t><tr id=r></tr></table>");
  wnode *row = by_id(d, "r");
  for (int i = 0; i < 200; i++) {
    wnode *td = dom_element(d, A_td, NS_HTML);
    if (i == 60) dom_set_attr(td, A_colspan, "40", 2);
    dom_append(td, dom_text(d, "x", 1));
    dom_append(row, td);
  }
  style_document(d, 800, 600);
  wlayout *l = layout_document(d, 800, 600);
  float box[4];
  CHECK("a row of 200 cells is laid out", layout_node_rect(l, by_id(d, "t"), box) && box[2] > 0);
  layout_free(l);
  done(d);
  {
    wbuf h = {0};
    wbuf_puts(&h, "<!DOCTYPE html><table id=t><tr>");
    for (int i = 0; i < 200; i++) wbuf_printf(&h, "<td id=c%d>x</td>", i);
    wbuf_puts(&h, "</tr>");
    for (int i = 1; i < 1500; i++) wbuf_printf(&h, "<tr><td id=r%d rowspan=%d>y</td><td>z</td></tr>", i, i % 7 == 0 ? 3 : 1);
    wbuf_puts(&h, "</table>");
    d = doc_from(h.p);
    wbuf_free(&h);
    style_document(d, 800, 600);
    l = layout_document(d, 800, 600);
    float c150[4], c199[4], r1400[4], r1499[4];
    CHECK("the 200th column and the 1500th row of a table are laid out",
          layout_node_rect(l, by_id(d, "c150"), c150) && layout_node_rect(l, by_id(d, "c199"), c199) && c150[2] > 0 && c199[0] > c150[0] &&
          layout_node_rect(l, by_id(d, "r1400"), r1400) && layout_node_rect(l, by_id(d, "r1499"), r1499) && r1400[3] > 0 && r1499[1] > r1400[1]);
    layout_free(l);
    done(d);
  }

  wbuf css = {0};
  wbuf_puts(&css, "<!DOCTYPE html><style>:root{--a0: xxxxxxxx;");
  for (int i = 1; i <= 40; i++) wbuf_printf(&css, "--a%d: var(--a%d) var(--a%d);", i, i - 1, i - 1);
  wbuf_puts(&css, "} p { margin-left: var(--a40); width: 100px }</style><p id=p>x</p>");
  d = doc_from(css.p);
  wbuf_free(&css);
  double t0 = web_now_ms();
  style_document(d, 800, 600);
  l = layout_document(d, 800, 600);
  CHECK("forty variables that each double the one before end at once", web_now_ms() - t0 < 2000 && layout_node_rect(l, by_id(d, "p"), box) && box[2] == 100);
  layout_free(l);
  done(d);

  d = run_page("file:///t.html", "<a id=x href=first href=second class=a class=b>l</a><script>"
    "var a = document.getElementById('x'); document.title = a.getAttribute('href') + ' ' + a.getAttribute('class');</script>");
  CHECK("of two attributes with one name the first stays", title_is(d, "first a"));
  done(d);

  {
    int before = web_atom_count();
    wbuf h = {0};
    wbuf_puts(&h, "<!DOCTYPE html><style>.zz-only-here { color: red }</style>");
    for (int i = 0; i < 500; i++) wbuf_printf(&h, "<p data-u%d=x class=zz%d>x</p>", i, i);
    d = doc_from(h.p);
    wbuf_free(&h);
    style_document(d, 800, 600);
    int during = web_atom_count();
    done(d);
    CHECK("the names a page made go when its last node goes", during >= before + 1000 && web_atom_count() == before);
    d = run_page("file:///t.html", "<p id=q class=zz1 data-u1=y>x</p><script>document.title = document.getElementById('q').getAttribute('data-u1') + document.querySelectorAll('.zz1').length;</script>");
    CHECK("and the next page gets them afresh", title_is(d, "y1"));
    done(d);
  }
  {
    wresp q;
    web_stop_hook = always_stop;
    double t0 = web_now_ms();
    int rc = net_fetch("file:///etc/passwd", &q);
    CHECK("a fetch after a stop request does not start", rc < 0 && q.error && !strcmp(q.error, "stopped"));
    net_resp_free(&q);
    d = run_page("file:///t.html", "<script>document.title = 'in'; for (;;) {}</script>");
    CHECK("a script stops at once when the load is stopped", web_now_ms() - t0 < 2000 && title_is(d, "in"));
    web_stop_hook = NULL;
    done(d);
  }
  {
    wbuf h = {0};
    wbuf_puts(&h, "<!DOCTYPE html><style>#g { display: grid; grid-template-columns: 30px repeat(20, 1fr) 30px; width: 660px }</style><div id=g>");
    for (int i = 0; i < 22; i++) wbuf_printf(&h, "<div id=k%d>x</div>", i);
    wbuf_puts(&h, "</div>");
    d = doc_from(h.p);
    wbuf_free(&h);
    style_document(d, 800, 600);
    wlayout *gl = layout_document(d, 800, 600);
    float k0[4], k1[4], k21[4];
    CHECK("a grid with repeat(20, 1fr) has all its columns",
          layout_node_rect(gl, by_id(d, "k0"), k0) && layout_node_rect(gl, by_id(d, "k1"), k1) && layout_node_rect(gl, by_id(d, "k21"), k21) &&
          k21[1] == k0[1] && k0[2] == 30 && k21[2] == 30 && k1[2] == 30 && k21[0] > k1[0]);
    layout_free(gl);
    done(d);
  }
  {
    static const char *const dots[][3] = {
      { "file:///tmp/dl/site/page.html", "../../.env", "file:///tmp/.env" },
      { "file:///tmp/dl/site/page.html", "../.env", "file:///tmp/dl/.env" },
      { "file:///tmp/dl/site/page.html", "../../../../x", "file:///x" },
      { "http://a.test/b/c/d;p?q", "../../../g", "http://a.test/g" },
      { "http://a.test/b/c/d;p?q", "../../g", "http://a.test/g" },
      { "http://a.test/b/c/d;p?q", "../..", "http://a.test/" },
      { "http://a.test/b/c/d;p?q", "./../g", "http://a.test/b/g" },
      { "http://a.test/b/c/d;p?q", "g/../h", "http://a.test/b/c/h" },
      { "http://a.test/b/c/d;p?q", "/a/b/../../c/./d", "http://a.test/c/d" },
      { "http://a.test/b/c/d;p?q", "..", "http://a.test/b/" },
    };
    int good = 1;
    for (unsigned i = 0; i < sizeof dots / sizeof dots[0]; i++) {
      char *u = url_resolve(dots[i][0], dots[i][1]);
      if (strcmp(u, dots[i][2])) { good = 0; printf("    %s + %s gave %s, not %s\n", dots[i][0], dots[i][1], u, dots[i][2]); }
      free(u);
    }
    CHECK("several .. steps in a relative address each go up one folder", good);
  }
  {
    static const char page[] = "<!DOCTYPE html><p id=p>x</p><noscript id=n><b id=b>shown</b></noscript><script>document.getElementById('p').textContent = 'ran';</script>";
    wdoc *on = html_parse_with(page, (int)sizeof page - 1, "file:///t.html", "utf-8", 0);
    wdoc *off = html_parse_with(page, (int)sizeof page - 1, "file:///t.html", "utf-8", HTML_NOSCRIPT);
    script_init(on, NULL, NULL, 800, 600); script_run_pending(on);
    script_init(off, NULL, NULL, 800, 600); script_run_pending(off);
    style_document(on, 800, 600); style_document(off, 800, 600);
    wbuf a1 = {0}, a2 = {0};
    dom_text_content(by_id(on, "p"), &a1); dom_text_content(by_id(off, "p"), &a2);
    wnode *non = by_id(on, "n"), *noff = by_id(off, "n");
    CHECK("scripting off: no script runs, <noscript> is markup and shown; on: hidden raw text",
          a1.len == 3 && !memcmp(a1.p, "ran", 3) && a2.len == 1 && !by_id(on, "b") && by_id(off, "b") &&
          non && non->style && non->style->display == D_NONE && noff && noff->style && noff->style->display != D_NONE);
    wbuf_free(&a1); wbuf_free(&a2);
    done(on); done(off);
  }
  d = run_page("file:///t.html", "<div id=p><b id=e>x</b></div><script>var e = document.getElementById('e');"
    "try { e.outerHTML = { toString: function () { e.remove(); return '<i>y</i>'; } }; } catch (x) {}"
    "document.title = 'alive ' + document.getElementById('p').childNodes.length;</script>");
  CHECK("outerHTML: a toString that detaches the element is safe", title_is(d, "alive 0"));
  done(d);
  {
    wbuf h = {0};
    for (int i = 0; i < 20000; i++) wbuf_puts(&h, "<div>");
    d = doc_from(h.p);
    wbuf_free(&h);
    wbuf o = {0};
    dom_dump(d->root, &o);
    CHECK("the DOM dump of 20,000 nested elements finishes", o.len > 20000 * 7);
    wbuf_free(&o);
    done(d);
  }
  /* second review round */
  d = run_page("file:///t.html", "<body><div id=g><div><span id=s>s</span></div></div><script>"
    "var s = document.getElementById('s'), g = document.getElementById('g');"
    "s.replaceWith({ toString: function () { g.textContent = ''; return 'z'; } });"
    "var x; for (var i = 0; i < 200000; i++) x = {a: [i]}; document.title = 'ok ' + g.childNodes.length;</script>");
  CHECK("replaceWith: an argument's toString may empty the tree", title_is(d, "ok 0"));
  done(d);
  d = run_page("file:///t.html", "<body><p>x</p><script>var b = document.body;"
    "b.append('a', { toString: function () { b.textContent = ''; return 'b'; } });"
    "var n1 = b.childNodes.length; b.textContent = ''; b.append(document.createElement('p'));"
    "b.prepend({ toString: function () { b.textContent = ''; return 'c'; } });"
    "var x; for (var i = 0; i < 200000; i++) x = {a: [i]}; document.title = n1 + ' ' + b.childNodes.length;</script>");
  CHECK("append and prepend: an argument's toString may empty the parent", title_is(d, "2 1"));
  done(d);
  d = run_page("file:///t.html", "<body><p id=a>a</p><p id=b>b</p><script>var b = document.body, a = document.getElementById('a'), r = [];"
    "try { b.append('x', { toString: function () { throw new Error('no'); } }); } catch (e) { r.push(b.childNodes.length); }"
    "try { a.after('y', { toString: function () { document.getElementById('b').remove(); return 'z'; } }); } catch (e) { r.push(String(e).indexOf('NotFoundError') >= 0, b.childNodes.length); }"
    "try { a.append('q', b); } catch (e) { r.push(a.childNodes.length); }"
    "document.title = r.join(' ');</script>");
  CHECK("an insert that throws leaves the tree as it was", title_is(d, "3 true 2 1"));
  done(d);
  d = run_page("file:///t.html", "<body><input id=a><div><input id=b></div><script>"
    "document.getElementById('a').onblur = function () { document.body.innerHTML = ''; };</script>");
  {
    wnode *a = by_id(d, "a"), *b = by_id(d, "b");
    int hold = script_hold(d, b);
    script_dispatch(d, a, "blur", 0, 0, 0, 0, 0, 0);
    CHECK("a held node outlives innerHTML set by a handler", b && !(b->state & ST_CONNECTED) && b->tag == A_input);
    script_release(d, hold);
  }
  done(d);
  d = run_page("file:///t.html", "<body><script>"
    "function names(p) { var s = ''; for (var x = p.firstChild; x; x = x.nextSibling) s += x.id; return s; }"
    "function el(i) { var e = document.createElement('b'); e.id = i; return e; }"
    "var d = document.createElement('div'), a = el('a'), b = el('b'), c = el('c'), r = [];"
    "d.append(a, c); d.prepend(a, b); r.push(names(d));"
    "d.textContent = ''; d.append(a, c); a.before(a, b); r.push(names(d));"
    "d.textContent = ''; d.append(a, b, c); b.after(c, b); r.push(names(d));"
    "d.textContent = ''; d.append(a, c); c.replaceWith(b, c); r.push(names(d));"
    "document.title = r.join(' ');</script>");
  CHECK("prepend, before, after, replaceWith with the reference among the arguments", title_is(d, "abc abc acb abc"));
  done(d);
  {
    wbuf h = {0};
    wbuf_puts(&h, "<!DOCTYPE html><p id=p");
    for (int i = 0; i < 3000; i++) wbuf_printf(&h, " a%d=%d", i, i);
    wbuf_puts(&h, ">x</p>");
    d = doc_from(h.p);
    wbuf_free(&h);
    wnode *p = by_id(d, "p");
    CHECK("a tag keeps its first 1024 attributes", p && p->nattrs == WEB_MAX_ATTRS);
    done(d);
  }

  static const unsigned char sof[] = { 0xff, 0xd8, 0xff, 0xc0, 0x00, 0x08, 0x08, 0x00, 0x01, 0x00, 0x01, 0x03 };
  static const unsigned char dqt[] = { 0xff, 0xd8, 0xff, 0xdb, 0x00, 0x04, 0x10, 0x01 };
  unsigned *px = NULL; int w, h;
  CHECK("a JPEG frame header cut short is refused", image_decode_jpeg(sof, sizeof sof, &px, &w, &h) < 0);
  CHECK("a JPEG table cut short is refused", image_decode_jpeg(dqt, sizeof dqt, &px, &w, &h) < 0);

  char dir[64], name[128];
  snprintf(dir, sizeof dir, "/tmp/webtest-%d", (int)getpid());
  snprintf(name, sizeof name, "%s/a<b>&\"c", dir);
  mkdir(dir, 0700);
  int fd = open(name, O_CREAT | O_WRONLY, 0600);
  if (fd >= 0) close(fd);
  char url[96];
  snprintf(url, sizeof url, "file://%s/", dir);
  int ok = net_fetch(url, &r) == 0 && r.body;
  CHECK("a folder listing escapes the names it shows", ok && strstr(r.body, "a&lt;b&gt;&amp;&quot;c") && strstr(r.body, "/a%3Cb%3E%26%22c\"") && !strstr(r.body, "a<b>"));
  net_resp_free(&r);
  unlink(name); rmdir(dir);
  parse_limits();
}

int main(void) {
  parsing();
  selectors();
  cascade();
  layouts();
  images();
  scripts();
  review();
  printf("webtest: %d checks, %d failed\n", checks, fails);
  return fails != 0;
}
