// SPDX-License-Identifier: GPL-2.0-or-later
/* Reflect. Most functions forward to the Object built-ins of the same meaning. */
#include "jsi.h"
#include <stdlib.h>

static int need_obj(js_rt *rt, jsval v) { if (!V_ISOBJ(v)) return THROW_TYPE("Reflect method called on non-object"); return 0; }

NATIVE(reflect_apply) {
  if (!obj_is_callable(A(0))) return THROW_TYPE("Reflect.apply target is not callable");
  jobj *l;
  if (list_from_arraylike(rt, A(2), &l) < 0) return -1;
  tmp_push(rt, V_OBJ(l));
  int r = vm_call(rt, A(0), A(1), (int)l->u.arr.len, l->u.arr.v, ret);
  tmp_pop(rt, 1);
  return r;
}

NATIVE(reflect_construct) {
  if (!obj_is_ctor(A(0))) return THROW_TYPE("Reflect.construct target is not a constructor");
  jsval nt = argc > 2 ? A(2) : A(0);
  if (!obj_is_ctor(nt)) return THROW_TYPE("Reflect.construct newTarget is not a constructor");
  jobj *l;
  if (list_from_arraylike(rt, A(1), &l) < 0) return -1;
  tmp_push(rt, V_OBJ(l));
  int r = vm_construct(rt, A(0), (int)l->u.arr.len, l->u.arr.v, nt, ret);
  tmp_pop(rt, 1);
  return r;
}

static int call_object(js_rt *rt, const char *name, int argc, const jsval *argv, jsval *ret) {
  jsval o;
  if (get_prop(rt, V_OBJ(rt->global), atom_cstr(rt, "Object"), &o) < 0) return -1;
  return call_method(rt, o, atom_cstr(rt, name), argc, argv, ret);
}

NATIVE(reflect_define_property) {
  if (need_obj(rt, A(0)) < 0) return -1;
  jsval r;
  jsval args[3] = { A(0), A(1), A(2) };
  if (call_object(rt, "defineProperty", 3, args, &r) < 0) {
    jsval e = js_exception(rt);
    if (V_ISOBJ(e) && obj_proto(O(e)) == rt->err_protos[E_TYPE]) { *ret = V_FALSE; return 0; }
    return throw_val(rt, e);
  }
  *ret = V_TRUE;
  return 0;
}

NATIVE(reflect_delete_property) {
  if (need_obj(rt, A(0)) < 0) return -1;
  int r;
  if (del_elem_ex(rt, A(0), A(1), &r, 0) < 0) return -1;
  *ret = V_BOOL(r);
  return 0;
}

NATIVE(reflect_get) {
  if (need_obj(rt, A(0)) < 0) return -1;
  jatom a; uint32_t idx;
  int r = to_key(rt, A(1), &a, &idx);
  if (r < 0) return -1;
  if (r == 1) a = atom_index(rt, idx);
  return get_prop_recv(rt, A(0), a, argc > 2 ? A(2) : A(0), ret);
}

NATIVE(reflect_set) {
  if (need_obj(rt, A(0)) < 0) return -1;
  jatom a; uint32_t idx;
  int r = to_key(rt, A(1), &a, &idx);
  if (r < 0) return -1;
  if (r == 1) a = atom_index(rt, idx);
  r = set_prop_ex(rt, A(0), a, A(2), argc > 3 ? A(3) : A(0), 0);
  if (r < 0) return -1;
  *ret = V_BOOL(r);
  return 0;
}

NATIVE(reflect_gopd) { if (need_obj(rt, A(0)) < 0) return -1; return call_object(rt, "getOwnPropertyDescriptor", argc, argv, ret); }
NATIVE(reflect_get_proto) { if (need_obj(rt, A(0)) < 0) return -1; jobj *p = obj_proto(O(A(0))); *ret = p ? V_OBJ(p) : V_NULL; return 0; }
NATIVE(reflect_set_proto) {
  if (need_obj(rt, A(0)) < 0) return -1;
  jsval p = A(1);
  if (!V_ISOBJ(p) && p != V_NULL) return THROW_TYPE("Object prototype may only be an Object or null");
  for (jobj *q = V_ISOBJ(p) ? O(p) : NULL; q; q = obj_proto(q)) if (q == O(A(0))) { *ret = V_FALSE; return 0; }
  if (!(O(A(0))->of & OF_EXT) && obj_proto(O(A(0))) != (V_ISOBJ(p) ? O(p) : NULL)) { *ret = V_FALSE; return 0; }
  obj_set_proto(rt, O(A(0)), V_ISOBJ(p) ? O(p) : NULL);
  *ret = V_TRUE;
  return 0;
}
NATIVE(reflect_has) {
  if (need_obj(rt, A(0)) < 0) return -1;
  int r = has_elem(rt, O(A(0)), A(1));
  if (r < 0) return -1;
  *ret = V_BOOL(r);
  return 0;
}
NATIVE(reflect_is_ext) { if (need_obj(rt, A(0)) < 0) return -1; *ret = V_BOOL(O(A(0))->of & OF_EXT); return 0; }
NATIVE(reflect_prevent_ext) { if (need_obj(rt, A(0)) < 0) return -1; O(A(0))->of &= ~OF_EXT; if (O(A(0))->cls == JC_ARRAY) O(A(0))->of |= OF_ARRSLOW; *ret = V_TRUE; return 0; }
NATIVE(reflect_own_keys) {
  if (need_obj(rt, A(0)) < 0) return -1;
  jobj *k;
  if (get_own_keys(rt, O(A(0)), 3, &k) < 0) return -1;
  *ret = V_OBJ(k);
  return 0;
}

void init_reflect(js_rt *rt) {
  jobj *r = obj_new(rt);
  define_native(rt, r, "apply", reflect_apply, 3);
  define_native(rt, r, "construct", reflect_construct, 2);
  define_native(rt, r, "defineProperty", reflect_define_property, 3);
  define_native(rt, r, "deleteProperty", reflect_delete_property, 2);
  define_native(rt, r, "get", reflect_get, 2);
  define_native(rt, r, "set", reflect_set, 3);
  define_native(rt, r, "getOwnPropertyDescriptor", reflect_gopd, 2);
  define_native(rt, r, "getPrototypeOf", reflect_get_proto, 1);
  define_native(rt, r, "setPrototypeOf", reflect_set_proto, 2);
  define_native(rt, r, "has", reflect_has, 2);
  define_native(rt, r, "isExtensible", reflect_is_ext, 1);
  define_native(rt, r, "preventExtensions", reflect_prevent_ext, 1);
  define_native(rt, r, "ownKeys", reflect_own_keys, 1);
  obj_def(rt, r, &rt->s_toStringTag->h, V_STR(str_cstr(rt, "Reflect")), P_C);
  define_val(rt, rt->global, "Reflect", V_OBJ(r), P_HIDDEN);
}
