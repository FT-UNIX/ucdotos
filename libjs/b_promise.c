// SPDX-License-Identifier: GPL-2.0-or-later
/* Promises and the job queue. The combinators (all, allSettled, race, any)
 * and finally are written in JavaScript, in the prelude at the end. */
#include "jsi.h"
#include <stdio.h>
#include <stdlib.h>

void enqueue_job(js_rt *rt, int kind, jsval a, jsval b, jsval c, jsval d) {
  uint32_t next = (rt->jtail + 1) & (rt->jcap - 1);
  if (next == rt->jhead) {
    uint32_t nc = rt->jcap * 2;
    uint64_t bytes = (uint64_t)nc * sizeof(job);   /* computed in 64 bits: the size must not wrap where size_t has 32 */
    if (nc <= rt->jcap || bytes != (size_t)bytes) jm_oom();
    job *nj = jm_xmalloc((size_t)bytes);
    uint32_t n = 0;
    for (uint32_t i = rt->jhead; i != rt->jtail; i = (i + 1) & (rt->jcap - 1)) nj[n++] = rt->jobs[i];
    free(rt->jobs);
    rt->jobs = nj; rt->jcap = nc; rt->jhead = 0; rt->jtail = n;
    next = n + 1;
  }
  job *j = &rt->jobs[rt->jtail];
  j->kind = kind; j->a = a; j->b = b; j->c = c; j->d = d;
  rt->jtail = next;
}

int js_jobs_pending(js_rt *rt) { return rt->jhead != rt->jtail; }

jobj *promise_new(js_rt *rt) {
  jobj *p = obj_alloc(rt, JC_PROMISE, rt->promise_proto);
  p->u.pr.value = V_UNDEF;
  return p;
}

static void unhandled_add(js_rt *rt, jobj *p) {
  if (rt->nunhandled == rt->unhcap) {
    rt->unhcap = rt->unhcap ? rt->unhcap * 2 : 16;
    rt->unhandled = jm_xrealloc(rt->unhandled, rt->unhcap * sizeof(jsval));
  }
  rt->unhandled[rt->nunhandled++] = V_OBJ(p);
}
static void unhandled_remove(js_rt *rt, jobj *p) {
  for (uint32_t i = 0; i < rt->nunhandled; i++)
    if (rt->unhandled[i] == V_OBJ(p)) { rt->unhandled[i] = rt->unhandled[--rt->nunhandled]; return; }
}

void promise_settle(js_rt *rt, jobj *p, int rejected, jsval v) {
  if (p->u.pr.state) return;
  p->u.pr.state = rejected ? 2 : 1;
  p->u.pr.value = v;
  preact *r = p->u.pr.reacts;
  p->u.pr.reacts = NULL;
  /* reactions were added in order at the head: reverse */
  preact *rev = NULL;
  while (r) { preact *n = r->next; r->next = rev; rev = r; r = n; }
  for (r = rev; r; ) {
    enqueue_job(rt, JOB_REACTION, rejected ? r->onrej : r->onful, r->cap, v, V_BOOL(rejected));
    preact *n = r->next;
    jm_free(rt, r, sizeof *r);
    r = n;
  }
  if (rejected && !p->u.pr.handled) unhandled_add(rt, p);
}

/* Resolving functions share a record: the promise and "already resolved".
 * It is an engine-private pair (a jacc: get holds the promise, set the
 * flag), not an object, and it hangs off each function under a private
 * symbol, so no script can reach it or change it. */
static jacc *resolving_record(js_rt *rt, jobj *p) {
  jacc *rec = gc_new(rt, sizeof(jacc), GT_ACC);
  rec->get = V_OBJ(p);
  rec->set = V_FALSE;
  return rec;
}

static int resolving_fn(js_rt *rt, int argc, const jsval *argv, void *data, int rejected) {
  /* data is the function object itself; the record hangs off it */
  jobj *self = data;
  int i = shape_find(self->sh, &rt->s_priv->h);
  if (i < 0) return 0;
  jsval rv = self->slots[i];
  if (!V_ISPTR(rv) || ((gch *)V_PTR(rv))->type != GT_ACC) return 0;
  jacc *rec = V_PTR(rv);
  if (rec->set != V_FALSE) return 0;
  rec->set = V_TRUE;
  if (!V_ISOBJ(rec->get) || O(rec->get)->cls != JC_PROMISE) return 0;
  jobj *p = O(rec->get);
  if (rejected) promise_settle(rt, p, 1, A(0));
  else return promise_resolve_fn(rt, p, A(0));
  return 0;
}
NATIVE(promise_resolve_cb) { (void)this_; (void)ret; return resolving_fn(rt, argc, argv, data, 0); }
NATIVE(promise_reject_cb) { (void)this_; (void)ret; return resolving_fn(rt, argc, argv, data, 1); }

static void make_resolvers(js_rt *rt, jobj *p, jsval *res, jsval *rej) {
  uint32_t m = TMP_MARK(rt);
  jacc *rec = resolving_record(rt, p);
  tmp_push(rt, V_P(rec));
  jobj *a = native_new(rt, "", 1, promise_resolve_cb, NULL);
  a->u.nat.data = a;
  obj_add(rt, a, &rt->s_priv->h, V_P(rec), 0);
  tmp_push(rt, V_OBJ(a));
  jobj *b = native_new(rt, "", 1, promise_reject_cb, NULL);
  b->u.nat.data = b;
  obj_add(rt, b, &rt->s_priv->h, V_P(rec), 0);
  TMP_RESET(rt, m);
  *res = V_OBJ(a); *rej = V_OBJ(b);
}

int promise_resolve_fn(js_rt *rt, jobj *p, jsval v) {
  if (v == V_OBJ(p)) { promise_settle(rt, p, 1, V_OBJ(make_error(rt, E_TYPE, str_cstr(rt, "Chaining cycle detected for promise")))); return 0; }
  if (!V_ISOBJ(v)) { promise_settle(rt, p, 0, v); return 0; }
  jsval then;
  tmp_push(rt, V_OBJ(p));
  int e = get_prop(rt, v, rt->a_then, &then);
  tmp_pop(rt, 1);
  if (e < 0) { promise_settle(rt, p, 1, js_exception(rt)); return 0; }
  if (!obj_is_callable(then)) { promise_settle(rt, p, 0, v); return 0; }
  enqueue_job(rt, JOB_THENABLE, V_OBJ(p), v, then, V_UNDEF);
  return 0;
}

/* capv: the promise the reaction settles (a Promise of ours), a capability
 * record for a promise that another constructor made (see new_capability),
 * or undefined. */
static int then_cap(js_rt *rt, jobj *p, jsval onful, jsval onrej, jsval capv) {
  if (p->u.pr.state == 2 && !p->u.pr.handled) unhandled_remove(rt, p);
  p->u.pr.handled = 1;
  if (p->u.pr.state == 0) {
    preact *r = jm_alloc(rt, sizeof *r);
    r->onful = onful; r->onrej = onrej; r->cap = capv; r->kind = 0;
    r->next = p->u.pr.reacts;
    p->u.pr.reacts = r;
    return 0;
  }
  int rejected = p->u.pr.state == 2;
  enqueue_job(rt, JOB_REACTION, rejected ? onrej : onful, capv, p->u.pr.value, V_BOOL(rejected));
  return 0;
}

int promise_then_internal(js_rt *rt, jobj *p, jsval onful, jsval onrej, jobj *cap) {
  return then_cap(rt, p, onful, onrej, cap ? V_OBJ(cap) : V_UNDEF);
}

/* ---- promises of other constructors ----
 * Promise.resolve.call(C, x), a subclass's then and the like must make
 * their promise with new C(executor), and settle it through the two
 * functions C hands to that executor. The record (a jacc: get holds
 * resolve, set holds reject) hangs off the executor under the private
 * symbol, like the record of the resolving functions. */
NATIVE(capability_executor) {
  (void)this_; (void)ret;
  jobj *self = data;
  int i = shape_find(self->sh, &rt->s_priv->h);
  if (i < 0) return 0;
  jacc *rec = V_PTR(self->slots[i]);
  if (rec->get != V_UNDEF || rec->set != V_UNDEF) return THROW_TYPE("Promise executor has already been invoked with non-undefined arguments");
  rec->get = A(0);
  rec->set = A(1);
  return 0;
}

/* *promise is the new object; *recp its record, to settle it with settle_cap. */
static int new_capability(js_rt *rt, jsval c, jsval *promise, jacc **recp) {
  if (!obj_is_ctor(c)) return THROW_TYPE("%s is not a constructor", V_ISOBJ(c) ? "object" : typeof_str(c));
  uint32_t m = TMP_MARK(rt);
  jacc *rec = gc_new(rt, sizeof(jacc), GT_ACC);
  rec->get = rec->set = V_UNDEF;
  tmp_push(rt, V_P(rec));
  jobj *ex = native_new(rt, "", 2, capability_executor, NULL);
  ex->u.nat.data = ex;
  tmp_push(rt, V_OBJ(ex));
  obj_add(rt, ex, &rt->s_priv->h, V_P(rec), 0);
  jsval exv = V_OBJ(ex), pv;
  if (vm_construct(rt, c, 1, &exv, c, &pv) < 0) { TMP_RESET(rt, m); return -1; }
  TMP_RESET(rt, m);
  if (!obj_is_callable(rec->get) || !obj_is_callable(rec->set)) return THROW_TYPE("Promise resolve or reject function is not callable");
  *promise = pv;
  *recp = rec;
  return 0;
}

/* settles the promise behind capv: resolves it with v, or rejects it */
static void settle_cap(js_rt *rt, jsval capv, int rejected, jsval v) {
  if (V_ISOBJ(capv)) {
    if (rejected) promise_settle(rt, O(capv), 1, v);
    else promise_resolve_fn(rt, O(capv), v);
  } else if (V_ISPTR(capv)) {
    jacc *rec = V_PTR(capv);
    jsval r;
    if (vm_call(rt, rejected ? rec->set : rec->get, V_UNDEF, 1, &v, &r) < 0) js_exception(rt);   /* nobody to tell */
  }
}

/* the constructor a method called on o makes its result with: o.constructor[Symbol.species], or Promise */
static int species_ctor(js_rt *rt, jsval o, jsval *out) {
  jsval c, sp;
  *out = V_OBJ(rt->promise_ctor);
  if (get_prop(rt, o, rt->a_constructor, &c) < 0) return -1;
  if (c == V_UNDEF) return 0;
  if (!V_ISOBJ(c)) return THROW_TYPE("The constructor property of a promise is not an object");
  tmp_push(rt, c);
  int e = get_prop(rt, c, &rt->s_species->h, &sp);
  tmp_pop(rt, 1);
  if (e < 0) return -1;
  if (V_ISNULLISH(sp)) return 0;
  if (!obj_is_ctor(sp)) return THROW_TYPE("object.constructor[Symbol.species] is not a constructor");
  *out = sp;
  return 0;
}

int promise_resolve_value(js_rt *rt, jsval v, jobj **out) {
  if (V_ISOBJ(v) && O(v)->cls == JC_PROMISE) {
    jsval c;
    if (get_prop(rt, v, rt->a_constructor, &c) < 0) return -1;
    if (c == V_OBJ(rt->promise_ctor)) { *out = O(v); return 0; }
  }
  jobj *p = promise_new(rt);
  tmp_push(rt, V_OBJ(p));
  promise_resolve_fn(rt, p, v);
  tmp_pop(rt, 1);
  *out = p;
  return 0;
}

void async_await(js_rt *rt, gen *g, jobj *genobj, jsval v) {
  (void)genobj;
  jobj *p;
  tmp_push(rt, V_P(g));
  if (promise_resolve_value(rt, v, &p) < 0) {
    jsval e = js_exception(rt);
    tmp_pop(rt, 1);
    enqueue_job(rt, JOB_ASYNC_RESUME, V_P(g), e, V_TRUE, V_UNDEF);
    return;
  }
  promise_then_internal(rt, p, V_P(g), V_P(g), NULL);
  tmp_pop(rt, 1);
}

static void report(js_rt *rt, const char *prefix, jsval e) {
  rt->exc = e; rt->has_exc = 1;
  rt->exc_file = NULL;
  const char *m = js_exception_message(rt);
  char *buf = malloc(strlen(m) + strlen(prefix) + 1);
  if (buf) { strcpy(buf, prefix); strcat(buf, m); js_print(rt, 2, buf, strlen(buf)); free(buf); }
  rt->has_exc = 0; rt->exc = V_UNDEF;
}

static void run_job(js_rt *rt, job *j) {
  switch (j->kind) {
  case JOB_REACTION: {
    jsval h = j->a, cap = j->b, v = j->c;
    int rejected = j->d == V_TRUE;
    if (V_ISPTR(h)) { async_resume(rt, (gen *)V_PTR(h), rejected, v); return; }
    if (obj_is_callable(h)) {
      jsval r;
      if (vm_call(rt, h, V_UNDEF, 1, &v, &r) < 0) {
        jsval e = js_exception(rt);
        if (V_ISOBJ(cap) || V_ISPTR(cap)) { tmp_push(rt, e); settle_cap(rt, cap, 1, e); tmp_pop(rt, 1); }
        else report(rt, "Uncaught (in promise) ", e);
        return;
      }
      tmp_push(rt, r);
      settle_cap(rt, cap, 0, r);
      tmp_pop(rt, 1);
      return;
    }
    settle_cap(rt, cap, rejected, v);
    return;
  }
  case JOB_THENABLE: {
    jobj *p = O(j->a);
    jsval res, rej, r;
    make_resolvers(rt, p, &res, &rej);
    tmp_push(rt, res); tmp_push(rt, rej);
    jsval args[2] = { res, rej };
    if (vm_call(rt, j->c, j->b, 2, args, &r) < 0) {
      jsval e = js_exception(rt);
      jsval rr;
      vm_call(rt, rej, V_UNDEF, 1, &e, &rr);
    }
    tmp_pop(rt, 2);
    return;
  }
  case JOB_ASYNC_RESUME:
    async_resume(rt, (gen *)V_PTR(j->a), j->c == V_TRUE, j->b);
    return;
  case JOB_CALL: {
    jsval r;
    if (vm_call(rt, j->a, V_UNDEF, 0, NULL, &r) < 0) report(rt, "Uncaught ", js_exception(rt));
    return;
  }
  }
}

void js_run_jobs(js_rt *rt) {
  if (rt->native_depth) return; /* jobs run only from the top level */
  while (rt->jhead != rt->jtail) {
    job j = rt->jobs[rt->jhead];
    /* keep the job's values reachable while it runs */
    tmp_push(rt, j.a); tmp_push(rt, j.b); tmp_push(rt, j.c); tmp_push(rt, j.d);
    rt->jhead = (rt->jhead + 1) & (rt->jcap - 1);
    run_job(rt, &j);
    rt->terminating = 0;   /* a stop ends this job, not the jobs after it (the host's limit trips again if needed) */
    tmp_pop(rt, 4);
    gc_maybe(rt);
  }
  while (rt->nunhandled) {
    jsval p = rt->unhandled[--rt->nunhandled];
    report(rt, "Uncaught (in promise) ", O(p)->u.pr.value);
  }
}

/* ---- Promise constructor and methods ---- */

NATIVE(promise_ctor) {
  jsval nt = rt->new_target;
  if (nt == V_UNDEF) return THROW_TYPE("Promise constructor cannot be invoked without 'new'");
  if (!obj_is_callable(A(0))) return THROW_TYPE("Promise resolver is not a function");
  jobj *p = obj_create_from_ctor(rt, nt, rt->promise_proto, JC_PROMISE);
  if (!p) return -1;
  p->u.pr.value = V_UNDEF;
  uint32_t m = TMP_MARK(rt);
  tmp_push(rt, V_OBJ(p));
  jsval res, rej, r;
  make_resolvers(rt, p, &res, &rej);
  tmp_push(rt, res); tmp_push(rt, rej);
  jsval args[2] = { res, rej };
  if (vm_call(rt, A(0), V_UNDEF, 2, args, &r) < 0) {
    jsval e = js_exception(rt);
    vm_call(rt, rej, V_UNDEF, 1, &e, &r);
  }
  TMP_RESET(rt, m);
  *ret = V_OBJ(p);
  return 0;
}

NATIVE(promise_then) {
  if (!V_ISOBJ(this_) || O(this_)->cls != JC_PROMISE) return THROW_TYPE("Promise.prototype.then called on incompatible receiver");
  jobj *p = O(this_);
  jsval c;
  if (species_ctor(rt, this_, &c) < 0) return -1;
  jsval f = obj_is_callable(A(0)) ? A(0) : V_UNDEF, r = obj_is_callable(A(1)) ? A(1) : V_UNDEF;
  if (c == V_OBJ(rt->promise_ctor)) {
    jobj *cap = promise_new(rt);
    then_cap(rt, p, f, r, V_OBJ(cap));
    *ret = V_OBJ(cap);
    return 0;
  }
  jsval pv; jacc *rec;
  tmp_push(rt, c);
  int e = new_capability(rt, c, &pv, &rec);
  tmp_pop(rt, 1);
  if (e < 0) return -1;
  then_cap(rt, p, f, r, V_P(rec));
  *ret = pv;
  return 0;
}

NATIVE(promise_species) { (void)argc; (void)argv; (void)data; (void)rt; *ret = this_; return 0; }

NATIVE(promise_catch) {
  jsval args[2] = { V_UNDEF, A(0) };
  return call_method(rt, this_, rt->a_then, 2, args, ret);
}

/* Promise.resolve and Promise.reject, called on any constructor */
static int resolve_or_reject(js_rt *rt, jsval this_, jsval x, int rejected, jsval *ret) {
  if (!V_ISOBJ(this_)) return THROW_TYPE("Promise.%s called on non-object", rejected ? "reject" : "resolve");
  if (!rejected && V_ISOBJ(x) && O(x)->cls == JC_PROMISE) {
    jsval c;
    if (get_prop(rt, x, rt->a_constructor, &c) < 0) return -1;
    if (c == this_) { *ret = x; return 0; }
  }
  if (this_ == V_OBJ(rt->promise_ctor)) {
    jobj *p = promise_new(rt);
    tmp_push(rt, V_OBJ(p));
    if (rejected) promise_settle(rt, p, 1, x);
    else promise_resolve_fn(rt, p, x);
    tmp_pop(rt, 1);
    *ret = V_OBJ(p);
    return 0;
  }
  jsval pv, r; jacc *rec;
  if (new_capability(rt, this_, &pv, &rec) < 0) return -1;
  uint32_t m = TMP_MARK(rt);
  tmp_push(rt, pv); tmp_push(rt, V_P(rec));
  int e = vm_call(rt, rejected ? rec->set : rec->get, V_UNDEF, 1, &x, &r);
  TMP_RESET(rt, m);
  if (e < 0) return -1;
  *ret = pv;
  return 0;
}

NATIVE(promise_resolve_static) { (void)argc; (void)data; return resolve_or_reject(rt, this_, A(0), 0, ret); }
NATIVE(promise_reject_static) { (void)argc; (void)data; return resolve_or_reject(rt, this_, A(0), 1, ret); }

void init_promise(js_rt *rt) {
  jobj *pp = obj_alloc(rt, JC_OBJECT, rt->object_proto);
  rt->promise_proto = pp;
  jobj *c = ctor_new(rt, "Promise", 1, promise_ctor, pp);
  rt->promise_ctor = c;
  jobj *then = native_new(rt, "then", 2, promise_then, NULL);
  rt->promise_then_fn = V_OBJ(then);
  obj_def(rt, pp, rt->a_then, V_OBJ(then), P_HIDDEN);
  define_native(rt, pp, "catch", promise_catch, 1);
  obj_def(rt, pp, &rt->s_toStringTag->h, V_STR(str_cstr(rt, "Promise")), P_C);
  define_native(rt, c, "resolve", promise_resolve_static, 1);
  define_native(rt, c, "reject", promise_reject_static, 1);
  obj_def_acc(rt, c, &rt->s_species->h, V_OBJ(native_new(rt, "get [Symbol.species]", 0, promise_species, NULL)), V_UNDEF, P_C);
  define_val(rt, rt->global, "Promise", V_OBJ(c), P_HIDDEN);
}

/* Built-ins that are clearer in JavaScript. They run once per runtime. */
static const char prelude[] =
  "(function(){\n"
  "var def = function(o, n, f) { Object.defineProperty(o, n, { value: f, writable: true, configurable: true, enumerable: false }); };\n"
  "var P = Promise;\n"
  "def(P.prototype, 'finally', function(f) {\n"
  "  if (typeof f !== 'function') return this.then(f, f);\n"
  "  var C = this.constructor || P;\n"
  "  return this.then(function(v) { return C.resolve(f()).then(function() { return v; }); },\n"
  "                   function(e) { return C.resolve(f()).then(function() { throw e; }); });\n"
  "});\n"
  "var defp = Object.defineProperty, TE = TypeError, AE = AggregateError;\n"
  "function cap(C) {\n"
  "  var res, rej;\n"
  "  var p = new C(function(a, b) {\n"
  "    if (res !== undefined || rej !== undefined) throw new TE('Promise executor has already been invoked with non-undefined arguments');\n"
  "    res = a; rej = b;\n"
  "  });\n"
  "  if (typeof res !== 'function' || typeof rej !== 'function') throw new TE('Promise resolve or reject function is not callable');\n"
  "  return { p: p, res: res, rej: rej };\n"
  "}\n"
  "function put(list, k, v) { defp(list, k, { value: v, writable: true, enumerable: true, configurable: true }); }\n"
  "function combine(name, C, it, onEach, onEmpty) {\n"
  "  if ((typeof C !== 'object' && typeof C !== 'function') || C === null) throw new TE('Promise.' + name + ' called on non-object');\n"
  "  var c = cap(C);\n"
  "  try {\n"
  "    var resolve = C.resolve;\n"
  "    if (typeof resolve !== 'function') throw new TE('Promise resolve or reject function is not callable');\n"
  "    var st = { n: 1, list: [] }, i = 0;\n"
  "    for (var x of it) { put(st.list, i, undefined); st.n++; onEach(c, st, resolve.call(C, x), i++); }\n"
  "    if (--st.n === 0) onEmpty(c, st);\n"
  "  } catch (e) { c.rej(e); }\n"
  "  return c.p;\n"
  "}\n"
  "function once(f) { var called = false; return function(v) { if (called) return; called = true; f(v); }; }\n"
  "def(P, 'all', { all(it) { return combine('all', this, it, function(c, st, p, k) {\n"
  "  p.then(once(function(v) { put(st.list, k, v); if (--st.n === 0) c.res(st.list); }), c.rej);\n"
  "}, function(c, st) { c.res(st.list); }); } }.all);\n"
  "def(P, 'allSettled', { allSettled(it) { return combine('allSettled', this, it, function(c, st, p, k) {\n"
  "  p.then(once(function(v) { put(st.list, k, { status: 'fulfilled', value: v }); if (--st.n === 0) c.res(st.list); }),\n"
  "         once(function(e) { put(st.list, k, { status: 'rejected', reason: e }); if (--st.n === 0) c.res(st.list); }));\n"
  "}, function(c, st) { c.res(st.list); }); } }.allSettled);\n"
  "def(P, 'race', { race(it) { return combine('race', this, it, function(c, st, p) { p.then(c.res, c.rej); }, function() {}); } }.race);\n"
  "def(P, 'any', { any(it) { return combine('any', this, it, function(c, st, p, k) {\n"
  "  p.then(c.res, once(function(e) { put(st.list, k, e); if (--st.n === 0) c.rej(new AE(st.list, 'All promises were rejected')); }));\n"
  "}, function(c, st) { c.rej(new AE(st.list, 'All promises were rejected')); }); } }.any);\n"
  "var AP = Array.prototype, slice = AP.slice;\n"
  "def(AP, 'toSorted', function(cmp) { return slice.call(this).sort(cmp); });\n"
  "def(AP, 'toReversed', function() { return slice.call(this).reverse(); });\n"
  "def(AP, 'toSpliced', function() { var a = slice.call(this); a.splice.apply(a, arguments); return a; });\n"
  "def(AP, 'with', function(i, v) { var a = slice.call(this), n = a.length; i = Math.trunc(i) || 0; if (i < 0) i += n;\n"
  "  if (i < 0 || i >= n) throw new RangeError('Invalid index'); a[i] = v; return a; });\n"
  "def(Object, 'groupBy', function(items, fn) { var out = Object.create(null), i = 0;\n"
  "  for (var x of items) { var k = fn(x, i++); (out[k] || (out[k] = [])).push(x); } return out; });\n"
  "def(Map, 'groupBy', function(items, fn) { var out = new Map(), i = 0;\n"
  "  for (var x of items) { var k = fn(x, i++); if (!out.has(k)) out.set(k, []); out.get(k).push(x); } return out; });\n"
  "def(String.prototype, 'isWellFormed', function() { return !/[\\ud800-\\udbff](?![\\udc00-\\udfff])|(?:[^\\ud800-\\udbff]|^)[\\udc00-\\udfff]/.test(String(this)); });\n"
  "})();\n";

void init_prelude(js_rt *rt) {
  if (js_eval(rt, prelude, sizeof prelude - 1, "<prelude>", NULL) < 0) {
    const char *m = js_exception_message(rt);
    js_print(rt, 2, m, strlen(m));
    js_exception(rt);
  }
}
