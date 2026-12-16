// SPDX-License-Identifier: GPL-2.0-or-later
/* Objects and their shapes.
 *
 * A shape lists the own properties of an object (key and attributes, in
 * insertion order; property i lives in slot i) and holds the prototype.
 * Objects built the same way share shapes through a transition tree, which
 * is what the VM's inline caches key on. An object with many properties, or
 * one whose properties were deleted or reconfigured, gets a dictionary shape
 * of its own that changes in place.
 *
 * Arrays keep elements in a dense vector (holes are V_HOLE). An index far
 * beyond the end becomes a named property and the array is marked sparse. */
#include "jsi.h"
#include <stdlib.h>
#include <math.h>
#include <stdio.h>

#define DICT_AFTER 64   /* properties before an object switches to a dictionary */
#define LINEAR_MAX 8    /* shapes this small are searched without an index */
#define SPARSE_GAP 4096 /* an index this far past the end makes the array sparse */

static inline uint32_t key_hash(jatom k) {
  uint32_t x = (uint32_t)(uintptr_t)k;
  x ^= x >> 16; x *= 0x45d9f3b; x ^= x >> 16;
  return x;
}

static void shape_index(js_rt *rt, shape *s) {
  if (s->n <= LINEAR_MAX) {
    if (s->hidx) { jm_free(rt, s->hidx, (s->hmask + 1) * sizeof(uint32_t)); s->hidx = NULL; s->hmask = 0; }
    return;
  }
  uint32_t sz = 16;
  while (sz < s->n * 2) sz *= 2;
  if (!s->hidx || s->hmask + 1 != sz) {
    if (s->hidx) jm_free(rt, s->hidx, (s->hmask + 1) * sizeof(uint32_t));
    s->hidx = jm_alloc(rt, sz * sizeof(uint32_t));
    s->hmask = sz - 1;
  }
  memset(s->hidx, 0, sz * sizeof(uint32_t));
  for (uint32_t i = 0; i < s->n; i++) {
    if (!s->props[i].key) continue;   /* a gap left by a delete */
    uint32_t h = key_hash(s->props[i].key) & s->hmask;
    while (s->hidx[h]) h = (h + 1) & s->hmask;
    s->hidx[h] = i + 1;
  }
}

int shape_find(shape *s, jatom key) {
  if (!s->hidx) {
    for (uint32_t i = 0; i < s->n; i++) if (s->props[i].key == key) return (int)i;
    return -1;
  }
  uint32_t h = key_hash(key) & s->hmask;
  for (;;) {
    uint32_t e = s->hidx[h];
    if (!e) return -1;
    if (s->props[e - 1].key == key) return (int)(e - 1);
    h = (h + 1) & s->hmask;
  }
}

static shape *shape_alloc(js_rt *rt, jobj *proto, uint32_t cap) {
  shape *s = gc_new(rt, sizeof(shape), GT_SHAPE);
  s->proto = proto;
  s->cap = cap;
  s->props = cap ? jm_alloc(rt, cap * sizeof(jprop)) : NULL;
  return s;
}

/* Some prototype now has a property under an array index that an
 * assignment must respect (an accessor, a read-only element). From here on
 * every array takes the careful path when it gains an element. No page that
 * leaves the prototypes of arrays alone ever gets here. */
static void proto_idx_on(js_rt *rt) {
  if (rt->proto_idx) return;
  rt->proto_idx = 1;
  for (gch *h = rt->all; h; h = h->next)
    if (h->type == GT_OBJ && ((jobj *)h)->cls == JC_ARRAY) ((jobj *)h)->of |= OF_ARRSLOW;
}

static inline int key_is_index(js_rt *rt, jatom k) {
  if (!k || ATOM_ISSYM(k)) return 0;
  jstr *s = ATOM_STR(k);
  if (s->h.flags & SF_IDXCHK) return (s->h.flags & SF_ISIDX) != 0;
  if (!(s->h.flags & SF_ROPE) && s->len && (s->p[0] < '0' || s->p[0] > '9')) return 0;   /* most names: not a number */
  uint32_t idx;
  return str_is_index(rt, s, &idx);
}

/* o becomes a prototype */
static void proto_check(js_rt *rt, jobj *o) {
  if (rt->proto_idx) return;
  if (o->cls == JC_STRING ? S(o->u.prim.v)->len > 0 : (o->cls == JC_ARRAY || o->cls == JC_ARGUMENTS) && (o->of & OF_FROZENARR) && o->u.arr.dlen) { proto_idx_on(rt); return; }
  shape *s = o->sh;
  if (!(s->h.flags & SH_IDX)) return;   /* the usual prototype: no index among its keys */
  for (uint32_t i = 0; i < s->n; i++) if (key_is_index(rt, s->props[i].key)) { proto_idx_on(rt); return; }
}

void arr_frozen(js_rt *rt, jobj *o) { if (o->rootsh && o->u.arr.dlen) proto_idx_on(rt); }

shape *shape_root(js_rt *rt, jobj *proto) {
  if (!proto) {
    if (!rt->null_shape) rt->null_shape = shape_alloc(rt, NULL, 0);
    return rt->null_shape;
  }
  if (!proto->rootsh) { proto->rootsh = shape_alloc(rt, proto, 0); proto_check(rt, proto); }
  return proto->rootsh;
}

static shape *shape_add(js_rt *rt, shape *s, jatom key, uint32_t attrs) {
  for (uint32_t i = 0; i < s->ntr; i++)
    if (s->tr[i].key == key && s->tr[i].attrs == attrs) return s->tr[i].to;
  shape *t = shape_alloc(rt, s->proto, s->n + 1);
  if (s->n) memcpy(t->props, s->props, s->n * sizeof(jprop));
  t->props[s->n].key = key;
  t->props[s->n].attrs = attrs;
  t->n = s->n + 1;
  t->h.flags = (s->h.flags & SH_IDX) | (key_is_index(rt, key) ? SH_IDX : 0);
  shape_index(rt, t);
  if (s->ntr == s->trcap) {
    uint32_t nc = s->trcap ? s->trcap * 2 : 2;
    s->tr = jm_realloc(rt, s->tr, s->trcap * sizeof(struct strans), nc * sizeof(struct strans));
    s->trcap = nc;
  }
  s->tr[s->ntr].key = key; s->tr[s->ntr].attrs = attrs; s->tr[s->ntr].to = t;
  s->ntr++;
  return t;
}

void obj_make_dict(js_rt *rt, jobj *o) {
  if (o->sh->h.flags & SH_DICT) return;
  shape *s = o->sh;
  shape *d = shape_alloc(rt, s->proto, s->n < 8 ? 8 : s->n);
  d->h.flags = SH_DICT | (s->h.flags & SH_IDX);
  if (s->n) memcpy(d->props, s->props, s->n * sizeof(jprop));
  d->n = s->n;
  shape_index(rt, d);
  o->sh = d;
}

jobj *obj_with_shape(js_rt *rt, int cls, shape *sh) {
  jobj *o = gc_new(rt, sizeof(jobj), GT_OBJ);
  o->cls = cls;
  o->of = OF_EXT;
  o->sh = sh;
  if (sh->n) {
    o->slotcap = sh->n;
    o->slots = jm_alloc(rt, sh->n * sizeof(jsval));
    for (uint32_t i = 0; i < sh->n; i++) o->slots[i] = V_UNDEF;
  }
  return o;
}

jobj *obj_alloc(js_rt *rt, int cls, jobj *proto) { return obj_with_shape(rt, cls, LIKELY(proto && proto->rootsh) ? proto->rootsh : shape_root(rt, proto)); }
jobj *obj_new(js_rt *rt) { return obj_with_shape(rt, JC_OBJECT, rt->empty_shape); }

void obj_set_proto(js_rt *rt, jobj *o, jobj *proto) {
  if (o->sh->proto == proto) return;
  obj_make_dict(rt, o);
  o->sh->proto = proto;
  o->sh->ver++;
  if (proto) shape_root(rt, proto);   /* marks it as a prototype: its changes must reach the caches */
  rt->ic_epoch++;
}

void obj_slots_room(js_rt *rt, jobj *o, uint32_t n) {
  if (n <= o->slotcap) return;
  uint32_t nc = o->slotcap ? o->slotcap * 2 : 4;
  while (nc < n) nc *= 2;
  o->slots = jm_realloc(rt, o->slots, o->slotcap * sizeof(jsval), nc * sizeof(jsval));
  o->slotcap = nc;
}

int obj_add(js_rt *rt, jobj *o, jatom key, jsval v, uint32_t attrs) {
  shape *s = o->sh;
  if (o->rootsh) { /* a prototype gained a property: cached lookups through it may be stale */
    rt->ic_epoch++;
    if (UNLIKELY(!rt->proto_idx) && key_is_index(rt, key)) proto_idx_on(rt);
  }
  if (s->h.flags & SH_DICT) {
    if (s->n == s->cap) {
      uint32_t nc = s->cap * 2;
      s->props = jm_realloc(rt, s->props, s->cap * sizeof(jprop), nc * sizeof(jprop));
      s->cap = nc;
    }
    s->props[s->n].key = key; s->props[s->n].attrs = attrs;
    if (key_is_index(rt, key)) s->h.flags |= SH_IDX;
    s->n++;
    s->ver++;
    if (s->n > LINEAR_MAX) {
      if (!s->hidx || s->n * 2 > s->hmask + 1) shape_index(rt, s);
      else {
        uint32_t h = key_hash(key) & s->hmask;
        while (s->hidx[h]) h = (h + 1) & s->hmask;
        s->hidx[h] = s->n;
      }
    }
  } else if (s->n >= DICT_AFTER) {
    obj_make_dict(rt, o);
    return obj_add(rt, o, key, v, attrs);
  } else {
    o->sh = shape_add(rt, s, key, attrs);
  }
  obj_slots_room(rt, o, o->sh->n);
  o->slots[o->sh->n - 1] = v;
  return 0;
}

int obj_find_own(jobj *o, jatom key) { return shape_find(o->sh, key); }

int obj_def(js_rt *rt, jobj *o, jatom key, jsval v, uint32_t attrs) {
  int i = shape_find(o->sh, key);
  if (i < 0) return obj_add(rt, o, key, v, attrs);
  if (o->sh->props[i].attrs != attrs) {
    obj_make_dict(rt, o);
    o->sh->props[i].attrs = attrs;
    rt->ic_epoch++;
  }
  o->slots[i] = v;
  return 0;
}

int obj_def_acc(js_rt *rt, jobj *o, jatom key, jsval get, jsval set, uint32_t attrs) {
  int i = shape_find(o->sh, key);
  jacc *a;
  if (i >= 0 && (o->sh->props[i].attrs & P_ACC)) {
    a = V_PTR(o->slots[i]);
    if (get != V_HOLE) a->get = get;
    if (set != V_HOLE) a->set = set;
    if ((o->sh->props[i].attrs & ~P_ACC) != (attrs & ~P_ACC)) { obj_make_dict(rt, o); o->sh->props[i].attrs = attrs | P_ACC; }
    return 0;
  }
  a = gc_new(rt, sizeof(jacc), GT_ACC);
  a->get = get == V_HOLE ? V_UNDEF : get;
  a->set = set == V_HOLE ? V_UNDEF : set;
  return obj_def(rt, o, key, V_P(a), (attrs & ~P_W) | P_ACC);
}

/* Deleting from a dictionary leaves a gap (a NULL key) where the property
 * was, so the properties after it keep their slots. The gaps are squeezed
 * out once they are more than half of the table: a delete costs a constant
 * amount of work on average, whatever the size of the object. */
static void dict_pack(js_rt *rt, jobj *o) {
  shape *s = o->sh;
  uint32_t k = 0;
  for (uint32_t i = 0; i < s->n; i++) {
    if (!s->props[i].key) continue;
    if (k != i) { s->props[k] = s->props[i]; o->slots[k] = o->slots[i]; }
    k++;
  }
  s->n = k;
  s->ndel = 0;
  shape_index(rt, s);
}

int obj_del_own(js_rt *rt, jobj *o, jatom key) {
  int i = shape_find(o->sh, key);
  if (i < 0) return 1;
  if (!(o->sh->props[i].attrs & P_C)) return 0;
  obj_make_dict(rt, o);
  shape *s = o->sh;
  if (s->hidx) {
    /* take the entry out of the index and close the probe run behind it */
    uint32_t h = key_hash(key) & s->hmask;
    while (s->hidx[h] != (uint32_t)i + 1) h = (h + 1) & s->hmask;
    uint32_t hole = h;
    for (;;) {
      h = (h + 1) & s->hmask;
      uint32_t e = s->hidx[h];
      if (!e) break;
      uint32_t home = key_hash(s->props[e - 1].key) & s->hmask;
      /* e may move back to the hole unless its home lies between the hole and h */
      if (((h - home) & s->hmask) >= ((h - hole) & s->hmask)) { s->hidx[hole] = e; hole = h; }
    }
    s->hidx[hole] = 0;
  }
  s->props[i].key = NULL; s->props[i].attrs = 0;
  o->slots[i] = V_UNDEF;
  s->ndel++;
  s->ver++;
  while (s->n && !s->props[s->n - 1].key) { s->n--; s->ndel--; }   /* gaps at the end go at once */
  if (s->ndel > 8 && s->ndel * 2 > s->n) dict_pack(rt, o);
  else if (s->n <= LINEAR_MAX && s->hidx) shape_index(rt, s);
  rt->ic_epoch++;
  return 1;
}

/* ---- arrays ---- */

jobj *arr_new(js_rt *rt, uint32_t cap) {
  jobj *a = obj_with_shape(rt, JC_ARRAY, rt->array_shape);
  if (UNLIKELY(rt->proto_idx)) a->of |= OF_ARRSLOW;
  if (cap > ARR_DENSE_MAX) cap = 0;   /* only a hint: a huge one is not reserved, arr_reserve refuses later */
  if (cap) { a->u.arr.v = jm_alloc(rt, cap * sizeof(jsval)); a->u.arr.cap = cap; }
  return a;
}

int arr_reserve(js_rt *rt, jobj *a, uint32_t n) {
  if (n <= a->u.arr.cap) return 0;
  if (n > ARR_DENSE_MAX) return throw_err(rt, E_RANGE, "Invalid array length");
  uint32_t nc = a->u.arr.cap ? a->u.arr.cap + a->u.arr.cap / 2 : 8;
  if (nc < n || nc > ARR_DENSE_MAX) nc = n;
  a->u.arr.v = jm_realloc(rt, a->u.arr.v, a->u.arr.cap * sizeof(jsval), (size_t)nc * sizeof(jsval));
  a->u.arr.cap = nc;
  return 0;
}

int arr_push(js_rt *rt, jobj *a, jsval v) {
  if (UNLIKELY(a->u.arr.len == UINT32_MAX)) return throw_err(rt, E_RANGE, "Invalid array length");
  if (a->u.arr.dlen == a->u.arr.len) {
    if (a->u.arr.dlen == a->u.arr.cap && arr_reserve(rt, a, a->u.arr.dlen + 1) < 0) return -1;
    a->u.arr.v[a->u.arr.dlen++] = v;
    a->u.arr.len++;
    return 0;
  }
  return arr_define_index(rt, a, a->u.arr.len, v);
}

jobj *arr_from(js_rt *rt, const jsval *v, uint32_t n) {
  jobj *a = arr_new(rt, n);
  if (n) memcpy(a->u.arr.v, v, n * sizeof(jsval));
  if (n >= 256) native_work(rt, n >> 4);   /* a loop of big copies reaches the interrupt hook in time */
  a->u.arr.len = a->u.arr.dlen = n;
  return a;
}

uint32_t arr_len(jobj *a) { return a->u.arr.len; }

/* Sets the length. Elements at or past it are deleted from the top down,
 * and one that cannot be deleted stops the length just above itself.
 * Returns 1 when the length is now len, 0 when it stopped higher. */
int arr_set_len_ex(js_rt *rt, jobj *a, uint32_t len) {
  if (a->of & OF_LENRO) return len == a->u.arr.len;
  if (len >= a->u.arr.len) {
    if (len > a->u.arr.len && (a->of & OF_FROZENARR)) return 0;
    a->u.arr.len = len;
    return 1;
  }
  uint32_t floor = len;   /* the lowest length the undeletable elements allow */
  if (a->of & OF_SPARSE) {
    shape *s = a->sh;
    for (uint32_t i = 0; i < s->n; i++) {
      jatom k = s->props[i].key; uint32_t idx;
      if (k && !ATOM_ISSYM(k) && !(s->props[i].attrs & P_C) && str_is_index(rt, ATOM_STR(k), &idx) && idx >= floor) floor = idx + 1;
    }
  }
  if ((a->of & OF_SEALARR) && floor < a->u.arr.dlen) {
    uint32_t top = a->u.arr.dlen;
    while (top > floor && a->u.arr.v[top - 1] == V_HOLE) top--;
    floor = top;
  }
  if (a->of & OF_SPARSE) {
    /* drop named index properties at or beyond the new length */
    for (uint32_t i = a->sh->n; i-- > 0;) {
      shape *s = a->sh;
      if (i >= s->n) continue;   /* a delete may have packed the table */
      jatom k = s->props[i].key; uint32_t idx;
      if (k && !ATOM_ISSYM(k) && str_is_index(rt, ATOM_STR(k), &idx) && idx >= floor) obj_del_own(rt, a, k);
    }
  }
  if (floor < a->u.arr.dlen) a->u.arr.dlen = floor;
  a->u.arr.len = floor;
  /* shrink storage if a lot is unused */
  if (a->u.arr.cap > 64 && a->u.arr.dlen < a->u.arr.cap / 4) {
    uint32_t nc = a->u.arr.dlen < 8 ? 8 : a->u.arr.dlen;
    a->u.arr.v = jm_realloc(rt, a->u.arr.v, a->u.arr.cap * sizeof(jsval), nc * sizeof(jsval));
    a->u.arr.cap = nc;
  }
  return floor == len;
}

int arr_set_len(js_rt *rt, jobj *a, uint32_t len) {
  if (arr_set_len_ex(rt, a, len)) return 0;
  if (len > a->u.arr.len) return THROW_TYPE("Cannot add property, object is not extensible");
  return THROW_TYPE("Cannot delete array elements of a sealed array");
}

/* ---- keys ---- */

int to_key(js_rt *rt, jsval k, jatom *out, uint32_t *idx) {
  if (V_ISNUM(k)) {
    double d = v_num(k);
    uint32_t u; if (d_u32(d, &u) && u != 0xffffffffu) { *idx = u; return 1; }
    jstr *s = num_to_str(rt, d);
    *out = atom_str(rt, s);
    return 0;
  }
  if (V_ISSTR(k)) {
    jstr *s = S(k);
    if (str_is_index(rt, s, idx)) return 1;
    *out = atom_str(rt, s);
    return 0;
  }
  if (V_ISSYM(k)) { *out = V_PTR(k); return 0; }
  jsval p;
  if (V_ISOBJ(k)) { if (to_primitive(rt, k, 2, &p) < 0) return -1; return to_key(rt, p, out, idx); }
  jstr *s = to_string(rt, k);
  if (!s) return -1;
  if (str_is_index(rt, s, idx)) return 1;
  *out = atom_str(rt, s);
  return 0;
}

static int is_arraylike(jobj *o) { return o->cls == JC_ARRAY || o->cls == JC_ARGUMENTS; }

/* ---- get ---- */

static int call_getter(js_rt *rt, jsval acc, jsval recv, jsval *out) {
  jacc *a = V_PTR(acc);
  if (a->get == V_UNDEF) { *out = V_UNDEF; return 0; }
  return vm_call(rt, a->get, recv, 0, NULL, out);
}

static jobj *proto_of_prim(js_rt *rt, jsval v) {
  if (V_ISNUM(v)) return rt->number_proto;
  if (V_ISSTR(v)) return rt->string_proto;
  if (V_ISBOOL(v)) return rt->boolean_proto;
  if (V_ISSYM(v)) return rt->symbol_proto;
  return NULL;
}

static int throw_nullish_read(js_rt *rt, jsval obj, jatom key) {
  if (ATOM_ISSYM(key)) return THROW_TYPE("Cannot read properties of %s", obj == V_NULL ? "null" : "undefined");
  char *k = str_to_utf8(rt, ATOM_STR(key), NULL);
  int r = THROW_TYPE("Cannot read properties of %s (reading '%s')", obj == V_NULL ? "null" : "undefined", k ? k : "");
  free(k);
  return r;
}

static int get_index_from(js_rt *rt, jobj *o, uint32_t i, jsval recv, jsval *out);

int get_prop_recv(js_rt *rt, jsval objv, jatom key, jsval recv, jsval *out) {
  jobj *o;
  if (LIKELY(V_ISOBJ(objv))) o = O(objv);
  else {
    if (V_ISNULLISH(objv)) return throw_nullish_read(rt, objv, key);
    if (V_ISSTR(objv)) {
      if (key == rt->a_length) { *out = V_NUM(S(objv)->len); return 0; }
      uint32_t idx;
      if (!ATOM_ISSYM(key) && str_is_index(rt, ATOM_STR(key), &idx)) return get_index(rt, objv, idx, out);
    }
    o = proto_of_prim(rt, objv);
  }
  while (o) {
    if (UNLIKELY(o->cls == JC_ARRAY || o->cls == JC_STRING || o->cls == JC_ARGUMENTS)) {
      if (key == rt->a_length && o->cls == JC_ARRAY) { *out = V_NUM(o->u.arr.len); return 0; }
      if (key == rt->a_length && o->cls == JC_STRING) { *out = V_NUM(S(o->u.prim.v)->len); return 0; }
      uint32_t idx;
      if (!ATOM_ISSYM(key) && str_is_index(rt, ATOM_STR(key), &idx)) return get_index_from(rt, o, idx, recv, out);
    }
    int i = shape_find(o->sh, key);
    if (i >= 0) {
      if (UNLIKELY(o->sh->props[i].attrs & P_ACC)) return call_getter(rt, o->slots[i], recv, out);
      *out = o->slots[i];
      return 0;
    }
    o = o->sh->proto;
  }
  *out = V_UNDEF;
  return 0;
}

int get_prop(js_rt *rt, jsval obj, jatom key, jsval *out) { return get_prop_recv(rt, obj, key, obj, out); }

static int get_index_from(js_rt *rt, jobj *o, uint32_t i, jsval recv, jsval *out) {
  jatom key = NULL;
  while (o) {
    if (is_arraylike(o)) {
      if (i < o->u.arr.dlen && o->u.arr.v[i] != V_HOLE) { *out = o->u.arr.v[i]; return 0; }
      if (o->cls == JC_ARRAY && !(o->of & OF_SPARSE)) { o = o->sh->proto; continue; }
    } else if (o->cls == JC_STRING) {
      jstr *s = str_flat(rt, S(o->u.prim.v));
      if (i < s->len) { *out = V_STR(str_char(rt, s->p[i])); return 0; }
    }
    if (o->sh->n) {
      if (!key) key = atom_index(rt, i);
      int k = shape_find(o->sh, key);
      if (k >= 0) {
        if (o->sh->props[k].attrs & P_ACC) return call_getter(rt, o->slots[k], recv, out);
        *out = o->slots[k];
        return 0;
      }
    }
    o = o->sh->proto;
  }
  *out = V_UNDEF;
  return 0;
}

int get_index(js_rt *rt, jsval objv, uint32_t i, jsval *out) {
  if (LIKELY(V_ISOBJ(objv))) {
    jobj *o = O(objv);
    if (LIKELY(o->cls == JC_ARRAY) && i < o->u.arr.dlen && o->u.arr.v[i] != V_HOLE) { *out = o->u.arr.v[i]; return 0; }
    return get_index_from(rt, o, i, objv, out);
  }
  if (V_ISSTR(objv)) {
    jstr *s = str_flat(rt, S(objv));
    if (i < s->len) { *out = V_STR(str_char(rt, s->p[i])); return 0; }
    return get_index_from(rt, rt->string_proto, i, objv, out);
  }
  if (V_ISNULLISH(objv)) return THROW_TYPE("Cannot read properties of %s (reading '%u')", objv == V_NULL ? "null" : "undefined", i);
  return get_index_from(rt, proto_of_prim(rt, objv), i, objv, out);
}

int get_elem(js_rt *rt, jsval obj, jsval key, jsval *out) {
  if (V_ISNUM(key)) {
    double d = v_num(key);
    uint32_t u;
    if (d_u32(d, &u) && u != 0xffffffffu) return get_index(rt, obj, u, out);
  }
  if (V_ISNULLISH(obj)) {
    jstr *ks = V_ISSYM(key) ? NULL : to_string(rt, key);
    char *k = ks ? str_to_utf8(rt, ks, NULL) : NULL;
    int r = THROW_TYPE("Cannot read properties of %s (reading '%s')", obj == V_NULL ? "null" : "undefined", k ? k : "");
    free(k);
    return r;
  }
  jatom a; uint32_t idx;
  int r = to_key(rt, key, &a, &idx);
  if (r < 0) return -1;
  if (r == 1) return get_index(rt, obj, idx, out);
  return get_prop(rt, obj, a, out);
}

/* ---- set ----
 * The functions ending in _ex return 1 when the value was stored, 0 when
 * the assignment was refused and strict is 0 (sloppy code goes on as if
 * nothing happened), and -1 with an exception thrown: a refusal in strict
 * code, or an error from a setter or a conversion. */

enum { RF_READONLY, RF_GETTER, RF_NOEXT, RF_PRIM, RF_ACC };

static int refuse(js_rt *rt, int why, jatom key, jsval recv, int strict) {
  if (!strict) return 0;
  char *k = ATOM_ISSYM(key) ? NULL : str_to_utf8(rt, ATOM_STR(key), NULL);
  switch (why) {
  case RF_READONLY:
    if (!k) THROW_TYPE("Cannot assign to read only property");
    else THROW_TYPE("Cannot assign to read only property '%s' of %s", k, V_ISSTR(recv) || (V_ISOBJ(recv) && O(recv)->cls == JC_STRING) ? "string" : "object");
    break;
  case RF_GETTER: THROW_TYPE("Cannot set property %s which has only a getter", k ? k : ""); break;
  case RF_NOEXT: THROW_TYPE("Cannot add property %s, object is not extensible", k ? k : ""); break;
  case RF_PRIM: THROW_TYPE("Cannot create property '%s' on %s", k ? k : "", typeof_str(recv)); break;
  default: THROW_TYPE("Cannot redefine accessor through assignment");
  }
  free(k);
  return -1;
}

static int call_setter(js_rt *rt, jsval acc, jsval recv, jsval v, jatom key, int strict) {
  jacc *a = V_PTR(acc);
  if (a->set == V_UNDEF) return refuse(rt, RF_GETTER, key, recv, strict);
  jsval r;
  return vm_call(rt, a->set, recv, 1, &v, &r) < 0 ? -1 : 1;
}

/* The own property of o under key, as a script sees it (array elements, the
 * characters and the length of a String object, then named properties).
 * Returns 1 when there is one: *attrs has P_ACC for an accessor, whose pair
 * is then *val. */
static int own_lookup(js_rt *rt, jobj *o, jatom key, jsval *val, uint32_t *attrs) {
  if (UNLIKELY(is_arraylike(o) || o->cls == JC_STRING) && !ATOM_ISSYM(key)) {
    uint32_t idx;
    if (key == rt->a_length) {
      if (o->cls == JC_ARRAY) { *val = V_NUM(o->u.arr.len); *attrs = (o->of & (OF_FROZENARR | OF_LENRO)) ? 0 : P_W; return 1; }
      if (o->cls == JC_STRING) { *val = V_NUM(S(o->u.prim.v)->len); *attrs = 0; return 1; }
    } else if (str_is_index(rt, ATOM_STR(key), &idx)) {
      if (o->cls == JC_STRING) {
        if (idx < S(o->u.prim.v)->len) { *val = V_UNDEF; *attrs = P_E; return 1; }
      } else if (idx < o->u.arr.dlen && o->u.arr.v[idx] != V_HOLE) {
        *val = o->u.arr.v[idx];
        *attrs = (o->of & OF_FROZENARR) ? P_E : (o->of & OF_SEALARR) ? (P_E | P_W) : P_DEFAULT;
        return 1;
      }
    }
  }
  int i = shape_find(o->sh, key);
  if (i < 0) return 0;
  *val = o->slots[i];
  *attrs = o->sh->props[i].attrs;
  return 1;
}

/* array.length = v */
static int arr_assign_len(js_rt *rt, jobj *o, jsval v, int strict) {
  double d;
  if (to_number(rt, v, &d) < 0) return -1;
  uint32_t n;
  if (!d_u32(d, &n)) return THROW_RANGE("Invalid array length");
  if (o->of & (OF_FROZENARR | OF_LENRO)) return refuse(rt, RF_READONLY, rt->a_length, V_OBJ(o), strict);
  int r = arr_set_len_ex(rt, o, n);
  if (r == 0 && strict) return THROW_TYPE("Cannot delete array elements of a sealed array");
  return r;
}

/* Element i of array o, stored as its own property (the receiver is o).
 * define: the element is created whatever the prototypes hold at that index
 * (array literals, results of built-ins); else a setter or a read-only
 * property found there decides, as for any assignment. */
static int arr_store(js_rt *rt, jobj *o, uint32_t i, jsval v, int strict, int define) {
  if (UNLIKELY(o->of & OF_ARRMASK)) {
    if (i < o->u.arr.dlen && o->u.arr.v[i] != V_HOLE) {
      if (o->of & OF_FROZENARR) return refuse(rt, RF_READONLY, atom_index(rt, i), V_OBJ(o), strict);
      o->u.arr.v[i] = v;
      return 1;
    }
    /* no such element yet */
    if (o->of & OF_SEALARR) goto named;
    if ((o->of & OF_LENRO) && i >= o->u.arr.len) return refuse(rt, RF_NOEXT, atom_index(rt, i), V_OBJ(o), strict);
    if (rt->proto_idx && !define) {
      jatom k = atom_index(rt, i);
      if ((o->of & OF_SPARSE) && shape_find(o->sh, k) >= 0) goto named;
      jsval pv; uint32_t at;
      for (jobj *p = o->sh->proto; p; p = p->sh->proto) {
        if (!own_lookup(rt, p, k, &pv, &at)) continue;
        if (at & P_ACC) return call_setter(rt, pv, V_OBJ(o), v, k, strict);
        if (!(at & P_W)) return refuse(rt, RF_READONLY, k, V_OBJ(p), strict);
        break;
      }
    }
  } else if (i < o->u.arr.dlen) {
    o->u.arr.v[i] = v;
    return 1;
  }
  if (i < o->u.arr.dlen + SPARSE_GAP && (!(o->of & OF_SPARSE) || i < o->u.arr.dlen + 1) && (o->of & OF_EXT)) {
    /* a sparse array may hold this index as a named property (an accessor, or one with attributes) */
    if ((o->of & OF_SPARSE) && shape_find(o->sh, atom_index(rt, i)) >= 0) goto named;
    if (i >= o->u.arr.cap && arr_reserve(rt, o, i + 1) < 0) return -1;
    for (uint32_t k = o->u.arr.dlen; k < i; k++) o->u.arr.v[k] = V_HOLE;
    o->u.arr.v[i] = v;
    if (o->u.arr.dlen < i + 1) o->u.arr.dlen = i + 1;
    if (o->u.arr.len < i + 1) o->u.arr.len = i + 1;
    /* absorb named index properties that now fall inside the dense part */
    if (o->of & OF_SPARSE) {
      for (;;) {
        uint32_t n = o->u.arr.dlen;
        jatom k = atom_index(rt, n);
        int s = shape_find(o->sh, k);
        if (s < 0 || (o->sh->props[s].attrs & (P_ACC | P_DEFAULT)) != P_DEFAULT) break;
        if (n >= o->u.arr.cap && arr_reserve(rt, o, n + 1) < 0) return -1;
        o->u.arr.v[n] = o->slots[s];
        o->u.arr.dlen++;
        obj_del_own(rt, o, k);
      }
    }
    return 1;
  }
named:;
  jatom k = atom_index(rt, i);
  int s = (o->of & OF_SPARSE) ? shape_find(o->sh, k) : -1;
  if (s >= 0) {
    if (o->sh->props[s].attrs & P_ACC) return call_setter(rt, o->slots[s], V_OBJ(o), v, k, strict);
    if (!(o->sh->props[s].attrs & P_W)) return refuse(rt, RF_READONLY, k, V_OBJ(o), strict);
    o->slots[s] = v;
    return 1;
  }
  if (!(o->of & OF_EXT)) return refuse(rt, RF_NOEXT, k, V_OBJ(o), strict);
  o->of |= OF_SPARSE;
  obj_add(rt, o, k, v, P_DEFAULT);
  if (o->u.arr.len <= i && i != UINT32_MAX) o->u.arr.len = i + 1;   /* 4294967295 is a name, not an index */
  return 1;
}

int arr_define_index(js_rt *rt, jobj *a, uint32_t i, jsval v) { return arr_store(rt, a, i, v, 1, 1) < 0 ? -1 : 0; }

/* The full assignment, as the standard writes it: the first object on the
 * chain from o that has the property decides (a setter runs, a read-only
 * one refuses), then the value becomes an own property of the receiver. */
static int set_slow(js_rt *rt, jobj *o, jatom key, jsval v, jsval recv, int strict) {
  jsval pv; uint32_t at;
  for (jobj *p = o; p; p = p->sh->proto) {
    if (!own_lookup(rt, p, key, &pv, &at)) continue;
    if (at & P_ACC) return call_setter(rt, pv, recv, v, key, strict);
    if (!(at & P_W)) return refuse(rt, RF_READONLY, key, V_OBJ(p), strict);
    break;
  }
  if (!V_ISOBJ(recv)) return refuse(rt, RF_PRIM, key, recv, strict);
  jobj *r = O(recv);
  uint32_t idx = 0;
  int is_idx = !ATOM_ISSYM(key) && str_is_index(rt, ATOM_STR(key), &idx);
  if (own_lookup(rt, r, key, &pv, &at)) {
    if (at & P_ACC) return refuse(rt, RF_ACC, key, recv, strict);
    if (!(at & P_W)) return refuse(rt, RF_READONLY, key, recv, strict);
    if (is_arraylike(r)) {
      if (is_idx && idx < r->u.arr.dlen && r->u.arr.v[idx] != V_HOLE) { r->u.arr.v[idx] = v; return 1; }
      if (key == rt->a_length && r->cls == JC_ARRAY) return arr_assign_len(rt, r, v, strict);
    }
    r->slots[shape_find(r->sh, key)] = v;
    return 1;
  }
  if (!(r->of & OF_EXT)) return refuse(rt, RF_NOEXT, key, recv, strict);
  if (is_idx && r->cls == JC_ARRAY) return arr_store(rt, r, idx, v, strict, 1);
  obj_add(rt, r, key, v, P_DEFAULT);
  return 1;
}

/* an assignment whose base is a primitive value */
static int set_on_prim(js_rt *rt, jsval objv, jatom key, jsval v, jsval recv, int strict) {
  if (V_ISNULLISH(objv)) {
    char *k = ATOM_ISSYM(key) ? NULL : str_to_utf8(rt, ATOM_STR(key), NULL);
    int r = THROW_TYPE("Cannot set properties of %s (setting '%s')", objv == V_NULL ? "null" : "undefined", k ? k : "");
    free(k);
    return r;
  }
  if (V_ISSTR(objv) && !ATOM_ISSYM(key)) {
    uint32_t idx;
    if (key == rt->a_length || (str_is_index(rt, ATOM_STR(key), &idx) && idx < S(objv)->len)) return refuse(rt, RF_READONLY, key, objv, strict);
  }
  return set_slow(rt, proto_of_prim(rt, objv), key, v, recv, strict);
}

/* from_index: set_index_ex found no element to write and sends the index
 * here as a named key. It must not be sent back there (a String object with
 * an index past its length would go round for ever). */
static int set_named(js_rt *rt, jsval objv, jatom key, jsval v, jsval recv, int from_index, int strict) {
  if (UNLIKELY(!V_ISOBJ(objv))) return set_on_prim(rt, objv, key, v, recv, strict);
  jobj *o = O(objv);
  if (UNLIKELY(recv != objv)) return set_slow(rt, o, key, v, recv, strict);
  if (UNLIKELY(is_arraylike(o) || o->cls == JC_STRING)) {
    uint32_t idx;
    if (!from_index && !ATOM_ISSYM(key) && str_is_index(rt, ATOM_STR(key), &idx)) return set_index_ex(rt, objv, idx, v, strict);
    if (key == rt->a_length) {
      /* the length of a String object is not a slot: it cannot be assigned */
      if (o->cls == JC_STRING) return refuse(rt, RF_READONLY, key, recv, strict);
      if (o->cls == JC_ARRAY) return arr_assign_len(rt, o, v, strict);
    }
  }
  /* own property */
  int i = shape_find(o->sh, key);
  if (i >= 0) {
    uint32_t at = o->sh->props[i].attrs;
    if (LIKELY((at & (P_W | P_ACC)) == P_W)) { o->slots[i] = v; return 1; }
    if (at & P_ACC) return call_setter(rt, o->slots[i], recv, v, key, strict);
    return refuse(rt, RF_READONLY, key, recv, strict);
  }
  /* walk the prototype chain for setters and read-only properties */
  for (jobj *p = o->sh->proto; p; p = p->sh->proto) {
    jsval pv; uint32_t at;
    if (UNLIKELY(is_arraylike(p) || p->cls == JC_STRING)) {
      if (!own_lookup(rt, p, key, &pv, &at)) continue;
    } else {
      int k = shape_find(p->sh, key);
      if (k < 0) continue;
      pv = p->slots[k]; at = p->sh->props[k].attrs;
    }
    if (at & P_ACC) return call_setter(rt, pv, recv, v, key, strict);
    if (!(at & P_W)) return refuse(rt, RF_READONLY, key, V_OBJ(p), strict);
    break;
  }
  if (!(o->of & OF_EXT)) return refuse(rt, RF_NOEXT, key, recv, strict);
  obj_add(rt, o, key, v, P_DEFAULT);
  return 1;
}

int set_prop_ex(js_rt *rt, jsval obj, jatom key, jsval v, jsval recv, int strict) { return set_named(rt, obj, key, v, recv, 0, strict); }

int set_prop(js_rt *rt, jsval obj, jatom key, jsval v) { return set_named(rt, obj, key, v, obj, 0, 1) < 0 ? -1 : 0; }

int set_prop_with_receiver(js_rt *rt, jsval obj, jatom key, jsval v, jsval recv) { return set_named(rt, obj, key, v, recv, 0, 1) < 0 ? -1 : 0; }

int set_index_ex(js_rt *rt, jsval objv, uint32_t i, jsval v, int strict) {
  if (LIKELY(V_ISOBJ(objv))) {
    jobj *o = O(objv);
    if (LIKELY(o->cls == JC_ARRAY)) return arr_store(rt, o, i, v, strict, 0);
    if (o->cls == JC_ARGUMENTS) {
      if (i < o->u.arr.dlen) {
        if (o->u.arr.v[i] != V_HOLE) {
          if (o->of & OF_FROZENARR) return refuse(rt, RF_READONLY, atom_index(rt, i), objv, strict);
          o->u.arr.v[i] = v;
          return 1;
        }
        if ((o->of & OF_EXT) && !rt->proto_idx) { o->u.arr.v[i] = v; return 1; }   /* a deleted argument comes back */
      }
    } else if (o->cls == JC_STRING) {
      if (i < S(o->u.prim.v)->len) return refuse(rt, RF_READONLY, atom_index(rt, i), objv, strict);
    }
  }
  /* the ordinary property path, without the index check that would lead back here */
  return set_named(rt, objv, atom_index(rt, i), v, objv, 1, strict);
}

int set_index(js_rt *rt, jsval objv, uint32_t i, jsval v) {
  if (LIKELY(V_ISOBJ(objv))) {
    jobj *o = O(objv);
    if (LIKELY(o->cls == JC_ARRAY && i < o->u.arr.dlen && !(o->of & OF_ARRMASK))) { o->u.arr.v[i] = v; return 0; }
  }
  return set_index_ex(rt, objv, i, v, 1) < 0 ? -1 : 0;
}

int set_elem_ex(js_rt *rt, jsval obj, jsval key, jsval v, int strict) {
  if (V_ISNUM(key)) {
    double d = v_num(key);
    uint32_t u;
    if (d_u32(d, &u) && u != 0xffffffffu) return set_index_ex(rt, obj, u, v, strict);
  }
  if (V_ISNULLISH(obj)) {
    jstr *ks = V_ISSYM(key) ? NULL : to_string(rt, key);
    char *k = ks ? str_to_utf8(rt, ks, NULL) : NULL;
    int r = THROW_TYPE("Cannot set properties of %s (setting '%s')", obj == V_NULL ? "null" : "undefined", k ? k : "");
    free(k);
    return r;
  }
  jatom a; uint32_t idx;
  int r = to_key(rt, key, &a, &idx);
  if (r < 0) return -1;
  if (r == 1) return set_index_ex(rt, obj, idx, v, strict);
  return set_named(rt, obj, a, v, obj, 0, strict);
}

int set_elem(js_rt *rt, jsval obj, jsval key, jsval v) { return set_elem_ex(rt, obj, key, v, 1) < 0 ? -1 : 0; }

/* ---- define (own, no setters) ---- */

/* An element at idx needs attributes or an accessor: elements from idx on
 * leave the dense vector and become named properties. */
void arr_spill(js_rt *rt, jobj *o, uint32_t idx) {
  if (idx < o->u.arr.dlen) {
    for (uint32_t k = idx; k < o->u.arr.dlen; k++)
      if (o->u.arr.v[k] != V_HOLE) obj_def(rt, o, atom_index(rt, k), o->u.arr.v[k], P_DEFAULT);
    o->u.arr.dlen = idx;
  }
  o->of |= OF_SPARSE;
  if (o->u.arr.len <= idx) o->u.arr.len = idx + 1;
}

int def_elem(js_rt *rt, jobj *o, jsval key, jsval v, uint32_t attrs) {
  jatom a; uint32_t idx;
  int r = to_key(rt, key, &a, &idx);
  if (r < 0) return -1;
  if (r == 1) {
    if (o->cls == JC_ARRAY && attrs == P_DEFAULT) {
      if (idx < o->u.arr.dlen && !(o->of & OF_ARRMASK)) { o->u.arr.v[idx] = v; return 0; }
      return arr_define_index(rt, o, idx, v);
    }
    a = atom_index(rt, idx);
    if (o->cls == JC_ARRAY) arr_spill(rt, o, idx);
  }
  return obj_def(rt, o, a, v, attrs);
}

/* ---- has / delete ---- */

int has_own(js_rt *rt, jobj *o, jatom key) {
  uint32_t idx;
  if ((is_arraylike(o) || o->cls == JC_STRING) && !ATOM_ISSYM(key)) {
    if (key == rt->a_length && (o->cls == JC_ARRAY || o->cls == JC_STRING)) return 1;
    if (str_is_index(rt, ATOM_STR(key), &idx)) {
      if (o->cls == JC_STRING) { if (idx < S(o->u.prim.v)->len) return 1; }
      else if (idx < o->u.arr.dlen && o->u.arr.v[idx] != V_HOLE) return 1;
    }
  }
  return shape_find(o->sh, key) >= 0;
}

int has_prop(js_rt *rt, jobj *o, jatom key) {
  for (; o; o = o->sh->proto) if (has_own(rt, o, key)) return 1;
  return 0;
}

int has_elem(js_rt *rt, jobj *o, jsval key) {
  jatom a; uint32_t idx;
  int r = to_key(rt, key, &a, &idx);
  if (r < 0) return -1;
  if (r == 1) {
    for (jobj *p = o; p; p = p->sh->proto) {
      if (is_arraylike(p) && idx < p->u.arr.dlen && p->u.arr.v[idx] != V_HOLE) return 1;
      if (p->cls == JC_STRING && idx < S(p->u.prim.v)->len) return 1;
      if (p->sh->n && shape_find(p->sh, atom_index(rt, idx)) >= 0) return 1;
    }
    return 0;
  }
  return has_prop(rt, o, a);
}

/* *res: 1 when the property is gone. One that cannot be deleted throws in
 * strict code and gives *res 0 otherwise. */
int del_elem_ex(js_rt *rt, jsval objv, jsval key, int *res, int strict) {
  if (!V_ISOBJ(objv)) {
    if (V_ISNULLISH(objv)) return THROW_TYPE("Cannot convert undefined or null to object");
    *res = 1;
    if (V_ISSTR(objv)) {
      jatom a; uint32_t idx;
      int r = to_key(rt, key, &a, &idx);
      if (r < 0) return -1;
      if (r == 1 ? idx < S(objv)->len : a == rt->a_length) {
        *res = 0;
        if (strict) return r == 1 ? THROW_TYPE("Cannot delete property '%u' of string", idx) : THROW_TYPE("Cannot delete property 'length' of string");
      }
    }
    return 0;
  }
  jobj *o = O(objv);
  jatom a; uint32_t idx;
  int r = to_key(rt, key, &a, &idx);
  if (r < 0) return -1;
  *res = 0;
  if (r == 1) {
    if (is_arraylike(o) && idx < o->u.arr.dlen) {
      if (o->u.arr.v[idx] == V_HOLE) { *res = 1; return 0; }
      if (o->of & OF_SEALARR) return strict ? THROW_TYPE("Cannot delete property '%u'", idx) : 0;
      o->u.arr.v[idx] = V_HOLE;
      *res = 1;
      return 0;
    }
    if (o->cls == JC_STRING && idx < S(o->u.prim.v)->len) return strict ? THROW_TYPE("Cannot delete property '%u' of string", idx) : 0;
    a = atom_index(rt, idx);
  } else if (a == rt->a_length && (o->cls == JC_ARRAY || o->cls == JC_STRING)) {
    return strict ? THROW_TYPE("Cannot delete property 'length'") : 0;
  }
  *res = obj_del_own(rt, o, a);
  if (!*res && strict) {
    char *k = ATOM_ISSYM(a) ? NULL : str_to_utf8(rt, ATOM_STR(a), NULL);
    int e = THROW_TYPE("Cannot delete property '%s'", k ? k : "");
    free(k);
    return e;
  }
  return 0;
}

int del_elem(js_rt *rt, jsval objv, jsval key, int *res) { return del_elem_ex(rt, objv, key, res, 1); }

/* ---- own property listing ---- */

static int idx_cmp(const void *a, const void *b) {
  uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
  return x < y ? -1 : x > y;
}

/* flags: 1 string keys, 2 symbol keys, 4 only enumerable */
int get_own_keys(js_rt *rt, jobj *o, int flags, jobj **out) {
  jobj *res = arr_new(rt, 0);
  tmp_push(rt, V_OBJ(res));
  if (flags & 1) {
    uint32_t nidx = 0, cap = 0;
    uint32_t *idx = NULL;
    if (is_arraylike(o)) {
      for (uint32_t i = 0; i < o->u.arr.dlen; i++) if (o->u.arr.v[i] != V_HOLE) {
        if (nidx == cap) { cap = cap ? cap * 2 : 16; idx = jm_xrealloc(idx, cap * sizeof(uint32_t)); }
        idx[nidx++] = i;
      }
      native_work(rt, o->u.arr.dlen >> 4);
    } else if (o->cls == JC_STRING) {
      uint32_t n = S(o->u.prim.v)->len;
      for (uint32_t i = 0; i < n; i++) {
        if (nidx == cap) { cap = cap ? cap * 2 : 16; idx = jm_xrealloc(idx, cap * sizeof(uint32_t)); }
        idx[nidx++] = i;
      }
    }
    uint32_t dense = nidx;
    shape *s = o->sh;
    for (uint32_t i = 0; i < s->n; i++) {
      jatom k = s->props[i].key; uint32_t ix;
      if ((i & 1023) == 1023 && native_poll_n(rt, 4096) < 0) { free(idx); tmp_pop(rt, 1); return -1; }
      if (!k || ATOM_ISSYM(k)) continue;
      if ((flags & 4) && !(s->props[i].attrs & P_E)) continue;
      if (str_is_index(rt, ATOM_STR(k), &ix)) {
        if (nidx == cap) { cap = cap ? cap * 2 : 16; idx = jm_xrealloc(idx, cap * sizeof(uint32_t)); }
        idx[nidx++] = ix;
      }
    }
    if (nidx > dense) qsort(idx, nidx, sizeof(uint32_t), idx_cmp);
    /* a name per index: the long part of listing a big array, and the one a host can stop */
    if (arr_reserve(rt, res, nidx + s->n) < 0) { free(idx); tmp_pop(rt, 1); return -1; }
    for (uint32_t i = 0; i < nidx; i++) {
      if (native_poll_n(rt, 8) < 0) { free(idx); tmp_pop(rt, 1); return -1; }
      arr_push(rt, res, V_STR(atom_index(rt, idx[i])));
    }
    free(idx);
    if (o->cls == JC_ARRAY && !(flags & 4)) arr_push(rt, res, V_STR(rt->a_length));
    if (o->cls == JC_STRING && !(flags & 4)) arr_push(rt, res, V_STR(rt->a_length));
    for (uint32_t i = 0; i < s->n; i++) {
      jatom k = s->props[i].key; uint32_t ix;
      if ((i & 1023) == 1023 && native_poll_n(rt, 4096) < 0) { tmp_pop(rt, 1); return -1; }
      if (!k || ATOM_ISSYM(k)) continue;
      if ((flags & 4) && !(s->props[i].attrs & P_E)) continue;
      if (str_is_index(rt, ATOM_STR(k), &ix)) continue;
      arr_push(rt, res, V_STR(k));
    }
  }
  if (flags & 2) {
    shape *s = o->sh;
    for (uint32_t i = 0; i < s->n; i++) {
      jatom k = s->props[i].key;
      if ((i & 1023) == 1023 && native_poll_n(rt, 2048) < 0) { tmp_pop(rt, 1); return -1; }
      if (!k || !ATOM_ISSYM(k)) continue;
      if (k->flags & SYF_PRIVATE) continue;   /* never shown to a script */
      if ((flags & 4) && !(s->props[i].attrs & P_E)) continue;
      arr_push(rt, res, V_SYM(k));
    }
  }
  tmp_pop(rt, 1);
  *out = res;
  return 0;
}

/* The own property for key: *val is the value, or V_P(jacc) for an accessor. */
int get_own_prop(js_rt *rt, jobj *o, jsval key, jsval *val, uint32_t *attrs, int *found) {
  jatom a; uint32_t idx;
  int r = to_key(rt, key, &a, &idx);
  *found = 0;
  if (r < 0) return -1;
  if (r == 1) {
    if (is_arraylike(o) && idx < o->u.arr.dlen && o->u.arr.v[idx] != V_HOLE) {
      *val = o->u.arr.v[idx];
      *attrs = (o->of & OF_FROZENARR) ? P_E : (o->of & OF_SEALARR) ? (P_E | P_W) : P_DEFAULT;
      *found = 1;
      return 0;
    }
    if (o->cls == JC_STRING) {
      jstr *s = str_flat(rt, S(o->u.prim.v));
      if (idx < s->len) { *val = V_STR(str_char(rt, s->p[idx])); *attrs = P_E; *found = 1; return 0; }
    }
    a = atom_index(rt, idx);
  } else if (a == rt->a_length) {
    if (o->cls == JC_ARRAY) { *val = V_NUM(o->u.arr.len); *attrs = (o->of & (OF_FROZENARR | OF_LENRO)) ? 0 : P_W; *found = 1; return 0; }
    if (o->cls == JC_STRING) { *val = V_NUM(S(o->u.prim.v)->len); *attrs = 0; *found = 1; return 0; }
  }
  int i = shape_find(o->sh, a);
  if (i < 0) return 0;
  *val = o->slots[i];
  *attrs = o->sh->props[i].attrs;
  *found = 1;
  return 0;
}

/* ---- helpers for building built-ins ---- */

jobj *native_new(js_rt *rt, const char *name, int nargs, js_native f, void *data) {
  jobj *o = obj_with_shape(rt, JC_NATIVE, rt->func_shape);
  o->u.nat.f = f;
  o->u.nat.data = data;
  o->u.nat.nargs = nargs;
  o->slots[0] = V_NUM(nargs);
  o->slots[1] = V_STR(name ? ATOM_STR(atom_cstr(rt, name)) : ATOM_STR(rt->a_empty));
  return o;
}

jobj *ctor_new(js_rt *rt, const char *name, int nargs, js_native f, jobj *proto) {
  jobj *c = native_new(rt, name, nargs, f, NULL);
  c->of |= OF_CTOR;
  if (proto) {
    obj_add(rt, c, rt->a_prototype, V_OBJ(proto), 0);
    obj_def(rt, proto, rt->a_constructor, V_OBJ(c), P_HIDDEN);
  }
  return c;
}

void define_native(js_rt *rt, jobj *o, const char *name, js_native f, int nargs) {
  jobj *fn = native_new(rt, name, nargs, f, NULL);
  obj_def(rt, o, atom_cstr(rt, name), V_OBJ(fn), P_HIDDEN);
}

void define_native_sym(js_rt *rt, jobj *o, jsym *s, const char *name, js_native f, int nargs) {
  jobj *fn = native_new(rt, name, nargs, f, NULL);
  obj_def(rt, o, &s->h, V_OBJ(fn), P_HIDDEN);
}

void define_val(js_rt *rt, jobj *o, const char *name, jsval v, uint32_t attrs) {
  obj_def(rt, o, atom_cstr(rt, name), v, attrs);
}

void define_getter(js_rt *rt, jobj *o, const char *name, js_native f) {
  char buf[80];
  snprintf(buf, sizeof buf, "get %s", name);
  jobj *fn = native_new(rt, buf, 0, f, NULL);
  obj_def_acc(rt, o, atom_cstr(rt, name), V_OBJ(fn), V_UNDEF, P_C);
}

int obj_is_callable(jsval v) {
  if (!V_ISOBJ(v)) return 0;
  int c = O(v)->cls;
  return c == JC_FUNCTION || c == JC_NATIVE || c == JC_BOUND;
}

int obj_is_ctor(jsval v) {
  if (!V_ISOBJ(v)) return 0;
  jobj *o = O(v);
  if (o->cls == JC_BOUND) o = O(o->u.bound.callee);   /* bind flattened the chain: callee is never bound */
  if (o->cls == JC_FUNCTION) return !(o->u.fn.fb->flags & (FB_ARROW | FB_METHOD | FB_NOCTOR | FB_GEN | FB_ASYNC));
  if (o->cls == JC_NATIVE) return (o->of & OF_CTOR) != 0;
  return 0;
}

/* The object a constructor called with new makes: its prototype comes from
 * newtarget.prototype when that is an object, else the fallback. */
jobj *obj_create_from_ctor(js_rt *rt, jsval newtarget, jobj *fallback, int cls) {
  jobj *proto = fallback;
  if (V_ISOBJ(newtarget)) {
    jsval p;
    if (get_prop(rt, newtarget, rt->a_prototype, &p) < 0) return NULL;
    if (V_ISOBJ(p)) proto = O(p);
  }
  jobj *o = obj_alloc(rt, cls, proto);
  if (cls == JC_ARRAY && rt->proto_idx) o->of |= OF_ARRSLOW;
  return o;
}
