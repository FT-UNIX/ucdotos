// SPDX-License-Identifier: GPL-2.0-or-later
/* HTML: bytes to a DOM tree, following the WHATWG HTML standard's parsing
 * chapter (section 13.2): a tokenizer and a tree builder with insertion
 * modes, the stack of open elements, the list of active formatting elements
 * (with the adoption agency algorithm) and foster parenting for tables.
 *
 * Simplifications, on purpose: template contents are ordinary children (and
 * hidden by the style sheet); the scripting flag is the document's (wdoc.noscript
 * set before the parse turns it off: <noscript> is then parsed as markup); a document's encoding is decided once, before parsing (no restart);
 * scripts run after the parse, not during it; a processing instruction is
 * kept as a marked comment node (see insert_comment). */
#include <stdlib.h>
#include <string.h>
#include "web.h"

/* ---------------------------------------------------------------- encodings */
static const unsigned short cp1252[32] = {
  0x20AC, 0x81, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0x8D, 0x017D, 0x8F,
  0x90, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0x9D, 0x017E, 0x0178 };

static int enc_kind(const char *cs) {
  if (!cs) return 0;
  while (*cs == ' ' || *cs == '"' || *cs == '\'') cs++;
  char t[24]; int n = 0;
  while (*cs && *cs != '"' && *cs != '\'' && *cs != ';' && *cs != ' ' && n < 23) t[n++] = *cs++;
  t[n] = 0;
  if (wstrieq(t, "utf-8") || wstrieq(t, "utf8") || wstrieq(t, "unicode-1-1-utf-8")) return 1;
  if (wstrieq(t, "windows-1252") || wstrieq(t, "iso-8859-1") || wstrieq(t, "latin1") || wstrieq(t, "us-ascii") ||
      wstrieq(t, "ascii") || wstrieq(t, "iso8859-1") || wstrieq(t, "cp1252") || wstrieq(t, "l1") || wstrieq(t, "iso-8859-15")) return 2;
  if (wstrieq(t, "utf-16le") || wstrieq(t, "utf-16")) return 3;
  if (wstrieq(t, "utf-16be")) return 4;
  return 0;
}
/* Look for <meta charset> in the first 1024 bytes (a light version of the
 * standard's prescan). */
static int prescan(const char *b, int len) {
  if (len > 1024) len = 1024;
  for (int i = 0; i + 5 < len; i++) {
    if (b[i] != '<' || !wstrnieq(b + i + 1, "meta", 4)) continue;
    int end = i;
    while (end < len && b[end] != '>') end++;
    for (int k = i; k + 8 < end; k++)
      if (wstrnieq(b + k, "charset", 7)) {
        int p = k + 7;
        while (p < end && (b[p] == ' ' || b[p] == '=')) p++;
        char t[32]; int n = 0;
        while (p < end && n < 31 && b[p] != '>' && b[p] != '/') t[n++] = b[p++];
        t[n] = 0;
        int e = enc_kind(t);
        if (e) return e == 3 || e == 4 ? 1 : e;
      }
  }
  return 0;
}
/* nul: what U+0000 becomes. The parser asks for 0 and deals with it by
 * state, as the standard says; everyone else gets U+FFFD. */
static char *decode(const char *bytes, int len, const char *charset, int *outlen, unsigned nul) {
  const unsigned char *u = (const unsigned char *)bytes;
  int kind = 0, skip = 0;
  if (len >= 3 && u[0] == 0xEF && u[1] == 0xBB && u[2] == 0xBF) { kind = 1; skip = 3; }
  else if (len >= 2 && u[0] == 0xFF && u[1] == 0xFE) { kind = 3; skip = 2; }
  else if (len >= 2 && u[0] == 0xFE && u[1] == 0xFF) { kind = 4; skip = 2; }
  if (!kind) kind = enc_kind(charset);
  if (!kind) kind = prescan(bytes, len);
  if (!kind) { /* no label: UTF-8 if it decodes cleanly, else windows-1252 */
    kind = 1;
    const char *p = bytes, *e = bytes + len;
    int bad = 0, n = 0;
    while (p < e && n < 65536) { const char *q = p; if (wutf8_next(&p, e) == 0xFFFD && !(p - q == 3 && (unsigned char)q[0] == 0xEF)) bad++; n++; }
    if (bad) kind = 2;
  }
  wbuf o = {0};
  if (kind == 1) {
    /* copy, replacing invalid sequences, CR LF and lone CR with LF, NUL with U+FFFD */
    const char *p = bytes + skip, *e = bytes + len;
    while (p < e) {
      const char *s = p;
      while (p < e && (unsigned char)*p >= 0x20 && (unsigned char)*p < 0x80) p++;
      wbuf_put(&o, s, (int)(p - s));
      if (p >= e) break;
      unsigned char c = (unsigned char)*p;
      if (c == '\r') { wbuf_putc(&o, '\n'); p++; if (p < e && *p == '\n') p++; continue; }
      if (c == 0) { if (nul) wbuf_utf8(&o, nul); else wbuf_putc(&o, 0); p++; continue; }
      if (c < 0x80) { wbuf_putc(&o, c); p++; continue; }
      const char *q = p;
      unsigned cp = wutf8_next(&p, e);
      if (cp == 0xFFFD && !(p - q == 3)) wbuf_utf8(&o, 0xFFFD); else wbuf_put(&o, q, (int)(p - q));
    }
  } else if (kind == 2) {
    for (int i = skip; i < len; i++) {
      unsigned c = u[i];
      if (c == '\r') { wbuf_putc(&o, '\n'); if (i + 1 < len && u[i + 1] == '\n') i++; continue; }
      if (c >= 0x80 && c < 0xA0) c = cp1252[c - 0x80];
      if (c == 0) c = nul;
      if (c) wbuf_utf8(&o, c); else wbuf_putc(&o, 0);
    }
  } else {
    int be = kind == 4;
    for (int i = skip; i + 1 < len; i += 2) {
      unsigned c = be ? (unsigned)(u[i] << 8 | u[i + 1]) : (unsigned)(u[i + 1] << 8 | u[i]);
      if (c >= 0xD800 && c < 0xDC00 && i + 3 < len) {
        unsigned d = be ? (unsigned)(u[i + 2] << 8 | u[i + 3]) : (unsigned)(u[i + 3] << 8 | u[i + 2]);
        if (d >= 0xDC00 && d < 0xE000) { c = 0x10000 + ((c - 0xD800) << 10) + (d - 0xDC00); i += 2; }
        else c = 0xFFFD;
      } else if (c >= 0xD800 && c < 0xE000) c = 0xFFFD;
      if (c == '\r') { wbuf_putc(&o, '\n'); continue; }
      if (c == 0) c = nul;
      if (c) wbuf_utf8(&o, c); else wbuf_putc(&o, 0);
    }
  }
  *outlen = o.len;
  return wbuf_take(&o);
}
char *html_decode(const char *bytes, int len, const char *charset, int *outlen) { return decode(bytes, len, charset, outlen, 0xFFFD); }

/* ---------------------------------------------------------------- tokenizer */
/* The tokenizer of section 13.2.5, written as scanners instead of one state
 * per character: text comes in runs, a tag or a comment is read in one go.
 * U+0000 becomes U+FFFD wherever the standard says so; in the data state and
 * in CDATA sections it is passed on as written (has_nul) and the tree builder
 * drops or replaces it. */
enum { TK_START = 1, TK_END, TK_TEXT, TK_COMMENT, TK_PI, TK_DOCTYPE, TK_EOF };
enum { TS_DATA = 0, TS_RCDATA, TS_RAWTEXT, TS_SCRIPT, TS_PLAINTEXT };

typedef struct {
  int type, tag, self_closing, force_quirks;
  int has_nul;                       /* text: it holds U+0000 bytes */
  char *name; int namelen;           /* the tag name, lowercased; the doctype name; the target of a processing instruction */
  wattr *attrs; int nattrs, cattrs;
  wbuf text;                         /* text, comment data, processing instruction data */
  int has_public, has_system;
  char *public_id, *system_id;
} token;

typedef struct {
  const char *s, *e, *p;
  int state;
  const char *last_name; int last_len; /* the last start tag, for the end of raw text; NULL: no end tag ends it (fragments) */
  int foreign;                       /* the adjusted current node is SVG or MathML (CDATA is real) */
  int xml;                           /* XML coercion: tokens are made fit for an XML infoset (see xml_coerce) */
  token t;
} tokenizer;

static int is_alpha(int c) { return (c | 32) >= 'a' && (c | 32) <= 'z'; }
static int is_alnum(int c) { return is_alpha(c) || (c >= '0' && c <= '9'); }
static int is_space(int c) { return c == ' ' || c == '\t' || c == '\n' || c == '\f' || c == '\r'; }

static void tok_reset(token *t) {
  for (int i = 0; i < t->nattrs; i++) free(t->attrs[i].value);
  t->nattrs = 0;
  t->text.len = 0;
  if (t->text.p) t->text.p[0] = 0;
  free(t->name); t->name = NULL; t->namelen = 0;
  free(t->public_id); free(t->system_id); t->public_id = t->system_id = NULL;
  t->has_public = t->has_system = 0;
  t->self_closing = t->force_quirks = t->has_nul = 0;
  t->tag = 0;
}

/* Appends s..f with every U+0000 replaced by U+FFFD. */
static void put_fix(wbuf *o, const char *s, const char *f) {
  while (s < f) {
    const char *z = memchr(s, 0, (size_t)(f - s));
    if (!z) { wbuf_put(o, s, (int)(f - s)); return; }
    wbuf_put(o, s, (int)(z - s));
    wbuf_utf8(o, 0xFFFD);
    s = z + 1;
  }
}
/* A name as the tokenizer keeps it: ASCII lowercased, U+0000 as U+FFFD. */
static char *lower_name(const char *s, int n, int *outlen) {
  char *r = malloc((size_t)n + 1);
  if (!r) abort();
  int k = 0, nul = 0;
  for (; k < n && s[k]; k++) { int c = (unsigned char)s[k]; r[k] = (char)(c >= 'A' && c <= 'Z' ? c + 32 : c); }
  if (k == n) { r[n] = 0; *outlen = n; return r; }
  /* the rare case: U+0000 in the name */
  for (int i = 0; i < n; i++) if (!s[i]) nul++;
  r = realloc(r, (size_t)n + 2 * (size_t)nul + 1);
  if (!r) abort();
  k = 0;
  for (int i = 0; i < n; i++) {
    int c = (unsigned char)s[i];
    if (!c) { r[k++] = (char)0xEF; r[k++] = (char)0xBF; r[k++] = (char)0xBD; }
    else r[k++] = (char)(c >= 'A' && c <= 'Z' ? c + 32 : c);
  }
  r[k] = 0;
  *outlen = k;
  return r;
}

/* Character references. p points after '&'. Appends the result and returns
 * the new position; when nothing matches, appends '&' and returns p. */
static const unsigned short c1fix[32] = {
  0x20AC, 0, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0, 0x017D, 0,
  0, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0, 0x017E, 0x0178 };
static const char *charref(const char *p, const char *e, wbuf *o, int in_attr) {
  if (p < e && *p == '#') {
    const char *q = p + 1;
    int hex = q < e && (*q | 32) == 'x';
    if (hex) q++;
    unsigned long v = 0; int digits = 0;
    while (q < e) {
      int c = (unsigned char)*q, d;
      if (c >= '0' && c <= '9') d = c - '0';
      else if (hex && (c | 32) >= 'a' && (c | 32) <= 'f') d = (c | 32) - 'a' + 10;
      else break;
      if (v < 0x110000) v = v * (hex ? 16 : 10) + (unsigned long)d;
      digits++; q++;
    }
    if (!digits) { wbuf_putc(o, '&'); return p; }
    if (q < e && *q == ';') q++;
    if (v == 0 || v > 0x10FFFF || (v >= 0xD800 && v <= 0xDFFF)) v = 0xFFFD;
    else if (v >= 0x80 && v <= 0x9F && c1fix[v - 0x80]) v = c1fix[v - 0x80];
    wbuf_utf8(o, (unsigned)v);
    return q;
  }
  if (p >= e || !is_alnum((unsigned char)*p)) { wbuf_putc(o, '&'); return p; }
  unsigned cp[2]; int used = 0;
  int n = 0;
  while (p + n < e && n < 40 && is_alnum((unsigned char)p[n])) n++;
  if (p + n < e && p[n] == ';') n++;
  if (!html_entity(p, n, cp, &used)) { wbuf_putc(o, '&'); return p; }
  /* historical rule: in an attribute, a reference without ';' followed by
   * '=' or an alphanumeric is left alone */
  if (in_attr && p[used - 1] != ';' && p + used < e && (p[used] == '=' || is_alnum((unsigned char)p[used]))) {
    wbuf_putc(o, '&'); return p;
  }
  wbuf_utf8(o, cp[0]);
  if (cp[1]) wbuf_utf8(o, cp[1]);
  return p + used;
}

/* Returns the index of the new attribute, or -1 when it is not kept. */
static int add_attr(token *t, const char *n, int nl, int has_nul) {
  /* A tag keeps WEB_MAX_ATTRS attributes; the rest are ignored. The search for a
   * duplicate below is a walk, and 80,000 attributes in one tag took 18 s of it. */
  if (t->nattrs >= WEB_MAX_ATTRS) return -1;
  int a;
  if (has_nul) { int fl; char *f = lower_name(n, nl, &fl); a = atom(f, fl); free(f); }
  else a = atom_lower(n, nl);
  for (int i = 0; i < t->nattrs; i++) if (t->attrs[i].name == a) return -1;   /* a duplicate: the first one stays, this one is ignored */
  if (t->nattrs == t->cattrs) { t->cattrs = t->cattrs ? t->cattrs * 2 : 8; t->attrs = realloc(t->attrs, sizeof *t->attrs * (size_t)t->cattrs); if (!t->attrs) abort(); }
  t->attrs[t->nattrs].name = a;
  t->attrs[t->nattrs].value = NULL;
  return t->nattrs++;
}

/* A tag, from its name (just after '<' or "</"). Implements the tag name,
 * attribute name and attribute value states. A tag cut off by the end of
 * input is dropped: the token is then the end of file. */
static void read_tag(tokenizer *z, int end) {
  token *t = &z->t;
  const char *p = z->p, *e = z->e;
  const char *n0 = p;
  while (p < e && !is_space((unsigned char)*p) && *p != '/' && *p != '>') p++;
  t->type = end ? TK_END : TK_START;
  t->name = lower_name(n0, (int)(p - n0), &t->namelen);
  t->tag = atom(t->name, t->namelen);
  for (;;) {
    /* between attributes: a '/' counts only when '>' follows it */
    while (p < e && (is_space((unsigned char)*p) || *p == '/')) {
      if (*p == '/' && p + 1 < e && p[1] == '>') { t->self_closing = 1; p++; break; }
      p++;
    }
    if (p >= e) { t->type = TK_EOF; z->p = e; return; }
    if (*p == '>') { p++; break; }
    /* attribute name (a leading '=' belongs to the name) */
    const char *a0 = p;
    int nul = 0;
    if (*p == '=') p++;
    while (p < e && !is_space((unsigned char)*p) && *p != '/' && *p != '>' && *p != '=') { if (!*p) nul = 1; p++; }
    int idx = add_attr(t, a0, (int)(p - a0), nul);
    while (p < e && is_space((unsigned char)*p)) p++;
    wbuf v = {0};
    if (p < e && *p == '=') {
      p++;
      while (p < e && is_space((unsigned char)*p)) p++;
      if (p < e && (*p == '"' || *p == '\'')) {
        char q = *p++;
        while (p < e && *p != q) {
          if (*p == '&') p = charref(p + 1, e, &v, 1);
          else { const char *s = p; while (p < e && *p != q && *p != '&') p++; put_fix(&v, s, p); }
        }
        if (p < e) p++;
      } else {
        while (p < e && !is_space((unsigned char)*p) && *p != '>') {
          if (*p == '&') p = charref(p + 1, e, &v, 1);
          else { const char *s = p; while (p < e && !is_space((unsigned char)*p) && *p != '>' && *p != '&') p++; put_fix(&v, s, p); }
        }
      }
    }
    if (idx >= 0) t->attrs[idx].value = wbuf_take(&v); else wbuf_free(&v);
  }
  if (end) { for (int i = 0; i < t->nattrs; i++) free(t->attrs[i].value); t->nattrs = 0; t->self_closing = 0; }
  z->p = p;
}

/* A comment, from just after "<!--": the comment states. */
static void read_comment(tokenizer *z, const char *p) {
  token *t = &z->t;
  const char *e = z->e;
  wbuf *o = &t->text;
  t->type = TK_COMMENT;
  enum { TEXT, DASH, END, BANG } st = TEXT;
  /* the start: "<!-->" and "<!--->" are empty comments */
  if (p < e && *p == '>') { z->p = p + 1; return; }
  if (p < e && *p == '-') {
    p++;
    if (p < e && *p == '>') { z->p = p + 1; return; }
    if (p < e && *p == '-') { p++; st = END; }
    else if (p < e) wbuf_putc(o, '-');
  }
  while (p < e) {
    switch (st) {
    case TEXT: {
      const char *s = p;
      while (p < e && *p != '-') p++;
      put_fix(o, s, p);
      if (p < e) { p++; st = DASH; }
      break;
    }
    case DASH:   /* one '-' seen */
      if (*p == '-') { p++; st = END; } else { wbuf_putc(o, '-'); st = TEXT; }
      break;
    case END:    /* "--" seen */
      if (*p == '>') { z->p = p + 1; return; }
      if (*p == '!') { p++; st = BANG; }
      else if (*p == '-') { wbuf_putc(o, '-'); p++; }
      else { wbuf_puts(o, "--"); st = TEXT; }
      break;
    case BANG:   /* "--!" seen */
      if (*p == '>') { z->p = p + 1; return; }
      if (*p == '-') { wbuf_puts(o, "--!"); p++; st = DASH; }
      else { wbuf_puts(o, "--!"); st = TEXT; }
      break;
    }
  }
  /* end of input inside a comment: dashes that may have started "-->" are not data */
  z->p = e;
}
/* A bogus comment: everything from s to the next '>'. */
static void read_bogus(tokenizer *z, const char *s) {
  token *t = &z->t;
  const char *q = s, *e = z->e;
  while (q < e && *q != '>') q++;
  t->type = TK_COMMENT;
  put_fix(&t->text, s, q);
  z->p = q < e ? q + 1 : e;
}

/* A doctype, from just after "<!DOCTYPE": the DOCTYPE states. */
static void read_doctype(tokenizer *z, const char *p) {
  token *t = &z->t;
  const char *e = z->e;
  t->type = TK_DOCTYPE;
  z->p = e;                          /* every early return below is the end of input */
  while (p < e && is_space((unsigned char)*p)) p++;
  if (p >= e || *p == '>') { t->force_quirks = 1; if (p < e) z->p = p + 1; return; }
  const char *s = p;
  while (p < e && !is_space((unsigned char)*p) && *p != '>') p++;
  t->name = lower_name(s, (int)(p - s), &t->namelen);
  while (p < e && is_space((unsigned char)*p)) p++;
  if (p >= e) { t->force_quirks = 1; return; }
  if (*p == '>') { z->p = p + 1; return; }
  int kw = e - p >= 6 && wstrnieq(p, "public", 6) ? 1 : e - p >= 6 && wstrnieq(p, "system", 6) ? 2 : 0;
  if (!kw) { t->force_quirks = 1; goto bogus; }
  p += 6;
  for (int which = kw; which <= 2; which++) {
    /* after the keyword, or between the two identifiers */
    while (p < e && is_space((unsigned char)*p)) p++;
    if (p >= e) { t->force_quirks = 1; return; }
    if (*p == '>') { if (which == kw) t->force_quirks = 1; z->p = p + 1; return; }
    if (*p != '"' && *p != '\'') { t->force_quirks = 1; goto bogus; }
    char q = *p++;
    s = p;
    while (p < e && *p != q && *p != '>') p++;
    wbuf b = {0};
    put_fix(&b, s, p);
    if (which == 1) { t->public_id = wbuf_take(&b); t->has_public = 1; }
    else { t->system_id = wbuf_take(&b); t->has_system = 1; }
    if (p >= e) { t->force_quirks = 1; return; }
    if (*p == '>') { t->force_quirks = 1; z->p = p + 1; return; }
    p++;
  }
  while (p < e && is_space((unsigned char)*p)) p++;
  if (p >= e) { t->force_quirks = 1; return; }
  if (*p == '>') { z->p = p + 1; return; }
bogus:
  while (p < e && *p != '>') p++;
  z->p = p < e ? p + 1 : e;
}

/* A processing instruction, from just after "<?". The target is letters,
 * digits, '-' and '_' and starts with a letter or '_'; "xml" and
 * "xml-stylesheet" are not allowed. Anything else is a bogus comment that
 * starts with the '?'. One cut off by the end of input is dropped. */
static void read_pi(tokenizer *z, const char *p) {
  token *t = &z->t;
  const char *e = z->e, *s = p;
  if (p >= e) { t->type = TK_EOF; z->p = e; return; }
  if (is_alpha((unsigned char)*p) || *p == '_') {
    while (p < e && (is_alnum((unsigned char)*p) || *p == '-' || *p == '_')) p++;
    if (p >= e) { t->type = TK_EOF; z->p = e; return; }
    int n = (int)(p - s);
    if ((is_space((unsigned char)*p) || *p == '?' || *p == '>') &&
        !(n == 3 && wstrnieq(s, "xml", 3)) && !(n == 14 && wstrnieq(s, "xml-stylesheet", 14))) {
      t->name = wstrndup(s, n); t->namelen = n;
      while (p < e && is_space((unsigned char)*p)) p++;
      const char *d = p;
      for (;; p++) {
        while (p < e && *p != '>' && *p != '?') p++;
        if (p >= e) { t->type = TK_EOF; z->p = e; return; }
        if (*p == '>' || (p + 1 < e && p[1] == '>')) break;   /* a '?' right before the '>' is not data */
      }
      t->type = TK_PI;
      put_fix(&t->text, d, p);
      z->p = p + (*p == '>' ? 1 : 2);
      return;
    }
  }
  read_bogus(z, s - 1);
}

/* p is at '<': is this the end tag that ends RCDATA, RAWTEXT or script data? */
static int raw_end(const tokenizer *z, const char *p) {
  int nl = z->last_len;
  if (!z->last_name || z->e - p <= 2 + nl || p[1] != '/' || !wstrnieq(p + 2, z->last_name, nl)) return 0;
  int c = (unsigned char)p[2 + nl];
  return is_space(c) || c == '/' || c == '>';
}
/* p is at the first letter after '<' or "</" inside escaped script data: is
 * it "script" followed by a space, '/' or '>'? *next is where to go on. */
static int script_word(const char *p, const char *e, const char **next) {
  const char *q = p;
  while (q < e && is_alpha((unsigned char)*q)) q++;
  if (q < e && (is_space((unsigned char)*q) || *q == '/' || *q == '>')) {
    *next = q + 1;
    return q - p == 6 && wstrnieq(p, "script", 6);
  }
  *next = q;
  return 0;
}
/* RCDATA, RAWTEXT and script data: text up to the matching end tag. */
static void read_raw(tokenizer *z) {
  token *t = &z->t;
  const char *p = z->p, *e = z->e, *s = p;
  int rc = z->state == TS_RCDATA, script = z->state == TS_SCRIPT;
  int esc = 0;   /* script data: 1 escaped ("<!--" seen), 2 double escaped ("<script" inside that) */
  for (;;) {
    while (p < e && *p != '<' && !(rc && *p == '&') && !(esc && *p == '-')) p++;
    if (p >= e) break;
    if (*p == '-') {   /* only when escaped: "-->" leaves the escape */
      while (p < e && *p == '-') p++;
      if (p < e && *p == '>' && p[-2] == '-') { esc = 0; p++; }
      continue;
    }
    if (*p == '&') {
      put_fix(&t->text, s, p);
      p = charref(p + 1, e, &t->text, 0);
      s = p;
      continue;
    }
    if (esc != 2 && raw_end(z, p)) break;
    if (!script) { p++; continue; }
    if (!esc) {
      if (e - p >= 4 && p[1] == '!' && p[2] == '-' && p[3] == '-') {
        p += 4;
        while (p < e && *p == '-') p++;
        if (p < e && *p == '>') p++; else esc = 1;
      } else p++;
    } else if (esc == 1) {
      if (p + 1 < e && is_alpha((unsigned char)p[1])) { if (script_word(p + 1, e, &p)) esc = 2; }
      else p++;
    } else {
      if (p + 1 < e && p[1] == '/') { if (script_word(p + 2, e, &p)) esc = 1; }
      else p++;
    }
  }
  put_fix(&t->text, s, p);
  if (t->text.len) { t->type = TK_TEXT; z->p = p; return; }
  if (p >= e) { t->type = TK_EOF; z->p = e; return; }
  z->state = TS_DATA;
  z->p = p + 2;
  read_tag(z, 1);
}

/* The next token. Text comes in runs. */
/* XML coercion (the standard's "coercing an HTML DOM into an infoset", the html5lib
 * tests' xmlViolation): a character XML does not allow becomes U+FFFD, U+000C becomes a
 * space, and in a comment "--" becomes "- -" and a final "-" gets a space after it.
 * U+0000 is left alone: the tree builder deals with it by state. Returns a new string
 * (len in *out_len), or NULL when nothing changes. */
static char *xml_coerce(const char *s, int n, int comment, int *out_len) {
  int change = 0;
  for (int i = 0; i < n && !change; i++) {
    unsigned char c = (unsigned char)s[i];
    if ((c < 0x20 && c != 0 && c != '\t' && c != '\n' && c != '\r') || (comment && c == '-' && (i + 1 == n || s[i + 1] == '-'))) change = 1;
    else if (c == 0xEF && i + 2 < n && (unsigned char)s[i + 1] == 0xBF && ((unsigned char)s[i + 2] == 0xBE || (unsigned char)s[i + 2] == 0xBF)) change = 1;
  }
  if (!change) return NULL;
  wbuf o = {0};
  for (int i = 0; i < n; i++) {
    unsigned char c = (unsigned char)s[i];
    if (c == '\f') wbuf_putc(&o, ' ');
    else if (c < 0x20 && c != 0 && c != '\t' && c != '\n' && c != '\r') wbuf_utf8(&o, 0xFFFD);
    else if (c == 0xEF && i + 2 < n && (unsigned char)s[i + 1] == 0xBF && ((unsigned char)s[i + 2] == 0xBE || (unsigned char)s[i + 2] == 0xBF)) { wbuf_utf8(&o, 0xFFFD); i += 2; }
    else if (comment && c == '-' && (i + 1 == n || s[i + 1] == '-')) wbuf_puts(&o, "- ");
    else wbuf_putc(&o, (char)c);
  }
  *out_len = o.len;
  return wbuf_take(&o);
}
static void next_token_raw(tokenizer *z);
static void next_token(tokenizer *z) {
  next_token_raw(z);
  if (!z->xml) return;
  token *t = &z->t;
  int n;
  if (t->type == TK_TEXT || t->type == TK_COMMENT) {
    char *r = xml_coerce(t->text.p ? t->text.p : "", t->text.len, t->type == TK_COMMENT, &n);
    if (r) { t->text.len = 0; wbuf_put(&t->text, r, n); free(r); }
  } else if (t->type == TK_START) {
    for (int i = 0; i < t->nattrs; i++) if (t->attrs[i].value) {
      char *r = xml_coerce(t->attrs[i].value, (int)strlen(t->attrs[i].value), 0, &n);
      if (r) { free(t->attrs[i].value); t->attrs[i].value = r; }
    }
  }
}
static void next_token_raw(tokenizer *z) {
  token *t = &z->t;
  tok_reset(t);
  const char *p = z->p, *e = z->e;
  if (p >= e) { t->type = TK_EOF; return; }
  if (z->state == TS_PLAINTEXT) { t->type = TK_TEXT; put_fix(&t->text, p, e); z->p = e; return; }
  if (z->state != TS_DATA) { read_raw(z); return; }
  /* the bytes that end a run of plain text: U+0000, '&' and '<' */
  static const unsigned char stop[256] = { [0] = 1, ['&'] = 1, ['<'] = 1 };
  const char *s = p;
  for (;;) {
    while (p < e && !stop[(unsigned char)*p]) p++;
    if (p >= e) break;
    if (*p == '&') {
      wbuf_put(&t->text, s, (int)(p - s));
      p = charref(p + 1, e, &t->text, 0);
      s = p;
      continue;
    }
    if (!*p) { t->has_nul = 1; p++; continue; }
    /* '<': markup only before a letter, '/', '!' or '?' */
    int c = p + 1 < e ? (unsigned char)p[1] : 0;
    if (c == '/') {
      if (p + 2 >= e) { p = e; break; }                       /* "</" at the end is text */
      if (p[2] == '>') { wbuf_put(&t->text, s, (int)(p - s)); p += 3; s = p; continue; }   /* "</>" is dropped */
      break;
    }
    if (c == '!' && z->foreign && e - p >= 9 && !memcmp(p + 2, "[CDATA[", 7)) {   /* a CDATA section: text up to "]]>" */
      wbuf_put(&t->text, s, (int)(p - s));
      s = p + 9;
      for (p = s; p < e && !(*p == ']' && e - p >= 3 && p[1] == ']' && p[2] == '>'); p++) if (!*p) t->has_nul = 1;
      wbuf_put(&t->text, s, (int)(p - s));
      if (p < e) p += 3;
      s = p;
      continue;
    }
    if (is_alpha(c) || c == '!' || c == '?') break;
    p++;
  }
  if (p > s) wbuf_put(&t->text, s, (int)(p - s));
  if (t->text.len) { t->type = TK_TEXT; z->p = p; return; }
  if (p >= e) { t->type = TK_EOF; z->p = e; return; }
  const char *q = p + 1;
  if (is_alpha((unsigned char)*q)) { z->p = q; read_tag(z, 0); return; }
  if (*q == '/') {
    q++;
    if (is_alpha((unsigned char)*q)) { z->p = q; read_tag(z, 1); return; }
    read_bogus(z, q);
    return;
  }
  if (*q == '?') { read_pi(z, q + 1); return; }
  q++;   /* after "<!" */
  if (e - q >= 2 && q[0] == '-' && q[1] == '-') { read_comment(z, q + 2); return; }
  if (e - q >= 7 && wstrnieq(q, "doctype", 7)) { read_doctype(z, q + 7); return; }
  read_bogus(z, q);
}

/* ------------------------------------------------------------- tree builder */
enum { IM_INITIAL, IM_BEFORE_HTML, IM_BEFORE_HEAD, IM_IN_HEAD, IM_AFTER_HEAD, IM_IN_BODY, IM_TEXT,
       IM_IN_TABLE, IM_IN_TABLE_TEXT, IM_IN_CAPTION, IM_IN_COLGROUP, IM_IN_TBODY, IM_IN_ROW, IM_IN_CELL,
       IM_IN_TEMPLATE, IM_AFTER_BODY, IM_IN_FRAMESET, IM_AFTER_FRAMESET,
       IM_AFTER_AFTER_BODY, IM_AFTER_AFTER_FRAMESET, IM_IN_HEAD_NOSCRIPT };

#define MARKER ((wnode *)1)
enum { SC_DEFAULT, SC_LIST, SC_BUTTON, SC_TABLE,   /* the four kinds of scope */
       SB_SPECIAL,                                 /* a special element */
       SB_ITEM,                                    /* a special element other than address, div and p */
       SB_HTML,                                    /* an element in the HTML namespace */
       SB_COUNT };
typedef struct { int *v, n, c; } ivec;             /* a growing list of ints */
typedef struct {
  wdoc *doc;
  tokenizer z;
  int mode, orig_mode;
  wnode **stack; int ns, cs;
  wnode **orphans; int norphans, corphans; /* subtrees taken out of the tree (<frameset> drops the body), freed at the end */
  /* An index of the stack, so that no question about it needs a walk (see index_add) */
  unsigned char *kbits; int *keys;        /* per stack entry: the kinds of boundary it is (bits); its name key (~key: SVG or MathML) */
  ivec bars[SB_COUNT];                    /* per kind of boundary: the stack indices of those entries, lowest first */
  ivec *names, *fnames; int nnames;       /* per name atom: the stack indices of open HTML elements, of SVG and MathML ones */
  wnode **afe; int nafe, cafe;            /* active formatting elements (MARKER = a scope marker) */
  unsigned *afe_key; int nmark;           /* per entry: its class (see afe_push); the number of markers in the list */
  int mark1;                              /* the index of the first entry after the last marker (0: no marker) */
  unsigned *ck; int *cc, ccap, cused;     /* a hash table: class -> how many entries have it */
  wnode **lk; int *lc, lcap, lused;       /* a hash table: element -> 1 while it is in the list (see afe_has) */
  size_t node_limit;                      /* dom_live may not pass this (see PARSE_MAX_NODES) */
  wnode *head, *form;
  int frameset_ok, foster, stopped;
  wbuf table_text; int table_text_nonspace;
  wnode *context;                         /* fragment parsing */
  int ignore_lf;                          /* a newline right after <pre>, <listing>, <textarea> is dropped */
  int *tmodes; int ntm, ctm;              /* the stack of template insertion modes */
  /* <selectedcontent> (see option_popped). Nothing below is touched until one is inserted. */
  int a_selc;                             /* the atom of "selectedcontent" */
  int selc_seen, selc_scans;
  wnode *sc_select, *sc_node, *sc_first, *sc_last;   /* a select, its first <selectedcontent>, its first option that can be chosen, its last option with "selected" */
} parser;

static wnode *cur(parser *P) { return P->ns ? P->stack[P->ns - 1] : NULL; }
static int cur_is(parser *P, int tag) { wnode *c = cur(P); return c && c->ns == NS_HTML && c->tag == tag; }
/* The stack of open elements is asked the same questions all the time: is a
 * <p> in button scope, where is the nearest <table>, would this end tag
 * reach its element before a special one. Walking the stack for each answer
 * made deep pages quadratic ("<p><object>" and 100,000 nested <div> took 98
 * s). So the parser keeps lists of stack indices, lowest first: one per kind
 * of boundary (the entries that are such a boundary) and one per element name
 * (the open elements with that name). Each question then reads the end of a
 * list or two, and a push or a pop adds or drops the last item of a few.
 *
 * A change in the middle of the stack (an element taken out) rebuilds the
 * lists from that point up. The adoption agency moves entries only among a
 * few neighbours, and for that case index_range rewrites just their items. */
static void iv_grow(ivec *a) { a->c = a->c ? a->c * 2 : 8; a->v = realloc(a->v, sizeof *a->v * (size_t)a->c); if (!a->v) abort(); }
static inline void iv_push(ivec *a, int x) {
  if (a->n == a->c) iv_grow(a);
  a->v[a->n++] = x;
}
static int iv_top(const ivec *a) { return a->n ? a->v[a->n - 1] : -1; }
static int iv_lower(const ivec *a, int x) {   /* the first item >= x */
  int lo = 0, hi = a->n;
  while (lo < hi) { int m = (lo + hi) / 2; if (a->v[m] < x) lo = m + 1; else hi = m; }
  return lo;
}
static unsigned stop_bits(const wnode *n);
static unsigned html_bits(int tag);
static ivec *key_list(parser *P, int key) { return key >= 0 ? &P->names[key] : &P->fnames[~key]; }
/* Entry i joins the lists; it must be above every entry already in them. */
static void index_add(parser *P, int i) {
  const wnode *n = P->stack[i];
  unsigned bits = n->ns == NS_HTML ? html_bits(n->tag) : stop_bits(n);
  int key = n->tag;
  if (n->ns != NS_HTML) { const char *s = web_atom_str(n->tag); key = atom_lower(s, (int)strlen(s)); }   /* end tags come lowercased */
  if (key >= P->nnames) {
    int c = P->nnames ? P->nnames : 512;
    while (c <= key) c *= 2;
    P->names = realloc(P->names, sizeof *P->names * (size_t)c);
    P->fnames = realloc(P->fnames, sizeof *P->fnames * (size_t)c);
    if (!P->names || !P->fnames) abort();
    memset(P->names + P->nnames, 0, sizeof *P->names * (size_t)(c - P->nnames));
    memset(P->fnames + P->nnames, 0, sizeof *P->fnames * (size_t)(c - P->nnames));
    P->nnames = c;
  }
  P->kbits[i] = (unsigned char)bits;
  P->keys[i] = n->ns == NS_HTML ? key : ~key;
  for (; bits; bits &= bits - 1) iv_push(&P->bars[__builtin_ctz(bits)], i);
  iv_push(key_list(P, P->keys[i]), i);
}
/* Entry i leaves the lists; it must be the highest entry in them. */
static void index_drop(parser *P, int i) {
  for (unsigned bits = P->kbits[i]; bits; bits &= bits - 1) P->bars[__builtin_ctz(bits)].n--;
  key_list(P, P->keys[i])->n--;
}
/* Entries lo..hi changed places among themselves, nothing above hi moved, and
 * each name and kind of boundary is there as often as before. So every list
 * keeps its length; its items within lo..hi are written again, in order. */
static void index_range(parser *P, int lo, int hi) {
  for (int k = 0; k < SB_COUNT; k++) {
    ivec *a = &P->bars[k];
    int s = iv_lower(a, lo);
    for (int j = lo; j <= hi; j++) if (P->kbits[j] >> k & 1) a->v[s++] = j;
  }
  for (int j = lo; j <= hi; j++) {
    int key = P->keys[j], seen = 0;
    for (int q = lo; q < j && !seen; q++) seen = P->keys[q] == key;
    if (seen) continue;   /* written with the first entry of that name */
    ivec *a = key_list(P, key);
    int s = iv_lower(a, lo);
    for (int q = j; q <= hi; q++) if (P->keys[q] == key) a->v[s++] = q;
  }
}
static void grow_stack(parser *P) {
  if (P->ns < P->cs) return;
  P->cs = P->cs ? P->cs * 2 : 64;
  P->stack = realloc(P->stack, sizeof *P->stack * (size_t)P->cs);
  P->kbits = realloc(P->kbits, sizeof *P->kbits * (size_t)P->cs);
  P->keys = realloc(P->keys, sizeof *P->keys * (size_t)P->cs);
  if (!P->stack || !P->kbits || !P->keys) abort();
}
static void push(parser *P, wnode *n) {
  grow_stack(P);
  P->stack[P->ns] = n;
  n->state |= ST_OPEN;
  index_add(P, P->ns);
  P->ns++;
}
static int html_is(const wnode *n, int tag) { return n && n->type == N_ELEM && n->ns == NS_HTML && n->tag == tag; }
static void option_popped(parser *P, wnode *o);
static inline wnode *pop(parser *P) {
  if (!P->ns) return NULL;
  wnode *n = P->stack[--P->ns];
  n->state &= (unsigned char)~ST_OPEN;
  index_drop(P, P->ns);
  if (P->selc_seen && html_is(n, A_option)) option_popped(P, n);
  return n;
}
/* The highest stack index of an open HTML element with this name, or -1. */
static int open_index(parser *P, int tag) {
  return tag >= 0 && tag < P->nnames ? iv_top(&P->names[tag]) : -1;
}
static int none_open(parser *P, int tag) { return open_index(P, tag) < 0; }

static int is_special(const wnode *n) {
  if (n->ns == NS_SVG) return n->tag == A_foreignObject || n->tag == A_desc || n->tag == A_title;
  if (n->ns == NS_MATHML) return n->tag == A_mi || n->tag == A_mo || n->tag == A_mn || n->tag == A_ms || n->tag == A_mtext || n->tag == A_annotation_xml;
  switch (n->tag) {
  case A_address: case A_applet: case A_area: case A_article: case A_aside: case A_base: case A_basefont:
  case A_bgsound: case A_blockquote: case A_body: case A_br: case A_button: case A_caption: case A_center:
  case A_col: case A_colgroup: case A_dd: case A_details: case A_dir: case A_div: case A_dl: case A_dt:
  case A_embed: case A_fieldset: case A_figcaption: case A_figure: case A_footer: case A_form: case A_frame:
  case A_frameset: case A_h1: case A_h2: case A_h3: case A_h4: case A_h5: case A_h6: case A_head:
  case A_header: case A_hgroup: case A_hr: case A_html: case A_iframe: case A_img: case A_input:
  case A_keygen: case A_li: case A_link: case A_listing: case A_main: case A_marquee: case A_menu:
  case A_meta: case A_nav: case A_noembed: case A_noframes: case A_noscript: case A_object: case A_ol:
  case A_p: case A_param: case A_plaintext: case A_pre: case A_script: case A_search: case A_section:
  case A_select: case A_source: case A_style: case A_summary: case A_table: case A_tbody: case A_td:
  case A_template_: case A_textarea: case A_tfoot: case A_th: case A_thead: case A_title: case A_tr:
  case A_track: case A_ul: case A_wbr: case A_xmp: return 1;
  }
  return 0;
}
static int is_heading(int t) { return t >= A_h1 && t <= A_h6; }
typedef char headings_are_consecutive[A_h6 - A_h1 == 5 ? 1 : -1];

/* The boundaries n is, as bits (1 << kind). */
static unsigned stop_bits(const wnode *n) {
  const unsigned scopes = 1u << SC_DEFAULT | 1u << SC_LIST | 1u << SC_BUTTON;
  unsigned b = 0;
  if (n->ns == NS_HTML) {
    b |= 1u << SB_HTML;
    switch (n->tag) {
    case A_html: case A_table: case A_template_: b |= scopes | 1u << SC_TABLE; break;
    case A_applet: case A_caption: case A_td: case A_th: case A_marquee: case A_object: case A_select: b |= scopes; break;
    case A_ol: case A_ul: b |= 1u << SC_LIST; break;
    case A_button: b |= 1u << SC_BUTTON; break;
    }
  }
  if (is_special(n)) {
    if (n->ns != NS_HTML) b |= scopes;   /* the SVG and MathML ones are the same elements that bound a scope */
    b |= 1u << SB_SPECIAL;
    if (n->ns != NS_HTML || (n->tag != A_address && n->tag != A_div && n->tag != A_p)) b |= 1u << SB_ITEM;
  }
  return b;
}
/* stop_bits for an HTML element with a built-in name, worked out once:
 * every push asks, and deep pages push hundreds of thousands of times. */
static unsigned html_bits(int tag) {
  static unsigned char bits[A__COUNT];
  static int ready;
  if (!ready) {
    wnode x = {0};
    x.type = N_ELEM; x.ns = NS_HTML;
    for (int t = 0; t < A__COUNT; t++) { x.tag = t; bits[t] = (unsigned char)stop_bits(&x); }
    ready = 1;
  }
  return tag >= 0 && tag < A__COUNT ? bits[tag] : 1u << SB_HTML;
}
typedef char stop_bits_fit_a_byte[SB_COUNT <= 8 ? 1 : -1];
/* The highest boundary of this kind on the stack (an index, or -1). */
static int top_bar(parser *P, int kind) { return iv_top(&P->bars[kind]); }

/* "has an element in scope" and its variants: the element is above every boundary, or is the boundary */
static int in_scope(parser *P, int tag, int kind) {
  int i = open_index(P, tag);
  return i >= 0 && i >= top_bar(P, kind);
}
static int heading_index(parser *P) {
  int best = -1;
  for (int t = A_h1; t <= A_h6; t++) { int i = open_index(P, t); if (i > best) best = i; }
  return best;
}
static int heading_in_scope(parser *P) {
  int i = heading_index(P);
  return i >= 0 && i >= top_bar(P, SC_DEFAULT);
}
static int node_in_scope(parser *P, wnode *x) {
  int b = top_bar(P, SC_DEFAULT);
  for (int i = P->ns - 1; i >= 0 && i >= b; i--) if (P->stack[i] == x) return 1;
  return 0;
}
static int on_stack(parser *P, wnode *x) { (void)P; return (x->state & ST_OPEN) != 0; }   /* O(1): a formatting element can sit deep in the stack */
/* Takes entry i out of the stack: the entries above it move down one, and
 * their items in the index are made again. */
static void remove_at(parser *P, int i) {
  for (int j = P->ns - 1; j >= i; j--) index_drop(P, j);
  P->stack[i]->state &= (unsigned char)~ST_OPEN;
  memmove(P->stack + i, P->stack + i + 1, sizeof *P->stack * (size_t)(P->ns - i - 1));
  P->ns--;
  for (int j = i; j < P->ns; j++) index_add(P, j);
}
static void remove_from_stack(parser *P, wnode *x) {
  if (!on_stack(P, x)) return;
  for (int i = P->ns - 1; i >= 0; i--) if (P->stack[i] == x) { remove_at(P, i); return; }
}
static void pop_until(parser *P, int tag) { int i = open_index(P, tag); if (i >= 0) while (P->ns > i) pop(P); }
static void pop_until_heading(parser *P) { while (P->ns) { wnode *n = pop(P); if (n->ns == NS_HTML && is_heading(n->tag)) return; } }

static void implied_end(parser *P, int except) {
  for (;;) {
    wnode *c = cur(P);
    if (!c || c->ns != NS_HTML || c->tag == except) return;
    switch (c->tag) {
    case A_dd: case A_dt: case A_li: case A_optgroup: case A_option: case A_p: case A_rb: case A_rp:
    case A_rt: case A_rtc: pop(P); continue;
    }
    return;
  }
}
static void implied_end_all(parser *P) {
  for (;;) {
    wnode *c = cur(P);
    if (!c || c->ns != NS_HTML) return;
    switch (c->tag) {
    case A_caption: case A_colgroup: case A_dd: case A_dt: case A_li: case A_optgroup: case A_option:
    case A_p: case A_rb: case A_rp: case A_rt: case A_rtc: case A_tbody: case A_td: case A_tfoot:
    case A_th: case A_thead: case A_tr: pop(P); continue;
    }
    return;
  }
}
static void close_p(parser *P) { implied_end(P, A_p); pop_until(P, A_p); }

/* Limits. The standard lets a parser have them ("implementation-specific
 * limits on otherwise unconstrained inputs"), and browsers do.
 *
 * PARSE_DEPTH is Blink's: an element whose parent would be deeper than the
 * 512th open element goes into that one instead, as a sibling of the ones
 * before it. Gecko does the same (nodeFromStackWithBlinkCompat). The stack of
 * open elements still grows; only the tree stays at most 513 deep. Text and
 * comments go into the current node, as in Gecko.
 *
 * AFE_MAX bounds the list of active formatting elements after its last
 * marker. Noah's Ark (the standard's own limit) keeps at most three equal
 * entries, but entries that differ (<b id=1>, <b id=2>...) were not bounded,
 * and every <p> made a copy of each one: "<p>" and 3,000 "<b id=N>x</p><p>"
 * built 4.5 million elements. Chrome and Firefox copy them all too, but
 * past the 512th open element their copies only pile up as siblings. Here a
 * push past the limit drops the oldest entry after the marker, so one copy
 * run makes at most AFE_MAX elements; up to that many entries the tree is
 * theirs.
 *
 * PARSE_MAX_NODES bounds the nodes one parse may make. When the document
 * reaches it, the parse ends there, as if the input ended: the page is cut,
 * not the browser. */
#define PARSE_DEPTH 512
#define AFE_MAX 512
#define PARSE_MAX_NODES ((size_t)1 << 20)
static int over_budget(const parser *P) { return dom_live > P->node_limit; }
/* stack[i] as a parent: past the PARSE_DEPTH'th open element, that one */
static wnode *cap_node(parser *P, int i) { return i < 0 ? NULL : P->stack[i < PARSE_DEPTH - 1 ? i : PARSE_DEPTH - 1]; }
/* Where a node goes: normally the target (the current node when NULL); with
 * foster parenting on and the target a table part, before the table. When
 * not fostered, an element goes into `capped` (see PARSE_DEPTH) if given. */
static void insertion_place(parser *P, wnode *target, wnode *capped, wnode **parent, wnode **before) {
  if (!target) target = cur(P);
  *before = NULL;
  if (P->foster && target && target->ns == NS_HTML &&
      (target->tag == A_table || target->tag == A_tbody || target->tag == A_tfoot || target->tag == A_thead || target->tag == A_tr)) {
    for (int i = P->ns - 1; i >= 0; i--) {
      if (html_is(P->stack[i], A_template_)) { *parent = P->stack[i]; return; }
      if (html_is(P->stack[i], A_table)) {
        wnode *t = P->stack[i];
        if (t->parent) { *parent = t->parent; *before = t; return; }
        *parent = P->stack[i - 1];
        return;
      }
    }
    *parent = P->stack[0];
    return;
  }
  *parent = capped ? capped : target;
}
static void insert_text(parser *P, const char *s, int n) {
  if (n <= 0) return;
  wnode *parent, *before;
  insertion_place(P, NULL, NULL, &parent, &before);
  if (!parent || parent->type == N_DOC) return;
  wnode *prev = before ? before->prev : parent->last;
  if (prev && prev->type == N_TEXT) {
    prev->data = realloc(prev->data, (size_t)prev->len + (size_t)n + 1);
    if (!prev->data) abort();
    memcpy(prev->data + prev->len, s, (size_t)n);
    prev->len += n;
    prev->data[prev->len] = 0;
    return;
  }
  dom_insert_before(parent, dom_text(P->doc, s, n), before);
}
/* A comment or a processing instruction. The tree has no node type for the
 * second: it is a comment node whose data is "target data" and whose caret
 * field holds the length of the target (dom.c prints it as <?target data?>). */
static int is_cmt(const token *t) { return t->type == TK_COMMENT || t->type == TK_PI; }
static void insert_comment(parser *P, const token *t, wnode *where) {
  wnode *c = dom_new(P->doc, N_COMMENT);
  if (t->type == TK_PI) {
    wbuf b = {0};
    wbuf_put(&b, t->name, t->namelen); wbuf_putc(&b, ' '); wbuf_put(&b, t->text.p, t->text.len);
    c->len = b.len; c->data = wbuf_take(&b); c->caret = t->namelen;
  } else { c->data = wstrndup(t->text.p ? t->text.p : "", t->text.len); c->len = t->text.len; }
  if (where) { dom_append(where, c); return; }
  wnode *parent, *before;
  insertion_place(P, NULL, NULL, &parent, &before);
  dom_insert_before(parent, c, before);
}

/* SVG tag and attribute names that keep their case */
static int svg_tag_fix(int tag) {
  static const char *names[] = { "altGlyph", "altGlyphDef", "altGlyphItem", "animateColor", "animateMotion",
    "animateTransform", "clipPath", "feBlend", "feColorMatrix", "feComponentTransfer", "feComposite",
    "feConvolveMatrix", "feDiffuseLighting", "feDisplacementMap", "feDistantLight", "feDropShadow", "feFlood",
    "feFuncA", "feFuncB", "feFuncG", "feFuncR", "feGaussianBlur", "feImage", "feMerge", "feMergeNode",
    "feMorphology", "feOffset", "fePointLight", "feSpecularLighting", "feSpotLight", "feTile", "feTurbulence",
    "foreignObject", "glyphRef", "linearGradient", "radialGradient", "textPath" };
  const char *s = web_atom_str(tag);
  for (unsigned i = 0; i < sizeof names / sizeof *names; i++) if (wstrieq(s, names[i])) return atom(names[i], (int)strlen(names[i]));
  return tag;
}
static int svg_attr_fix(int name) {
  static const char *names[] = { "attributeName", "attributeType", "baseFrequency", "baseProfile", "calcMode",
    "clipPathUnits", "diffuseConstant", "edgeMode", "filterUnits", "glyphRef", "gradientTransform",
    "gradientUnits", "kernelMatrix", "kernelUnitLength", "keyPoints", "keySplines", "keyTimes", "lengthAdjust",
    "limitingConeAngle", "markerHeight", "markerUnits", "markerWidth", "maskContentUnits", "maskUnits",
    "numOctaves", "pathLength", "patternContentUnits", "patternTransform", "patternUnits", "pointsAtX",
    "pointsAtY", "pointsAtZ", "preserveAlpha", "preserveAspectRatio", "primitiveUnits", "refX", "refY",
    "repeatCount", "repeatDur", "requiredExtensions", "requiredFeatures", "specularConstant",
    "specularExponent", "spreadMethod", "startOffset", "stdDeviation", "stitchTiles", "surfaceScale",
    "systemLanguage", "tableValues", "targetX", "targetY", "textLength", "viewBox", "viewTarget",
    "xChannelSelector", "yChannelSelector", "zoomAndPan" };
  const char *s = web_atom_str(name);
  for (unsigned i = 0; i < sizeof names / sizeof *names; i++) if (wstrieq(s, names[i])) return atom(names[i], (int)strlen(names[i]));
  return name;
}
static void selc_inserted(parser *P, wnode *e);
static void orphan(parser *P, wnode *n);
static wnode *create_element(parser *P, token *t, int ns) {
  int tag = t->tag;
  if (ns == NS_SVG) tag = svg_tag_fix(tag);
  wnode *e = dom_element(P->doc, tag, ns);
  for (int i = 0; i < t->nattrs; i++) {
    int name = t->attrs[i].name;
    if (ns == NS_SVG) name = svg_attr_fix(name);
    else if (ns == NS_MATHML && wstrieq(web_atom_str(name), "definitionurl")) name = atom("definitionURL", 13);
    dom_set_attr(e, name, t->attrs[i].value, -1);
  }
  return e;
}
static wnode *insert_element(parser *P, token *t, int ns) {
  wnode *e = create_element(P, t, ns);
  wnode *parent, *before;
  insertion_place(P, NULL, cap_node(P, P->ns - 1), &parent, &before);
  dom_insert_before(parent, e, before);
  push(P, e);
  if (ns == NS_HTML && t->tag == P->a_selc) selc_inserted(P, e);
  return e;
}
static wnode *insert_html(parser *P, int tag) {
  token t = {0};
  t.tag = tag;
  return insert_element(P, &t, NS_HTML);
}

/* The list of active formatting elements.
 *
 * Noah's Ark keeps at most three equal elements (same name, same attributes)
 * after the last marker, so each push looked at every entry back to the
 * marker: 100,000 <b> tags with distinct attributes took 10 s. Now each entry
 * has a class: a hash of its name, attributes and the number of markers
 * before it. A table counts the entries of each class. A push looks back only
 * when its class already has three entries, and then compares the classes
 * first. Classes can collide; that costs a look, never a wrong answer, as
 * the real comparison decides. */
static unsigned afe_class(const parser *P, const wnode *e) {
  unsigned h = (unsigned)e->tag * 2654435761u ^ (unsigned)e->ns * 40503u ^ (unsigned)e->nattrs * 97u;
  for (int k = 0; k < e->nattrs; k++) {   /* the order of the attributes does not count: a sum */
    unsigned a = (unsigned)e->attrs[k].name * 2246822519u + 1;
    for (const unsigned char *v = (const unsigned char *)(e->attrs[k].value ? e->attrs[k].value : ""); *v; v++) a = (a ^ *v) * 16777619u;
    h += a ^ a >> 15;
  }
  h = (h ^ (unsigned)P->nmark * 3266489917u) * 668265263u;
  return h ? h : 1;   /* 0 marks a free slot in the table */
}
static int *class_count(parser *P, unsigned key) {
  if (2 * (P->cused + 1) > P->ccap) {   /* grow; classes nobody has any more are dropped */
    unsigned *ok = P->ck; int *oc = P->cc, on = P->ccap, live = 0;
    for (int i = 0; i < on; i++) live += ok[i] && oc[i];
    P->ccap = 64;
    while (P->ccap < 4 * (live + 1)) P->ccap *= 2;
    P->ck = calloc((size_t)P->ccap, sizeof *P->ck); P->cc = calloc((size_t)P->ccap, sizeof *P->cc);
    if (!P->ck || !P->cc) abort();
    P->cused = 0;
    for (int i = 0; i < on; i++) if (ok[i] && oc[i]) { *class_count(P, ok[i]) = oc[i]; }
    free(ok); free(oc);
  }
  unsigned m = (unsigned)P->ccap - 1, i = key & m;
  while (P->ck[i] && P->ck[i] != key) i = (i + 1) & m;
  if (!P->ck[i]) { P->ck[i] = key; P->cused++; }
  return &P->cc[i];
}
/* Is e in the list? Asked with e not in it, a walk of the whole list (all its
 * markers too) cost a lot with many <object> or <td> open. A second table
 * keeps the elements that are in the list. Grown like the one above: entries
 * at 0 are dropped then. */
static unsigned ptr_hash(const wnode *e) {
  unsigned long long x = (unsigned long long)(size_t)e;
  x ^= x >> 33; x *= 0xff51afd7ed558ccdull; x ^= x >> 33;
  return (unsigned)x;
}
static int *afe_slot(parser *P, wnode *e) {
  if (2 * (P->lused + 1) > P->lcap) {
    wnode **ok = P->lk; int *oc = P->lc, on = P->lcap, live = 0;
    for (int i = 0; i < on; i++) live += ok[i] && oc[i];
    P->lcap = 64;
    while (P->lcap < 4 * (live + 1)) P->lcap *= 2;
    P->lk = calloc((size_t)P->lcap, sizeof *P->lk); P->lc = calloc((size_t)P->lcap, sizeof *P->lc);
    if (!P->lk || !P->lc) abort();
    P->lused = 0;
    for (int i = 0; i < on; i++) if (ok[i] && oc[i]) { *afe_slot(P, ok[i]) = oc[i]; }
    free(ok); free(oc);
  }
  unsigned m = (unsigned)P->lcap - 1, i = ptr_hash(e) & m;
  while (P->lk[i] && P->lk[i] != e) i = (i + 1) & m;
  if (!P->lk[i]) { P->lk[i] = e; P->lused++; }
  return &P->lc[i];
}
static int afe_has(const parser *P, const wnode *e) {
  if (!P->lcap) return 0;
  unsigned m = (unsigned)P->lcap - 1, i = ptr_hash(e) & m;
  while (P->lk[i]) { if (P->lk[i] == e) return P->lc[i] > 0; i = (i + 1) & m; }
  return 0;
}
static void afe_in(parser *P, wnode *e) { if (e != MARKER) (*afe_slot(P, e))++; }
static void afe_out(parser *P, wnode *e) { if (e != MARKER) { int *c = afe_slot(P, e); if (*c > 0) (*c)--; } }
static void afe_room(parser *P) {
  if (P->nafe < P->cafe) return;
  P->cafe = P->cafe ? P->cafe * 2 : 32;
  P->afe = realloc(P->afe, sizeof *P->afe * (size_t)P->cafe);
  P->afe_key = realloc(P->afe_key, sizeof *P->afe_key * (size_t)P->cafe);
  if (!P->afe || !P->afe_key) abort();
}
static void afe_cut(parser *P, int i) {   /* takes entry i out of the list */
  if (P->afe[i] == MARKER) {
    P->nmark--;
    if (i == P->mark1 - 1) {   /* the last marker: the one before it is the last now (a stretch is at most AFE_MAX long) */
      int j = i - 1;
      while (j >= 0 && P->afe[j] != MARKER) j--;
      P->mark1 = j + 1;
    } else if (i < P->mark1) P->mark1--;
  } else {
    (*class_count(P, P->afe_key[i]))--; afe_out(P, P->afe[i]);
    if (i < P->mark1) P->mark1--;
  }
  memmove(P->afe + i, P->afe + i + 1, sizeof *P->afe * (size_t)(P->nafe - i - 1));
  memmove(P->afe_key + i, P->afe_key + i + 1, sizeof *P->afe_key * (size_t)(P->nafe - i - 1));
  P->nafe--;
}
static void afe_put(parser *P, int i, wnode *e, unsigned key) {   /* puts e in at i */
  afe_room(P);
  if (i < P->mark1) P->mark1++;
  memmove(P->afe + i + 1, P->afe + i, sizeof *P->afe * (size_t)(P->nafe - i));
  memmove(P->afe_key + i + 1, P->afe_key + i, sizeof *P->afe_key * (size_t)(P->nafe - i));
  P->afe[i] = e; P->afe_key[i] = key; P->nafe++;
  (*class_count(P, key))++;
  afe_in(P, e);
}
static void afe_push(parser *P, wnode *e) {
  /* Noah's Ark: at most three equal elements after the last marker */
  unsigned key = afe_class(P, e);
  int *count = class_count(P, key), have = *count;
  if (have < 3) (*count)++;   /* else one of this class leaves and e comes in: the count stays */
  else {
    int same = 0, first = -1;
    for (int i = P->nafe - 1; i >= 0 && P->afe[i] != MARKER && have; i--) {
      if (P->afe_key[i] != key) continue;
      have--;   /* every entry of this class is seen once: the look stops at the last one */
      wnode *x = P->afe[i];
      if (x->tag != e->tag || x->ns != e->ns || x->nattrs != e->nattrs) continue;
      int eq = 1;
      for (int k = 0; k < e->nattrs && eq; k++) {
        const char *v = dom_attr(x, e->attrs[k].name);
        if (!v || strcmp(v, e->attrs[k].value)) eq = 0;
      }
      if (eq) { same++; first = i; }
    }
    if (same >= 3) {
      afe_out(P, P->afe[first]);
      if (first < P->mark1) P->mark1--;
      memmove(P->afe + first, P->afe + first + 1, sizeof *P->afe * (size_t)(P->nafe - first - 1));
      memmove(P->afe_key + first, P->afe_key + first + 1, sizeof *P->afe_key * (size_t)(P->nafe - first - 1));
      P->nafe--;
    } else (*count)++;   /* none left after all (the three were only alike in class) */
  }
  /* AFE_MAX: a full stretch after the last marker loses its oldest entry.
   * A stretch only grows here, so none is ever longer. */
  if (P->nafe - P->mark1 >= AFE_MAX) afe_cut(P, P->mark1);
  afe_room(P);
  P->afe[P->nafe] = e; P->afe_key[P->nafe] = key; P->nafe++;
  afe_in(P, e);
}
static void afe_marker(parser *P) {
  afe_room(P);
  P->afe[P->nafe] = MARKER; P->afe_key[P->nafe] = 0; P->nafe++;
  P->nmark++;
  P->mark1 = P->nafe;
}
static void afe_clear_to_marker(parser *P) {
  while (P->nafe) { int m = P->afe[P->nafe - 1] == MARKER; afe_cut(P, P->nafe - 1); if (m) return; }
}
static int afe_index(parser *P, wnode *e) {
  if (!afe_has(P, e)) return -1;
  for (int i = P->nafe - 1; i >= 0; i--) if (P->afe[i] == e) return i;
  return -1;
}
static void afe_remove(parser *P, wnode *e) {
  int i = afe_index(P, e);
  if (i >= 0) afe_cut(P, i);
}
static wnode *clone_element(parser *P, wnode *e) {
  wnode *c = dom_element(P->doc, e->tag, e->ns);
  for (int i = 0; i < e->nattrs; i++) dom_set_attr(c, e->attrs[i].name, e->attrs[i].value, -1);
  return c;
}
static void reconstruct_afe(parser *P) {
  if (!P->nafe) return;
  int i = P->nafe - 1;
  if (P->afe[i] == MARKER || on_stack(P, P->afe[i])) return;
  while (i > 0 && P->afe[i - 1] != MARKER && !on_stack(P, P->afe[i - 1])) i--;
  for (; i < P->nafe && !over_budget(P); i++) {
    wnode *c = clone_element(P, P->afe[i]);
    wnode *parent, *before;
    insertion_place(P, NULL, cap_node(P, P->ns - 1), &parent, &before);
    dom_insert_before(parent, c, before);
    push(P, c);
    afe_out(P, P->afe[i]);
    P->afe[i] = c;
    afe_in(P, c);
  }
}

/* The adoption agency algorithm (13.2.6.4.7, "any other end tag" for
 * formatting elements). Returns 0 when the caller should treat the token as
 * "any other end tag". */
static void any_other_end(parser *P, int tag);
static int is_formatting(const wnode *n) {
  if (n->ns != NS_HTML) return 0;
  switch (n->tag) {
  case A_a: case A_b: case A_big: case A_code: case A_em: case A_font: case A_i: case A_nobr: case A_s:
  case A_small: case A_strike: case A_strong: case A_tt: case A_u: return 1;
  }
  return 0;
}
static int adoption(parser *P, int tag) {
  wnode *c = cur(P);
  if (html_is(c, tag) && afe_index(P, c) < 0) { pop(P); return 1; }
  for (int outer = 0; outer < 8; outer++) {
    wnode *fe = NULL;
    for (int i = P->nafe - 1; i >= 0 && P->afe[i] != MARKER; i--) if (P->afe[i]->tag == tag && P->afe[i]->ns == NS_HTML) { fe = P->afe[i]; break; }
    if (!fe) return 0;
    if (!on_stack(P, fe)) { afe_remove(P, fe); return 1; }
    int fi = 0;   /* its place: among the open elements with its name, from the highest down */
    { const ivec *a = &P->names[tag];
      int k = a->n - 1;
      while (k >= 0 && P->stack[a->v[k]] != fe) k--;   /* fe is open, so it is in that list */
      if (k < 0) return 1;
      fi = a->v[k]; }
    if (fi < top_bar(P, SC_DEFAULT)) return 1;   /* not in scope */
    wnode *furthest = NULL; int fbi = -1;
    for (int i = fi + 1; i < P->ns; i++) if (is_special(P->stack[i])) { furthest = P->stack[i]; fbi = i; break; }
    if (!furthest) {
      while (P->ns > fi) pop(P);
      afe_remove(P, fe);
      return 1;
    }
    wnode *common = P->stack[fi - 1];
    int bookmark = afe_index(P, fe);
    wnode *node = furthest, *last = furthest;
    int ni = fbi, gone = 0;
    for (int inner = 1;; inner++) {
      ni--;
      node = P->stack[ni];
      if (node == fe) break;
      int ai = is_formatting(node) ? afe_index(P, node) : -1;   /* only those are ever in the list */
      if (inner > 3 && ai >= 0) { afe_remove(P, node); if (ai < bookmark) bookmark--; ai = -1; }
      if (ai < 0) {   /* off the stack: the hole is closed below, together with the others */
        node->state &= (unsigned char)~ST_OPEN; P->stack[ni] = NULL; gone++;
        continue;
      }
      /* a copy takes the node's place; same name, same kinds of boundary, so the index stands */
      wnode *nc = clone_element(P, node);
      nc->state |= furthest->state & ST_CONNECTED;   /* see ne below */
      afe_out(P, node);
      P->afe[ai] = nc;
      afe_in(P, nc);
      node->state &= (unsigned char)~ST_OPEN; P->stack[ni] = nc; nc->state |= ST_OPEN;
      node = nc;
      if (last == furthest) bookmark = ai + 1;
      dom_append(cap_node(P, ni), last);   /* nc itself, unless deeper than PARSE_DEPTH */
      last = node;
    }
    /* last goes where a node would go with common as the target (foster parenting applies) */
    { wnode *parent, *before;
      insertion_place(P, common, cap_node(P, fi - 1), &parent, &before);
      dom_insert_before(parent, last, before); }
    wnode *ne = clone_element(P, fe);
    /* The copies go into the tree furthest is in before this step ends. Marked
     * as in that tree (or not) from the start, they take furthest's subtree
     * without a walk over all of it to clear and set that mark again: with
     * deep content, those walks made each round cost the whole depth. */
    ne->state |= furthest->state & ST_CONNECTED;
    while (furthest->first) dom_append(ne, furthest->first);
    dom_append(furthest, ne);
    int fai = afe_index(P, fe);
    unsigned fkey = P->afe_key[fai];   /* ne is of fe's class, in the same stretch after the last marker */
    afe_cut(P, fai);
    if (fai < bookmark) bookmark--;
    if (bookmark > P->nafe) bookmark = P->nafe;
    afe_put(P, bookmark, ne, fkey);
    /* The stack: fe leaves, ne goes in right above furthest, the holes close.
     * Without holes, entries fi + 1 .. fbi move down one and ne takes fbi:
     * nothing above fbi moves, and ne has fe's name and kinds of boundary,
     * so only the index items within fi..fbi change (a few entries: at most
     * three copies sit between fe and furthest). */
    fe->state &= (unsigned char)~ST_OPEN; ne->state |= ST_OPEN;
    if (!gone) {
      unsigned char fb = P->kbits[fi]; int fk = P->keys[fi];
      memmove(P->stack + fi, P->stack + fi + 1, sizeof *P->stack * (size_t)(fbi - fi));
      memmove(P->kbits + fi, P->kbits + fi + 1, sizeof *P->kbits * (size_t)(fbi - fi));
      memmove(P->keys + fi, P->keys + fi + 1, sizeof *P->keys * (size_t)(fbi - fi));
      P->stack[fbi] = ne; P->kbits[fbi] = fb; P->keys[fbi] = fk;
      index_range(P, fi, fbi);
    } else {
      for (int j = P->ns - 1; j >= fi; j--) index_drop(P, j);
      int w = fi;
      for (int j = fi; j < P->ns; j++) {
        wnode *x = P->stack[j];
        if (!x || x == fe) continue;
        P->stack[w++] = x;
        if (x == furthest) P->stack[w++] = ne;
      }
      P->ns = w;
      for (int j = fi; j < P->ns; j++) index_add(P, j);
    }
  }
  return 1;
}
static void any_other_end(parser *P, int tag) {
  /* the nearest element with this name, unless a special element is above it */
  int i = open_index(P, tag);
  if (i < 0 || i < top_bar(P, SB_SPECIAL)) return;
  implied_end(P, tag);
  while (P->ns > i) pop(P);
}

static int mode_of(parser *P, int tag, int last) {
  switch (tag) {
  case A_td: case A_th: if (!last) return IM_IN_CELL; break;
  case A_tr: return IM_IN_ROW;
  case A_tbody: case A_thead: case A_tfoot: return IM_IN_TBODY;
  case A_caption: return IM_IN_CAPTION;
  case A_colgroup: return IM_IN_COLGROUP;
  case A_table: return IM_IN_TABLE;
  case A_template_: return P->ntm ? P->tmodes[P->ntm - 1] : IM_IN_BODY;
  case A_head: if (!last) return IM_IN_HEAD; break;
  case A_body: return IM_IN_BODY;
  case A_frameset: return IM_IN_FRAMESET;
  case A_html: return P->head ? IM_AFTER_HEAD : IM_BEFORE_HEAD;
  }
  return IM_IN_BODY;
}
/* "Reset the insertion mode appropriately": the highest element on the stack
 * that decides. The bottom entry stands for the context element in a fragment. */
static void reset_mode(parser *P) {
  static const int tags[] = { A_td, A_th, A_tr, A_tbody, A_thead, A_tfoot, A_caption, A_colgroup, A_table, A_template_,
                              A_head, A_body, A_frameset, A_html };
  int best = 0, bt = 0;
  for (unsigned k = 0; k < sizeof tags / sizeof *tags; k++) { int i = open_index(P, tags[k]); if (i > best) { best = i; bt = tags[k]; } }
  if (best > 0) { P->mode = mode_of(P, bt, 0); return; }
  const wnode *n = P->context ? P->context : P->ns ? P->stack[0] : NULL;
  P->mode = n && n->ns == NS_HTML ? mode_of(P, n->tag, 1) : IM_IN_BODY;
}

/* Public identifiers that mean quirks mode: the standard's list (13.2.6.4.1). */
static int quirks_public(const char *id) {
  static const char *whole[] = { "-//w3o//dtd w3 html strict 3.0//en//", "-/w3c/dtd html 4.0 transitional/en", "html" };
  static const char *pre[] = { "+//silmaril//dtd html pro v0r11 19970101//", "-//as//dtd html 3.0 aswedit + extensions//",
    "-//advasoft ltd//dtd html 3.0 aswedit + extensions//", "-//ietf//dtd html 2.0 level 1//", "-//ietf//dtd html 2.0 level 2//",
    "-//ietf//dtd html 2.0 strict level 1//", "-//ietf//dtd html 2.0 strict level 2//", "-//ietf//dtd html 2.0 strict//",
    "-//ietf//dtd html 2.0//", "-//ietf//dtd html 2.1e//", "-//ietf//dtd html 3.0//", "-//ietf//dtd html 3.2 final//",
    "-//ietf//dtd html 3.2//", "-//ietf//dtd html 3//", "-//ietf//dtd html level 0//", "-//ietf//dtd html level 1//",
    "-//ietf//dtd html level 2//", "-//ietf//dtd html level 3//", "-//ietf//dtd html strict level 0//",
    "-//ietf//dtd html strict level 1//", "-//ietf//dtd html strict level 2//", "-//ietf//dtd html strict level 3//",
    "-//ietf//dtd html strict//", "-//ietf//dtd html//", "-//metrius//dtd metrius presentational//",
    "-//microsoft//dtd internet explorer 2.0 html strict//", "-//microsoft//dtd internet explorer 2.0 html//",
    "-//microsoft//dtd internet explorer 2.0 tables//", "-//microsoft//dtd internet explorer 3.0 html strict//",
    "-//microsoft//dtd internet explorer 3.0 html//", "-//microsoft//dtd internet explorer 3.0 tables//",
    "-//netscape comm. corp.//dtd html//", "-//netscape comm. corp.//dtd strict html//",
    "-//o'reilly and associates//dtd html 2.0//", "-//o'reilly and associates//dtd html extended 1.0//",
    "-//o'reilly and associates//dtd html extended relaxed 1.0//", "-//sq//dtd html 2.0 hotmetal + extensions//",
    "-//softquad software//dtd hotmetal pro 6.0::19990601::extensions to html 4.0//",
    "-//softquad//dtd hotmetal pro 4.0::19971010::extensions to html 4.0//", "-//spyglass//dtd html 2.0 extended//",
    "-//sun microsystems corp.//dtd hotjava html//", "-//sun microsystems corp.//dtd hotjava strict html//",
    "-//w3c//dtd html 3 1995-03-24//", "-//w3c//dtd html 3.2 draft//", "-//w3c//dtd html 3.2 final//",
    "-//w3c//dtd html 3.2//", "-//w3c//dtd html 3.2s draft//", "-//w3c//dtd html 4.0 frameset//",
    "-//w3c//dtd html 4.0 transitional//", "-//w3c//dtd html experimental 19960712//",
    "-//w3c//dtd html experimental 970421//", "-//w3c//dtd w3 html//", "-//w3o//dtd w3 html 3.0//",
    "-//webtechs//dtd mozilla html 2.0//", "-//webtechs//dtd mozilla html//" };
  for (unsigned i = 0; i < sizeof whole / sizeof *whole; i++) if (wstrieq(id, whole[i])) return 1;
  for (unsigned i = 0; i < sizeof pre / sizeof *pre; i++) if (wstrnieq(id, pre[i], (int)strlen(pre[i]))) return 1;
  return 0;
}

static void process(parser *P, token *t);
static void process_rules(parser *P, int mode, token *t);

/* Split off leading whitespace of a text token: returns its length. */
static int lead_ws(const token *t) { int i = 0; while (i < t->text.len && is_space((unsigned char)t->text.p[i])) i++; return i; }

static void switch_tokenizer(parser *P, int state, int tag) {
  P->z.state = state;
  P->z.last_name = web_atom_str(tag); P->z.last_len = (int)strlen(P->z.last_name);
}
static void strip_nul(token *t) {
  int k = 0;
  for (int i = 0; i < t->text.len; i++) if (t->text.p[i]) t->text.p[k++] = t->text.p[i];
  t->text.len = k; t->text.p[k] = 0; t->has_nul = 0;
}
static void tm_push(parser *P, int mode) {
  if (P->ntm == P->ctm) { P->ctm = P->ctm ? P->ctm * 2 : 8; P->tmodes = realloc(P->tmodes, sizeof *P->tmodes * (size_t)P->ctm); if (!P->tmodes) abort(); }
  P->tmodes[P->ntm++] = mode;
}

static void generic_raw(parser *P, token *t, int state) {
  insert_element(P, t, NS_HTML);
  switch_tokenizer(P, state, t->tag);
  P->orig_mode = P->mode;
  P->mode = IM_TEXT;
}

static int in_head_start(parser *P, token *t) {
  switch (t->tag) {
  case A_base: case A_basefont: case A_bgsound: case A_link: case A_meta:
    insert_element(P, t, NS_HTML); pop(P);
    if (t->tag == A_base && !P->doc->base) { const char *h = NULL; for (int i = 0; i < t->nattrs; i++) if (t->attrs[i].name == A_href) h = t->attrs[i].value; if (h) P->doc->base = url_resolve(P->doc->url ? P->doc->url : "", h); }
    return 1;
  case A_title: generic_raw(P, t, TS_RCDATA); return 1;
  case A_noscript:
    if (P->doc->noscript) { insert_element(P, t, NS_HTML); P->mode = IM_IN_HEAD_NOSCRIPT; return 1; }   /* scripting off */
    generic_raw(P, t, TS_RAWTEXT); return 1;
  case A_noframes: case A_style: generic_raw(P, t, TS_RAWTEXT); return 1;
  case A_script: generic_raw(P, t, TS_SCRIPT); return 1;
  case A_template_: insert_element(P, t, NS_HTML); afe_marker(P); P->frameset_ok = 0; P->mode = IM_IN_TEMPLATE; tm_push(P, IM_IN_TEMPLATE); return 1;
  }
  return 0;
}

static void end_template(parser *P) {
  if (none_open(P, A_template_)) return;
  implied_end_all(P); pop_until(P, A_template_); afe_clear_to_marker(P);
  if (P->ntm) P->ntm--;
  reset_mode(P);
}
static void close_cell(parser *P) {
  implied_end(P, 0);
  while (P->ns) { wnode *n = pop(P); if (html_is(n, A_td) || html_is(n, A_th)) break; }
  afe_clear_to_marker(P);
  P->mode = IM_IN_ROW;
}
static void clear_to_table_context(parser *P, int kind) {
  for (;;) {
    wnode *c = cur(P);
    if (!c || c->ns != NS_HTML) { if (!c) return; pop(P); continue; }
    if (c->tag == A_html || c->tag == A_template_) return;
    if (kind == 0 && c->tag == A_table) return;
    if (kind == 1 && (c->tag == A_tbody || c->tag == A_tfoot || c->tag == A_thead)) return;
    if (kind == 2 && c->tag == A_tr) return;
    pop(P);
  }
}

static int foreign_breakout(token *t) {
  switch (t->tag) {
  case A_b: case A_big: case A_blockquote: case A_body: case A_br: case A_center: case A_code: case A_dd:
  case A_div: case A_dl: case A_dt: case A_em: case A_embed: case A_h1: case A_h2: case A_h3: case A_h4:
  case A_h5: case A_h6: case A_head: case A_hr: case A_i: case A_img: case A_li: case A_listing: case A_menu:
  case A_meta: case A_nobr: case A_ol: case A_p: case A_pre: case A_ruby: case A_s: case A_small: case A_span:
  case A_strong: case A_strike: case A_sub: case A_sup: case A_table: case A_tt: case A_u: case A_ul: case A_var:
    return 1;
  case A_font:
    for (int i = 0; i < t->nattrs; i++) if (t->attrs[i].name == A_color || t->attrs[i].name == A_face || t->attrs[i].name == A_size) return 1;
  }
  return 0;
}

static void in_body(parser *P, token *t);

static void in_table_anything_else(parser *P, token *t) {
  int save = P->foster;
  P->foster = 1;
  in_body(P, t);
  P->foster = save;
}

static void in_body(parser *P, token *t) {
  if (t->type == TK_TEXT) {
    if (t->has_nul) strip_nul(t);   /* U+0000 is ignored here */
    const char *s = t->text.p; int n = t->text.len;
    if (!n) return;
    reconstruct_afe(P);
    insert_text(P, s, n);
    for (int i = 0; i < n; i++) if (!is_space((unsigned char)s[i])) { P->frameset_ok = 0; break; }
    return;
  }
  if (is_cmt(t)) { insert_comment(P, t, NULL); return; }
  if (t->type == TK_DOCTYPE) return;
  if (t->type == TK_EOF) {
    if (P->ntm) process_rules(P, IM_IN_TEMPLATE, t); else P->stopped = 1;
    return;
  }
  int tag = t->tag;
  if (t->type == TK_START) {
    switch (tag) {
    case A_html:
      if (!none_open(P, A_template_)) return;
      for (int i = 0; i < t->nattrs; i++) if (!dom_attr(P->stack[0], t->attrs[i].name)) dom_set_attr(P->stack[0], t->attrs[i].name, t->attrs[i].value, -1);
      return;
    case A_base: case A_basefont: case A_bgsound: case A_link: case A_meta: case A_noframes: case A_script:
    case A_style: case A_template_: case A_title:
      in_head_start(P, t); return;
    case A_body:
      if (P->ns < 2 || !html_is(P->stack[1], A_body) || !none_open(P, A_template_)) return;
      P->frameset_ok = 0;
      for (int i = 0; i < t->nattrs; i++) if (!dom_attr(P->stack[1], t->attrs[i].name)) dom_set_attr(P->stack[1], t->attrs[i].name, t->attrs[i].value, -1);
      return;
    case A_frameset:
      if (!P->frameset_ok || P->ns < 2 || !html_is(P->stack[1], A_body)) return;
      /* the list of active formatting elements may still point into it: free it when the parse ends */
      orphan(P, P->stack[1]);
      while (P->ns > 1) pop(P);
      insert_element(P, t, NS_HTML);
      P->mode = IM_IN_FRAMESET;
      return;
    case A_address: case A_article: case A_aside: case A_blockquote: case A_center: case A_details:
    case A_dialog: case A_dir: case A_div: case A_dl: case A_fieldset: case A_figcaption: case A_figure:
    case A_footer: case A_header: case A_hgroup: case A_main: case A_menu: case A_nav: case A_ol: case A_p:
    case A_search: case A_section: case A_summary: case A_ul:
      if (in_scope(P, A_p, SC_BUTTON)) close_p(P);
      insert_element(P, t, NS_HTML);
      return;
    case A_h1: case A_h2: case A_h3: case A_h4: case A_h5: case A_h6:
      if (in_scope(P, A_p, SC_BUTTON)) close_p(P);
      if (cur(P) && cur(P)->ns == NS_HTML && is_heading(cur(P)->tag)) pop(P);
      insert_element(P, t, NS_HTML);
      return;
    case A_pre: case A_listing:
      if (in_scope(P, A_p, SC_BUTTON)) close_p(P);
      insert_element(P, t, NS_HTML);
      P->ignore_lf = 1;
      P->frameset_ok = 0;
      return;
    case A_form: {
      int tpl = P->ntm > 0;   /* parsing template contents: the form pointer is left alone */
      if (P->form && !tpl) return;
      if (in_scope(P, A_p, SC_BUTTON)) close_p(P);
      wnode *f = insert_element(P, t, NS_HTML);
      if (!tpl) P->form = f;
      return;
    }
    case A_li: case A_dd: case A_dt:
      P->frameset_ok = 0;
      {   /* an open li (or dd, dt) ends, unless a special element other than address, div and p is above it */
        int i = open_index(P, tag == A_li ? A_li : A_dd);
        if (tag != A_li) { int k = open_index(P, A_dt); if (k > i) i = k; }
        if (i >= 0 && i >= top_bar(P, SB_ITEM)) {
          implied_end(P, P->stack[i]->tag);
          while (P->ns > i) pop(P);
        }
      }
      if (in_scope(P, A_p, SC_BUTTON)) close_p(P);
      insert_element(P, t, NS_HTML);
      return;
    case A_plaintext:
      if (in_scope(P, A_p, SC_BUTTON)) close_p(P);
      insert_element(P, t, NS_HTML);
      P->z.state = TS_PLAINTEXT;
      return;
    case A_button:
      if (in_scope(P, A_button, SC_DEFAULT)) { implied_end(P, 0); pop_until(P, A_button); }
      reconstruct_afe(P);
      insert_element(P, t, NS_HTML);
      P->frameset_ok = 0;
      return;
    case A_a:
      for (int i = P->nafe - 1; i >= 0 && P->afe[i] != MARKER; i--)
        if (html_is(P->afe[i], A_a)) {
          wnode *old = P->afe[i];
          adoption(P, A_a);
          afe_remove(P, old);
          remove_from_stack(P, old);   /* a quick no when the agency took it off already */
          break;
        }
      reconstruct_afe(P);
      afe_push(P, insert_element(P, t, NS_HTML));
      return;
    case A_b: case A_big: case A_code: case A_em: case A_font: case A_i: case A_s: case A_small:
    case A_strike: case A_strong: case A_tt: case A_u:
      reconstruct_afe(P);
      afe_push(P, insert_element(P, t, NS_HTML));
      return;
    case A_nobr:
      reconstruct_afe(P);
      if (in_scope(P, A_nobr, SC_DEFAULT)) { if (!adoption(P, A_nobr)) any_other_end(P, A_nobr); reconstruct_afe(P); }
      afe_push(P, insert_element(P, t, NS_HTML));
      return;
    case A_applet: case A_marquee: case A_object:
      reconstruct_afe(P);
      insert_element(P, t, NS_HTML);
      afe_marker(P);
      P->frameset_ok = 0;
      return;
    case A_table:
      if (!P->doc->quirks && in_scope(P, A_p, SC_BUTTON)) close_p(P);
      insert_element(P, t, NS_HTML);
      P->frameset_ok = 0;
      P->mode = IM_IN_TABLE;
      return;
    case A_area: case A_br: case A_embed: case A_img: case A_keygen: case A_wbr: case A_input: {
      if (tag == A_input) {   /* an <input> ends an open <select> */
        if (html_is(P->context, A_select)) return;
        if (in_scope(P, A_select, SC_DEFAULT)) pop_until(P, A_select);
      }
      reconstruct_afe(P);
      insert_element(P, t, NS_HTML); pop(P);
      int hidden = 0;
      if (tag == A_input) for (int i = 0; i < t->nattrs; i++) if (t->attrs[i].name == A_type && wstrieq(t->attrs[i].value, "hidden")) hidden = 1;
      if (!hidden) P->frameset_ok = 0;
      return;
    }
    case A_param: case A_source: case A_track:
      insert_element(P, t, NS_HTML); pop(P);
      return;
    case A_hr:
      if (in_scope(P, A_p, SC_BUTTON)) close_p(P);
      if (in_scope(P, A_select, SC_DEFAULT)) implied_end(P, 0);
      insert_element(P, t, NS_HTML); pop(P);
      P->frameset_ok = 0;
      return;
    case A_image:
      t->tag = A_img; in_body(P, t); return;
    case A_textarea:
      insert_element(P, t, NS_HTML);
      P->ignore_lf = 1;
      switch_tokenizer(P, TS_RCDATA, A_textarea);
      P->orig_mode = P->mode;
      P->frameset_ok = 0;
      P->mode = IM_TEXT;
      return;
    case A_xmp:
      if (in_scope(P, A_p, SC_BUTTON)) close_p(P);
      reconstruct_afe(P);
      P->frameset_ok = 0;
      generic_raw(P, t, TS_RAWTEXT);
      return;
    case A_iframe: P->frameset_ok = 0; generic_raw(P, t, TS_RAWTEXT); return;
    case A_noscript:
      if (P->doc->noscript) { reconstruct_afe(P); insert_element(P, t, NS_HTML); return; }   /* scripting off: an ordinary element */
      generic_raw(P, t, TS_RAWTEXT); return;
    case A_noembed: generic_raw(P, t, TS_RAWTEXT); return;
    case A_select:
      /* A select has no insertion mode of its own (the standard dropped "in select"):
       * its content is parsed like any other, and a second <select> ends the first. */
      if (html_is(P->context, A_select)) return;
      if (in_scope(P, A_select, SC_DEFAULT)) { pop_until(P, A_select); return; }
      reconstruct_afe(P);
      insert_element(P, t, NS_HTML);
      P->frameset_ok = 0;
      return;
    case A_optgroup: case A_option:
      if (in_scope(P, A_select, SC_DEFAULT)) implied_end(P, tag == A_option ? A_optgroup : 0);
      else if (cur_is(P, A_option)) pop(P);
      reconstruct_afe(P);
      insert_element(P, t, NS_HTML);
      return;
    case A_rb: case A_rtc:
      if (in_scope(P, A_ruby, SC_DEFAULT)) implied_end(P, 0);
      insert_element(P, t, NS_HTML);
      return;
    case A_rp: case A_rt:
      if (in_scope(P, A_ruby, SC_DEFAULT)) implied_end(P, A_rtc);
      insert_element(P, t, NS_HTML);
      return;
    case A_math: case A_svg:
      reconstruct_afe(P);
      insert_element(P, t, tag == A_svg ? NS_SVG : NS_MATHML);
      if (t->self_closing) pop(P);
      return;
    case A_caption: case A_col: case A_colgroup: case A_frame: case A_head: case A_tbody: case A_td:
    case A_tfoot: case A_th: case A_thead: case A_tr:
      return;
    }
    reconstruct_afe(P);
    insert_element(P, t, NS_HTML);
    return;
  }
  /* end tags */
  switch (tag) {
  case A_template_: end_template(P); return;
  case A_body: case A_html:
    if (!in_scope(P, A_body, SC_DEFAULT)) return;
    P->mode = IM_AFTER_BODY;
    if (tag == A_html) process(P, t);
    return;
  case A_address: case A_article: case A_aside: case A_blockquote: case A_button: case A_center:
  case A_details: case A_dialog: case A_dir: case A_div: case A_dl: case A_fieldset: case A_figcaption:
  case A_figure: case A_footer: case A_header: case A_hgroup: case A_listing: case A_main: case A_menu:
  case A_nav: case A_ol: case A_pre: case A_search: case A_section: case A_select: case A_summary: case A_ul:
    if (!in_scope(P, tag, SC_DEFAULT)) return;
    implied_end(P, 0);
    pop_until(P, tag);
    return;
  case A_form: {
    if (P->ntm) {   /* parsing template contents */
      if (!in_scope(P, A_form, SC_DEFAULT)) return;
      implied_end(P, 0); pop_until(P, A_form);
      return;
    }
    wnode *node = P->form;
    P->form = NULL;
    if (!node || !node_in_scope(P, node)) return;
    implied_end(P, 0);
    remove_from_stack(P, node);
    return;
  }
  case A_p:
    if (!in_scope(P, A_p, SC_BUTTON)) insert_html(P, A_p);
    close_p(P);
    return;
  case A_li:
    if (!in_scope(P, A_li, SC_LIST)) return;
    implied_end(P, A_li); pop_until(P, A_li);
    return;
  case A_dd: case A_dt:
    if (!in_scope(P, tag, SC_DEFAULT)) return;
    implied_end(P, tag); pop_until(P, tag);
    return;
  case A_h1: case A_h2: case A_h3: case A_h4: case A_h5: case A_h6:
    if (!heading_in_scope(P)) return;
    implied_end(P, 0); pop_until_heading(P);
    return;
  case A_a: case A_b: case A_big: case A_code: case A_em: case A_font: case A_i: case A_nobr: case A_s:
  case A_small: case A_strike: case A_strong: case A_tt: case A_u:
    if (!adoption(P, tag)) any_other_end(P, tag);
    return;
  case A_applet: case A_marquee: case A_object:
    if (!in_scope(P, tag, SC_DEFAULT)) return;
    implied_end(P, 0); pop_until(P, tag); afe_clear_to_marker(P);
    return;
  case A_br:
    t->type = TK_START; t->nattrs = 0;
    in_body(P, t);
    return;
  }
  any_other_end(P, tag);
}

/* ---------------------------------------------------------- selectedcontent */
/* A <selectedcontent> inside a <select> holds a copy of the chosen option's
 * content. The parser makes the copy when an option is popped off the stack
 * (also at the end of input) and when a <selectedcontent> is inserted. The
 * chosen option is the last one with a "selected" attribute, or else the
 * first one that is not disabled. A select with "multiple" shows nothing. */
static void orphan(parser *P, wnode *n) {
  dom_remove(n);
  if (P->norphans == P->corphans) { P->corphans = P->corphans ? P->corphans * 2 : 4; P->orphans = realloc(P->orphans, sizeof *P->orphans * (size_t)P->corphans); if (!P->orphans) abort(); }
  P->orphans[P->norphans++] = n;
}
/* The select an option or a <selectedcontent> belongs to. The climb stops
 * after WEB_MAX_DEPTH levels, so that it stays cheap on a hostile page. */
static wnode *select_of(const wnode *n, int option) {
  int groups = 0, depth = 0;
  for (wnode *a = n->parent; a && depth < WEB_MAX_DEPTH; a = a->parent, depth++) {
    if (a->type != N_ELEM || a->ns != NS_HTML) continue;
    if (a->tag == A_select) return a;
    if (!option) continue;
    if (a->tag == A_datalist || a->tag == A_hr || a->tag == A_option) return NULL;
    if (a->tag == A_optgroup && groups++) return NULL;
  }
  return NULL;
}
static void sc_note(parser *P, wnode *o) {
  if (dom_attr(o, A_selected)) P->sc_last = o;
  else if (!P->sc_first && !dom_attr(o, A_disabled) && !(html_is(o->parent, A_optgroup) && dom_attr(o->parent, A_disabled))) P->sc_first = o;
}
/* Makes P->sc_* describe sel. A page gets 64 walks over a select; after that
 * (selects nested in each other, taking turns) the copies stop. */
static int sc_state(parser *P, wnode *sel) {
  if (P->sc_select == sel) return 1;
  if (P->selc_scans >= 64) return 0;
  P->selc_scans++;
  P->sc_select = sel; P->sc_node = P->sc_first = P->sc_last = NULL;
  for (wnode *x = dom_next(sel, sel); x; x = dom_next(x, sel)) {
    if (x->type != N_ELEM || x->ns != NS_HTML) continue;
    if (x->tag == P->a_selc) { if (!P->sc_node) P->sc_node = x; }
    else if (x->tag == A_option) sc_note(P, x);
  }
  return 1;
}
static wnode *clone_node(parser *P, const wnode *n) {
  if (n->type == N_ELEM) return clone_element(P, (wnode *)n);
  if (n->type == N_TEXT) return dom_text(P->doc, n->data, n->len);
  wnode *c = dom_new(P->doc, n->type);
  c->data = wstrndup(n->data ? n->data : "", n->len); c->len = n->len; c->caret = n->caret;
  return c;
}
static void sc_fill(parser *P) {
  wnode *dst = P->sc_node, *src = P->sc_last ? P->sc_last : P->sc_first;
  if (!dst || !src || dom_attr(P->sc_select, A_multiple)) return;
  /* copy the option's subtree into a holder first (the option may contain dst); no recursion */
  wnode *hold = dom_element(P->doc, A_div, NS_HTML), *to = hold;
  for (const wnode *x = src->first; x && !over_budget(P); ) {
    wnode *c = clone_node(P, x);
    dom_append(to, c);
    if (x->first) { x = x->first; to = c; continue; }
    while (x != src && !x->next) { x = x->parent; if (x != src) to = to->parent; }
    if (x == src) break;
    x = x->next;
  }
  /* what dst held may be on the stack of open elements: it is set aside and freed when the parse ends */
  while (dst->first) orphan(P, dst->first);
  while (hold->first) dom_append(dst, hold->first);
  dom_free(hold);
}
static void option_popped(parser *P, wnode *o) {
  wnode *sel = select_of(o, 1);
  if (!sel || !sc_state(P, sel)) return;
  sc_note(P, o);
  if ((P->sc_last ? P->sc_last : P->sc_first) == o) sc_fill(P);
}
static void selc_inserted(parser *P, wnode *e) {
  P->selc_seen = 1;
  wnode *sel = select_of(e, 0);
  if (!sel || !sc_state(P, sel)) return;
  if (!P->sc_node) P->sc_node = e;
  if (P->sc_node == e) sc_fill(P);
}

/* --------------------------------------------------------------- dispatcher */
static void process_mode(parser *P, token *t);
static int integration_point(const wnode *n) {
  if (n->ns == NS_HTML) return 1;
  if (n->ns == NS_SVG) return n->tag == A_foreignObject || n->tag == A_desc || n->tag == A_title;
  if (n->tag == A_mi || n->tag == A_mo || n->tag == A_mn || n->tag == A_ms || n->tag == A_mtext) return 1;
  const char *enc = n->tag == A_annotation_xml ? dom_attr(n, A_encoding) : NULL;
  return enc && (wstrieq(enc, "text/html") || wstrieq(enc, "application/xhtml+xml"));
}
/* The rules for foreign content (13.2.6.5). c is the adjusted current node. */
static void foreign(parser *P, token *t, const wnode *c) {
  if (t->type == TK_TEXT) {
    for (int i = 0; i < t->text.len; i++) if (t->text.p[i] && !is_space((unsigned char)t->text.p[i])) { P->frameset_ok = 0; break; }
    if (t->has_nul) {   /* U+0000 becomes U+FFFD here */
      wbuf b = {0};
      put_fix(&b, t->text.p, t->text.p + t->text.len);
      insert_text(P, b.p, b.len);
      wbuf_free(&b);
    } else insert_text(P, t->text.p, t->text.len);
    return;
  }
  if (is_cmt(t)) { insert_comment(P, t, NULL); return; }
  if (t->type == TK_DOCTYPE) return;
  if (t->type == TK_START) {
    if (foreign_breakout(t)) {
      while (P->ns > 1 && !integration_point(cur(P))) pop(P);
      process_mode(P, t);
      return;
    }
    insert_element(P, t, c->ns);
    if (t->self_closing) pop(P);
    return;
  }
  /* an end tag */
  if (t->tag == A_br || t->tag == A_p) {
    while (P->ns > 1 && !integration_point(cur(P))) pop(P);
    process_mode(P, t);
    return;
  }
  if (P->ns == 1) return;   /* a fragment whose context is the foreign element */
  /* the nearest SVG or MathML element with this name (case does not count), if no HTML element is above it */
  int hb = top_bar(P, SB_HTML);
  int i = t->tag < P->nnames ? iv_top(&P->fnames[t->tag]) : -1;
  if (i > hb) { while (P->ns > i) pop(P); return; }
  process_mode(P, t);
}
static void process(parser *P, token *t) {
  wnode *c = cur(P);
  if (P->context && P->ns == 1) c = P->context;   /* the adjusted current node of a fragment */
  if (c && c->ns != NS_HTML && t->type != TK_EOF) {
    int html_point = (c->ns == NS_SVG && (c->tag == A_foreignObject || c->tag == A_desc || c->tag == A_title)) ||
                     (c->ns == NS_MATHML && c->tag == A_annotation_xml && dom_attr(c, A_encoding) &&
                      (wstrieq(dom_attr(c, A_encoding), "text/html") || wstrieq(dom_attr(c, A_encoding), "application/xhtml+xml")));
    int text_point = c->ns == NS_MATHML && (c->tag == A_mi || c->tag == A_mo || c->tag == A_mn || c->tag == A_ms || c->tag == A_mtext);
    int html_rules = 0;
    if (text_point && t->type == TK_START && strcmp(t->name, "mglyph") && strcmp(t->name, "malignmark")) html_rules = 1;
    if (text_point && t->type == TK_TEXT) html_rules = 1;
    if (c->ns == NS_MATHML && c->tag == A_annotation_xml && t->type == TK_START && t->tag == A_svg) html_rules = 1;
    if (html_point && (t->type == TK_START || t->type == TK_TEXT)) html_rules = 1;
    if (!html_rules) { foreign(P, t, c); return; }
  }
  process_mode(P, t);
}
static void process_mode(parser *P, token *t) {
  if (P->mode == IM_IN_BODY) in_body(P, t); else process_rules(P, P->mode, t);
}

/* Drops the leading white space of a text token. */
static void drop_lead(token *t, int w) { memmove(t->text.p, t->text.p + w, (size_t)(t->text.len - w) + 1); t->text.len -= w; }
static int is_table_part(int tag, int with_cells) {
  switch (tag) {
  case A_caption: case A_col: case A_colgroup: case A_tbody: case A_tfoot: case A_thead: case A_tr: return 1;
  case A_td: case A_th: return with_cells;
  }
  return 0;
}

static void process_rules(parser *P, int mode, token *t) {
  int start = t->type == TK_START, end = t->type == TK_END, tag = t->tag;
  switch (mode) {
  case IM_INITIAL:
    if (t->type == TK_TEXT) {
      int w = lead_ws(t);
      if (w == t->text.len) return;
      drop_lead(t, w);
    }
    if (is_cmt(t)) { insert_comment(P, t, P->doc->root); return; }
    if (t->type == TK_DOCTYPE) {
      wnode *d = dom_new(P->doc, N_DOCTYPE);
      wbuf b = {0};
      wbuf_put(&b, t->name, t->namelen);
      if (t->has_public || t->has_system) {
        wbuf_puts(&b, " \""); wbuf_puts(&b, t->public_id ? t->public_id : "");
        wbuf_puts(&b, "\" \""); wbuf_puts(&b, t->system_id ? t->system_id : ""); wbuf_putc(&b, '"');
      }
      d->len = b.len; d->data = wbuf_take(&b);
      dom_append(P->doc->root, d);
      if (t->force_quirks || strcmp(t->name ? t->name : "", "html") ||
          (t->public_id && quirks_public(t->public_id)) ||
          (t->system_id && wstrieq(t->system_id, "http://www.ibm.com/data/dtd/v11/ibmxhtml1-transitional.dtd")) ||
          (!t->has_system && t->public_id && (wstrnieq(t->public_id, "-//w3c//dtd html 4.01 frameset//", 32) || wstrnieq(t->public_id, "-//w3c//dtd html 4.01 transitional//", 36))))
        P->doc->quirks = 1;
      P->mode = IM_BEFORE_HTML;
      return;
    }
    P->doc->quirks = 1;
    P->mode = IM_BEFORE_HTML;
    process(P, t);
    return;
  case IM_BEFORE_HTML:
    if (t->type == TK_DOCTYPE) return;
    if (is_cmt(t)) { insert_comment(P, t, P->doc->root); return; }
    if (t->type == TK_TEXT) {
      int w = lead_ws(t);
      if (w == t->text.len) return;
      drop_lead(t, w);
    }
    if (start && tag == A_html) {
      wnode *h = create_element(P, t, NS_HTML);
      dom_append(P->doc->root, h); push(P, h);
      P->mode = IM_BEFORE_HEAD;
      return;
    }
    if (end && tag != A_head && tag != A_body && tag != A_html && tag != A_br) return;
    { wnode *h = dom_element(P->doc, A_html, NS_HTML); dom_append(P->doc->root, h); push(P, h); }
    P->mode = IM_BEFORE_HEAD;
    process(P, t);
    return;
  case IM_BEFORE_HEAD:
    if (t->type == TK_TEXT) {
      int w = lead_ws(t);
      if (w == t->text.len) return;
      drop_lead(t, w);
    }
    if (is_cmt(t)) { insert_comment(P, t, NULL); return; }
    if (t->type == TK_DOCTYPE) return;
    if (start && tag == A_html) { in_body(P, t); return; }
    if (start && tag == A_head) { P->head = insert_element(P, t, NS_HTML); P->mode = IM_IN_HEAD; return; }
    if (end && tag != A_head && tag != A_body && tag != A_html && tag != A_br) return;
    P->head = insert_html(P, A_head);
    P->mode = IM_IN_HEAD;
    process(P, t);
    return;
  case IM_IN_HEAD:
    if (t->type == TK_TEXT) {
      int w = lead_ws(t);
      insert_text(P, t->text.p, w);
      if (w == t->text.len) return;
      drop_lead(t, w);
    } else if (is_cmt(t)) { insert_comment(P, t, NULL); return; }
    else if (t->type == TK_DOCTYPE) return;
    else if (start) {
      if (tag == A_html) { in_body(P, t); return; }
      if (in_head_start(P, t)) return;
      if (tag == A_head) return;
    } else if (end) {
      if (tag == A_head) { pop(P); P->mode = IM_AFTER_HEAD; return; }
      if (tag == A_template_) { end_template(P); return; }
      if (tag != A_body && tag != A_html && tag != A_br) return;
    }
    pop(P);
    P->mode = IM_AFTER_HEAD;
    process(P, t);
    return;
  case IM_IN_HEAD_NOSCRIPT:   /* only with scripting off */
    if (t->type == TK_DOCTYPE) return;
    if (start && tag == A_html) { in_body(P, t); return; }
    if (end && tag == A_noscript) { pop(P); P->mode = IM_IN_HEAD; return; }
    if (t->type == TK_TEXT) {
      int w = lead_ws(t);
      insert_text(P, t->text.p, w);
      if (w == t->text.len) return;
      drop_lead(t, w);
    } else if (is_cmt(t)) { insert_comment(P, t, NULL); return; }
    else if (start && (tag == A_basefont || tag == A_bgsound || tag == A_link || tag == A_meta || tag == A_noframes || tag == A_style)) { process_rules(P, IM_IN_HEAD, t); return; }
    else if (start && (tag == A_head || tag == A_noscript)) return;
    else if (end && tag != A_br) return;
    pop(P);   /* anything else: the noscript ends here */
    P->mode = IM_IN_HEAD;
    process(P, t);
    return;
  case IM_AFTER_HEAD:
    if (t->type == TK_TEXT) {
      int w = lead_ws(t);
      insert_text(P, t->text.p, w);
      if (w == t->text.len) return;
      drop_lead(t, w);
    } else if (is_cmt(t)) { insert_comment(P, t, NULL); return; }
    else if (t->type == TK_DOCTYPE) return;
    else if (start) {
      if (tag == A_html) { in_body(P, t); return; }
      if (tag == A_body) { insert_element(P, t, NS_HTML); P->frameset_ok = 0; P->mode = IM_IN_BODY; return; }
      if (tag == A_frameset) { insert_element(P, t, NS_HTML); P->mode = IM_IN_FRAMESET; return; }
      switch (tag) {
      case A_base: case A_basefont: case A_bgsound: case A_link: case A_meta: case A_noframes: case A_script:
      case A_style: case A_template_: case A_title:
        if (P->head) push(P, P->head);
        in_head_start(P, t);
        if (P->head) remove_from_stack(P, P->head);
        return;
      case A_head: return;
      }
    } else if (end) {
      if (tag == A_template_) { end_template(P); return; }
      if (tag != A_body && tag != A_html && tag != A_br) return;
    }
    /* a body nobody wrote: nothing so far was body content, so frameset-ok is
     * "ok" again (a <template> in the head turned it off) */
    insert_html(P, A_body);
    P->frameset_ok = 1;
    P->mode = IM_IN_BODY;
    process(P, t);
    return;
  case IM_IN_BODY: in_body(P, t); return;
  case IM_TEXT:
    if (t->type == TK_TEXT) { insert_text(P, t->text.p, t->text.len); return; }
    if (t->type == TK_EOF) { pop(P); P->mode = P->orig_mode; process(P, t); return; }
    if (end) { pop(P); P->mode = P->orig_mode; }
    return;
  case IM_IN_TABLE:
    if (t->type == TK_TEXT && cur(P) && cur(P)->ns == NS_HTML &&
        (cur(P)->tag == A_table || cur(P)->tag == A_tbody || cur(P)->tag == A_tfoot || cur(P)->tag == A_thead || cur(P)->tag == A_tr || cur(P)->tag == A_template_)) {
      P->table_text.len = 0; P->table_text_nonspace = 0;
      P->orig_mode = P->mode;
      P->mode = IM_IN_TABLE_TEXT;
      process(P, t);
      return;
    }
    if (is_cmt(t)) { insert_comment(P, t, NULL); return; }
    if (t->type == TK_DOCTYPE) return;
    if (start) {
      switch (tag) {
      case A_caption: clear_to_table_context(P, 0); afe_marker(P); insert_element(P, t, NS_HTML); P->mode = IM_IN_CAPTION; return;
      case A_colgroup: clear_to_table_context(P, 0); insert_element(P, t, NS_HTML); P->mode = IM_IN_COLGROUP; return;
      case A_col: clear_to_table_context(P, 0); insert_html(P, A_colgroup); P->mode = IM_IN_COLGROUP; process(P, t); return;
      case A_tbody: case A_tfoot: case A_thead: clear_to_table_context(P, 0); insert_element(P, t, NS_HTML); P->mode = IM_IN_TBODY; return;
      case A_td: case A_th: case A_tr: clear_to_table_context(P, 0); insert_html(P, A_tbody); P->mode = IM_IN_TBODY; process(P, t); return;
      case A_table:
        if (!in_scope(P, A_table, SC_TABLE)) return;
        pop_until(P, A_table); reset_mode(P); process(P, t);
        return;
      case A_style: case A_script: case A_template_: in_head_start(P, t); return;
      case A_input: {
        int hidden = 0;
        for (int i = 0; i < t->nattrs; i++) if (t->attrs[i].name == A_type && wstrieq(t->attrs[i].value, "hidden")) hidden = 1;
        if (hidden) { insert_element(P, t, NS_HTML); pop(P); return; }
        break;
      }
      case A_form:
        if (P->form && !P->ntm) return;
        { wnode *f = insert_element(P, t, NS_HTML); if (!P->ntm) P->form = f; }
        pop(P);
        return;
      }
    } else if (end) {
      switch (tag) {
      case A_table:
        if (!in_scope(P, A_table, SC_TABLE)) return;
        pop_until(P, A_table); reset_mode(P);
        return;
      case A_body: case A_caption: case A_col: case A_colgroup: case A_html: case A_tbody: case A_td:
      case A_tfoot: case A_th: case A_thead: case A_tr: return;
      case A_template_: end_template(P); return;
      }
    } else if (t->type == TK_EOF) { in_body(P, t); return; }
    in_table_anything_else(P, t);
    return;
  case IM_IN_TABLE_TEXT:
    if (t->type == TK_TEXT) {
      if (t->has_nul) strip_nul(t);
      wbuf_put(&P->table_text, t->text.p, t->text.len);
      for (int i = 0; i < t->text.len; i++) if (!is_space((unsigned char)t->text.p[i])) P->table_text_nonspace = 1;
      return;
    }
    if (P->table_text.len) {
      if (P->table_text_nonspace) {
        token tt = {0};
        tt.type = TK_TEXT;
        wbuf_put(&tt.text, P->table_text.p, P->table_text.len);
        in_table_anything_else(P, &tt);
        wbuf_free(&tt.text);
      } else insert_text(P, P->table_text.p, P->table_text.len);
      P->table_text.len = 0;
    }
    P->mode = P->orig_mode;
    process(P, t);
    return;
  case IM_IN_CAPTION:
    if ((end && tag == A_caption) || (start && is_table_part(tag, 1)) || (end && tag == A_table)) {
      if (!in_scope(P, A_caption, SC_TABLE)) return;
      implied_end(P, 0); pop_until(P, A_caption); afe_clear_to_marker(P);
      P->mode = IM_IN_TABLE;
      if (!(end && tag == A_caption)) process(P, t);
      return;
    }
    if (end && (tag == A_body || tag == A_html || (is_table_part(tag, 1) && tag != A_caption))) return;
    in_body(P, t);
    return;
  case IM_IN_COLGROUP:
    if (t->type == TK_TEXT) {
      int w = lead_ws(t);
      insert_text(P, t->text.p, w);
      if (w == t->text.len) return;
      drop_lead(t, w);
    } else if (is_cmt(t)) { insert_comment(P, t, NULL); return; }
    else if (t->type == TK_DOCTYPE) return;
    else if (start && tag == A_html) { in_body(P, t); return; }
    else if (start && tag == A_col) { insert_element(P, t, NS_HTML); pop(P); return; }
    else if (end && tag == A_colgroup) { if (cur_is(P, A_colgroup)) { pop(P); P->mode = IM_IN_TABLE; } return; }
    else if (end && tag == A_col) return;
    else if (start && tag == A_template_) { in_head_start(P, t); return; }
    else if (end && tag == A_template_) { end_template(P); return; }
    else if (t->type == TK_EOF) { in_body(P, t); return; }
    if (!cur_is(P, A_colgroup)) return;
    pop(P); P->mode = IM_IN_TABLE; process(P, t);
    return;
  case IM_IN_TBODY:
    if (start && tag == A_tr) { clear_to_table_context(P, 1); insert_element(P, t, NS_HTML); P->mode = IM_IN_ROW; return; }
    if (start && (tag == A_th || tag == A_td)) { clear_to_table_context(P, 1); insert_html(P, A_tr); P->mode = IM_IN_ROW; process(P, t); return; }
    if (end && (tag == A_tbody || tag == A_tfoot || tag == A_thead)) {
      if (!in_scope(P, tag, SC_TABLE)) return;
      clear_to_table_context(P, 1); pop(P); P->mode = IM_IN_TABLE;
      return;
    }
    if ((start && is_table_part(tag, 0) && tag != A_tr) || (end && tag == A_table)) {
      if (!in_scope(P, A_tbody, SC_TABLE) && !in_scope(P, A_thead, SC_TABLE) && !in_scope(P, A_tfoot, SC_TABLE)) return;
      clear_to_table_context(P, 1); pop(P); P->mode = IM_IN_TABLE; process(P, t);
      return;
    }
    if (end && (tag == A_body || tag == A_caption || tag == A_col || tag == A_colgroup || tag == A_html || tag == A_td || tag == A_th || tag == A_tr)) return;
    process_rules(P, IM_IN_TABLE, t);
    return;
  case IM_IN_ROW:
    if (start && (tag == A_th || tag == A_td)) {
      clear_to_table_context(P, 2); insert_element(P, t, NS_HTML); P->mode = IM_IN_CELL; afe_marker(P);
      return;
    }
    if (end && tag == A_tr) {
      if (!in_scope(P, A_tr, SC_TABLE)) return;
      clear_to_table_context(P, 2); pop(P); P->mode = IM_IN_TBODY;
      return;
    }
    if ((start && is_table_part(tag, 0)) || (end && tag == A_table)) {
      if (!in_scope(P, A_tr, SC_TABLE)) return;
      clear_to_table_context(P, 2); pop(P); P->mode = IM_IN_TBODY; process(P, t);
      return;
    }
    if (end && (tag == A_tbody || tag == A_tfoot || tag == A_thead)) {
      if (!in_scope(P, tag, SC_TABLE) || !in_scope(P, A_tr, SC_TABLE)) return;
      clear_to_table_context(P, 2); pop(P); P->mode = IM_IN_TBODY; process(P, t);
      return;
    }
    if (end && (tag == A_body || tag == A_caption || tag == A_col || tag == A_colgroup || tag == A_html || tag == A_td || tag == A_th)) return;
    process_rules(P, IM_IN_TABLE, t);
    return;
  case IM_IN_CELL:
    if (end && (tag == A_td || tag == A_th)) {
      if (!in_scope(P, tag, SC_TABLE)) return;
      implied_end(P, 0); pop_until(P, tag); afe_clear_to_marker(P); P->mode = IM_IN_ROW;
      return;
    }
    if (start && is_table_part(tag, 1)) {
      if (!in_scope(P, A_td, SC_TABLE) && !in_scope(P, A_th, SC_TABLE)) return;
      close_cell(P); process(P, t);
      return;
    }
    if (end && (tag == A_body || tag == A_caption || tag == A_col || tag == A_colgroup || tag == A_html)) return;
    if (end && (tag == A_table || tag == A_tbody || tag == A_tfoot || tag == A_thead || tag == A_tr)) {
      if (!in_scope(P, tag, SC_TABLE)) return;
      close_cell(P); process(P, t);
      return;
    }
    in_body(P, t);
    return;
  case IM_IN_TEMPLATE:
    if (t->type == TK_TEXT || is_cmt(t) || t->type == TK_DOCTYPE) { in_body(P, t); return; }
    if (start) {
      int m = IM_IN_BODY;
      switch (tag) {
      case A_base: case A_basefont: case A_bgsound: case A_link: case A_meta: case A_noframes: case A_script:
      case A_style: case A_template_: case A_title:
        in_head_start(P, t); return;
      case A_caption: case A_colgroup: case A_tbody: case A_tfoot: case A_thead: m = IM_IN_TABLE; break;
      case A_col: m = IM_IN_COLGROUP; break;
      case A_tr: m = IM_IN_TBODY; break;
      case A_td: case A_th: m = IM_IN_ROW; break;
      }
      /* the first tag in a template says how the rest of it is parsed */
      if (P->ntm) P->tmodes[P->ntm - 1] = m;
      P->mode = m;
      process(P, t);
      return;
    }
    if (end) { if (tag == A_template_) end_template(P); return; }
    /* the end of input: every open template ends (a loop: templates nest to any depth) */
    if (none_open(P, A_template_)) { P->stopped = 1; return; }
    while (!none_open(P, A_template_)) {
      pop_until(P, A_template_); afe_clear_to_marker(P);
      if (P->ntm) P->ntm--;
    }
    reset_mode(P);
    process(P, t);
    return;
  case IM_AFTER_BODY:
    if (t->type == TK_TEXT && lead_ws(t) == t->text.len) { in_body(P, t); return; }
    if (is_cmt(t)) { insert_comment(P, t, P->stack[0]); return; }
    if (t->type == TK_DOCTYPE) return;
    if (start && tag == A_html) { in_body(P, t); return; }
    if (end && tag == A_html) { if (!P->context) P->mode = IM_AFTER_AFTER_BODY; return; }
    if (t->type == TK_EOF) { P->stopped = 1; return; }
    P->mode = IM_IN_BODY; process(P, t);
    return;
  case IM_IN_FRAMESET: case IM_AFTER_FRAMESET:
    if (t->type == TK_TEXT) {   /* only the white space counts */
      wbuf ws = {0};
      for (int i = 0; i < t->text.len; i++) if (is_space((unsigned char)t->text.p[i])) wbuf_putc(&ws, t->text.p[i]);
      insert_text(P, ws.p, ws.len); wbuf_free(&ws);
      return;
    }
    if (is_cmt(t)) { insert_comment(P, t, NULL); return; }
    if (t->type == TK_EOF) { P->stopped = 1; return; }
    if (start && tag == A_html) { in_body(P, t); return; }
    if (start && tag == A_noframes) { in_head_start(P, t); return; }
    if (mode == IM_AFTER_FRAMESET) {
      if (end && tag == A_html) P->mode = IM_AFTER_AFTER_FRAMESET;
      return;
    }
    if (start && tag == A_frameset) { insert_element(P, t, NS_HTML); return; }
    if (start && tag == A_frame) { insert_element(P, t, NS_HTML); pop(P); return; }
    if (end && tag == A_frameset) {
      if (P->ns <= 1) return;   /* the root of a fragment stays */
      pop(P);
      if (!P->context && !cur_is(P, A_frameset)) P->mode = IM_AFTER_FRAMESET;
    }
    return;
  case IM_AFTER_AFTER_BODY: case IM_AFTER_AFTER_FRAMESET:
    if (is_cmt(t)) { insert_comment(P, t, P->doc->root); return; }
    if (t->type == TK_DOCTYPE || (start && tag == A_html)) { in_body(P, t); return; }
    if (t->type == TK_EOF) { P->stopped = 1; return; }
    if (mode == IM_AFTER_AFTER_FRAMESET) {
      if (t->type == TK_TEXT) {   /* the white space goes in, the rest is ignored */
        int k = 0;
        for (int i = 0; i < t->text.len; i++) if (is_space((unsigned char)t->text.p[i])) t->text.p[k++] = t->text.p[i];
        t->text.len = k; t->text.p[k] = 0; t->has_nul = 0;
        if (k) in_body(P, t);
      } else if (start && tag == A_noframes) in_head_start(P, t);
      return;
    }
    if (t->type == TK_TEXT && lead_ws(t) == t->text.len) { in_body(P, t); return; }
    P->mode = IM_IN_BODY; process(P, t);
    return;
  }
}

/* The parse ends early, leaving the tree it has, when the program asks it to
 * stop (web_poll_stop: the window is closing, Escape during a load) or when
 * the document reaches PARSE_MAX_NODES. */
static void run(parser *P) {
  P->node_limit = dom_live + PARSE_MAX_NODES;
  while (!P->stopped) {
    if (web_poll_stop() || over_budget(P)) break;   /* web_poll_stop: a long document, the rest of UC.OS gets its turn */
    wnode *c = cur(P);
    if (P->context && P->ns == 1) c = P->context;
    P->z.foreign = c && c->ns != NS_HTML;
    next_token(&P->z);
    token *t = &P->z.t;
    if (P->ignore_lf) {   /* a newline right after <pre>, <listing>, <textarea> */
      P->ignore_lf = 0;
      if (t->type == TK_TEXT && t->text.p[0] == '\n') {
        memmove(t->text.p, t->text.p + 1, (size_t)t->text.len); t->text.len--;
        if (!t->text.len) continue;
      }
    }
    process(P, t);
    if (t->type == TK_EOF) break;
  }
  if (P->selc_seen) while (P->ns) pop(P);   /* the parse stops: an option still open counts as ended */
}
static int cmp_ptr(const void *a, const void *b) {
  const wnode *x = *(wnode *const *)a, *y = *(wnode *const *)b;
  return x < y ? -1 : x > y;
}
static void parser_init(parser *P, wdoc *d, const char *s, int n) {
  P->doc = d;
  P->z.s = P->z.p = s; P->z.e = s + n;
  P->z.xml = d->xml;
  P->a_selc = atom("selectedcontent", 15);
}
static void parser_free(parser *P) {
  for (int i = 0; i < P->ns; i++) P->stack[i]->state &= (unsigned char)~ST_OPEN;
  tok_reset(&P->z.t);
  free(P->z.t.attrs);
  wbuf_free(&P->z.t.text);
  free(P->stack);
  free(P->kbits); free(P->keys);
  for (int k = 0; k < SB_COUNT; k++) free(P->bars[k].v);
  for (int i = 0; i < P->nnames; i++) { free(P->names[i].v); free(P->fnames[i].v); }
  free(P->names); free(P->fnames);
  free(P->afe); free(P->afe_key); free(P->ck); free(P->cc); free(P->lk); free(P->lc);
  free(P->tmodes);
  wbuf_free(&P->table_text);
  /* what was taken out of the tree and not put back since (a node may be listed twice) */
  if (P->norphans > 1) qsort(P->orphans, (size_t)P->norphans, sizeof *P->orphans, cmp_ptr);
  for (int i = 0; i < P->norphans; i++)
    if ((!i || P->orphans[i] != P->orphans[i - 1]) && !P->orphans[i]->parent) dom_free(P->orphans[i]);
  free(P->orphans);
}

wdoc *html_parse(const char *bytes, int len, const char *url, const char *charset) { return html_parse_with(bytes, len, url, charset, 0); }
wdoc *html_parse_with(const char *bytes, int len, const char *url, const char *charset, int flags) {
  int n;
  char *s = decode(bytes, len, charset, &n, 0);
  wdoc *d = calloc(1, sizeof *d);
  if (!d) abort();
  d->noscript = (flags & HTML_NOSCRIPT) != 0;
  d->xml = (flags & HTML_XML) != 0;
  d->url = url ? wstrndup(url, (int)strlen(url)) : NULL;
  d->root = dom_new(d, N_DOC);
  parser P = {0};
  parser_init(&P, d, s, n);
  P.frameset_ok = 1;
  run(&P);
  /* the document always has html, head and body */
  wnode *html = dom_find_tag(d->root, A_html);
  if (!html) { html = dom_element(d, A_html, NS_HTML); dom_append(d->root, html); }
  if (!dom_find_tag(html, A_head)) dom_insert_before(html, dom_element(d, A_head, NS_HTML), html->first);
  if (!dom_find_tag(html, A_body) && !dom_find_tag(html, A_frameset)) dom_append(html, dom_element(d, A_body, NS_HTML));
  wnode *title = dom_find_tag(html, A_title);
  if (title) {
    wbuf b = {0};
    dom_text_content(title, &b);
    /* strip and collapse white space */
    wbuf o = {0};
    int sp = 0;
    for (int i = 0; i < b.len; i++) {
      if (is_space((unsigned char)b.p[i])) { sp = o.len > 0; continue; }
      if (sp) wbuf_putc(&o, ' ');
      sp = 0;
      wbuf_putc(&o, b.p[i]);
    }
    d->title = wbuf_take(&o);
    wbuf_free(&b);
  }
  parser_free(&P);
  free(s);
  return d;
}

void html_parse_fragment(wnode *parent, const char *s, int len) {
  wdoc *d = parent->doc;
  wnode *root = dom_element(d, A_html, NS_HTML);
  /* the input stream: CR LF and a lone CR are LF */
  char *copy = NULL;
  if (len > 0 && memchr(s, '\r', (size_t)len)) {
    copy = malloc((size_t)len);
    if (!copy) abort();
    int k = 0;
    for (int i = 0; i < len; i++) {
      if (s[i] != '\r') { copy[k++] = s[i]; continue; }
      copy[k++] = '\n';
      if (i + 1 < len && s[i + 1] == '\n') i++;
    }
    s = copy; len = k;
  }
  parser P = {0};
  parser_init(&P, d, s, len);
  P.frameset_ok = 0;
  P.context = parent;
  push(&P, root);
  /* No start tag came out of this tokenizer, so no end tag ends the raw text
   * of the context element: "</title>" in a title's innerHTML is text. */
  if (parent->ns == NS_HTML) {
    switch (parent->tag) {
    case A_title: case A_textarea: P.z.state = TS_RCDATA; break;
    case A_noscript: if (!d->noscript) P.z.state = TS_RAWTEXT; break;   /* scripting off: markup */
    case A_style: case A_xmp: case A_iframe: case A_noembed: case A_noframes: P.z.state = TS_RAWTEXT; break;
    case A_script: P.z.state = TS_SCRIPT; break;
    case A_plaintext: P.z.state = TS_PLAINTEXT; break;
    case A_template_: tm_push(&P, IM_IN_TEMPLATE); break;
    }
  }
  for (wnode *f = parent; f; f = f->parent) if (html_is(f, A_form)) { P.form = f; break; }
  reset_mode(&P);
  run(&P);
  while (root->first) dom_append(parent, root->first);
  parser_free(&P);   /* first: it clears marks on the stack, which holds root */
  dom_free(root);
  free(copy);
}
