// SPDX-License-Identifier: GPL-2.0-or-later
/* Iterator prototypes, array iterators, generator objects. */
#include "jsi.h"
#include <stdlib.h>

jobj *iter_result(js_rt *rt, jsval v, int done) {
  jobj *o = obj_new(rt);
  obj_add(rt, o, rt->a_value, v, P_DEFAULT);
  obj_add(rt, o, rt->a_done, V_BOOL(done), P_DEFAULT);
  return o;
}

int iterate_to_array(js_rt *rt, jsval iterable, jobj **out) {
  jobj *a = arr_new(rt, 0);
  uint32_t m = TMP_MARK(rt);
  tmp_push(rt, V_OBJ(a));
  jsval it, nx;
  if (get_iterator(rt, iterable, &it, &nx) < 0) { TMP_RESET(rt, m); return -1; }
  tmp_push(rt, it); tmp_push(rt, nx);
  for (;;) {
    jsval v; int done;
    if (native_poll_n(rt, POLL_CALL) < 0) { iter_close(rt, it); TMP_RESET(rt, m); return -1; }
    if (iter_step(rt, it, nx, &v, &done) < 0) { TMP_RESET(rt, m); return -1; }
    if (done) break;
    if (arr_push(rt, a, v) < 0) { iter_close(rt, it); TMP_RESET(rt, m); return -1; }   /* an iterator without an end */
  }
  TMP_RESET(rt, m);
  *out = a;
  return 0;
}

NATIVE(iter_self) { *ret = this_; return 0; }

/* ---- array iterators ---- */

jobj *array_iter_new(js_rt *rt, jsval obj, int kind) {
  jobj *ai = obj_alloc(rt, JC_ARRAYITER, rt->array_iter_proto);
  ai->u.it.obj = obj; ai->u.it.i = 0; ai->u.it.kind = kind;
  return ai;
}

NATIVE(array_iter_next) {
  if (!V_ISOBJ(this_) || O(this_)->cls != JC_ARRAYITER) return THROW_TYPE("next method called on incompatible receiver");
  jobj *ai = O(this_);
  jsval arr = ai->u.it.obj;
  if (arr == V_UNDEF) { *ret = V_OBJ(iter_result(rt, V_UNDEF, 1)); return 0; }
  uint32_t len;
  if (V_ISOBJ(arr) && O(arr)->cls == JC_ARRAY) len = O(arr)->u.arr.len;
  else { long long l = js_length(rt, arr); if (l < 0) return -1; len = (uint32_t)l; }
  if (ai->u.it.i >= len) { ai->u.it.obj = V_UNDEF; *ret = V_OBJ(iter_result(rt, V_UNDEF, 1)); return 0; }
  uint32_t i = ai->u.it.i++;
  jsval v = V_UNDEF;
  if (ai->u.it.kind != 0 && get_index(rt, arr, i, &v) < 0) return -1;
  if (ai->u.it.kind == 0) v = V_NUM(i);
  else if (ai->u.it.kind == 2) {
    jsval pair[2] = { V_NUM(i), v };
    v = V_OBJ(arr_from(rt, pair, 2));
  }
  *ret = V_OBJ(iter_result(rt, v, 0));
  return 0;
}

/* ---- generators ---- */

static int gen_method(js_rt *rt, jsval this_, int mode, jsval v, jsval *ret) {
  if (!V_ISOBJ(this_) || O(this_)->cls != JC_GENERATOR || !O(this_)->u.gen || O(this_)->u.gen->kind != 0)
    return THROW_TYPE("next method called on incompatible receiver");
  jsval r; int done;
  if (gen_resume(rt, O(this_), mode, v, &r, &done) < 0) return -1;
  if (done == -1) { *ret = r; return 0; }
  *ret = V_OBJ(iter_result(rt, r, done));
  return 0;
}
NATIVE(gen_next) { return gen_method(rt, this_, 0, A(0), ret); }
NATIVE(gen_throw) { return gen_method(rt, this_, 1, A(0), ret); }
NATIVE(gen_return) { return gen_method(rt, this_, 2, A(0), ret); }
NATIVE(agen_next) { return agen_request(rt, this_, 0, A(0), ret); }
NATIVE(agen_throw) { return agen_request(rt, this_, 1, A(0), ret); }
NATIVE(agen_return) { return agen_request(rt, this_, 2, A(0), ret); }

/* ---- async-from-sync iterator (for await over a sync iterable) ---- */

NATIVE(wrap_not_done) { *ret = V_OBJ(iter_result(rt, A(0), 0)); return 0; }
NATIVE(wrap_done) { *ret = V_OBJ(iter_result(rt, A(0), 1)); return 0; }

/* the rest of next, return and throw once the sync iterator gave the result r:
 * cap settles with r's value, awaited, and r's done */
static void afs_continue(js_rt *rt, jobj *cap, jsval r) {
  uint32_t m = TMP_MARK(rt);
  jsval d, v;
  int done = 0;
  /* done is turned into a flag at once: the getter for value may run script code */
  if (get_prop(rt, r, rt->a_done, &d) < 0 || (done = to_bool(d), get_prop(rt, r, rt->a_value, &v)) < 0) {
    promise_settle(rt, cap, 1, js_exception(rt));
    return;
  }
  jobj *p;
  if (promise_resolve_value(rt, v, &p) < 0) { promise_settle(rt, cap, 1, js_exception(rt)); return; }
  tmp_push(rt, V_OBJ(p));
  jobj *wrap = native_new(rt, "", 1, done ? wrap_done : wrap_not_done, NULL);
  tmp_push(rt, V_OBJ(wrap));
  promise_then_internal(rt, p, V_OBJ(wrap), V_UNDEF, cap);
  TMP_RESET(rt, m);
}

NATIVE(afs_next) {
  if (!V_ISOBJ(this_) || O(this_)->cls != JC_ASYNCFROMSYNC) return THROW_TYPE("not an async-from-sync iterator");
  jobj *w = O(this_);
  jsval it = w->u.it.obj, nx, r;
  if (get_prop(rt, this_, rt->a_next, &nx) < 0) return -1;
  jobj *cap = promise_new(rt);
  uint32_t m = TMP_MARK(rt);
  tmp_push(rt, V_OBJ(cap));
  *ret = V_OBJ(cap);
  if (vm_call(rt, nx, it, argc ? 1 : 0, argv, &r) < 0 || !V_ISOBJ(r)) {
    jsval e = rt->has_exc ? js_exception(rt) : V_OBJ(make_error(rt, E_TYPE, str_cstr(rt, "Iterator result is not an object")));
    promise_settle(rt, cap, 1, e);
    TMP_RESET(rt, m);
    return 0;
  }
  afs_continue(rt, cap, r);
  TMP_RESET(rt, m);
  return 0;
}

/* return and throw: the sync iterator's method of that name, if it has
 * one, its result awaited as next's is. Without return, the value comes
 * back done. Without throw, the sync iterator is closed and the promise
 * rejected with a TypeError: the loop that called throw broke a protocol. */
static int afs_method(js_rt *rt, jsval this_, int argc, const jsval *argv, jsval *ret, int is_throw) {
  if (!V_ISOBJ(this_) || O(this_)->cls != JC_ASYNCFROMSYNC) return THROW_TYPE("not an async-from-sync iterator");
  jsval it = O(this_)->u.it.obj, fn, r;
  jobj *cap = promise_new(rt);
  uint32_t m = TMP_MARK(rt);
  tmp_push(rt, V_OBJ(cap));
  *ret = V_OBJ(cap);
  if (get_prop(rt, it, is_throw ? rt->a_throw_ : rt->a_return_, &fn) < 0) goto reject;
  if (!V_ISNULLISH(fn) && !obj_is_callable(fn)) { THROW_TYPE("%s is not a function", is_throw ? "throw" : "return"); goto reject; }
  if (V_ISNULLISH(fn)) {
    if (!is_throw) {
      promise_settle(rt, cap, 0, V_OBJ(iter_result(rt, A(0), 1)));
      TMP_RESET(rt, m);
      return 0;
    }
    jsval rf, rr;
    if (get_prop(rt, it, rt->a_return_, &rf) < 0) goto reject;
    if (!V_ISNULLISH(rf)) {
      if (!obj_is_callable(rf)) { THROW_TYPE("return is not a function"); goto reject; }
      if (vm_call(rt, rf, it, 0, NULL, &rr) < 0) goto reject;
      if (!V_ISOBJ(rr)) { THROW_TYPE("Iterator result is not an object"); goto reject; }
    }
    THROW_TYPE("The iterator does not provide a 'throw' method");
    goto reject;
  }
  if (vm_call(rt, fn, it, argc ? 1 : 0, argv, &r) < 0) goto reject;
  if (!V_ISOBJ(r)) { THROW_TYPE("Iterator result is not an object"); goto reject; }
  tmp_push(rt, r);
  afs_continue(rt, cap, r);
  TMP_RESET(rt, m);
  return 0;
reject:
  promise_settle(rt, cap, 1, js_exception(rt));
  TMP_RESET(rt, m);
  return 0;
}
NATIVE(afs_return) { (void)data; return afs_method(rt, this_, argc, argv, ret, 0); }
NATIVE(afs_throw) { (void)data; return afs_method(rt, this_, argc, argv, ret, 1); }

void init_iter(js_rt *rt) {
  jobj *ip = obj_alloc(rt, JC_OBJECT, rt->object_proto);
  rt->iterator_proto = ip;
  define_native_sym(rt, ip, rt->s_iterator, "[Symbol.iterator]", iter_self, 0);
  jobj *aip = obj_alloc(rt, JC_OBJECT, rt->object_proto);
  rt->async_iterator_proto = aip;
  define_native_sym(rt, aip, rt->s_asyncIterator, "[Symbol.asyncIterator]", iter_self, 0);

  jobj *arrit = obj_alloc(rt, JC_OBJECT, ip);
  rt->array_iter_proto = arrit;
  jobj *nf = native_new(rt, "next", 0, array_iter_next, NULL);
  rt->array_iter_next_fn = V_OBJ(nf);
  obj_def(rt, arrit, rt->a_next, V_OBJ(nf), P_HIDDEN);
  obj_def(rt, arrit, &rt->s_toStringTag->h, V_STR(str_cstr(rt, "Array Iterator")), P_C);

  /* generators */
  jobj *gp = obj_alloc(rt, JC_OBJECT, ip);
  rt->generator_proto = gp;
  define_native(rt, gp, "next", gen_next, 1);
  define_native(rt, gp, "return", gen_return, 1);
  define_native(rt, gp, "throw", gen_throw, 1);
  obj_def(rt, gp, &rt->s_toStringTag->h, V_STR(str_cstr(rt, "Generator")), P_C);
  jobj *gfp = obj_alloc(rt, JC_OBJECT, rt->function_proto);
  rt->generator_fn_proto = gfp;
  obj_def(rt, gfp, rt->a_prototype, V_OBJ(gp), P_C);
  obj_def(rt, gp, rt->a_constructor, V_OBJ(gfp), P_C);
  obj_def(rt, gfp, &rt->s_toStringTag->h, V_STR(str_cstr(rt, "GeneratorFunction")), P_C);

  jobj *agp = obj_alloc(rt, JC_OBJECT, aip);
  rt->async_generator_proto = agp;
  define_native(rt, agp, "next", agen_next, 1);
  define_native(rt, agp, "return", agen_return, 1);
  define_native(rt, agp, "throw", agen_throw, 1);
  obj_def(rt, agp, &rt->s_toStringTag->h, V_STR(str_cstr(rt, "AsyncGenerator")), P_C);
  jobj *agfp = obj_alloc(rt, JC_OBJECT, rt->function_proto);
  rt->async_generator_fn_proto = agfp;
  obj_def(rt, agfp, rt->a_prototype, V_OBJ(agp), P_C);
  obj_def(rt, agfp, &rt->s_toStringTag->h, V_STR(str_cstr(rt, "AsyncGeneratorFunction")), P_C);

  jobj *afp = obj_alloc(rt, JC_OBJECT, rt->function_proto);
  rt->async_fn_proto = afp;
  obj_def(rt, afp, &rt->s_toStringTag->h, V_STR(str_cstr(rt, "AsyncFunction")), P_C);

  jobj *afs = obj_alloc(rt, JC_OBJECT, aip);
  rt->async_from_sync_proto = afs;
  rt->async_from_sync_next = V_OBJ(native_new(rt, "next", 1, afs_next, NULL));
  define_native(rt, afs, "return", afs_return, 1);
  define_native(rt, afs, "throw", afs_throw, 1);
}
