// SPDX-License-Identifier: GPL-2.0-or-later
/* Strings: UTF-16 code units, flat or as ropes (concatenation trees that are
 * flattened on first use, so building a string in a loop is linear).
 * Atoms: interned strings used as property keys; the table is weak. */
#include "jsi.h"
#include <stdlib.h>
#include <stdio.h>

#define ROPE_MIN 32 /* shorter results are copied flat */

jstr *str_alloc(js_rt *rt, uint32_t len) {
  jstr *s = gc_new(rt, sizeof(jstr) + 2 * (size_t)len, GT_STR);
  s->len = len;
  s->p = (uint16_t *)(s + 1);
  return s;
}

jstr *str_ascii(js_rt *rt, const char *a, size_t n) {
  jstr *s = str_alloc(rt, n);
  for (size_t i = 0; i < n; i++) s->p[i] = (unsigned char)a[i];
  return s;
}

jstr *str_cstr(js_rt *rt, const char *a) { return str_utf8(rt, a, strlen(a)); }

jstr *str_u16(js_rt *rt, const uint16_t *p, size_t n) {
  jstr *s = str_alloc(rt, n);
  if (n) memcpy(s->p, p, 2 * n);
  if (n >= 256) native_work(rt, n >> 6);
  return s;
}

/* Decode one UTF-8 sequence; invalid input gives U+FFFD and consumes one byte. */
static uint32_t utf8_next(const unsigned char *s, size_t n, size_t *i) {
  unsigned c = s[*i];
  if (c < 0x80) { (*i)++; return c; }
  int len; uint32_t cp, min;
  if ((c & 0xe0) == 0xc0) { len = 2; cp = c & 0x1f; min = 0x80; }
  else if ((c & 0xf0) == 0xe0) { len = 3; cp = c & 0x0f; min = 0x800; }
  else if ((c & 0xf8) == 0xf0) { len = 4; cp = c & 0x07; min = 0x10000; }
  else { (*i)++; return 0xfffd; }
  if (*i + len > n) { (*i)++; return 0xfffd; }
  for (int k = 1; k < len; k++) {
    unsigned d = s[*i + k];
    if ((d & 0xc0) != 0x80) { (*i)++; return 0xfffd; }
    cp = (cp << 6) | (d & 0x3f);
  }
  if (cp < min || cp > 0x10ffff || (cp >= 0xd800 && cp <= 0xdfff)) { (*i)++; return 0xfffd; }
  *i += len;
  return cp;
}

jstr *str_utf8(js_rt *rt, const char *a, size_t n) {
  const unsigned char *s = (const unsigned char *)a;
  size_t units = 0, i = 0;
  int ascii = 1;
  for (size_t k = 0; k < n; k++) if (s[k] >= 0x80) { ascii = 0; break; }
  if (ascii) return str_ascii(rt, a, n);
  while (i < n) { uint32_t c = utf8_next(s, n, &i); units += c > 0xffff ? 2 : 1; }
  jstr *r = str_alloc(rt, units);
  i = 0; size_t j = 0;
  while (i < n) {
    uint32_t c = utf8_next(s, n, &i);
    if (c > 0xffff) { c -= 0x10000; r->p[j++] = 0xd800 + (c >> 10); r->p[j++] = 0xdc00 + (c & 0x3ff); }
    else r->p[j++] = c;
  }
  if (n >= 256) native_work(rt, n >> 3);
  return r;
}

char *str_to_utf8(js_rt *rt, jstr *s, size_t *lenp) {
  s = str_flat(rt, s);
  if (s->len >= 256) native_work(rt, s->len >> 3);
  size_t n = 0;
  for (uint32_t i = 0; i < s->len; i++) {
    uint16_t c = s->p[i];
    if (c < 0x80) n += 1;
    else if (c < 0x800) n += 2;
    else if (c >= 0xd800 && c <= 0xdbff && i + 1 < s->len && s->p[i + 1] >= 0xdc00 && s->p[i + 1] <= 0xdfff) { n += 4; i++; }
    else n += 3;
  }
  char *out = malloc(n + 1);
  if (!out) return NULL;
  size_t j = 0;
  for (uint32_t i = 0; i < s->len; i++) {
    uint32_t c = s->p[i];
    if (c >= 0xd800 && c <= 0xdbff && i + 1 < s->len && s->p[i + 1] >= 0xdc00 && s->p[i + 1] <= 0xdfff) {
      c = 0x10000 + ((c - 0xd800) << 10) + (s->p[++i] - 0xdc00);
      out[j++] = 0xf0 | (c >> 18); out[j++] = 0x80 | ((c >> 12) & 0x3f);
      out[j++] = 0x80 | ((c >> 6) & 0x3f); out[j++] = 0x80 | (c & 0x3f);
    } else if (c < 0x80) out[j++] = c;
    else if (c < 0x800) { out[j++] = 0xc0 | (c >> 6); out[j++] = 0x80 | (c & 0x3f); }
    else {
      if (c >= 0xd800 && c <= 0xdfff) c = 0xfffd; /* a lone surrogate has no UTF-8 form */
      out[j++] = 0xe0 | (c >> 12); out[j++] = 0x80 | ((c >> 6) & 0x3f); out[j++] = 0x80 | (c & 0x3f);
    }
  }
  out[j] = 0;
  if (lenp) *lenp = j;
  return out;
}

jstr *str_concat(js_rt *rt, jstr *a, jstr *b) {
  if (!a->len) return b;
  if (!b->len) return a;
  uint32_t n = a->len + b->len;
  if (n >= STR_MAX || n < a->len) { throw_err(rt, E_RANGE, "Invalid string length"); return NULL; }
  if (n < ROPE_MIN) {
    a = str_flat(rt, a); b = str_flat(rt, b);
    jstr *s = str_alloc(rt, n);
    memcpy(s->p, a->p, 2 * a->len);
    memcpy(s->p + a->len, b->p, 2 * b->len);
    return s;
  }
  /* appending a short piece to a rope whose right side is short: merge the
   * two short pieces, which keeps typical s += c loops from making one
   * node per character */
  if ((a->h.flags & SF_ROPE) && b->len < ROPE_MIN) {
    jrope *ra = (jrope *)a;
    jstr *r = ra->r;
    if (!(r->h.flags & SF_ROPE) && r->len + b->len < 256) {
      b = str_flat(rt, b);
      jstr *m = str_alloc(rt, r->len + b->len);
      memcpy(m->p, r->p, 2 * r->len);
      memcpy(m->p + r->len, b->p, 2 * b->len);
      jrope *x = gc_new(rt, sizeof(jrope), GT_STR);
      x->s.h.flags = SF_ROPE; x->s.len = n; x->l = ra->l; x->r = m;
      return &x->s;
    }
  }
  jrope *x = gc_new(rt, sizeof(jrope), GT_STR);
  x->s.h.flags = SF_ROPE;
  x->s.len = n;
  x->l = a; x->r = b;
  return &x->s;
}

jstr *str_flatten(js_rt *rt, jstr *s) {
  jrope *top = (jrope *)s;
  uint16_t *buf = jm_alloc(rt, 2 * (size_t)s->len);
  uint32_t pos = s->len;
  jstr *stk0[64], **stk = stk0;
  uint32_t n = 0, cap = 64;
  stk[n++] = s;
  while (n) {
    jstr *x = stk[--n];
    if (x->h.flags & SF_ROPE) {
      if (n + 2 > cap) {
        jstr **ns = jm_xmalloc(2 * (size_t)cap * sizeof(jstr *));
        memcpy(ns, stk, n * sizeof(jstr *));
        if (stk != stk0) free(stk);
        stk = ns; cap *= 2;
      }
      stk[n++] = ((jrope *)x)->l;
      stk[n++] = ((jrope *)x)->r;
    } else {
      pos -= x->len;
      memcpy(buf + pos, x->p, 2 * (size_t)x->len);
    }
  }
  if (stk != stk0) free(stk);
  native_work(rt, s->len >> 6);
  top->l = top->r = NULL;
  s->p = buf;
  s->h.flags = (s->h.flags & ~SF_ROPE) | SF_EXTBUF;
  return s;
}

jstr *str_sub(js_rt *rt, jstr *s, uint32_t start, uint32_t end) {
  s = str_flat(rt, s);
  if (start == 0 && end == s->len) return s;
  if (end <= start) return ATOM_STR(rt->a_empty);
  return str_u16(rt, s->p + start, end - start);
}

jstr *str_char(js_rt *rt, uint16_t c) {
  if (c < 128) return ATOM_STR(atom_u16(rt, &c, 1));
  return str_u16(rt, &c, 1);
}

int str_eq(js_rt *rt, jstr *a, jstr *b) {
  if (a == b) return 1;
  if (a->len != b->len) return 0;
  if ((a->h.flags & SF_ATOM) && (b->h.flags & SF_ATOM)) return 0;
  a = str_flat(rt, a); b = str_flat(rt, b);
  if (a->hash && b->hash && a->hash != b->hash) return 0;
  if (a->len >= 256) native_work(rt, a->len >> 6);
  return memcmp(a->p, b->p, 2 * (size_t)a->len) == 0;
}

int str_cmp(js_rt *rt, jstr *a, jstr *b) {
  a = str_flat(rt, a); b = str_flat(rt, b);
  uint32_t n = a->len < b->len ? a->len : b->len;
  for (uint32_t i = 0; i < n; i++) if (a->p[i] != b->p[i]) { if (i >= 256) native_work(rt, i >> 4); return a->p[i] < b->p[i] ? -1 : 1; }
  if (n >= 256) native_work(rt, n >> 4);
  return a->len < b->len ? -1 : a->len > b->len;
}

int str_eq_ascii(js_rt *rt, jstr *s, const char *a) {
  size_t n = strlen(a);
  if (s->len != n) return 0;
  s = str_flat(rt, s);
  for (size_t i = 0; i < n; i++) if (s->p[i] != (unsigned char)a[i]) return 0;
  return 1;
}

static uint32_t hash16(const uint16_t *p, size_t n) {
  uint32_t h = 2166136261u;
  for (size_t i = 0; i < n; i++) { h ^= p[i]; h *= 16777619u; }
  return h ? h : 1;
}

uint32_t str_hash(js_rt *rt, jstr *s) {
  if (!s->hash) { s = str_flat(rt, s); s->hash = hash16(s->p, s->len); }
  return s->hash;
}

int str_is_index(js_rt *rt, jstr *s, uint32_t *idx) {
  if (!(s->h.flags & SF_IDXCHK)) {
    s = str_flat(rt, s);
    s->h.flags |= SF_IDXCHK;
    uint32_t n = s->len;
    if (n == 0 || n > 10 || (n > 1 && s->p[0] == '0')) return 0;
    uint64_t v = 0;
    for (uint32_t i = 0; i < n; i++) {
      if (s->p[i] < '0' || s->p[i] > '9') return 0;
      v = v * 10 + (s->p[i] - '0');
    }
    if (v >= 0xffffffffull) return 0;
    s->idx = (uint32_t)v;
    s->h.flags |= SF_ISIDX;
  }
  if (s->h.flags & SF_ISIDX) { *idx = s->idx; return 1; }
  return 0;
}

/* Searches. A short pattern is compared at each start (at most SHORT_PAT
 * characters a start, so a block of starts has a known cost). A longer one
 * uses Knuth, Morris and Pratt: at most two steps per character of the
 * string and of the pattern, whatever the text, where comparing at each
 * start could cost the product of the two lengths. Both poll by the work
 * done. The result is -2 when the poll threw. */
#define SHORT_PAT 64

/* kmp table of the pattern read forwards (rev 0) or backwards (rev 1):
 * t[q] is the length of the longest proper border of its first q + 1 characters */
static uint32_t *kmp_table(js_rt *rt, const uint16_t *p, uint32_t m, int rev) {
  uint32_t *t = jm_xmalloc((size_t)m * sizeof(uint32_t));
#define PAT(j) (rev ? p[m - 1 - (j)] : p[j])
  t[0] = 0;
  uint32_t k = 0;
  for (uint32_t q = 1; q < m; q++) {
    while (k && PAT(k) != PAT(q)) k = t[k - 1];
    if (PAT(k) == PAT(q)) k++;
    t[q] = k;
    if (!(q & 0xffff) && native_poll_n(rt, 4096) < 0) { free(t); return NULL; }
  }
  return t;
}

int64_t str_index_of(js_rt *rt, jstr *s, jstr *pat, uint32_t from) {
  s = str_flat(rt, s); pat = str_flat(rt, pat);
  uint32_t m = pat->len, n = s->len;
  if (m == 0) return from <= n ? from : n;
  if (m > n || from > n - m) return -1;
  const uint16_t *sp = s->p, *pp = pat->p;
  if (m <= SHORT_PAT) {
    uint16_t c0 = pp[0];
    uint32_t i = from, end = n - m + 1;   /* the last start + 1 */
    uint32_t block = 65536 / m;           /* starts between polls: at most 65,536 characters compared */
    while (i < end) {
      uint32_t stop = end - i > block ? i + block : end;
      for (; i < stop; i++)
        if (sp[i] == c0 && memcmp(sp + i, pp, 2 * (size_t)m) == 0) goto found;
      if (i < end && native_poll_n(rt, 4096) < 0) return -2;
    }
  found:
    size_t rest = (size_t)((i - from) % block) * m;   /* characters the last, unpolled block may have compared */
    if (rest >= 256) native_work(rt, rest >> 4);
    return i < end ? (int64_t)i : -1;
  }
  uint32_t *t = kmp_table(rt, pp, m, 0);
  if (!t) return -2;
  uint32_t q = 0;
  int64_t r = -1;
  for (uint32_t i = from; i < n; i++) {
    if (n - i < m - q) break;   /* too few characters left for a match */
    while (q && pp[q] != sp[i]) q = t[q - 1];
    if (pp[q] == sp[i] && ++q == m) { r = (int64_t)i - m + 1; break; }
    if (!((i - from + 1) & 0xffff) && native_poll_n(rt, 8192) < 0) { r = -2; break; }
  }
  free(t);
  native_work(rt, ((size_t)m + n - from) >> 4);
  return r;
}

int64_t str_last_index_of(js_rt *rt, jstr *s, jstr *pat, int64_t from) {
  s = str_flat(rt, s); pat = str_flat(rt, pat);
  uint32_t m = pat->len, n = s->len;
  if (m > n) return -1;
  int64_t start = (int64_t)n - m;
  if (from < start) start = from;
  if (!m) return start;
  const uint16_t *sp = s->p, *pp = pat->p;
  if (m <= SHORT_PAT) {
    int64_t i = start, block = 65536 / m;
    uint16_t c0 = pp[0];
    while (i >= 0) {
      int64_t stop = i >= block ? i - block : -1;
      for (; i > stop; i--)
        if (sp[i] == c0 && memcmp(sp + i, pp, 2 * (size_t)m) == 0) goto found;
      if (i >= 0 && native_poll_n(rt, 4096) < 0) return -2;
    }
  found:
    size_t rest = (size_t)((start - i) % block) * m;
    if (rest >= 256) native_work(rt, rest >> 4);
    return i;
  }
  /* the same search on both strings read backwards, from the last character
   * a match starting at start could end on */
  uint32_t *t = kmp_table(rt, pp, m, 1);
  if (!t) return -2;
  uint32_t q = 0;
  int64_t r = -1, top = start + m - 1;
  for (int64_t i = top; i >= 0; i--) {
    if (i + 1 < (int64_t)(m - q)) break;
    while (q && pp[m - 1 - q] != sp[i]) q = t[q - 1];
    if (pp[m - 1 - q] == sp[i] && ++q == m) { r = i; break; }
    if (!((top - i + 1) & 0xffff) && native_poll_n(rt, 8192) < 0) { r = -2; break; }
  }
  free(t);
  native_work(rt, ((size_t)m + (size_t)(top + 1)) >> 4);
  return r;
}

/* ---- atoms ---- */

static jstr **atom_slot(js_rt *rt, const uint16_t *p, size_t n, uint32_t h) {
  uint32_t mask = rt->atomcap - 1, i = h & mask;
  for (;;) {
    jstr *a = rt->atoms[i];
    if (!a || (a->hash == h && a->len == n && (n == 0 || memcmp(a->p, p, 2 * n) == 0))) return &rt->atoms[i];
    i = (i + 1) & mask;
  }
}

static void atoms_grow(js_rt *rt, uint32_t cap) {
  jstr **old = rt->atoms;
  uint32_t oldcap = rt->atomcap;
  rt->atoms = jm_xcalloc(cap, sizeof(jstr *));
  rt->atomcap = cap;
  for (uint32_t i = 0; i < oldcap; i++) if (old[i]) *atom_slot(rt, old[i]->p, old[i]->len, old[i]->hash) = old[i];
  free(old);
}

jatom atom_u16(js_rt *rt, const uint16_t *p, size_t n) {
  if (rt->natoms * 2 >= rt->atomcap) atoms_grow(rt, rt->atomcap ? rt->atomcap * 2 : 1024);
  uint32_t h = hash16(p, n);
  jstr **slot = atom_slot(rt, p, n, h);
  if (*slot) return &(*slot)->h;
  jstr *s = str_u16(rt, p, n);
  s->hash = h;
  s->h.flags |= SF_ATOM;
  *slot = s;
  rt->natoms++;
  return &s->h;
}

jatom atom_str(js_rt *rt, jstr *s) {
  if (s->h.flags & SF_ATOM) return &s->h;
  s = str_flat(rt, s);
  if (rt->natoms * 2 >= rt->atomcap) atoms_grow(rt, rt->atomcap ? rt->atomcap * 2 : 1024);
  uint32_t h = str_hash(rt, s);
  if (s->len >= 256) native_work(rt, s->len >> 4);
  jstr **slot = atom_slot(rt, s->p, s->len, h);
  if (*slot) return &(*slot)->h;
  /* intern this very string unless it borrows a buffer that is not its own */
  s->h.flags |= SF_ATOM;
  *slot = s;
  rt->natoms++;
  return &s->h;
}

jatom atom_cstr(js_rt *rt, const char *c) {
  uint16_t buf[64];
  size_t n = strlen(c);
  int ascii = 1;
  for (size_t i = 0; i < n; i++) if ((unsigned char)c[i] >= 0x80) ascii = 0;
  if (ascii && n <= 64) {
    for (size_t i = 0; i < n; i++) buf[i] = (unsigned char)c[i];
    return atom_u16(rt, buf, n);
  }
  return atom_str(rt, str_utf8(rt, c, n));
}

jatom atom_index(js_rt *rt, uint32_t i) {
  uint16_t buf[12]; int n = 0; char t[12];
  do { t[n++] = '0' + i % 10; i /= 10; } while (i);
  for (int k = 0; k < n; k++) buf[k] = t[n - 1 - k];
  return atom_u16(rt, buf, n);
}

void atoms_sweep(js_rt *rt) {
  jstr **old = rt->atoms;
  uint32_t cap = rt->atomcap, live = 0;
  for (uint32_t i = 0; i < cap; i++) if (old[i] && old[i]->h.mark) live++;
  uint32_t ncap = 1024;
  while (ncap < live * 4) ncap *= 2;
  rt->atoms = jm_xcalloc(ncap, sizeof(jstr *));
  rt->atomcap = ncap;
  rt->natoms = live;
  for (uint32_t i = 0; i < cap; i++)
    if (old[i] && old[i]->h.mark) *atom_slot(rt, old[i]->p, old[i]->len, old[i]->hash) = old[i];
  free(old);
}

jsym *sym_new(js_rt *rt, jstr *desc) {
  jsym *s = gc_new(rt, sizeof(jsym), GT_SYM);
  s->desc = desc;
  return s;
}

/* ---- numbers as strings ---- */

jstr *int_to_str(js_rt *rt, int64_t v) {
  char buf[24]; int n = 0, neg = v < 0;
  uint64_t u = neg ? (uint64_t)(-(v + 1)) + 1 : (uint64_t)v;
  char t[24];
  do { t[n++] = '0' + u % 10; u /= 10; } while (u);
  int k = 0;
  if (neg) buf[k++] = '-';
  while (n) buf[k++] = t[--n];
  if (k <= 10 && !neg) {
    uint16_t w[12];
    for (int i = 0; i < k; i++) w[i] = buf[i];
    if (k <= 3) return ATOM_STR(atom_u16(rt, w, k)); /* small numbers are common keys */
  }
  return str_ascii(rt, buf, k);
}

jstr *num_to_str(js_rt *rt, double d) {
  if (d >= -9007199254740992.0 && d <= 9007199254740992.0 && d == (double)(int64_t)d) {
    if (d == 0) return ATOM_STR(atom_u16(rt, (const uint16_t *)u"0", 1));
    return int_to_str(rt, (int64_t)d);
  }
  char buf[40];
  num_format(d, buf);
  return str_ascii(rt, buf, strlen(buf));
}

/* ---- string builder ---- */

void sb_init(sb *b) { b->p = NULL; b->n = b->cap = 0; b->oom = 0; }
void sb_free(sb *b) { free(b->p); b->p = NULL; b->n = b->cap = 0; }

static int sb_room(sb *b, uint32_t more) {
  if (b->n + more <= b->cap) return 1;
  if (more > STR_MAX || b->n + more > STR_MAX) { b->oom = 1; return 0; }   /* also keeps nc below from overflowing */
  uint32_t nc = b->cap ? b->cap : 32;
  while (nc < b->n + more) nc *= 2;
  uint16_t *np = realloc(b->p, 2 * (size_t)nc);
  if (!np) { b->oom = 1; return 0; }
  b->p = np; b->cap = nc;
  return 1;
}

void sb_unit(sb *b, uint16_t c) { if (b->n < b->cap || sb_room(b, 1)) b->p[b->n++] = c; }
void sb_putc(sb *b, uint32_t c) {
  if (c > 0xffff) { c -= 0x10000; sb_unit(b, 0xd800 + (c >> 10)); sb_unit(b, 0xdc00 + (c & 0x3ff)); }
  else sb_unit(b, c);
}
void sb_ascii(sb *b, const char *s) { sb_mem(b, s, strlen(s)); }
void sb_mem(sb *b, const char *s, size_t n) {
  if (!sb_room(b, n)) return;
  for (size_t i = 0; i < n; i++) b->p[b->n++] = (unsigned char)s[i];
}
void sb_u16(sb *b, const uint16_t *p, uint32_t n) {
  if (!sb_room(b, n)) return;
  if (n) memcpy(b->p + b->n, p, 2 * (size_t)n);
  b->n += n;
}
void sb_str(js_rt *rt, sb *b, jstr *s) { s = str_flat(rt, s); sb_u16(b, s->p, s->len); }
jstr *sb_done(js_rt *rt, sb *b) {
  if (b->oom) { sb_free(b); throw_err(rt, E_RANGE, "Invalid string length"); return NULL; }
  if (b->n >= 2048) {
    /* a long text keeps the buffer it was built in, cut to size: no second copy */
    size_t bytes = 2 * (size_t)b->n;
    uint16_t *p = realloc(b->p, bytes);
    if (!p) p = b->p;
    jrope *x = gc_new(rt, sizeof(jrope), GT_STR);
    x->s.h.flags = SF_EXTBUF;
    x->s.len = b->n;
    x->s.p = p;
    jm_adopt(rt, bytes);
    native_work(rt, b->n >> 6);
    b->p = NULL; b->n = b->cap = 0;
    return &x->s;
  }
  jstr *s = str_u16(rt, b->p, b->n);
  sb_free(b);
  return s;
}
jstr *sb_take(js_rt *rt, sb *b) {
  jstr *s = str_u16(rt, b->p, b->n);
  sb_free(b);
  return s;
}
int sb_finish(js_rt *rt, sb *b, jsval *out) {
  jstr *s = sb_done(rt, b);
  if (!s) return -1;
  *out = V_STR(s);
  return 0;
}
