// SPDX-License-Identifier: GPL-2.0-or-later
/* Array: constructor and prototype methods. Methods work on any array-like
 * `this`; dense arrays take fast paths. Values that live only in C while a
 * callback runs are kept in rooted arrays. */
#include "jsi.h"
#include <math.h>
#include <stdlib.h>

static int is_dense(jsval v) {
  if (!V_ISOBJ(v)) return 0;
  jobj *a = O(v);
  return a->cls == JC_ARRAY && a->u.arr.dlen == a->u.arr.len && !(a->of & (OF_SPARSE | OF_ARRSLOW | OF_LENRO));
}

static int this_len(js_rt *rt, jsval this_, jobj **o, double *len) {
  *o = to_object(rt, this_);
  if (!*o) return -1;
  if ((*o)->cls == JC_ARRAY) { *len = (*o)->u.arr.len; return 0; }
  jsval l;
  if (get_prop(rt, V_OBJ(*o), rt->a_length, &l) < 0) return -1;
  return to_length(rt, l, len);
}
/* methods that walk the whole array count it toward the script's time slice (js_charge) */
/* The work a method will do on o, charged to the running slice up front.
 * Holes are skipped by reading the keys that exist, so a huge length with
 * few elements costs what its elements cost, not what its length says. */
static inline void charge_len(js_rt *rt, jobj *o, double len) {
  double n = (double)o->sh->n + 16;
  if (o->cls == JC_ARRAY || o->cls == JC_ARGUMENTS) n += o->u.arr.dlen;
  else if (o->cls == JC_STRING) n += S(o->u.prim.v)->len;
  if (len > n) len = n;
  rt->charge += len < 1073741824.0 ? (size_t)len : 1073741824u;
}

static int get_i(js_rt *rt, jobj *o, double i, jsval *out) {
  if (i < 4294967295.0) return get_index(rt, V_OBJ(o), (uint32_t)i, out);
  return get_elem(rt, V_OBJ(o), V_NUM(i), out);
}
static int set_i(js_rt *rt, jobj *o, double i, jsval v) {
  if (i < 4294967295.0) return set_index(rt, V_OBJ(o), (uint32_t)i, v);
  return set_elem(rt, V_OBJ(o), V_NUM(i), v);
}
static int has_i(js_rt *rt, jobj *o, double i) {
  if (o->cls == JC_ARRAY && i < o->u.arr.dlen) {
    if (o->u.arr.v[(uint32_t)i] != V_HOLE) return 1;
  }
  return has_elem(rt, o, V_NUM(i));
}
static int del_i(js_rt *rt, jobj *o, double i) { int r; return del_elem(rt, V_OBJ(o), V_NUM(i), &r); }
static int set_len(js_rt *rt, jobj *o, double len) {
  if (o->cls == JC_ARRAY) {
    if (o->of & (OF_FROZENARR | OF_LENRO)) return THROW_TYPE("Cannot assign to read only property 'length' of object");
    if (!(len >= 0 && len <= 4294967295.0)) return THROW_RANGE("Invalid array length");
    return arr_set_len(rt, o, (uint32_t)len);
  }
  return set_prop(rt, V_OBJ(o), rt->a_length, V_NUM(len));
}

/* ---- holes ----
 * An array with a huge length and few elements must not be walked index by
 * index. When a method meets an index that holds nothing, holes_next gives
 * the next index that may hold something: it reads the keys that exist (of
 * the object and of its prototypes) instead of trying every number.
 *
 * The keys are gathered and sorted once. They stay good while no script
 * code ran (the runtime counts calls into functions; the methods that use
 * this only write behind their own position, so their own writes do not
 * matter), and also while the objects of the chain still have the shapes
 * they had (a callback that leaves the array alone changes nothing). When
 * neither holds they are read again, but only after a few holes were
 * stepped over one by one, so that an array with small gaps pays nothing.
 * A walk whose keys go stale at every step stops sorting and looks for the
 * nearest key each time: that is linear in the number of keys per gap. */
#define HOLES_CHAIN 6
typedef struct holes {
  double *keys; uint32_t n, pos;   /* the indices ahead that exist, in walking order */
  uint32_t misses;                 /* holes stepped over one by one since the keys were last read */
  uint32_t served;                 /* answers the current keys gave */
  uint64_t calls;                  /* rt->script_calls when the keys were gathered */
  struct { jobj *o; shape *sh; uint32_t n, ver; } st[HOLES_CHAIN]; int nst;   /* what the chain looked like then */
  int valid, dir, scan;
} holes;

static int dbl_up(const void *a, const void *b) { double x = *(const double *)a, y = *(const double *)b; return x < y ? -1 : x > y; }
static int dbl_down(const void *a, const void *b) { return dbl_up(b, a); }

/* a property key as an integer index, also past the largest array index */
static int key_index(js_rt *rt, jatom k, double *out) {
  if (!k || ATOM_ISSYM(k)) return 0;
  jstr *s = ATOM_STR(k);
  uint32_t ix;
  if (str_is_index(rt, s, &ix)) { *out = ix; return 1; }
  s = str_flat(rt, s);
  if (s->len < 10 || s->len > 16 || s->p[0] == '0') return 0;
  double d = 0;
  for (uint32_t i = 0; i < s->len; i++) {
    if (s->p[i] < '0' || s->p[i] > '9') return 0;
    d = d * 10 + (s->p[i] - '0');
  }
  if (d > 9007199254740991.0) return 0;
  *out = d;
  return 1;
}

/* Index k holds nothing in o or its prototypes. Returns the next index
 * after it (dir 1) or before it (dir -1) that may hold something, and end
 * when there is none before end. */
static double holes_next(js_rt *rt, holes *h, jobj *o, double k, double end, int dir) {
  double step = k + dir;
  if (dir > 0 ? step >= end : step <= end) return end;
  /* elements kept in a vector, and the characters of a String object: no skipping inside those */
  double dense = 0;
  uint32_t cost = 64;
  for (jobj *p = o; p; p = p->sh->proto) {
    double d = p->cls == JC_ARRAY || p->cls == JC_ARGUMENTS ? p->u.arr.dlen : p->cls == JC_STRING ? S(p->u.prim.v)->len : 0;
    if (d > dense) dense = d;
    cost += p->sh->n;
  }
  if (step < dense) return step;
  int good = h->valid && h->dir == dir;
  if (good && h->calls != rt->script_calls) {
    /* script code ran: the keys are still right if no object of the chain changed its own */
    int i = 0;
    for (jobj *p = o; p && good; p = p->sh->proto, i++)
      good = i < h->nst && h->st[i].o == p && h->st[i].sh == p->sh && h->st[i].n == p->sh->n && h->st[i].ver == p->sh->ver;
    if (good && i != h->nst) good = 0;
  }
  if (!good) {
    if (h->valid && h->served < 2) h->scan = 1;   /* stale before it was of use: do not sort again */
    h->valid = 0;
    if (++h->misses <= cost / 32 + 2) return step;
    if (h->scan) {
      double best = end;
      for (jobj *p = o; p; p = p->sh->proto) {
        shape *s = p->sh;
        for (uint32_t i = 0; i < s->n; i++) {
          double d;
          if (!key_index(rt, s->props[i].key, &d)) continue;
          if (dir > 0 ? d > k && d < best : d < k && d > best) best = d;
        }
      }
      if (dir < 0 && dense - 1 > best) best = dense - 1;
      h->misses = 0;
      return best;
    }
    uint32_t n = 0, cap = 0;
    h->nst = 0;
    for (jobj *p = o; p; p = p->sh->proto) {
      shape *s = p->sh;
      if (h->nst < HOLES_CHAIN) { h->st[h->nst].o = p; h->st[h->nst].sh = s; h->st[h->nst].n = s->n; h->st[h->nst].ver = s->ver; }
      h->nst++;   /* a longer chain never matches: its keys are read again after script code */
      for (uint32_t i = 0; i < s->n; i++) {
        double d;
        if (!key_index(rt, s->props[i].key, &d)) continue;
        if (dir > 0 ? d <= k : d >= k) continue;   /* every key ahead: a later call may ask with another end */
        if (n == cap) { cap = cap ? cap * 2 : 64; h->keys = jm_xrealloc(h->keys, cap * sizeof(double)); }
        h->keys[n++] = d;
      }
    }
    if (n > 1) qsort(h->keys, n, sizeof(double), dir > 0 ? dbl_up : dbl_down);
    h->n = n; h->pos = 0; h->misses = 0; h->served = 0;
    h->calls = rt->script_calls; h->dir = dir; h->valid = 1;
  }
  h->served++;
  double cand = end;
  if (dir > 0) {
    while (h->pos < h->n && h->keys[h->pos] <= k) h->pos++;
    if (h->pos < h->n && h->keys[h->pos] < end) cand = h->keys[h->pos];
  } else {
    while (h->pos < h->n && h->keys[h->pos] >= k) h->pos++;
    if (h->pos < h->n && h->keys[h->pos] > end) cand = h->keys[h->pos];
    if (dense - 1 > cand) cand = dense - 1;
  }
  return cand;
}

static int del_i(js_rt *rt, jobj *o, double i);

/* deletes the elements of o in lo <= index < hi, walking up (dir 1) or down */
static int del_span(js_rt *rt, holes *h, jobj *o, double lo, double hi, int dir) {
  for (double k = dir > 0 ? lo : hi - 1; dir > 0 ? k < hi : k >= lo; k += dir) {
    if (native_poll(rt) < 0) return -1;
    int e = has_i(rt, o, k);
    if (e < 0) return -1;
    if (e) { if (del_i(rt, o, k) < 0) return -1; }
    else k = holes_next(rt, h, o, k, dir > 0 ? hi : lo - 1, dir) - dir;
  }
  return 0;
}

/* A method that may walk holes: its body gets hw, two walkers that are
 * freed when it returns, whichever way it returns. */
#define NATIVE_H(name) \
  static int name##_h(js_rt *rt, jsval this_, int argc, const jsval *argv, jsval *ret, holes *hw); \
  NATIVE(name) { \
    (void)data; \
    holes h[2]; memset(h, 0, sizeof h); \
    int r = name##_h(rt, this_, argc, argv, ret, h); \
    free(h[0].keys); free(h[1].keys); \
    return r; \
  } \
  static int name##_h(js_rt *rt, jsval this_, int argc, const jsval *argv, jsval *ret, holes *hw)

/* A capacity hint for arr_new from a length that may be huge or stale. */
static uint32_t cap_hint(double n) { return n > 0 ? (uint32_t)fmin(n, 1 << 20) : 0; }

/* ---- constructor and statics ---- */

NATIVE(array_ctor) {
  jsval nt = rt->new_target;
  jobj *a;
  if (nt != V_UNDEF && nt != V_OBJ(rt->array_ctor)) {
    a = obj_create_from_ctor(rt, nt, rt->array_proto, JC_ARRAY);
    if (!a) return -1;
  } else a = arr_new(rt, 0);
  if (argc == 1 && V_ISNUM(argv[0])) {
    double d = v_num(argv[0]);
    uint32_t n;
    if (!d_u32(d, &n)) return THROW_RANGE("Invalid array length");
    if (n <= 1u << 20) {
      arr_reserve(rt, a, n);
      for (uint32_t i = 0; i < n; i++) a->u.arr.v[i] = V_HOLE;
      a->u.arr.dlen = n;
    } else a->of |= OF_SPARSE;
    a->u.arr.len = n;
  } else {
    arr_reserve(rt, a, argc);
    for (int i = 0; i < argc; i++) a->u.arr.v[i] = argv[i];
    a->u.arr.len = a->u.arr.dlen = argc;
  }
  *ret = V_OBJ(a);
  return 0;
}

NATIVE(array_is_array) { *ret = V_BOOL(V_ISOBJ(A(0)) && O(A(0))->cls == JC_ARRAY); return 0; }

NATIVE(array_of) {
  *ret = V_OBJ(arr_from(rt, argv, argc));
  return 0;
}

NATIVE(array_from) {
  jsval src = A(0), mapfn = A(1), th = A(2);
  if (mapfn != V_UNDEF && !obj_is_callable(mapfn)) return THROW_TYPE("Array.from: when provided, the second argument must be a function");
  if (V_ISNULLISH(src)) return THROW_TYPE("Array.from requires an array-like object");
  jobj *res = arr_new(rt, 0);
  uint32_t m = TMP_MARK(rt);
  tmp_push(rt, V_OBJ(res));
  jsval itm;
  if (get_prop(rt, src, &rt->s_iterator->h, &itm) < 0) { TMP_RESET(rt, m); return -1; }
  if (!V_ISNULLISH(itm)) {
    jsval it, nx;
    if (get_iterator(rt, src, &it, &nx) < 0) { TMP_RESET(rt, m); return -1; }
    tmp_push(rt, it); tmp_push(rt, nx);
    for (uint32_t k = 0;; k++) {
      jsval v; int done;
      if (native_poll_n(rt, POLL_CALL) < 0) { iter_close(rt, it); TMP_RESET(rt, m); return -1; }
      if (iter_step(rt, it, nx, &v, &done) < 0) { TMP_RESET(rt, m); return -1; }
      if (done) break;
      if (mapfn != V_UNDEF) {
        jsval args[2] = { v, V_NUM(k) };
        tmp_push(rt, v);
        if (vm_call(rt, mapfn, th, 2, args, &v) < 0) { iter_close(rt, it); TMP_RESET(rt, m); return -1; }
        tmp_pop(rt, 1);
      }
      arr_push(rt, res, v);
    }
  } else {
    jobj *o = to_object(rt, src);
    if (!o) { TMP_RESET(rt, m); return -1; }
    tmp_push(rt, V_OBJ(o));
    double len;
    if (this_len(rt, V_OBJ(o), &o, &len) < 0) { TMP_RESET(rt, m); return -1; }
    for (double k = 0; k < len; k++) {
      if (native_poll_n(rt, mapfn != V_UNDEF ? POLL_CALL : 1) < 0) { TMP_RESET(rt, m); return -1; }
      jsval v;
      if (get_i(rt, o, k, &v) < 0) { TMP_RESET(rt, m); return -1; }
      if (mapfn != V_UNDEF) {
        jsval args[2] = { v, V_NUM(k) };
        if (vm_call(rt, mapfn, th, 2, args, &v) < 0) { TMP_RESET(rt, m); return -1; }
      }
      arr_push(rt, res, v);
    }
  }
  TMP_RESET(rt, m);
  *ret = V_OBJ(res);
  return 0;
}

/* ---- mutators ---- */

NATIVE(array_push) {
  if (is_dense(this_) && (O(this_)->of & OF_EXT) && !(O(this_)->of & OF_SEALARR)) {
    jobj *a = O(this_);
    if (arr_reserve(rt, a, a->u.arr.len + argc) < 0) return -1;
    for (int i = 0; i < argc; i++) a->u.arr.v[a->u.arr.dlen++] = argv[i];
    a->u.arr.len = a->u.arr.dlen;
    *ret = V_NUM(a->u.arr.len);
    return 0;
  }
  jobj *o; double len;
  if (this_len(rt, this_, &o, &len) < 0) return -1;
  for (int i = 0; i < argc; i++) if (native_poll(rt) < 0 || set_i(rt, o, len + i, argv[i]) < 0) return -1;
  if (set_len(rt, o, len + argc) < 0) return -1;
  *ret = V_NUM(len + argc);
  return 0;
}

NATIVE(array_pop) {
  if (is_dense(this_) && !(O(this_)->of & OF_SEALARR)) {
    jobj *a = O(this_);
    if (!a->u.arr.len) { *ret = V_UNDEF; return 0; }
    jsval v = a->u.arr.v[--a->u.arr.dlen];
    a->u.arr.len--;
    if (v == V_HOLE) { v = V_UNDEF; }
    *ret = v;
    return 0;
  }
  jobj *o; double len;
  if (this_len(rt, this_, &o, &len) < 0) return -1;
  if (len == 0) { *ret = V_UNDEF; return set_len(rt, o, 0); }
  if (get_i(rt, o, len - 1, ret) < 0 || del_i(rt, o, len - 1) < 0) return -1;
  tmp_push(rt, *ret);   /* a length setter may run script code */
  int e = set_len(rt, o, len - 1);
  tmp_pop(rt, 1);
  return e;
}

NATIVE_H(array_shift) {
  if (is_dense(this_) && !(O(this_)->of & OF_SEALARR)) {
    jobj *a = O(this_);
    if (!a->u.arr.len) { *ret = V_UNDEF; return 0; }
    jsval v = a->u.arr.v[0];
    memmove(a->u.arr.v, a->u.arr.v + 1, (a->u.arr.dlen - 1) * sizeof(jsval));
    if (a->u.arr.dlen >= 256) native_work(rt, a->u.arr.dlen >> 5);   /* a loop of shifts moves the whole array each time */
    a->u.arr.dlen--; a->u.arr.len--;
    *ret = v == V_HOLE ? V_UNDEF : v;
    return 0;
  }
  jobj *o; double len;
  if (this_len(rt, this_, &o, &len) < 0) return -1;
  if (len == 0) { *ret = V_UNDEF; return set_len(rt, o, 0); }
  if (get_i(rt, o, 0, ret) < 0) return -1;
  jsval first = *ret;
  tmp_push(rt, first);
  for (double k = 1; k < len; k++) {
    if (native_poll(rt) < 0) { tmp_pop(rt, 1); return -1; }
    jsval v;
    int h = has_i(rt, o, k);
    if (h < 0) { tmp_pop(rt, 1); return -1; }
    if (h) { if (get_i(rt, o, k, &v) < 0 || set_i(rt, o, k - 1, v) < 0) { tmp_pop(rt, 1); return -1; } }
    else {
      if (del_i(rt, o, k - 1) < 0) { tmp_pop(rt, 1); return -1; }
      /* the rest of a run of holes has nothing to move, and its targets are holes of the same run */
      k = holes_next(rt, &hw[0], o, k, len, 1) - 1;
    }
  }
  int e = del_i(rt, o, len - 1) < 0 ? -1 : set_len(rt, o, len - 1);   /* first stays rooted: a length setter may run script code */
  tmp_pop(rt, 1);
  *ret = first;
  return e;
}

NATIVE_H(array_unshift) {
  if (is_dense(this_) && (O(this_)->of & OF_EXT) && !(O(this_)->of & OF_SEALARR)) {
    jobj *a = O(this_);
    if (arr_reserve(rt, a, a->u.arr.len + argc) < 0) return -1;
    if (a->u.arr.dlen) memmove(a->u.arr.v + argc, a->u.arr.v, a->u.arr.dlen * sizeof(jsval));
    if (a->u.arr.dlen >= 256) native_work(rt, a->u.arr.dlen >> 5);
    for (int i = 0; i < argc; i++) a->u.arr.v[i] = argv[i];
    a->u.arr.dlen += argc; a->u.arr.len += argc;
    *ret = V_NUM(a->u.arr.len);
    return 0;
  }
  jobj *o; double len;
  if (this_len(rt, this_, &o, &len) < 0) return -1;
  for (double k = len; argc && k > 0; k--) {
    if (native_poll(rt) < 0) return -1;
    jsval v;
    double j = k - 1;
    int h = has_i(rt, o, j);
    if (h < 0) return -1;
    if (h) { if (get_i(rt, o, j, &v) < 0 || set_i(rt, o, j + argc, v) < 0) return -1; }
    else {
      /* j down to nx + 1 are holes. Their targets inside the run hold nothing
       * already; the ones above it may hold what was moved up before. */
      double nx = holes_next(rt, &hw[0], o, j, -1, -1);
      double lo = nx + 1 + argc > j + 1 ? nx + 1 + argc : j + 1;
      if (del_span(rt, &hw[1], o, lo, j + argc + 1, -1) < 0) return -1;
      k = nx + 2;
    }
  }
  for (int i = 0; i < argc; i++) if (native_poll(rt) < 0 || set_i(rt, o, i, argv[i]) < 0) return -1;
  *ret = V_NUM(len + argc);
  return set_len(rt, o, len + argc);
}

NATIVE_H(array_splice) {
  jobj *o; double len;
  if (this_len(rt, this_, &o, &len) < 0) return -1; charge_len(rt, o, len);
  double start, del;
  if (to_index_rel(rt, A(0), len, 0, &start) < 0) return -1;
  if (argc == 0) del = 0;
  else if (argc == 1) del = len - start;
  else {
    if (to_integer(rt, A(1), &del) < 0) return -1;
    if (del < 0) del = 0;
    if (del > len - start) del = len - start;
  }
  int ins = argc > 2 ? argc - 2 : 0;
  if (del > 4294967295.0) return THROW_RANGE("Invalid array length");
  jobj *removed = arr_new(rt, cap_hint(del));
  uint32_t m = TMP_MARK(rt);
  tmp_push(rt, V_OBJ(removed));
  /* The conversions above ran script code, which may have changed the
   * array: the fast path is taken only if the length is still the one read. */
  if (is_dense(V_OBJ(o)) && (o->of & OF_EXT) && !(o->of & OF_SEALARR) && (double)o->u.arr.len == len) {
    uint32_t s = (uint32_t)start, d = (uint32_t)del, n = o->u.arr.len;
    if (arr_reserve(rt, removed, d) < 0) { TMP_RESET(rt, m); return -1; }
    for (uint32_t i = 0; i < d; i++) { jsval v = o->u.arr.v[s + i]; removed->u.arr.v[i] = v == V_HOLE ? V_UNDEF : v; }
    removed->u.arr.len = removed->u.arr.dlen = d;
    if (arr_reserve(rt, o, n - d + ins) < 0) { TMP_RESET(rt, m); return -1; }
    if (n - s - d) memmove(o->u.arr.v + s + ins, o->u.arr.v + s + d, (size_t)(n - s - d) * sizeof(jsval));
    for (int i = 0; i < ins; i++) o->u.arr.v[s + i] = argv[2 + i];
    o->u.arr.len = o->u.arr.dlen = n - d + ins;
    TMP_RESET(rt, m);
    *ret = V_OBJ(removed);
    return 0;
  }
  for (double k = 0; k < del; k++) {
    if (native_poll(rt) < 0) { TMP_RESET(rt, m); return -1; }
    int h = has_i(rt, o, start + k);
    if (h < 0) { TMP_RESET(rt, m); return -1; }
    if (h) {
      jsval v;
      if (get_i(rt, o, start + k, &v) < 0) { TMP_RESET(rt, m); return -1; }
      if (arr_define_index(rt, removed, (uint32_t)k, v) < 0) { TMP_RESET(rt, m); return -1; }
    } else k = holes_next(rt, &hw[0], o, start + k, start + del, 1) - start - 1;
  }
  arr_set_len(rt, removed, (uint32_t)del);
  hw[0].valid = 0;
  if (ins < del) {
    double d = del - ins;   /* elements move down by d */
    for (double src = start + del; src < len; src++) {
      if (native_poll(rt) < 0) { TMP_RESET(rt, m); return -1; }
      jsval v;
      int h = has_i(rt, o, src);
      if (h < 0) { TMP_RESET(rt, m); return -1; }
      if (h) { if (get_i(rt, o, src, &v) < 0 || set_i(rt, o, src - d, v) < 0) { TMP_RESET(rt, m); return -1; } }
      else {
        /* src up to nx - 1 are holes: of their targets only those below the run can hold something */
        double nx = holes_next(rt, &hw[0], o, src, len, 1);
        double hi = nx - d < src ? nx - d : src;
        if (del_span(rt, &hw[1], o, src - d, hi, 1) < 0) { TMP_RESET(rt, m); return -1; }
        src = nx - 1;
      }
    }
    holes top; memset(&top, 0, sizeof top);
    int e = del_span(rt, &top, o, len - d, len, -1);
    free(top.keys);
    if (e < 0) { TMP_RESET(rt, m); return -1; }
  } else if (ins > del) {
    double d = ins - del;   /* elements move up by d */
    for (double src = len - 1; src >= start + del; src--) {
      if (native_poll(rt) < 0) { TMP_RESET(rt, m); return -1; }
      jsval v;
      int h = has_i(rt, o, src);
      if (h < 0) { TMP_RESET(rt, m); return -1; }
      if (h) { if (get_i(rt, o, src, &v) < 0 || set_i(rt, o, src + d, v) < 0) { TMP_RESET(rt, m); return -1; } }
      else {
        double nx = holes_next(rt, &hw[0], o, src, start + del - 1, -1);
        double lo = nx + 1 + d > src + 1 ? nx + 1 + d : src + 1;
        if (del_span(rt, &hw[1], o, lo, src + d + 1, -1) < 0) { TMP_RESET(rt, m); return -1; }
        src = nx + 1;
      }
    }
  }
  for (int i = 0; i < ins; i++) if (native_poll(rt) < 0 || set_i(rt, o, start + i, argv[2 + i]) < 0) { TMP_RESET(rt, m); return -1; }
  int e = set_len(rt, o, len - del + ins);   /* removed stays rooted: a length setter may run script code */
  TMP_RESET(rt, m);
  if (e < 0) return -1;
  *ret = V_OBJ(removed);
  return 0;
}

NATIVE_H(array_reverse) {
  jobj *o; double len;
  if (this_len(rt, this_, &o, &len) < 0) return -1; charge_len(rt, o, len);
  if (is_dense(V_OBJ(o)) && !(o->of & OF_FROZENARR)) {
    jsval *v = o->u.arr.v;
    for (uint32_t i = 0, j = o->u.arr.len; i + 1 < j; i++, j--) { jsval t = v[i]; v[i] = v[j - 1]; v[j - 1] = t; }
    *ret = V_OBJ(o);
    return 0;
  }
  for (double lo = 0, hi = len - 1; lo < hi; lo++, hi--) {
    if (native_poll(rt) < 0) return -1;
    jsval a = V_UNDEF, b = V_UNDEF;
    int ha = has_i(rt, o, lo), hb = has_i(rt, o, hi);
    if (ha < 0 || hb < 0) return -1;
    if (!ha && !hb) {
      /* two holes: go on at the next pair that has an element at either end */
      double a = holes_next(rt, &hw[0], o, lo, hi, 1), b = len - 1 - holes_next(rt, &hw[1], o, hi, lo, -1);
      double nlo = a < b ? a : b;
      lo = nlo - 1; hi = len - 1 - nlo + 1;
      continue;
    }
    /* a getter or setter may run script code: both values stay rooted until they are stored */
    uint32_t m = TMP_MARK(rt);
    int e = 0;
    if (ha) { e = get_i(rt, o, lo, &a); if (!e) tmp_push(rt, a); }
    if (!e && hb) { e = get_i(rt, o, hi, &b); if (!e) tmp_push(rt, b); }
    if (!e) e = hb ? set_i(rt, o, lo, b) : del_i(rt, o, lo);
    if (!e) e = ha ? set_i(rt, o, hi, a) : del_i(rt, o, hi);
    TMP_RESET(rt, m);
    if (e < 0) return -1;
  }
  *ret = V_OBJ(o);
  return 0;
}

NATIVE(array_fill) {
  jobj *o; double len, s, e;
  if (this_len(rt, this_, &o, &len) < 0) return -1; charge_len(rt, o, len);
  if (to_index_rel(rt, A(1), len, 0, &s) < 0 || to_index_rel(rt, A(2), len, len, &e) < 0) return -1;
  for (double k = s; k < e; k++) if (native_poll(rt) < 0 || set_i(rt, o, k, A(0)) < 0) return -1;
  *ret = V_OBJ(o);
  return 0;
}

NATIVE_H(array_copy_within) {
  jobj *o; double len, t, s, e;
  if (this_len(rt, this_, &o, &len) < 0) return -1; charge_len(rt, o, len);
  if (to_index_rel(rt, A(0), len, 0, &t) < 0 || to_index_rel(rt, A(1), len, 0, &s) < 0 || to_index_rel(rt, A(2), len, len, &e) < 0) return -1;
  double cnt = fmin(e - s, len - t);
  int dir = 1;
  if (s < t && t < s + cnt) { dir = -1; s += cnt - 1; t += cnt - 1; }
  for (; cnt > 0; cnt--, s += dir, t += dir) {
    if (native_poll(rt) < 0) return -1;
    jsval v;
    int h = has_i(rt, o, s);
    if (h < 0) return -1;
    if (h) { if (get_i(rt, o, s, &v) < 0 || set_i(rt, o, t, v) < 0) return -1; }
    else {
      /* a run of holes in the source: the same run of the target is emptied */
      double nx = holes_next(rt, &hw[0], o, s, s + dir * cnt, dir);
      double run = dir > 0 ? nx - s : s - nx;
      if (dir > 0 ? del_span(rt, &hw[1], o, t, t + run, 1) < 0 : del_span(rt, &hw[1], o, t - run + 1, t + 1, -1) < 0) return -1;
      cnt -= run - 1; s += dir * (run - 1); t += dir * (run - 1);
    }
  }
  *ret = V_OBJ(o);
  return 0;
}

/* ---- accessors ---- */

NATIVE_H(array_slice) {
  jobj *o; double len, s, e;
  if (this_len(rt, this_, &o, &len) < 0) return -1; charge_len(rt, o, len);
  if (to_index_rel(rt, A(0), len, 0, &s) < 0 || to_index_rel(rt, A(1), len, len, &e) < 0) return -1;
  if (e - s > 4294967295.0) return THROW_RANGE("Invalid array length");
  uint32_t n = e > s ? (uint32_t)(e - s) : 0;
  if (!n) { *ret = V_OBJ(arr_new(rt, 0)); return 0; }
  /* the conversions may have shrunk the array: copy only what is still there */
  if (is_dense(V_OBJ(o)) && e <= (double)o->u.arr.len) { *ret = V_OBJ(arr_from(rt, o->u.arr.v + (uint32_t)s, n)); return 0; }
  jobj *res = arr_new(rt, 0);
  tmp_push(rt, V_OBJ(res));
  for (double i = 0; i < n; i++) {
    if (native_poll(rt) < 0) { tmp_pop(rt, 1); return -1; }
    int h = has_i(rt, o, s + i);
    if (h < 0) { tmp_pop(rt, 1); return -1; }
    if (!h) { i = holes_next(rt, &hw[0], o, s + i, s + n, 1) - s - 1; continue; }
    jsval v;
    if (get_i(rt, o, s + i, &v) < 0 || arr_define_index(rt, res, (uint32_t)i, v) < 0) { tmp_pop(rt, 1); return -1; }
  }
  if (arr_set_len(rt, res, n) < 0) { tmp_pop(rt, 1); return -1; }
  tmp_pop(rt, 1);
  *ret = V_OBJ(res);
  return 0;
}

static int spreadable(js_rt *rt, jsval v) {
  if (!V_ISOBJ(v)) return 0;
  jsval s;
  if (get_prop(rt, v, &rt->s_isConcatSpreadable->h, &s) < 0) return -1;
  if (s != V_UNDEF) return to_bool(s);
  return O(v)->cls == JC_ARRAY;
}

NATIVE_H(array_concat) {
  jobj *o = to_object(rt, this_);
  if (!o) return -1;
  jobj *res = arr_new(rt, 0);
  uint32_t m = TMP_MARK(rt);
  tmp_push(rt, V_OBJ(res));
  for (int i = -1; i < argc; i++) {
    jsval e = i < 0 ? V_OBJ(o) : argv[i];
    int sp = spreadable(rt, e);
    if (sp < 0) { TMP_RESET(rt, m); return -1; }
    if (!sp) {
      if (arr_push(rt, res, e) < 0) { TMP_RESET(rt, m); return -1; }
      continue;
    }
    if (is_dense(e)) {
      jobj *a = O(e);
      uint32_t base = res->u.arr.len, n = a->u.arr.len;
      if ((double)base + n > 4294967295.0) { TMP_RESET(rt, m); return THROW_RANGE("Invalid array length"); }
      if (native_poll_n(rt, n / 16 + 1) < 0) { TMP_RESET(rt, m); return -1; }
      if (res->u.arr.dlen == base) {   /* the result is dense so far: the elements follow, holes and all */
        if (arr_reserve(rt, res, base + n) < 0) { TMP_RESET(rt, m); return -1; }
        for (uint32_t k = 0; k < n; k++) if (arr_push(rt, res, a->u.arr.v[k]) < 0) { TMP_RESET(rt, m); return -1; }
      } else {   /* after a long sparse length: each element is defined at its index, holes stay holes */
        for (uint32_t k = 0; k < n; k++)
          if (a->u.arr.v[k] != V_HOLE && arr_define_index(rt, res, base + k, a->u.arr.v[k]) < 0) { TMP_RESET(rt, m); return -1; }
        if (arr_set_len(rt, res, base + n) < 0) { TMP_RESET(rt, m); return -1; }
      }
      continue;
    }
    jobj *eo; double len;
    if (this_len(rt, e, &eo, &len) < 0) { TMP_RESET(rt, m); return -1; }
    charge_len(rt, eo, len);
    hw[0].valid = 0; hw[0].misses = 0;   /* another object: its keys are not the last one's */
    uint32_t base = res->u.arr.len;
    if (base + len > 4294967295.0) { TMP_RESET(rt, m); return THROW_RANGE("Invalid array length"); }
    for (double k = 0; k < len; k++) {
      if (native_poll(rt) < 0) { TMP_RESET(rt, m); return -1; }
      int h = has_i(rt, eo, k);
      if (h < 0) { TMP_RESET(rt, m); return -1; }
      if (!h) { k = holes_next(rt, &hw[0], eo, k, len, 1) - 1; continue; }
      jsval v = V_HOLE;
      if (get_i(rt, eo, k, &v) < 0) { TMP_RESET(rt, m); return -1; }
      if (v != V_HOLE && arr_define_index(rt, res, base + (uint32_t)k, v) < 0) { TMP_RESET(rt, m); return -1; }
    }
    arr_set_len(rt, res, base + (uint32_t)len);
  }
  TMP_RESET(rt, m);
  *ret = V_OBJ(res);
  return 0;
}

NATIVE_H(array_join) {
  jobj *o; double len;
  if (this_len(rt, this_, &o, &len) < 0) return -1; charge_len(rt, o, len);
  jstr *sep = NULL;
  if (A(0) != V_UNDEF) { sep = to_string(rt, A(0)); if (!sep) return -1; }
  for (int i = 0; i < rt->njoining; i++) if (rt->joining[i] == o) { *ret = V_STR(ATOM_STR(rt->a_empty)); return 0; }
  if (rt->njoining >= MAX_NATIVE_DEPTH) return THROW_RANGE("Maximum call stack size exceeded");
  int depth = rt->njoining;
  rt->joining[rt->njoining++] = o;
  uint32_t m = TMP_MARK(rt);
  if (sep) tmp_push(rt, V_STR(sep));
  uint32_t seplen = sep ? sep->len : 1;
  sb b; sb_init(&b);
  int err = 0;
  for (double k = 0; k < len; k++) {
    if (b.oom) break;   /* past the longest string: stop now, not after len rounds */
    if (native_poll(rt) < 0) { err = 1; break; }
    if (k > 0) { if (sep) sb_str(rt, &b, sep); else sb_unit(&b, ','); }
    jsval v;
    if (!(o->cls == JC_ARRAY && k < o->u.arr.dlen && o->u.arr.v[(uint32_t)k] != V_HOLE)) {
      int h = has_i(rt, o, k);
      if (h < 0) { err = 1; break; }
      if (!h) {
        /* a run of holes: nothing but the separators between them */
        double nx = holes_next(rt, &hw[0], o, k, len, 1);
        double seps = seplen ? nx - k - 1 : 0;
        if (seps * seplen + b.n > STR_MAX) { b.oom = 1; break; }
        for (; seps > 0 && !err; seps--) {
          if (native_poll(rt) < 0) err = 1;
          else if (sep) sb_str(rt, &b, sep); else sb_unit(&b, ',');
        }
        if (err) break;
        k = nx - 1;
        continue;
      }
    }
    if (get_i(rt, o, k, &v) < 0) { err = 1; break; }
    if (V_ISNULLISH(v)) continue;
    if (!V_ISSTR(v)) {
      jstr *s = to_string(rt, v);
      if (!s) { err = 1; break; }
      v = V_STR(s);
    }
    if (S(v)->len > 256 && native_poll_n(rt, S(v)->len / 16) < 0) { err = 1; break; }
    sb_str(rt, &b, S(v));
  }
  rt->njoining = depth;
  TMP_RESET(rt, m);
  if (err) { sb_free(&b); return -1; }
  if (b.oom) { sb_free(&b); return THROW_RANGE("Invalid string length"); }
  *ret = V_STR(sb_done(rt, &b));
  return 0;
}

NATIVE(array_to_string) {
  jsval j;
  if (get_prop(rt, this_, rt->a_join, &j) < 0) return -1;
  if (obj_is_callable(j)) return vm_call(rt, j, this_, 0, NULL, ret);
  /* no join: Object.prototype.toString, on this value */
  if (get_prop(rt, V_OBJ(rt->object_proto), rt->a_toString, &j) < 0) return -1;
  return vm_call(rt, j, this_, 0, NULL, ret);
}

NATIVE_H(array_index_of) {
  jobj *o; double len, k;
  if (this_len(rt, this_, &o, &len) < 0) return -1; charge_len(rt, o, len);
  if (to_index_rel(rt, A(1), len, 0, &k) < 0) return -1;
  jsval x = A(0);
  if (is_dense(V_OBJ(o))) {
    for (uint32_t i = (uint32_t)k; i < o->u.arr.len; i++) {
      if (POLL_CHARS(rt, i)) return -1;
      if (o->u.arr.v[i] != V_HOLE && strict_eq(rt, o->u.arr.v[i], x)) { *ret = V_NUM(i); return 0; }
    }
    *ret = V_NUM(-1);
    return 0;
  }
  for (; k < len; k++) {
    if (native_poll(rt) < 0) return -1;
    int h = has_i(rt, o, k);
    if (h < 0) return -1;
    if (!h) { k = holes_next(rt, &hw[0], o, k, len, 1) - 1; continue; }
    jsval v;
    if (get_i(rt, o, k, &v) < 0) return -1;
    if (strict_eq(rt, v, x)) { *ret = V_NUM(k); return 0; }
  }
  *ret = V_NUM(-1);
  return 0;
}

NATIVE_H(array_last_index_of) {
  jobj *o; double len, k;
  if (this_len(rt, this_, &o, &len) < 0) return -1; charge_len(rt, o, len);
  if (argc > 1) {
    if (to_integer(rt, A(1), &k) < 0) return -1;
    if (k < 0) k += len; else if (k > len - 1) k = len - 1;
  } else k = len - 1;
  for (; k >= 0; k--) {
    if (native_poll(rt) < 0) return -1;
    int h = has_i(rt, o, k);
    if (h < 0) return -1;
    if (!h) { k = holes_next(rt, &hw[0], o, k, -1, -1) + 1; continue; }
    jsval v;
    if (get_i(rt, o, k, &v) < 0) return -1;
    if (strict_eq(rt, v, A(0))) { *ret = V_NUM(k); return 0; }
  }
  *ret = V_NUM(-1);
  return 0;
}

NATIVE_H(array_includes) {
  jobj *o; double len, k;
  if (this_len(rt, this_, &o, &len) < 0) return -1; charge_len(rt, o, len);
  if (to_index_rel(rt, A(1), len, 0, &k) < 0) return -1;
  for (; k < len; k++) {
    if (native_poll(rt) < 0) return -1;
    jsval v;
    if (!(o->cls == JC_ARRAY && k < o->u.arr.dlen && o->u.arr.v[(uint32_t)k] != V_HOLE)) {
      int h = has_i(rt, o, k);
      if (h < 0) return -1;
      if (!h) {
        /* a hole reads as undefined, and so does every hole after it */
        if (A(0) == V_UNDEF) { *ret = V_TRUE; return 0; }
        k = holes_next(rt, &hw[0], o, k, len, 1) - 1;
        continue;
      }
    }
    if (get_i(rt, o, k, &v) < 0) return -1;
    if (same_value_zero(rt, v, A(0))) { *ret = V_TRUE; return 0; }
  }
  *ret = V_FALSE;
  return 0;
}

NATIVE(array_at) {
  jobj *o; double len, k;
  if (this_len(rt, this_, &o, &len) < 0) return -1;
  if (to_integer(rt, A(0), &k) < 0) return -1;
  if (k < 0) k += len;
  if (k < 0 || k >= len) { *ret = V_UNDEF; return 0; }
  return get_i(rt, o, k, ret);
}

/* ---- iteration with callbacks ---- */

enum { IT_FOREACH, IT_MAP, IT_FILTER, IT_SOME, IT_EVERY, IT_FIND, IT_FINDINDEX, IT_FINDLAST, IT_FINDLASTINDEX };

static int iterate_h(js_rt *rt, jsval this_, int argc, const jsval *argv, jsval *ret, int kind, holes *hw) {
  jobj *o; double len;
  if (this_len(rt, this_, &o, &len) < 0) return -1;
  jsval fn = A(0), th = A(1);
  if (!obj_is_callable(fn)) return THROW_TYPE("%s is not a function", typeof_str(fn));
  uint32_t m = TMP_MARK(rt);
  tmp_push(rt, V_OBJ(o));
  jobj *res = NULL;
  if (kind == IT_MAP && len > 4294967295.0) { TMP_RESET(rt, m); return THROW_RANGE("Invalid array length"); }
  if (kind == IT_MAP) { res = arr_new(rt, cap_hint(len)); tmp_push(rt, V_OBJ(res)); }   /* grows past that if needed */
  if (kind == IT_FILTER) { res = arr_new(rt, 0); tmp_push(rt, V_OBJ(res)); }
  int back = kind == IT_FINDLAST || kind == IT_FINDLASTINDEX;
  int skip_holes = kind <= IT_EVERY;
  for (double i = back ? len - 1 : 0; back ? i >= 0 : i < len; i += back ? -1 : 1) {
    if (native_poll_n(rt, POLL_CALL) < 0) goto fail;
    jsval v;
    if (skip_holes) {
      if (o->cls == JC_ARRAY && i < o->u.arr.dlen && o->u.arr.v[(uint32_t)i] != V_HOLE) v = o->u.arr.v[(uint32_t)i];
      else {
        int h = has_i(rt, o, i);
        if (h < 0) goto fail;
        if (!h) { i = holes_next(rt, hw, o, i, len, 1) - 1; continue; }
        if (get_i(rt, o, i, &v) < 0) goto fail;
      }
    } else if (get_i(rt, o, i, &v) < 0) goto fail;
    jsval args[3] = { v, V_NUM(i), V_OBJ(o) }, r;
    tmp_push(rt, v);
    if (vm_call(rt, fn, th, 3, args, &r) < 0) goto fail;
    tmp_pop(rt, 1);
    switch (kind) {
    case IT_MAP:
      if (arr_define_index(rt, res, (uint32_t)i, r) < 0) goto fail;
      break;
    case IT_FILTER: if (to_bool(r)) arr_push(rt, res, v); break;
    case IT_SOME: if (to_bool(r)) { *ret = V_TRUE; TMP_RESET(rt, m); return 0; } break;
    case IT_EVERY: if (!to_bool(r)) { *ret = V_FALSE; TMP_RESET(rt, m); return 0; } break;
    case IT_FIND: case IT_FINDLAST: if (to_bool(r)) { *ret = v; TMP_RESET(rt, m); return 0; } break;
    case IT_FINDINDEX: case IT_FINDLASTINDEX: if (to_bool(r)) { *ret = V_NUM(i); TMP_RESET(rt, m); return 0; } break;
    }
  }
  TMP_RESET(rt, m);
  switch (kind) {
  case IT_MAP: arr_set_len(rt, res, (uint32_t)len); *ret = V_OBJ(res); break;
  case IT_FILTER: *ret = V_OBJ(res); break;
  case IT_SOME: *ret = V_FALSE; break;
  case IT_EVERY: *ret = V_TRUE; break;
  case IT_FINDINDEX: case IT_FINDLASTINDEX: *ret = V_NUM(-1); break;
  default: *ret = V_UNDEF;
  }
  return 0;
fail:
  TMP_RESET(rt, m);
  return -1;
}
static int iterate(js_rt *rt, jsval this_, int argc, const jsval *argv, jsval *ret, int kind) {
  holes h; memset(&h, 0, sizeof h);
  int r = iterate_h(rt, this_, argc, argv, ret, kind, &h);
  free(h.keys);
  return r;
}

NATIVE(array_for_each) { return iterate(rt, this_, argc, argv, ret, IT_FOREACH); }
NATIVE(array_map) { return iterate(rt, this_, argc, argv, ret, IT_MAP); }
NATIVE(array_filter) { return iterate(rt, this_, argc, argv, ret, IT_FILTER); }
NATIVE(array_some) { return iterate(rt, this_, argc, argv, ret, IT_SOME); }
NATIVE(array_every) { return iterate(rt, this_, argc, argv, ret, IT_EVERY); }
NATIVE(array_find) { return iterate(rt, this_, argc, argv, ret, IT_FIND); }
NATIVE(array_find_index) { return iterate(rt, this_, argc, argv, ret, IT_FINDINDEX); }
NATIVE(array_find_last) { return iterate(rt, this_, argc, argv, ret, IT_FINDLAST); }
NATIVE(array_find_last_index) { return iterate(rt, this_, argc, argv, ret, IT_FINDLASTINDEX); }

static int reduce_h(js_rt *rt, jsval this_, int argc, const jsval *argv, jsval *ret, int right, holes *hw) {
  jobj *o; double len;
  if (this_len(rt, this_, &o, &len) < 0) return -1;
  jsval fn = A(0);
  if (!obj_is_callable(fn)) return THROW_TYPE("%s is not a function", typeof_str(fn));
  double k = right ? len - 1 : 0;
  jsval acc;
  uint32_t m = TMP_MARK(rt);
  tmp_push(rt, V_OBJ(o));
  /* The accumulator lives only here between two callbacks, and reading the
   * next element may run script code: slot ai of the root stack follows it. */
  uint32_t ai = TMP_MARK(rt);
  tmp_push(rt, V_UNDEF);
  if (argc > 1) acc = argv[1];
  else {
    for (;;) {
      if (native_poll(rt) < 0) { TMP_RESET(rt, m); return -1; }
      if (right ? k < 0 : k >= len) { TMP_RESET(rt, m); return THROW_TYPE("Reduce of empty array with no initial value"); }
      int h = has_i(rt, o, k);
      if (h < 0) { TMP_RESET(rt, m); return -1; }
      if (h) { if (get_i(rt, o, k, &acc) < 0) { TMP_RESET(rt, m); return -1; } rt->tmp[ai] = acc; k += right ? -1 : 1; break; }
      k = right ? holes_next(rt, hw, o, k, -1, -1) : holes_next(rt, hw, o, k, len, 1);
    }
  }
  for (; right ? k >= 0 : k < len; k += right ? -1 : 1) {
    if (native_poll_n(rt, POLL_CALL) < 0) { TMP_RESET(rt, m); return -1; }
    int h = has_i(rt, o, k);
    if (h < 0) { TMP_RESET(rt, m); return -1; }
    if (!h) { k = right ? holes_next(rt, hw, o, k, -1, -1) + 1 : holes_next(rt, hw, o, k, len, 1) - 1; continue; }
    jsval v;
    if (get_i(rt, o, k, &v) < 0) { TMP_RESET(rt, m); return -1; }
    jsval args[4] = { acc, v, V_NUM(k), V_OBJ(o) };   /* rooted by the call */
    if (vm_call(rt, fn, V_UNDEF, 4, args, &acc) < 0) { TMP_RESET(rt, m); return -1; }
    rt->tmp[ai] = acc;
  }
  TMP_RESET(rt, m);
  *ret = acc;
  return 0;
}
static int reduce(js_rt *rt, jsval this_, int argc, const jsval *argv, jsval *ret, int right) {
  holes h; memset(&h, 0, sizeof h);
  int r = reduce_h(rt, this_, argc, argv, ret, right, &h);
  free(h.keys);
  return r;
}
NATIVE(array_reduce) { return reduce(rt, this_, argc, argv, ret, 0); }
NATIVE(array_reduce_right) { return reduce(rt, this_, argc, argv, ret, 1); }

/* ---- sort: stable merge sort over a rooted copy ---- */

typedef struct { js_rt *rt; jsval cmp; jobj *keys; int err; } sortctx;

static int sort_less_eq(sortctx *sc, jsval a, jsval b, uint32_t ia, uint32_t ib) {
  /* returns 1 when a should come before or with b */
  js_rt *rt = sc->rt;
  if (a == V_UNDEF) return b == V_UNDEF;
  if (b == V_UNDEF) return 1;
  if (sc->cmp != V_UNDEF) {
    jsval args[2] = { a, b }, r;
    if (native_poll_n(rt, POLL_CALL) < 0 || vm_call(rt, sc->cmp, V_UNDEF, 2, args, &r) < 0) { sc->err = 1; return 1; }
    double d;
    if (V_ISNUM(r)) d = v_num(r);
    else if (to_number(rt, r, &d) < 0) { sc->err = 1; return 1; }
    return !(d > 0);
  }
  if (V_ISNUM(a) && V_ISNUM(b) && 0) return v_num(a) <= v_num(b);
  jstr *sa = S(sc->keys->u.arr.v[ia]), *sb2 = S(sc->keys->u.arr.v[ib]);
  /* two long strings may be compared to their ends */
  uint32_t w = sa->len < sb2->len ? sa->len : sb2->len;
  if (native_poll_n(rt, 2 + w / 64) < 0) { sc->err = 1; return 1; }
  return str_cmp(rt, sa, sb2) <= 0;
}

/* sorts idx[] (indices into vals) */
static void msort(sortctx *sc, const jsval *vals, uint32_t *idx, uint32_t *tmp, uint32_t n) {
  for (uint32_t w = 1; w < n && !sc->err; w *= 2) {
    for (uint32_t lo = 0; lo < n && !sc->err; lo += 2 * w) {
      uint32_t mid = lo + w < n ? lo + w : n, hi = lo + 2 * w < n ? lo + 2 * w : n;
      uint32_t i = lo, j = mid, k = lo;
      while (i < mid && j < hi) {
        if (sort_less_eq(sc, vals[idx[i]], vals[idx[j]], idx[i], idx[j])) tmp[k++] = idx[i++];
        else tmp[k++] = idx[j++];
        if (sc->err) return;
      }
      while (i < mid) tmp[k++] = idx[i++];
      while (j < hi) tmp[k++] = idx[j++];
      for (k = lo; k < hi; k++) idx[k] = tmp[k];
    }
  }
}

static int num_cmp_asc(const void *a, const void *b) {
  double x = *(const double *)a, y = *(const double *)b;
  return x < y ? -1 : x > y;
}

NATIVE_H(array_sort) {
  jsval cmp = A(0);
  if (cmp != V_UNDEF && !obj_is_callable(cmp)) return THROW_TYPE("The comparison function must be either a function or undefined");
  jobj *o; double len;
  if (this_len(rt, this_, &o, &len) < 0) return -1; charge_len(rt, o, len);
  uint32_t m = TMP_MARK(rt);
  tmp_push(rt, V_OBJ(o));
  /* collect present values */
  jobj *vals = arr_new(rt, cap_hint(len));
  tmp_push(rt, V_OBJ(vals));
  for (double k = 0; k < len; k++) {
    if (native_poll(rt) < 0) { TMP_RESET(rt, m); return -1; }
    int h = has_i(rt, o, k);
    if (h < 0) { TMP_RESET(rt, m); return -1; }
    if (!h) { k = holes_next(rt, &hw[0], o, k, len, 1) - 1; continue; }
    jsval v;
    if (get_i(rt, o, k, &v) < 0) { TMP_RESET(rt, m); return -1; }
    if (arr_push(rt, vals, v) < 0) { TMP_RESET(rt, m); return -1; }
  }
  uint32_t n = vals->u.arr.len;
  sortctx sc = { rt, cmp, NULL, 0 };
  uint32_t *idx = malloc(((size_t)n + 1) * sizeof(uint32_t)), *tmp = malloc(((size_t)n + 1) * sizeof(uint32_t));
  if (!idx || !tmp) { free(idx); free(tmp); TMP_RESET(rt, m); return THROW_RANGE("Invalid array length"); }
  for (uint32_t i = 0; i < n; i++) idx[i] = i;
  int all_num = cmp == V_UNDEF;
  if (cmp == V_UNDEF) {
    /* string keys, computed once */
    sc.keys = arr_new(rt, n);
    tmp_push(rt, V_OBJ(sc.keys));
    for (uint32_t i = 0; i < n; i++) {
      jsval v = vals->u.arr.v[i];
      if (!V_ISNUM(v)) all_num = 0;
      jstr *s = v == V_UNDEF ? ATOM_STR(rt->a_empty) : to_string(rt, v);
      if (!s || native_poll_n(rt, 4) < 0) { free(idx); free(tmp); TMP_RESET(rt, m); return -1; }
      arr_push(rt, sc.keys, V_STR(s));
    }
    (void)all_num;
  }
  msort(&sc, vals->u.arr.v, idx, tmp, n);
  if (sc.err) { free(idx); free(tmp); TMP_RESET(rt, m); return -1; }
  /* write back: sorted values, then holes */
  jobj *sorted = arr_new(rt, n);
  tmp_push(rt, V_OBJ(sorted));
  for (uint32_t i = 0; i < n; i++) arr_push(rt, sorted, vals->u.arr.v[idx[i]]);
  free(idx); free(tmp);
  for (uint32_t i = 0; i < n; i++) if (native_poll(rt) < 0 || set_i(rt, o, i, sorted->u.arr.v[i]) < 0) { TMP_RESET(rt, m); return -1; }
  /* the values moved to the front: whatever still sits behind them goes */
  if (del_span(rt, &hw[1], o, n, len, 1) < 0) { TMP_RESET(rt, m); return -1; }
  TMP_RESET(rt, m);
  *ret = V_OBJ(o);
  (void)num_cmp_asc;
  return 0;
}

/* ---- flat ---- */

static int flatten_h(js_rt *rt, jobj *res, jsval src, double depth, jsval mapfn, jsval th, int lvl, holes *hw);
static int flatten(js_rt *rt, jobj *res, jsval src, double depth, jsval mapfn, jsval th, int lvl) {
  holes h; memset(&h, 0, sizeof h);
  int r = flatten_h(rt, res, src, depth, mapfn, th, lvl, &h);
  free(h.keys);
  return r;
}
static int flatten_h(js_rt *rt, jobj *res, jsval src, double depth, jsval mapfn, jsval th, int lvl, holes *hw) {
  if (lvl > 200) return THROW_RANGE("Maximum call stack size exceeded");
  jobj *o; double len;
  if (this_len(rt, src, &o, &len) < 0) return -1; charge_len(rt, o, len);
  tmp_push(rt, V_OBJ(o));
  for (double k = 0; k < len; k++) {
    if (native_poll_n(rt, mapfn != V_UNDEF ? POLL_CALL : 1) < 0) { tmp_pop(rt, 1); return -1; }
    int h = has_i(rt, o, k);
    if (h < 0) { tmp_pop(rt, 1); return -1; }
    if (!h) { k = holes_next(rt, hw, o, k, len, 1) - 1; continue; }
    jsval v;
    if (get_i(rt, o, k, &v) < 0) { tmp_pop(rt, 1); return -1; }
    if (mapfn != V_UNDEF) {
      jsval args[3] = { v, V_NUM(k), V_OBJ(o) };
      if (vm_call(rt, mapfn, th, 3, args, &v) < 0) { tmp_pop(rt, 1); return -1; }
    }
    if (depth > 0 && V_ISOBJ(v) && O(v)->cls == JC_ARRAY) {
      tmp_push(rt, v);
      int e = flatten(rt, res, v, depth - 1, V_UNDEF, V_UNDEF, lvl + 1);
      tmp_pop(rt, 1);
      if (e < 0) { tmp_pop(rt, 1); return -1; }
    } else if (arr_push(rt, res, v) < 0) { tmp_pop(rt, 1); return -1; }
  }
  tmp_pop(rt, 1);
  return 0;
}

NATIVE(array_flat) {
  double d = 1;
  if (A(0) != V_UNDEF && to_integer(rt, A(0), &d) < 0) return -1;
  jobj *res = arr_new(rt, 0);
  tmp_push(rt, V_OBJ(res));
  int e = flatten(rt, res, this_, d, V_UNDEF, V_UNDEF, 0);
  tmp_pop(rt, 1);
  *ret = V_OBJ(res);
  return e;
}

NATIVE(array_flat_map) {
  if (!obj_is_callable(A(0))) return THROW_TYPE("flatMap mapper function is not callable");
  jobj *res = arr_new(rt, 0);
  tmp_push(rt, V_OBJ(res));
  int e = flatten(rt, res, this_, 1, A(0), A(1), 0);
  tmp_pop(rt, 1);
  *ret = V_OBJ(res);
  return e;
}

/* ---- iterators ---- */

static int make_iter(js_rt *rt, jsval this_, int kind, jsval *ret) {
  jobj *o = to_object(rt, this_);
  if (!o) return -1;
  *ret = V_OBJ(array_iter_new(rt, V_OBJ(o), kind));
  return 0;
}
NATIVE(array_keys) { return make_iter(rt, this_, 0, ret); }
NATIVE(array_values) { return make_iter(rt, this_, 1, ret); }
NATIVE(array_entries) { return make_iter(rt, this_, 2, ret); }

/* Every prototype method goes through here. A primitive `this` is boxed
 * once and kept rooted for the whole call: the methods run script code
 * (getters, valueOf, callbacks) and the box lives nowhere else. */
typedef struct { const char *n; js_native f; int a; } array_method;

NATIVE(array_call) {
  const array_method *am = data;
  if (V_ISOBJ(this_) || V_ISNULLISH(this_)) return am->f(rt, this_, argc, argv, ret, NULL);
  jobj *o = to_object(rt, this_);
  if (!o) return -1;
  uint32_t m = TMP_MARK(rt);
  tmp_push(rt, V_OBJ(o));
  int r = am->f(rt, V_OBJ(o), argc, argv, ret, NULL);
  TMP_RESET(rt, m);
  return r;
}

void init_array(js_rt *rt) {
  jobj *ap = rt->array_proto;
  jobj *c = ctor_new(rt, "Array", 1, array_ctor, ap);
  rt->array_ctor = c;
  define_native(rt, c, "isArray", array_is_array, 1);
  define_native(rt, c, "of", array_of, 0);
  define_native(rt, c, "from", array_from, 1);
  static const array_method m[] = {
    { "push", array_push, 1 }, { "pop", array_pop, 0 }, { "shift", array_shift, 0 }, { "unshift", array_unshift, 1 },
    { "splice", array_splice, 2 }, { "reverse", array_reverse, 0 }, { "fill", array_fill, 1 }, { "copyWithin", array_copy_within, 2 },
    { "slice", array_slice, 2 }, { "concat", array_concat, 1 }, { "join", array_join, 1 }, { "toString", array_to_string, 0 },
    { "toLocaleString", array_to_string, 0 },
    { "indexOf", array_index_of, 1 }, { "lastIndexOf", array_last_index_of, 1 }, { "includes", array_includes, 1 }, { "at", array_at, 1 },
    { "forEach", array_for_each, 1 }, { "map", array_map, 1 }, { "filter", array_filter, 1 }, { "some", array_some, 1 },
    { "every", array_every, 1 }, { "find", array_find, 1 }, { "findIndex", array_find_index, 1 }, { "findLast", array_find_last, 1 },
    { "findLastIndex", array_find_last_index, 1 }, { "reduce", array_reduce, 1 }, { "reduceRight", array_reduce_right, 1 },
    { "sort", array_sort, 1 }, { "flat", array_flat, 0 }, { "flatMap", array_flat_map, 1 }, { "keys", array_keys, 0 },
    { "entries", array_entries, 0 },
  };
  for (size_t i = 0; i < sizeof m / sizeof *m; i++)
    obj_def(rt, ap, atom_cstr(rt, m[i].n), V_OBJ(native_new(rt, m[i].n, m[i].a, array_call, (void *)&m[i])), P_HIDDEN);
  jobj *values = native_new(rt, "values", 0, array_values, NULL);
  rt->array_values_fn = V_OBJ(values);
  obj_def(rt, ap, atom_cstr(rt, "values"), V_OBJ(values), P_HIDDEN);
  obj_def(rt, ap, &rt->s_iterator->h, V_OBJ(values), P_HIDDEN);
  define_val(rt, rt->global, "Array", V_OBJ(c), P_HIDDEN);
}
