// SPDX-License-Identifier: GPL-2.0-or-later
/* The bytecode interpreter.
 *
 * JavaScript calls never recurse in C: a call pushes a frame on rt->frames
 * and the loop goes on in the callee. C recursion happens only when native
 * code calls back into JavaScript (vm_call), when a generator or async
 * function is resumed, and for getters, setters and super(); its depth is
 * limited and runs out as a RangeError.
 *
 * Exceptions unwind through a handler stack (rt->hs). Each frame owns the
 * handlers above its hbase. Generators and async functions keep their frame
 * (locals, operand stack, handlers) in a gen record while suspended. */
#include "jsi.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#define COLD __attribute__((noinline, cold))

enum { VM_RET = 0, VM_YIELD = 1, VM_AWAIT = 2, VM_CONTINUE = 3 };
/* The loop returns VM_CONTINUE after this many back-edges and calls, and
 * vm_exec enters it again. V8 does not replace a running wasm function with
 * its optimized version (no on-stack replacement), so a script that never
 * left vm_run would stay in baseline code. */
#define VM_SLICE 65536

static inline uint16_t rd16(const uint8_t *p) { uint16_t v; memcpy(&v, p, 2); return v; }
static inline int32_t rd32(const uint8_t *p) { int32_t v; memcpy(&v, p, 4); return v; }

static COLD int stack_overflow(js_rt *rt) { return throw_err(rt, E_RANGE, "Maximum call stack size exceeded"); }

/* ---- closures ---- */

jobj *closure_new(js_rt *rt, funcbc *fb, env *e, jobj *unused) {
  (void)unused;
  jobj *f;
  uint32_t fl = fb->flags;
  if (fl & (FB_ARROW | FB_METHOD | FB_CLASSCTOR)) {
    f = obj_with_shape(rt, JC_FUNCTION, rt->func_shape);
    if (fl & (FB_GEN | FB_ASYNC)) obj_set_proto(rt, f, (fl & FB_GEN) ? ((fl & FB_ASYNC) ? rt->async_generator_fn_proto : rt->generator_fn_proto) : rt->async_fn_proto);
    if ((fl & FB_GEN) && !(fl & FB_ARROW)) {
      f->u.fn.fb = fb;
      jobj *p = obj_alloc(rt, JC_OBJECT, (fl & FB_ASYNC) ? rt->async_generator_proto : rt->generator_proto);
      obj_add(rt, f, rt->a_prototype, V_OBJ(p), P_W);
    }
  } else if (fl & (FB_GEN | FB_ASYNC)) {
    f = obj_with_shape(rt, JC_FUNCTION, rt->func_shape);
    obj_set_proto(rt, f, (fl & FB_GEN) ? ((fl & FB_ASYNC) ? rt->async_generator_fn_proto : rt->generator_fn_proto) : rt->async_fn_proto);
    if (fl & FB_GEN) {
      jobj *p = obj_alloc(rt, JC_OBJECT, (fl & FB_ASYNC) ? rt->async_generator_proto : rt->generator_proto);
      obj_add(rt, f, rt->a_prototype, V_OBJ(p), P_W);
    }
  } else {
    f = obj_with_shape(rt, JC_FUNCTION, rt->func_shape_proto);
    f->u.fn.fb = fb;
    tmp_push(rt, V_OBJ(f));
    jobj *p = obj_new(rt);
    obj_add(rt, p, rt->a_constructor, V_OBJ(f), P_HIDDEN);
    f->slots[2] = V_OBJ(p);
    tmp_pop(rt, 1);
  }
  f->u.fn.fb = fb;
  f->u.fn.env = e;
  f->u.fn.home = V_UNDEF;
  f->u.fn.thisv = V_UNDEF;
  f->u.fn.newtarget = V_UNDEF;
  f->slots[0] = V_NUM(fb->length);
  f->slots[1] = V_STR(fb->name);
  return f;
}

/* ---- frames ---- */

/* argv is on the VM stack, with room above it. */
static int setup_frame(js_rt *rt, jobj *fn, jsval *argv, int argc, jsval thisv, jsval nt, jsval *ret, int flags) {
  funcbc *fb = fn->u.fn.fb;
  if (UNLIKELY(rt->nframes >= MAX_FRAMES)) return stack_overflow(rt);
  int np = fb->nparams;
  jsval *base;
  int start;
  if (argc > np && (fb->flags & FB_ARGS)) {
    base = argv + argc;
    if (base + fb->nlocals + fb->maxstack > rt->stack_end) return stack_overflow(rt);
    memcpy(base, argv, np * sizeof(jsval));
    start = np;
  } else {
    base = argv;
    if (base + fb->nlocals + fb->maxstack > rt->stack_end) return stack_overflow(rt);
    start = argc < np ? argc : np;
  }
  for (int i = start; i < fb->nlocals; i++) base[i] = V_UNDEF;
  frame *f = &rt->frames[rt->nframes++];
  f->fb = fb; f->fn = fn;
  f->pc = fb->code;
  f->base = base;
  f->sp = base + fb->nlocals;
  f->env = fn->u.fn.env;
  if (fb->flags & FB_ARROW) { thisv = fn->u.fn.thisv; nt = fn->u.fn.newtarget; }
  else if (!(fb->flags & FB_STRICT) && !V_ISOBJ(thisv)) {
    /* sloppy code: without a this it is the global object, and a primitive this is wrapped */
    if (V_ISNULLISH(thisv)) thisv = V_OBJ(rt->global);
    else if (V_ISNUM(thisv) || V_ISSTR(thisv) || V_ISBOOL(thisv) || V_ISSYM(thisv)) {
      jobj *box = to_object(rt, thisv);
      if (box) thisv = V_OBJ(box);
    }
  }
  f->thisv = thisv;
  f->newtarget = nt;
  f->argv = argv; f->argc = argc;
  f->ret = ret;
  f->hbase = rt->nhs;
  f->flags = flags;
  f->g = NULL;
  return 0;
}

static COLD void push_handler(js_rt *rt, const uint8_t *pc, jsval *sp, env *e, int kind) {
  if (rt->nhs == rt->hscap) {
    rt->hscap = rt->hscap ? rt->hscap * 2 : 64;
    rt->hs = jm_xrealloc(rt->hs, rt->hscap * sizeof(handler));
  }
  handler *h = &rt->hs[rt->nhs++];
  h->pc = pc; h->sp = sp; h->env = e; h->kind = kind; h->frame = rt->nframes - 1;
}

/* save a generator activation; the frame is then popped by the caller */
static COLD void save_gen(js_rt *rt, frame *f, const uint8_t *pc, jsval *sp) {
  gen *g = f->g;
  uint32_t n = sp - f->base;
  if (g->nvals < n) {
    uint32_t nc = n < 16 ? 16 : n;
    g->vals = jm_realloc(rt, g->vals, g->nvals * sizeof(jsval), nc * sizeof(jsval));
    g->nvals = nc;
  }
  if (n) memcpy(g->vals, f->base, n * sizeof(jsval));
  g->nlocals = n;
  g->pc = pc - f->fb->code;
  g->strictx = f->flags & FR_STRICTX;
  g->env = f->env;
  g->thisv = f->thisv;
  g->newtarget = f->newtarget;
  uint32_t nh = rt->nhs - f->hbase;
  if (nh != g->nhs) {
    g->hs = jm_realloc(rt, g->hs, g->nhs * sizeof(struct hsave), (nh ? nh : 1) * sizeof(struct hsave));
    g->nhs = nh;
  }
  for (uint32_t i = 0; i < nh; i++) {
    handler *h = &rt->hs[f->hbase + i];
    g->hs[i].pc = h->pc - f->fb->code;
    g->hs[i].sp = h->sp - f->base;
    g->hs[i].env = h->env;
    g->hs[i].kind = h->kind;
  }
  rt->nhs = f->hbase;
  g->state = GS_SUSPENDED;
}

/* ---- slow paths ---- */

static int is_special_cls(jobj *o) { return o->cls == JC_ARRAY || o->cls == JC_STRING || o->cls == JC_ARGUMENTS; }

static COLD int getfield_slow(js_rt *rt, jsval o, jatom key, ic *c, jsval *out) {
  if (V_ISOBJ(o)) {
    jobj *ob = O(o), *p = ob;
    while (p) {
      if (is_special_cls(p) && key == rt->a_length) break;
      int i = shape_find(p->sh, key);
      if (i >= 0) {
        if (p->sh->props[i].attrs & P_ACC) break;
        if (!(ob->sh->h.flags & SH_DICT)) {
          c->sh = ob->sh; c->slot = i;
          if (p == ob) { c->holder = NULL; c->hsh = NULL; }
          else { c->holder = p; c->hsh = p->sh; c->epoch = rt->ic_epoch; }
        }
        *out = p->slots[i];
        return 0;
      }
      p = p->sh->proto;
    }
  }
  return get_prop(rt, o, key, out);
}

static COLD int setfield_slow(js_rt *rt, jsval o, jatom key, jsval v, ic *c, int strict) {
  if (V_ISOBJ(o)) {
    jobj *ob = O(o);
    if (!(ob->sh->h.flags & SH_DICT) && !is_special_cls(ob)) {
      int i = shape_find(ob->sh, key);
      if (i >= 0) {
        if ((ob->sh->props[i].attrs & (P_W | P_ACC)) == P_W) {
          c->sh = ob->sh; c->slot = i; c->hsh = NULL;
          ob->slots[i] = v;
          return 0;
        }
      } else if (ob->of & OF_EXT) {
        for (jobj *p = ob->sh->proto; p; p = p->sh->proto) {
          if (is_special_cls(p) && key == rt->a_length) goto generic;
          int k = shape_find(p->sh, key);
          if (k >= 0) {
            if ((p->sh->props[k].attrs & (P_W | P_ACC)) != P_W) goto generic;
            break;
          }
        }
        shape *old = ob->sh;
        obj_add(rt, ob, key, v, P_DEFAULT);
        if (ob->sh != old && !(ob->sh->h.flags & SH_DICT)) {
          c->sh = old; c->hsh = ob->sh; c->slot = ob->sh->n - 1; c->epoch = rt->ic_epoch;
        }
        return 0;
      }
    }
  }
generic:
  return set_prop_ex(rt, o, key, v, o, strict);
}

static COLD int throw_not_defined(js_rt *rt, jatom key) {
  char *k = str_to_utf8(rt, ATOM_STR(key), NULL);
  int r = throw_err(rt, E_REFERENCE, "%s is not defined", k ? k : "");
  free(k);
  return r;
}
static COLD int throw_tdz(js_rt *rt, jsval namev) {
  char *k = V_ISSTR(namev) ? str_to_utf8(rt, S(namev), NULL) : NULL;
  int r = throw_err(rt, E_REFERENCE, "Cannot access '%s' before initialization", k ? k : "");
  free(k);
  return r;
}

static COLD int global_get(js_rt *rt, jatom key, ic *c, jsval *out) {
  int i = shape_find(rt->glex->sh, key);
  if (i >= 0) {
    jsval v = rt->glex->slots[i];
    if (v == V_HOLE) return throw_tdz(rt, atom_val(key));
    c->holder = rt->glex; c->slot = i; c->epoch = rt->ic_epoch;
    *out = v;
    return 0;
  }
  jobj *g = rt->global;
  i = shape_find(g->sh, key);
  if (i >= 0) {
    if (g->sh->props[i].attrs & P_ACC) return get_prop(rt, V_OBJ(g), key, out);
    c->holder = g; c->slot = i; c->epoch = rt->ic_epoch;
    *out = g->slots[i];
    return 0;
  }
  if (!has_prop(rt, g, key)) return throw_not_defined(rt, key);
  return get_prop(rt, V_OBJ(g), key, out);
}

static COLD int global_set(js_rt *rt, jatom key, jsval v, ic *c, int strict) {
  int i = shape_find(rt->glex->sh, key);
  if (i >= 0) {
    if (rt->glex->slots[i] == V_HOLE) return throw_tdz(rt, atom_val(key));
    if (!(rt->glex->sh->props[i].attrs & P_W)) return THROW_TYPE("Assignment to constant variable.");
    rt->glex->slots[i] = v;
    c->holder = rt->glex; c->slot = i; c->epoch = rt->ic_epoch;
    return 0;
  }
  jobj *g = rt->global;
  i = shape_find(g->sh, key);
  if (i >= 0 && (g->sh->props[i].attrs & (P_W | P_ACC)) == P_W) {
    g->slots[i] = v;
    c->holder = g; c->slot = i; c->epoch = rt->ic_epoch;
    return 0;
  }
  if (i < 0 && !has_prop(rt, g, key)) {
    if (strict) return throw_not_defined(rt, key);
    return obj_add(rt, g, key, v, P_DEFAULT);
  }
  return set_prop_ex(rt, V_OBJ(g), key, v, V_OBJ(g), strict);
}

static COLD int add_slow(js_rt *rt, jsval a, jsval b, jsval *out) {
  jsval pa, pb;
  if (to_primitive(rt, a, 0, &pa) < 0) return -1;
  tmp_push(rt, pa);   /* the second conversion may run script code; pa may be a new string */
  int e = to_primitive(rt, b, 0, &pb);
  tmp_pop(rt, 1);
  if (e < 0) return -1;
  if (V_ISSTR(pa) || V_ISSTR(pb)) {
    jstr *sa = to_string(rt, pa);
    if (!sa) return -1;
    tmp_push(rt, V_STR(sa));
    jstr *sb2 = to_string(rt, pb);
    tmp_pop(rt, 1);
    if (!sb2) return -1;
    jstr *r = str_concat(rt, sa, sb2);
    if (!r) return -1;
    *out = V_STR(r);
    return 0;
  }
  double x, y;
  if (to_number(rt, pa, &x) < 0 || to_number(rt, pb, &y) < 0) return -1;
  *out = V_NUM(x + y);
  return 0;
}

static double js_pow(double x, double y) {
  if (y != y) return NAN;
  if ((x == 1 || x == -1) && isinf(y)) return NAN;
  return pow(x, y);
}

static COLD int arith_slow(js_rt *rt, int op, jsval a, jsval b, jsval *out) {
  double x, y;
  if (to_number(rt, a, &x) < 0 || to_number(rt, b, &y) < 0) return -1;
  double r;
  switch (op) {
  case OP_SUB: r = x - y; break;
  case OP_MUL: r = x * y; break;
  case OP_DIV: r = x / y; break;
  case OP_MOD: r = fmod(x, y); break;
  case OP_EXP: r = js_pow(x, y); break;
  case OP_BAND: r = to_int32_d(x) & to_int32_d(y); break;
  case OP_BOR: r = to_int32_d(x) | to_int32_d(y); break;
  case OP_BXOR: r = to_int32_d(x) ^ to_int32_d(y); break;
  case OP_SHL: r = (int32_t)((uint32_t)to_int32_d(x) << (to_int32_d(y) & 31)); break;
  case OP_SAR: r = to_int32_d(x) >> (to_int32_d(y) & 31); break;
  case OP_SHR: r = (uint32_t)to_int32_d(x) >> (to_int32_d(y) & 31); break;
  default: r = NAN;
  }
  *out = V_NUM(r);
  return 0;
}

static COLD int compare_slow(js_rt *rt, int op, jsval a, jsval b, int *res) {
  int r;
  switch (op) {
  case OP_LT: if (js_less(rt, a, b, 1, &r) < 0) return -1; *res = r == 1; return 0;
  case OP_GT: if (js_less(rt, b, a, 0, &r) < 0) return -1; *res = r == 1; return 0;
  case OP_LE: if (js_less(rt, b, a, 0, &r) < 0) return -1; *res = r == 0; return 0;
  case OP_GE: if (js_less(rt, a, b, 1, &r) < 0) return -1; *res = r == 0; return 0;
  }
  return 0;
}

static COLD int throw_not_callable(js_rt *rt, jsval fnv, jsval name) {
  char *k = V_ISSTR(name) ? str_to_utf8(rt, S(name), NULL) : NULL;
  int r = THROW_TYPE("%s is not a function", k ? k : typeof_str(fnv));
  free(k);
  return r;
}

static int gen_call(js_rt *rt, jobj *fo, jsval thisv, int argc, const jsval *argv, jsval *ret);
static int async_call(js_rt *rt, jobj *fo, jsval thisv, int argc, const jsval *argv, jsval *ret);

int native_poll_slow(js_rt *rt) {
  rt->pollc = POLL_EVERY;
  int stop = rt->interrupt ? rt->interrupt(rt->interrupt_ctx) : 0;
  if (!stop) return 0;
  if (stop > 1) rt->terminating = 1;
  return throw_err(rt, E_ERROR, "interrupted");
}

static int vm_run(js_rt *rt, int throw_first, jsval *result);
static int vm_exec(js_rt *rt, int throw_first, jsval *result) {
  int st = vm_run(rt, throw_first, result);
  while (st == VM_CONTINUE) {
    int stop = rt->interrupt ? rt->interrupt(rt->interrupt_ctx) : 0;   /* not &&: 2 must stay 2 */
    if (stop) {
      if (stop > 1) rt->terminating = 1;
      throw_err(rt, E_ERROR, "interrupted");
      st = vm_run(rt, 1, result);
    } else st = vm_run(rt, 0, result);
  }
  return st;
}

/* A bound function may be bound again, any number of times. Bind
 * flattens the chain (b_object.c): callee and thisv are what runs, and the
 * bargs list holds the arguments. bound_fill writes them so that they end
 * at end, the innermost function's first; it takes one step per part that
 * has arguments, so never more steps than values it copies. */
static void bound_fill(const bargs *ba, jsval *end) {
  for (const bargs *p = ba->n ? ba : ba->next; p; p = p->next) {
    end -= p->n;
    memcpy(end, p->v, p->n * sizeof(jsval));
  }
}
/* arguments of a bound function call: the chain's bound arguments, then the given ones */
static jsval *bound_args(js_rt *rt, jobj *b, int argc, const jsval *argv, int *n) {
  uint32_t total = b->u.bound.ba->total;
  if ((size_t)total + argc > MAX_CALL_ARGS) { stack_overflow(rt); return NULL; }
  jsval *a = jm_xmalloc(((size_t)total + argc + 1) * sizeof(jsval));
  bound_fill(b->u.bound.ba, a + total);
  if (argc) memcpy(a + total, argv, argc * sizeof(jsval));
  *n = (int)total + argc;
  return a;
}
/* new.target after a bound function: [[Construct]] of each bound function
 * in the chain turns new.target into its target when new.target is that
 * bound function itself, so in the end it is the callee when new.target is
 * b or any bound function further up b's chain, and unchanged otherwise.
 * Only the second case needs a walk; it polls. */
static int bound_new_target(js_rt *rt, jobj *b, jsval *nt) {
  if (*nt == V_OBJ(b)) { *nt = b->u.bound.callee; return 0; }
  if (!V_ISOBJ(*nt) || O(*nt)->cls != JC_BOUND) return 0;
  jobj *x = O(*nt);
  if (x->u.bound.callee != b->u.bound.callee) return 0;
  uint32_t want = x->u.bound.ba->depth;
  for (jobj *p = b; p->cls == JC_BOUND && p->u.bound.ba->depth > want; ) {
    if (native_poll(rt) < 0) return -1;
    p = O(p->u.bound.target);
    if (p == x) { *nt = b->u.bound.callee; return 0; }
  }
  return 0;
}

static int vm_call2(js_rt *rt, jsval fnv, jsval thisv, int argc, const jsval *argv, jsval *ret);
static int vm_construct2(js_rt *rt, jsval fnv, int argc, const jsval *argv, jsval nt, jsval *ret);

/* A call from C. The function, the receiver and the arguments are roots
 * until it returns: the caller's array may be the only thing holding them,
 * and the callee (or a getter run while the call is set up) can collect. */
int vm_call(js_rt *rt, jsval fnv, jsval thisv, int argc, const jsval *argv, jsval *ret) {
  argroot ar = { argv, argc, thisv, fnv, rt->argroots };
  rt->argroots = &ar;
  rt->script_calls++;
  /* a native loop that calls script functions (a callback, an iterator's
   * next) collects here, as a script loop does at its back edge: the garbage
   * of a million calls must not pile up until the native returns */
  if (V_ISOBJ(fnv) && O(fnv)->cls == JC_FUNCTION) gc_maybe(rt);
  int r = vm_call2(rt, fnv, thisv, argc, argv, ret);
  rt->argroots = ar.prev;
  return r;
}

int vm_construct(js_rt *rt, jsval fnv, int argc, const jsval *argv, jsval nt, jsval *ret) {
  argroot ar = { argv, argc, nt, fnv, rt->argroots };
  rt->argroots = &ar;
  rt->script_calls++;
  /* a native loop that calls script functions (a callback, an iterator's
   * next) collects here, as a script loop does at its back edge: the garbage
   * of a million calls must not pile up until the native returns */
  if (V_ISOBJ(fnv) && O(fnv)->cls == JC_FUNCTION) gc_maybe(rt);
  int r = vm_construct2(rt, fnv, argc, argv, nt, ret);
  rt->argroots = ar.prev;
  return r;
}

static int vm_call2(js_rt *rt, jsval fnv, jsval thisv, int argc, const jsval *argv, jsval *ret) {
  *ret = V_UNDEF;
  if (!V_ISOBJ(fnv)) return THROW_TYPE("%s is not a function", typeof_str(fnv));
  jobj *fo = O(fnv);
  if (rt->native_depth >= MAX_NATIVE_DEPTH) return stack_overflow(rt);
  switch (fo->cls) {
  case JC_NATIVE: {
    rt->new_target = V_UNDEF;
    rt->native_depth++;
    int r = fo->u.nat.f(rt, thisv, argc, argv, ret, fo->u.nat.data);
    rt->native_depth--;
    if (UNLIKELY(argc >= 256)) native_work(rt, (size_t)argc >> 4);
    return r;
  }
  case JC_BOUND: {
    int n;
    jsval *a = bound_args(rt, fo, argc, argv, &n);
    if (!a) return -1;
    /* The merged list is rooted by the call that receives it. */
    rt->native_depth++;
    int r = vm_call(rt, fo->u.bound.callee, fo->u.bound.thisv, n, a, ret);
    rt->native_depth--;
    free(a);
    return r;
  }
  case JC_FUNCTION: {
    funcbc *fb = fo->u.fn.fb;
    if (fb->flags & FB_GEN) return gen_call(rt, fo, thisv, argc, argv, ret);
    if (fb->flags & FB_ASYNC) return async_call(rt, fo, thisv, argc, argv, ret);
    if (fb->flags & FB_CLASSCTOR) {
      char *k = str_to_utf8(rt, fb->name, NULL);
      int r = THROW_TYPE("Class constructor %s cannot be invoked without 'new'", k ? k : "");
      free(k);
      return r;
    }
    jsval *saved = rt->sp;
    jsval *base = rt->sp;
    if ((size_t)(rt->stack_end - base) < (size_t)argc + fb->nlocals + fb->maxstack) return stack_overflow(rt);
    if (argc) memcpy(base, argv, argc * sizeof(jsval));
    rt->sp = base + argc;
    if (setup_frame(rt, fo, base, argc, thisv, V_UNDEF, NULL, FR_ENTRY) < 0) { rt->sp = saved; return -1; }
    rt->native_depth++;
    int st = vm_exec(rt, 0, ret);
    rt->native_depth--;
    rt->sp = saved;
    return st < 0 ? -1 : 0;
  }
  default:
    return THROW_TYPE("object is not a function");
  }
}

static int vm_construct2(js_rt *rt, jsval fnv, int argc, const jsval *argv, jsval nt, jsval *ret) {
  *ret = V_UNDEF;
  if (!obj_is_ctor(fnv)) return THROW_TYPE("%s is not a constructor", obj_is_callable(fnv) ? "function" : typeof_str(fnv));
  if (rt->native_depth >= MAX_NATIVE_DEPTH) return stack_overflow(rt);
  jobj *fo = O(fnv);
  switch (fo->cls) {
  case JC_NATIVE: {
    int r;
    rt->native_depth++;
    if (fo->extra == 1) {
      jobj *th = obj_create_from_ctor(rt, nt, rt->object_proto, JC_OBJECT);
      if (!th) { rt->native_depth--; return -1; }
      tmp_push(rt, V_OBJ(th));
      rt->new_target = nt;
      jsval rv = V_UNDEF;
      r = fo->u.nat.f(rt, V_OBJ(th), argc, argv, &rv, fo->u.nat.data);
      tmp_pop(rt, 1);
      *ret = V_ISOBJ(rv) ? rv : V_OBJ(th);
    } else {
      rt->new_target = nt;
      r = fo->u.nat.f(rt, V_UNDEF, argc, argv, ret, fo->u.nat.data);
    }
    rt->new_target = V_UNDEF;
    rt->native_depth--;
    return r;
  }
  case JC_BOUND: {
    if (bound_new_target(rt, fo, &nt) < 0) return -1;
    int n;
    jsval *a = bound_args(rt, fo, argc, argv, &n);
    if (!a) return -1;
    rt->native_depth++;
    int r = vm_construct(rt, fo->u.bound.callee, n, a, nt, ret);
    rt->native_depth--;
    free(a);
    return r;
  }
  case JC_FUNCTION: {
    funcbc *fb = fo->u.fn.fb;
    jsval thisv = V_HOLE;
    if (!(fb->flags & FB_DERIVED)) {
      jobj *th = obj_create_from_ctor(rt, nt, rt->object_proto, JC_OBJECT);
      if (!th) return -1;
      thisv = V_OBJ(th);
    }
    jsval *saved = rt->sp;
    jsval *base = rt->sp;
    if ((size_t)(rt->stack_end - base) < (size_t)argc + 1 + fb->nlocals + fb->maxstack) return stack_overflow(rt);
    base[0] = thisv; /* keep the new object rooted */
    base++;
    if (argc) memcpy(base, argv, argc * sizeof(jsval));
    rt->sp = base + argc;
    if (setup_frame(rt, fo, base, argc, thisv, nt, NULL, FR_ENTRY | FR_CONSTRUCT) < 0) { rt->sp = saved; return -1; }
    rt->native_depth++;
    int st = vm_exec(rt, 0, ret);
    rt->native_depth--;
    rt->sp = saved;
    return st < 0 ? -1 : 0;
  }
  }
  return THROW_TYPE("not a constructor");
}

int call_method(js_rt *rt, jsval obj, jatom name, int argc, const jsval *argv, jsval *ret) {
  jsval f;
  /* A getter may delete the property and collect: the name is an atom that
   * only the shape may have kept alive, and it is read again below. */
  tmp_push(rt, atom_val(name));
  int e = get_prop(rt, obj, name, &f);
  tmp_pop(rt, 1);
  if (e < 0) return -1;
  if (!obj_is_callable(f)) {
    char *k = ATOM_ISSYM(name) ? NULL : str_to_utf8(rt, ATOM_STR(name), NULL);
    int r = THROW_TYPE("%s is not a function", k ? k : "method");
    free(k);
    return r;
  }
  return vm_call(rt, f, obj, argc, argv, ret);
}

jsval func_name(js_rt *rt, jobj *f) {
  int i = shape_find(f->sh, rt->a_name);
  if (i >= 0 && !(f->sh->props[i].attrs & P_ACC)) return f->slots[i];
  return V_STR(ATOM_STR(rt->a_empty));
}

/* ---- iteration ---- */

static COLD int is_plain_array_iter(js_rt *rt, jsval obj) {
  if (!V_ISOBJ(obj) || O(obj)->cls != JC_ARRAY) return 0;
  jobj *a = O(obj);
  if (a->sh->proto != rt->array_proto) return 0;
  int i = shape_find(rt->array_proto->sh, &rt->s_iterator->h);
  return i >= 0 && rt->array_proto->slots[i] == rt->array_values_fn && shape_find(a->sh, &rt->s_iterator->h) < 0;
}

int get_iterator(js_rt *rt, jsval obj, jsval *it, jsval *next) {
  if (is_plain_array_iter(rt, obj)) {
    jobj *ai = obj_alloc(rt, JC_ARRAYITER, rt->array_iter_proto);
    ai->u.it.obj = obj; ai->u.it.i = 0; ai->u.it.kind = 1;
    *it = V_OBJ(ai);
    *next = rt->array_iter_next_fn;
    return 0;
  }
  jsval m;
  if (get_prop(rt, obj, &rt->s_iterator->h, &m) < 0) return -1;
  if (!obj_is_callable(m)) return THROW_TYPE("%s is not iterable", V_ISNULLISH(obj) ? typeof_str(obj) : "object");
  jsval r;
  if (vm_call(rt, m, obj, 0, NULL, &r) < 0) return -1;
  if (!V_ISOBJ(r)) return THROW_TYPE("Result of the Symbol.iterator method is not an object");
  tmp_push(rt, r);
  int e = get_prop(rt, r, rt->a_next, next);
  tmp_pop(rt, 1);
  if (e < 0) return -1;
  *it = r;
  return 0;
}

/* one step: *done set, *val the value when not done */
int iter_step(js_rt *rt, jsval it, jsval next, jsval *val, int *done) {
  if (next == rt->array_iter_next_fn && V_ISOBJ(it) && O(it)->cls == JC_ARRAYITER && O(it)->u.it.kind == 1) {
    jobj *ai = O(it);
    jsval arr = ai->u.it.obj;
    if (arr == V_UNDEF) { *done = 1; return 0; }
    uint32_t len;
    if (V_ISOBJ(arr) && O(arr)->cls == JC_ARRAY) len = O(arr)->u.arr.len;
    else { long long l = js_length(rt, arr); if (l < 0) return -1; len = (uint32_t)l; }
    if (ai->u.it.i >= len) { ai->u.it.obj = V_UNDEF; *done = 1; return 0; }
    uint32_t i = ai->u.it.i++;
    *done = 0;
    if (V_ISOBJ(arr) && O(arr)->cls == JC_ARRAY && i < O(arr)->u.arr.dlen && O(arr)->u.arr.v[i] != V_HOLE) { *val = O(arr)->u.arr.v[i]; return 0; }
    return get_index(rt, arr, i, val);
  }
  jsval r;
  if (vm_call(rt, next, it, 0, NULL, &r) < 0) return -1;
  if (!V_ISOBJ(r)) return THROW_TYPE("Iterator result is not an object");
  tmp_push(rt, r);
  jsval d;
  int e = get_prop(rt, r, rt->a_done, &d);
  if (!e) {
    *done = to_bool(d);
    if (!*done) e = get_prop(rt, r, rt->a_value, val);
  }
  tmp_pop(rt, 1);
  return e;
}

int iter_close(js_rt *rt, jsval it) {
  if (!V_ISOBJ(it) || O(it)->cls == JC_ARRAYITER) return 0;
  jsval m;
  int pend = rt->has_exc; jsval pe = rt->exc;
  rt->has_exc = 0;
  if (pend) tmp_push(rt, pe);   /* return() may throw and catch: rt->exc does not keep pe alive */
  int e = get_prop(rt, it, rt->a_return_, &m);
  jsval r = V_OBJ(O(it));
  if (!e && !V_ISNULLISH(m)) {
    if (!obj_is_callable(m)) e = throw_err(rt, E_TYPE, "return is not a function");
    else e = vm_call(rt, m, it, 0, NULL, &r);
  }
  if (pend) { tmp_pop(rt, 1); rt->has_exc = 1; rt->exc = pe; return 0; }
  if (!e && !V_ISOBJ(r)) e = throw_err(rt, E_TYPE, "Iterator result is not an object");   /* IteratorClose */
  return e;
}

/* ---- the interpreter ---- */

#define SYNC() (f->pc = pc, rt->sp = sp)
#define LOAD() do { pc = f->pc; base = f->base; K = f->fb->consts; ICS = f->fb->ics; } while (0)
#define KATOM(k) ((jatom)V_PTR(K[k]))
/* The cache a slow path may fill. Site IC_NONE is shared by every site past
 * the 16-bit index, so it must stay empty: those fills go to a scratch entry. */
#define IC_SHARED(c) ((size_t)((c) - ICS) == IC_NONE)
#define ICW(c) (UNLIKELY(IC_SHARED(c)) ? &ic_scratch : (c))
#define THROWIF(e) do { if (UNLIKELY((e) < 0)) goto exception; } while (0)
/* the running function is strict code: a refused assignment or delete throws */
#define STRICT() ((f->fb->flags & FB_STRICT) || (f->flags & FR_STRICTX))
/* a loop's back edge: collect when the allocation debt is due, leave the slice when it is used up */
/* leaving vm_run before its slice is used up: the steps it took count
 * toward the run that called it (a native's callbacks run in nested runs,
 * each with a fresh slice, and would otherwise never reach the interrupt) */
#define LEAVE_CHARGE() do { \
    int used_ = budget > 0 ? VM_SLICE - budget + 1 : 1; \
    rt->charge += (size_t)used_; \
    if (rt->pollc > 0) rt->pollc -= used_;   /* a native that loops over callbacks reaches its poll sooner */ \
  } while (0)
#define BACKEDGE() do { \
    if (UNLIKELY(--budget <= 0 || rt->since_gc > rt->gc_threshold || rt->charge)) { \
      SYNC(); gc_maybe(rt); \
      if (rt->charge) { budget = rt->charge >= (size_t)budget ? 0 : budget - (int)rt->charge; rt->charge = 0; } \
      if (budget <= 0 || rt->over_limit) { f->sp = sp; return VM_CONTINUE; } \
    } \
  } while (0)

/* The code of a direct eval, compiled against the scopes of its call site
 * (rec) and run as an arrow function made in the caller's frame. */
static COLD int eval_direct(js_rt *rt, frame *f, jstr *src, jobj *rec, jsval *out) {
  size_t n;
  char *u = str_to_utf8(rt, src, &n);
  char err[256]; int line = 0;
  err[0] = 0;
  funcbc *fb = js_compile_eval(rt, u, n, rec, err, sizeof err, &line);
  free(u);
  if (!fb) return throw_err(rt, E_SYNTAX, "%s", err);
  uint32_t m = TMP_MARK(rt);
  tmp_push(rt, V_P(fb));
  jobj *fo = closure_new(rt, fb, f->env, NULL);
  fo->u.fn.thisv = f->thisv;
  fo->u.fn.newtarget = f->newtarget;
  fo->u.fn.home = f->fn ? f->fn->u.fn.home : V_UNDEF;
  tmp_push(rt, V_OBJ(fo));
  int r = vm_call(rt, V_OBJ(fo), V_UNDEF, 0, NULL, out);
  TMP_RESET(rt, m);
  return r;
}

/* Opcodes that are rare in hot loops, kept out of vm_run so that its body
 * stays small enough for V8 to compile it well. pc and sp are passed in and
 * out. Returns 0, or -1 when an exception was thrown. */
static COLD int vm_cold(js_rt *rt, frame *f, const uint8_t **pcp, jsval **spp, int opc) {
  const uint8_t *pc = *pcp;
  jsval *sp = *spp;
  jsval *base = f->base;
  const jsval *K = f->fb->consts;
  int r;
  jsval v;
  (void)base; (void)v; (void)r;
  switch (opc) {
    case OP_ROT4L: v = sp[-1]; sp[-1] = sp[-2]; sp[-2] = sp[-3]; sp[-3] = sp[-4]; sp[-4] = v; break; /* a b c d -> d a b c */
    case OP_SWAP2: { jsval a = sp[-4], b = sp[-3]; sp[-4] = sp[-2]; sp[-3] = sp[-1]; sp[-2] = a; sp[-1] = b; break; }

    /* ---- locals ---- */
    case OP_CHKLOC:
      if (UNLIKELY(base[rd16(pc)] == V_HOLE)) { SYNC(); throw_tdz(rt, K[rd16(pc + 2)]); goto exception; }
      pc += 4; break;

    /* ---- environments ---- */
    case OP_PUSHENV: {
      uint16_t n = rd16(pc); pc += 2;
      env *e = gc_new(rt, sizeof(env) + n * sizeof(jsval), GT_ENV);
      e->n = n;
      e->parent = f->env;
      for (uint16_t i = 0; i < n; i++) e->v[i] = V_UNDEF;
      f->env = e;
      break;
    }
    case OP_COPYENV: {
      env *o = f->env;
      env *e = gc_new(rt, sizeof(env) + o->n * sizeof(jsval), GT_ENV);
      e->n = o->n; e->parent = o->parent;
      memcpy(e->v, o->v, o->n * sizeof(jsval));
      f->env = e;
      break;
    }

    /* ---- globals ---- */
    case OP_TYPEOFGLOBAL: {
      jatom key = KATOM(rd16(pc)); pc += 2;
      SYNC();
      int i = shape_find(rt->glex->sh, key);
      if (i >= 0) {
        v = rt->glex->slots[i];
        if (v == V_HOLE) { throw_tdz(rt, atom_val(key)); goto exception; }
      } else if (has_prop(rt, rt->global, key)) { THROWIF(get_prop(rt, V_OBJ(rt->global), key, &v)); }
      else v = V_UNDEF;
      *sp++ = V_STR(ATOM_STR(typeof_atom(rt, v)));
      break;
    }
    case OP_DEFVAR: {
      jatom key = KATOM(rd16(pc)); pc += 2;
      SYNC();
      if (shape_find(rt->glex->sh, key) >= 0) {
        char *k = str_to_utf8(rt, ATOM_STR(key), NULL);
        throw_err(rt, E_SYNTAX, "Identifier '%s' has already been declared", k ? k : ""); free(k);
        goto exception;
      }
      if (shape_find(rt->global->sh, key) < 0) obj_add(rt, rt->global, key, V_UNDEF, P_W | P_E);
      break;
    }
    /* ---- vars of sloppy direct eval (compile.c ev_checks, eval_bind_vars) ----
     * The calling function keeps them in an object without prototype, in a
     * hidden variable of its own: undefined until an eval declares one. */
    case OP_STRICTX:
      if (*pc++) f->flags |= FR_STRICTX; else f->flags &= ~FR_STRICTX;
      break;
    case OP_EVGET: case OP_EVSET: case OP_EVDEL: {
      int d = pc[0];
      uint16_t idx = rd16(pc + 1);
      jatom key = KATOM(rd16(pc + 3));
      int pop = opc == OP_EVSET ? pc[5] : 0;
      pc += opc == OP_EVSET ? 6 : 5;
      int32_t off = rd32(pc);
      pc += 4;
      env *e = f->env;
      while (d--) e = e->parent;
      jsval ev = e->v[idx];
      if (!V_ISOBJ(ev)) break;
      int i = shape_find(O(ev)->sh, key);
      if (i < 0) break;
      if (opc == OP_EVGET) *sp++ = O(ev)->slots[i];
      else if (opc == OP_EVSET) { O(ev)->slots[i] = sp[-1]; if (pop) sp--; }
      else { obj_del_own(rt, O(ev), key); *sp++ = V_TRUE; }
      pc += off;
      break;
    }
    case OP_EVDEFVAR: case OP_EVDEFFUNC: {
      int global = pc[0], d = pc[1];
      uint16_t idx = rd16(pc + 2);
      jatom key = KATOM(rd16(pc + 4));
      pc += 6;
      SYNC();
      if (global) {
        /* the code of an eval at the top level: a property of the global object, deletable */
        if (opc == OP_EVDEFVAR) {
          if (shape_find(rt->glex->sh, key) >= 0) {
            char *k = str_to_utf8(rt, ATOM_STR(key), NULL);
            throw_err(rt, E_SYNTAX, "Identifier '%s' has already been declared", k ? k : ""); free(k);
            goto exception;
          }
          if (shape_find(rt->global->sh, key) < 0) obj_add(rt, rt->global, key, V_UNDEF, P_W | P_E | P_C);
        } else {
          v = sp[-1];   /* stays on the stack, rooted, until it is stored */
          int i = shape_find(rt->global->sh, key);
          if (i < 0) obj_add(rt, rt->global, key, v, P_W | P_E | P_C);
          else if (rt->global->sh->props[i].attrs & P_C) obj_def(rt, rt->global, key, v, P_W | P_E | P_C);
          else rt->global->slots[i] = v;
          sp--;
        }
        break;
      }
      env *e = f->env;
      while (d--) e = e->parent;
      if (!V_ISOBJ(e->v[idx])) e->v[idx] = V_OBJ(obj_alloc(rt, JC_OBJECT, NULL));
      jobj *o = O(e->v[idx]);
      int i = shape_find(o->sh, key);
      if (opc == OP_EVDEFVAR) { if (i < 0) obj_add(rt, o, key, V_UNDEF, P_W | P_E | P_C); }
      else {
        v = sp[-1];
        if (i < 0) obj_add(rt, o, key, v, P_W | P_E | P_C);
        else o->slots[i] = v;
        sp--;
      }
      break;
    }
    case OP_DELNAME: {   /* delete x, for a name no declaration binds */
      jatom key = KATOM(rd16(pc)); pc += 2;
      SYNC();
      int res = 1;
      if (shape_find(rt->glex->sh, key) >= 0) res = 0;
      else THROWIF(del_elem_ex(rt, V_OBJ(rt->global), atom_val(key), &res, 0));
      *sp++ = V_BOOL(res);
      break;
    }
    case OP_DEFFUNC: {
      jatom key = KATOM(rd16(pc)); pc += 2;
      v = *--sp;
      int i = shape_find(rt->global->sh, key);
      if (i < 0) obj_add(rt, rt->global, key, v, P_W | P_E);
      else if (rt->global->sh->props[i].attrs & P_C) obj_def(rt, rt->global, key, v, P_W | P_E);
      else rt->global->slots[i] = v;
      break;
    }
    case OP_DEFLEX: {
      jatom key = KATOM(rd16(pc));
      int isconst = pc[2];
      pc += 3;
      SYNC();
      int gi = shape_find(rt->global->sh, key);
      if (shape_find(rt->glex->sh, key) >= 0 || (gi >= 0 && !(rt->global->sh->props[gi].attrs & P_C))) {
        char *k = str_to_utf8(rt, ATOM_STR(key), NULL);
        throw_err(rt, E_SYNTAX, "Identifier '%s' has already been declared", k ? k : ""); free(k);
        goto exception;
      }
      obj_add(rt, rt->glex, key, V_HOLE, isconst ? P_E : (P_W | P_E));
      rt->ic_epoch++;
      break;
    }
    case OP_INITLEX: {
      jatom key = KATOM(rd16(pc)); pc += 2;
      int i = shape_find(rt->glex->sh, key);
      v = *--sp;
      if (i >= 0) rt->glex->slots[i] = v;
      break;
    }

    /* ---- properties ---- */
    case OP_DELFIELD: {
      jatom key = KATOM(rd16(pc)); pc += 2;
      SYNC();
      THROWIF(del_elem_ex(rt, sp[-1], atom_val(key), &r, STRICT()));
      sp[-1] = V_BOOL(r);
      break;
    }
    case OP_DELELEM:
      SYNC();
      THROWIF(del_elem_ex(rt, sp[-2], sp[-1], &r, STRICT()));
      sp[-2] = V_BOOL(r); sp--;
      break;
    case OP_IN: {
      jsval k = sp[-2], o = sp[-1];
      SYNC();
      if (!V_ISOBJ(o)) { THROW_TYPE("Cannot use 'in' operator to search for a key in %s", typeof_str(o)); goto exception; }
      r = has_elem(rt, O(o), k);
      THROWIF(r);
      sp[-2] = V_BOOL(r); sp--;
      break;
    }
    case OP_INSTANCEOF:
      SYNC();
      THROWIF(instance_of(rt, sp[-2], sp[-1], &r));
      sp[-2] = V_BOOL(r); sp--;
      break;

    /* ---- literals ---- */
    case OP_DEFELEM:
      SYNC();
      THROWIF(def_elem(rt, O(sp[-3]), sp[-2], sp[-1], P_DEFAULT));
      sp -= 2;
      break;
    case OP_DEFMETHOD: {
      int kind = *pc++;
      jsval tgt = sp[-3], key = sp[-2], fn = sp[-1];
      int enumerable = kind & 0x10;
      kind &= 15;
      SYNC();
      if (V_ISOBJ(fn) && O(fn)->cls == JC_FUNCTION) O(fn)->u.fn.home = tgt;
      if (kind == 3) {
        jsval res;
        THROWIF(vm_call(rt, fn, tgt, 0, NULL, &res));
        if (key != V_HOLE) THROWIF(def_elem(rt, O(tgt), key, res, P_DEFAULT));
        sp -= 2;
        break;
      }
      jatom a; uint32_t idx;
      r = to_key(rt, key, &a, &idx);
      THROWIF(r);
      if (r == 1) a = atom_index(rt, idx);
      /* a method named by a computed key gets the key as its name */
      if (V_ISOBJ(fn) && O(fn)->cls == JC_FUNCTION) {
        jobj *fo = O(fn);
        if (V_ISSTR(fo->slots[1]) && S(fo->slots[1])->len == 0) {
          jstr *nm = ATOM_ISSYM(a) ? NULL : ATOM_STR(a);
          if (ATOM_ISSYM(a) && ((jsym *)a)->desc) {
            nm = str_concat(rt, str_cstr(rt, "["), ((jsym *)a)->desc);
            nm = str_concat(rt, nm, str_cstr(rt, "]"));
          }
          if (nm && kind) nm = str_concat(rt, str_cstr(rt, kind == 1 ? "get " : "set "), nm);
          if (nm) fo->slots[1] = V_STR(nm);
        }
      }
      uint32_t at = P_W | P_C | (enumerable ? P_E : 0);
      if (kind == 0) obj_def(rt, O(tgt), a, fn, at);
      else obj_def_acc(rt, O(tgt), a, kind == 1 ? fn : V_HOLE, kind == 2 ? fn : V_HOLE, P_C | (enumerable ? P_E : 0));
      sp -= 2;
      break;
    }
    case OP_SPREADOBJ: {
      jsval src = sp[-1];
      SYNC();
      if (!V_ISNULLISH(src)) {
        jobj *so = to_object(rt, src);
        if (!so) goto exception;
        tmp_push(rt, V_OBJ(so));
        jobj *keys;
        r = get_own_keys(rt, so, 3, &keys);
        if (r < 0) { tmp_pop(rt, 1); goto exception; }
        tmp_push(rt, V_OBJ(keys));
        for (uint32_t i = 0; i < keys->u.arr.len; i++) {
          jsval kv = keys->u.arr.v[i], pv; uint32_t attrs; int found;
          if (native_poll_n(rt, 4) < 0 || get_own_prop(rt, so, kv, &pv, &attrs, &found) < 0) { tmp_pop(rt, 2); goto exception; }
          if (!found || !(attrs & P_E)) continue;
          if (get_elem(rt, V_OBJ(so), kv, &pv) < 0 || def_elem(rt, O(sp[-2]), kv, pv, P_DEFAULT) < 0) { tmp_pop(rt, 2); goto exception; }
        }
        tmp_pop(rt, 2);
      }
      sp--;
      break;
    }
    case OP_ARRHOLE: {
      jobj *a = O(sp[-1]);
      arr_push(rt, a, V_HOLE);
      break;
    }
    case OP_ARRSPREAD: {
      jsval src = sp[-1];
      jobj *a = O(sp[-2]);
      SYNC();
      if (is_plain_array_iter(rt, src)) {
        jobj *s = O(src);
        for (uint32_t i = 0; i < s->u.arr.len; i++) {
          jsval e = i < s->u.arr.dlen ? s->u.arr.v[i] : V_HOLE;
          THROWIF(native_poll(rt));
          if (e == V_HOLE) THROWIF(get_index(rt, src, i, &e));
          THROWIF(arr_push(rt, a, e));
        }
      } else {
        jsval it, nx;
        THROWIF(get_iterator(rt, src, &it, &nx));
        sp[0] = it; sp[1] = nx; sp += 2; rt->sp = sp;
        for (;;) {
          int done;
          jsval e;
          if (native_poll_n(rt, POLL_CALL) < 0) { iter_close(rt, it); sp -= 2; goto exception; }
          if (iter_step(rt, it, nx, &e, &done) < 0) { sp -= 2; goto exception; }
          if (done) break;
          if (arr_push(rt, a, e) < 0) { iter_close(rt, it); sp -= 2; goto exception; }
        }
        sp -= 2;
      }
      sp--;
      break;
    }
    case OP_SETPROTO: {
      jsval p = sp[-1];
      if (V_ISOBJ(p)) obj_set_proto(rt, O(sp[-2]), O(p));
      else if (p == V_NULL) obj_set_proto(rt, O(sp[-2]), NULL);
      sp--;
      break;
    }
    case OP_TEMPLATE: *sp++ = K[rd16(pc)]; pc += 2; break;
    case OP_REGEXP: {
      jsval pat = K[rd16(pc)], fl = K[rd16(pc + 2)];
      pc += 4;
      SYNC();
      THROWIF(regexp_create(rt, pat, fl, &v));
      *sp++ = v;
      break;
    }
    case OP_OBJREST: {
      uint16_t n = rd16(pc); pc += 2;
      jsval src = sp[-n - 1];
      SYNC();
      jobj *res = obj_new(rt);
      jobj *so = to_object(rt, src);
      if (!so) goto exception;
      sp[-n - 1] = V_OBJ(so);
      sp[0] = V_OBJ(res); sp++; rt->sp = sp;
      jobj *keys;
      if (get_own_keys(rt, so, 3, &keys) < 0) goto exception;
      sp[0] = V_OBJ(keys); sp++; rt->sp = sp;
      for (uint32_t i = 0; i < keys->u.arr.len; i++) {
        jsval kv = keys->u.arr.v[i], pv; uint32_t attrs; int found, skip = 0;
        THROWIF(native_poll_n(rt, 4));
        for (int j = 0; j < n; j++) {
          jsval ex = sp[-2 - n + j];
          if (strict_eq(rt, ex, kv)) { skip = 1; break; }
          if (V_ISNUM(ex) && V_ISSTR(kv)) { jstr *es = num_to_str(rt, v_num(ex)); if (str_eq(rt, es, S(kv))) { skip = 1; break; } }
        }
        if (skip) continue;
        if (get_own_prop(rt, so, kv, &pv, &attrs, &found) < 0) goto exception;
        if (!found || !(attrs & P_E)) continue;
        if (get_elem(rt, V_OBJ(so), kv, &pv) < 0) goto exception;
        if (def_elem(rt, res, kv, pv, P_DEFAULT) < 0) goto exception;
      }
      sp -= n + 2;
      sp[-1] = V_OBJ(res);
      break;
    }

    /* ---- functions ---- */
    case OP_SUPERCALL: case OP_SUPERCALLARR: {
      int argc;
      jsval *argv;
      if (opc == OP_SUPERCALL) { argc = rd16(pc); pc += 2; argv = sp - argc; }
      else {
        jobj *arr = O(sp[-1]);
        sp--;
        uint32_t n = arr->u.arr.len;
        if ((size_t)(rt->stack_end - sp) < (size_t)n + 64) { SYNC(); stack_overflow(rt); goto exception; }
        for (uint32_t i = 0; i < n; i++) sp[i] = i < arr->u.arr.dlen && arr->u.arr.v[i] != V_HOLE ? arr->u.arr.v[i] : V_UNDEF;
        argv = sp; argc = n; sp += n;
      }
      SYNC();
      jobj *self = f->fn;
      jobj *parent = obj_proto(self);
      if (!parent || !obj_is_ctor(V_OBJ(parent))) { THROW_TYPE("Super constructor is not a constructor"); goto exception; }
      THROWIF(vm_construct(rt, V_OBJ(parent), argc, argv, f->newtarget, &v));
      if (f->thisv != V_HOLE) { throw_err(rt, E_REFERENCE, "Super constructor may only be called once"); goto exception; }
      f->thisv = v;
      sp = argv;
      *sp++ = v;
      if (self->u.fn.fb->flags & FB_FIELDS && V_ISOBJ(self->u.fn.thisv)) {
        jsval dummy;
        rt->sp = sp;
        THROWIF(vm_call(rt, self->u.fn.thisv, v, 0, NULL, &dummy));
      }
      break;
    }
    case OP_INITFIELDS: {
      jobj *self = f->fn;
      if (V_ISOBJ(self->u.fn.thisv)) {
        SYNC();
        jsval dummy;
        THROWIF(vm_call(rt, self->u.fn.thisv, f->thisv, 0, NULL, &dummy));
      }
      break;
    }
    case OP_SETFIELDINIT: {
      /* [ctor proto fieldinit] */
      jsval fi = sp[-1];
      O(fi)->u.fn.home = sp[-2];
      O(sp[-3])->u.fn.thisv = fi;
      sp--;
      break;
    }
    case OP_ARGUMENTS: {
      jobj *a = obj_with_shape(rt, JC_ARGUMENTS, rt->args_shape);
      int n = f->argc;
      if (n) {
        a->u.arr.v = jm_alloc(rt, n * sizeof(jsval));
        a->u.arr.cap = n;
        memcpy(a->u.arr.v, f->argv, n * sizeof(jsval));
      }
      a->u.arr.len = a->u.arr.dlen = n;
      a->slots[0] = V_NUM(n);
      a->slots[1] = rt->array_values_fn;
      *sp++ = V_OBJ(a);
      break;
    }
    case OP_REST: {
      uint16_t k = rd16(pc); pc += 2;
      int n = f->argc > k ? f->argc - k : 0;
      *sp++ = V_OBJ(arr_from(rt, f->argv + k, n));
      break;
    }
    case OP_CLASS: {
      int has_heritage = *pc++;
      jsval heritage = sp[-2], ctor = sp[-1];
      jobj *protoParent = rt->object_proto, *ctorParent = rt->function_proto;
      SYNC();
      if (has_heritage && heritage != V_HOLE) {
        if (heritage == V_NULL) protoParent = NULL;
        else {
          if (!obj_is_ctor(heritage)) { THROW_TYPE("Class extends value is not a constructor or null"); goto exception; }
          jsval pp;
          THROWIF(get_prop(rt, heritage, rt->a_prototype, &pp));
          if (V_ISOBJ(pp)) protoParent = O(pp);
          else if (pp == V_NULL) protoParent = NULL;
          else { THROW_TYPE("Class extends value does not have valid prototype property"); goto exception; }
          ctorParent = O(heritage);
        }
      }
      jobj *proto = obj_alloc(rt, JC_OBJECT, protoParent);
      jobj *co = O(ctor);
      if (ctorParent != rt->function_proto) obj_set_proto(rt, co, ctorParent);
      obj_def(rt, co, rt->a_prototype, V_OBJ(proto), 0);
      obj_add(rt, proto, rt->a_constructor, ctor, P_HIDDEN);
      co->u.fn.home = V_OBJ(proto);
      sp[-2] = ctor;
      sp[-1] = V_OBJ(proto);
      break;
    }
    case OP_GETSUPER: {
      jsval key = sp[-1];
      jsval home = f->fn ? f->fn->u.fn.home : V_UNDEF;
      SYNC();
      if (!V_ISOBJ(home)) { throw_err(rt, E_SYNTAX, "'super' keyword unexpected here"); goto exception; }
      jobj *p = obj_proto(O(home));
      if (!p) { v = V_UNDEF; sp[-1] = v; break; }
      jatom a; uint32_t idx;
      /* converting the key may run script code that gives home another prototype and drops this one */
      tmp_push(rt, V_OBJ(p));
      r = to_key(rt, key, &a, &idx);
      if (r >= 0) {
        if (r == 1) a = atom_index(rt, idx);
        r = get_prop_recv(rt, V_OBJ(p), a, f->thisv, &v);
      }
      tmp_pop(rt, 1);
      THROWIF(r);
      sp[-1] = v;
      break;
    }
    case OP_SETSUPER: {
      jsval key = sp[-2], val = sp[-1];
      jsval home = f->fn ? f->fn->u.fn.home : V_UNDEF;
      SYNC();
      if (!V_ISOBJ(home)) { throw_err(rt, E_SYNTAX, "'super' keyword unexpected here"); goto exception; }
      jobj *p = obj_proto(O(home));
      jatom a; uint32_t idx;
      if (p) tmp_push(rt, V_OBJ(p));   /* as in GETSUPER: the key conversion may drop it */
      r = to_key(rt, key, &a, &idx);
      if (r >= 0) {
        if (r == 1) a = atom_index(rt, idx);
        r = p ? set_prop_ex(rt, V_OBJ(p), a, val, f->thisv, STRICT()) : set_prop_ex(rt, f->thisv, a, val, f->thisv, STRICT());
      }
      if (p) tmp_pop(rt, 1);
      THROWIF(r);
      sp[-2] = val; sp--;
      break;
    }
    case OP_NEWSYM: {   /* a class #name */
      jsym *ps = sym_new(rt, S(sp[-1]));
      ps->h.flags |= SYF_PRIVATE;
      sp[-1] = V_SYM(ps);
      break;
    }
    case OP_SETNAME: break;

    /* ---- operators ---- */
    case OP_BITNOT: {
      double d; SYNC();
      THROWIF(to_number(rt, sp[-1], &d));
      sp[-1] = V_NUM(~to_int32_d(d));
      break;
    }
    case OP_VOID: sp[-1] = V_UNDEF; break;
    case OP_TOKEY: {
      jsval k = sp[-1];
      if (V_ISOBJ(k)) {
        SYNC();
        THROWIF(to_primitive(rt, k, 2, &v));
        k = v;
      }
      if (!V_ISSTR(k) && !V_ISNUM(k) && !V_ISSYM(k)) {
        jstr *s = to_string(rt, k);
        if (!s) goto exception;
        k = V_STR(s);
      }
      sp[-1] = k;
      break;
    }
    case OP_TOOBJ:
      if (V_ISNULLISH(sp[-1])) { SYNC(); THROW_TYPE("Cannot destructure '%s' as it is %s.", typeof_str(sp[-1]), sp[-1] == V_NULL ? "null" : "undefined"); goto exception; }
      break;

    /* ---- jumps ---- */
    case OP_THROWERR: {
      int kind = *pc++;
      jsval m = K[rd16(pc)]; pc += 2;
      SYNC();
      char *s = str_to_utf8(rt, S(m), NULL);
      throw_err(rt, kind, "%s", s ? s : "");
      free(s);
      goto exception;
    }

    /* ---- iteration ---- */
    case OP_FORIN: {
      jsval o = sp[-1];
      SYNC();
      jobj *it = obj_alloc(rt, JC_FORIN, NULL);
      sp[-1] = V_OBJ(it);
      it->u.forin.obj = o;
      if (!V_ISNULLISH(o)) {
        jobj *ob = to_object(rt, o);
        if (!ob) goto exception;
        it->u.forin.obj = V_OBJ(ob);
        /* own and inherited string keys; a non-enumerable key still hides an inherited one */
        uint32_t n = 0, cap = 0;
        for (jobj *p = ob; p; p = obj_proto(p)) {
          jobj *ks;
          if (get_own_keys(rt, p, 1, &ks) < 0) goto exception;
          for (uint32_t i = 0; i < ks->u.arr.len; i++) {
            jsval k = ks->u.arr.v[i];
            int dup = 0;
            THROWIF(native_poll_n(rt, p != ob ? 4 + n / 16 : 4));
            if (p != ob) for (uint32_t j = 0; j < n; j++) {
              jsval e = it->u.forin.keys[j];
              if (str_eq(rt, V_ISPTR(e) ? (jstr *)V_PTR(e) : S(e), S(k))) { dup = 1; break; }
            }
            if (dup) continue;
            jsval pv; uint32_t attrs; int found;
            if (get_own_prop(rt, p, k, &pv, &attrs, &found) < 0) goto exception;
            if (n == cap) {
              cap = cap ? cap * 2 : 16;
              it->u.forin.keys = jm_xrealloc(it->u.forin.keys, cap * sizeof(jsval));
            }
            it->u.forin.keys[n++] = (found && !(attrs & P_E)) ? MKV(TAG_PTR, S(k)) : k;
            it->u.forin.n = n;
          }
        }
        uint32_t m = 0;
        for (uint32_t i = 0; i < n; i++) if (!V_ISPTR(it->u.forin.keys[i])) it->u.forin.keys[m++] = it->u.forin.keys[i];
        it->u.forin.n = m;
      }
      break;
    }
    case OP_FORINNEXT: {
      int32_t off = rd32(pc);
      pc += 4;
      jobj *it = O(sp[-1]);
      for (;;) {
        if (it->u.forin.i >= it->u.forin.n) { pc += off; break; }
        jsval k = it->u.forin.keys[it->u.forin.i++];
        /* skip keys deleted during the loop */
        SYNC();
        r = has_elem(rt, O(it->u.forin.obj), k);
        THROWIF(r);
        if (!r) continue;
        *sp++ = k;
        break;
      }
      break;
    }
    case OP_GETITER: {
      SYNC();
      jsval it, nx;
      THROWIF(get_iterator(rt, sp[-1], &it, &nx));
      sp[-1] = it;
      *sp++ = nx;
      break;
    }
    case OP_GETASYNCITER: {
      SYNC();
      jsval o = sp[-1], m;
      THROWIF(get_prop(rt, o, &rt->s_asyncIterator->h, &m));
      if (!V_ISNULLISH(m)) {
        jsval it, nx;
        THROWIF(vm_call(rt, m, o, 0, NULL, &it));
        if (!V_ISOBJ(it)) { THROW_TYPE("Result of the Symbol.asyncIterator method is not an object"); goto exception; }
        sp[-1] = it;
        THROWIF(get_prop(rt, it, rt->a_next, &nx));
        *sp++ = nx;
      } else {
        jsval it, nx;
        THROWIF(get_iterator(rt, o, &it, &nx));
        sp[-1] = it; *sp++ = nx; rt->sp = sp;
        jobj *w = obj_alloc(rt, JC_ASYNCFROMSYNC, rt->async_from_sync_proto);
        w->u.it.obj = it;
        /* the wrapper keeps the sync iterator's next method as a property */
        obj_add(rt, w, rt->a_next, nx, P_HIDDEN);
        sp[-2] = V_OBJ(w);
        sp[-1] = rt->async_from_sync_next;
      }
      break;
    }
    case OP_ITERVAL: {
      jsval it = sp[-2], nx = sp[-1];
      if (nx == V_UNDEF) { *sp++ = V_UNDEF; break; }
      SYNC();
      int done;
      r = iter_step(rt, it, nx, &v, &done);
      if (r < 0) { sp[-1] = V_UNDEF; goto exception; }
      if (done) { sp[-1] = V_UNDEF; v = V_UNDEF; }
      *sp++ = v;
      break;
    }
    case OP_ITERREST: {
      jsval it = sp[-2], nx = sp[-1];
      SYNC();
      jobj *a = arr_new(rt, 0);
      *sp++ = V_OBJ(a);
      rt->sp = sp;
      if (nx != V_UNDEF) {
        for (;;) {
          int done;
          jsval e;
          if (native_poll_n(rt, POLL_CALL) < 0) { iter_close(rt, it); sp[-2] = V_UNDEF; goto exception; }
          if (iter_step(rt, it, nx, &e, &done) < 0) { sp[-2] = V_UNDEF; goto exception; }
          if (done) break;
          if (arr_push(rt, a, e) < 0) { iter_close(rt, it); sp[-2] = V_UNDEF; goto exception; }
        }
        sp[-2] = V_UNDEF;
      }
      break;
    }
    case OP_ITERCLOSE: {
      jsval it = sp[-2], nx = sp[-1];
      sp -= 2;
      if (nx != V_UNDEF) { SYNC(); rt->sp = sp + 2; THROWIF(iter_close(rt, it)); }
      break;
    }
    case OP_ITERCLOSEA: {   /* [it next] -> [return() result, true] or [undefined, false] */
      jsval it = sp[-2], nx = sp[-1];
      sp[-2] = V_UNDEF; sp[-1] = V_FALSE;
      if (nx == V_UNDEF || !V_ISOBJ(it)) break;
      SYNC();
      rt->sp = sp;
      jsval m, r;
      THROWIF(get_prop(rt, it, rt->a_return_, &m));
      if (V_ISNULLISH(m)) break;
      if (!obj_is_callable(m)) { THROW_TYPE("return is not a function"); goto exception; }
      sp[-2] = it;   /* rooted while return() runs */
      THROWIF(vm_call(rt, m, it, 0, NULL, &r));
      sp[-2] = r; sp[-1] = V_TRUE;
      break;
    }
    case OP_ITERDONE: break;
    case OP_ITERCLOSEX: {
      /* [it next undefined exc]: an exception left the body of a for-of loop
       * or an array destructuring.
       * The iterator is closed; an error from its return() is dropped and
       * the exception goes on, unless the loop is left by a generator's
       * return, where such an error replaces it. */
      jsval it = sp[-4], nx = sp[-3], ex = sp[-1];
      SYNC();   /* the four slots stay on the stack (rooted) during return() */
      if (ex == V_GENRET) {
        if (nx != V_UNDEF && iter_close(rt, it) < 0) { sp -= 4; goto exception; }
      } else if (nx != V_UNDEF) {
        rt->exc = ex; rt->has_exc = 1;
        iter_close(rt, it);
      }
      sp -= 4;
      rt->exc = ex; rt->has_exc = 1;
      goto exception;
    }
    case OP_ASYNCITERRESULT:
      if (!V_ISOBJ(sp[-1])) { SYNC(); THROW_TYPE("Iterator result is not an object"); goto exception; }
      break;

    case OP_EVAL: {   /* eval(...) written as a plain call */
      uint16_t argc = rd16(pc), namek = rd16(pc + 2), dk = rd16(pc + 4);
      pc += 6;
      jsval *argv = sp - argc;
      jsval fnv = argv[-2];
      SYNC();
      if (is_eval_fn(fnv)) {
        /* a direct eval: the code sees the variables, this and super of the caller */
        v = argc ? argv[0] : V_UNDEF;
        if (V_ISSTR(v)) THROWIF(eval_direct(rt, f, S(v), O(K[dk]), &v));
      } else {
        if (!obj_is_callable(fnv)) { throw_not_callable(rt, fnv, K[namek]); goto exception; }
        THROWIF(vm_call(rt, fnv, argv[-1], argc, argv, &v));
      }
      sp = argv - 1;
      sp[-1] = v;
      break;
    }

    /* ---- generators and async ---- */
  default:
    SYNC();
    throw_err(rt, E_ERROR, "internal error: bad opcode %d", opc);
    goto exception;
  }
  *pcp = pc; *spp = sp;
  return 0;
exception:
  *pcp = pc; *spp = sp;
  return -1;
}

static int vm_run(js_rt *rt, int throw_first, jsval *result) {
  frame *f = &rt->frames[rt->nframes - 1];
  const uint8_t *pc;
  jsval *base, *sp = f->sp;
  const jsval *K;
  ic *ICS;
  ic ic_scratch;
  int r;
  jsval v;
  int budget = VM_SLICE;
  LOAD();
  if (throw_first) goto exception;
  for (;;) {
    uint8_t opc = *pc++;
    switch (opc) {
    case OP_NOP: break;
    case OP_UNDEF: *sp++ = V_UNDEF; break;
    case OP_NULL: *sp++ = V_NULL; break;
    case OP_TRUE: *sp++ = V_TRUE; break;
    case OP_FALSE: *sp++ = V_FALSE; break;
    case OP_HOLE: *sp++ = V_HOLE; break;
    case OP_INT8: *sp++ = v_rawnum((double)(int8_t)*pc++); break;
    case OP_INT32: *sp++ = v_rawnum((double)rd32(pc)); pc += 4; break;
    case OP_CONST: *sp++ = K[rd16(pc)]; pc += 2; break;
    case OP_POP: sp--; break;
    case OP_DUP: sp[0] = sp[-1]; sp++; break;
    case OP_DUP2: sp[0] = sp[-2]; sp[1] = sp[-1]; sp += 2; break;
    case OP_SWAP: v = sp[-1]; sp[-1] = sp[-2]; sp[-2] = v; break;
    case OP_OVER: sp[0] = sp[-2]; sp++; break;
    case OP_ROT3L: v = sp[-3]; sp[-3] = sp[-2]; sp[-2] = sp[-1]; sp[-1] = v; break;   /* a b c -> b c a */
    case OP_ROT3R: v = sp[-1]; sp[-1] = sp[-2]; sp[-2] = sp[-3]; sp[-3] = v; break;   /* a b c -> c a b */
    case OP_GETLOC: *sp++ = base[rd16(pc)]; pc += 2; break;
    case OP_SETLOC: base[rd16(pc)] = sp[-1]; pc += 2; break;
    case OP_PUTLOC: base[rd16(pc)] = *--sp; pc += 2; break;
    case OP_GETLOCC:
      v = base[rd16(pc)];
      if (UNLIKELY(v == V_HOLE)) { SYNC(); throw_tdz(rt, K[rd16(pc + 2)]); goto exception; }
      *sp++ = v; pc += 4; break;
    case OP_SETLOCC:
      if (UNLIKELY(base[rd16(pc)] == V_HOLE)) { SYNC(); throw_tdz(rt, K[rd16(pc + 2)]); goto exception; }
      base[rd16(pc)] = sp[-1]; pc += 4; break;
    case OP_GETENV: case OP_GETENVC: case OP_SETENV: case OP_PUTENV: case OP_SETENVC: case OP_CHKENV: {
      int d = *pc++;
      uint16_t idx = rd16(pc); pc += 2;
      env *e = f->env;
      while (d--) e = e->parent;
      if (opc == OP_GETENV) { *sp++ = e->v[idx]; break; }
      if (opc == OP_PUTENV) { e->v[idx] = *--sp; break; }
      if (opc == OP_SETENV) { e->v[idx] = sp[-1]; break; }
      uint16_t nk = rd16(pc); pc += 2;
      if (UNLIKELY(e->v[idx] == V_HOLE)) { SYNC(); throw_tdz(rt, K[nk]); goto exception; }
      if (opc == OP_GETENVC) *sp++ = e->v[idx];
      else if (opc == OP_SETENVC) e->v[idx] = sp[-1];
      break;
    }
    case OP_POPENV: f->env = f->env->parent; break;
    case OP_GETGLOBAL: {
      jatom key = KATOM(rd16(pc));
      ic *c = &ICS[rd16(pc + 2)];
      pc += 4;
      jobj *h = c->holder;
      if (h && c->epoch == rt->ic_epoch) {
        shape *s = h->sh;
        if (c->slot < s->n && s->props[c->slot].key == key && !(s->props[c->slot].attrs & P_ACC)) {
          v = h->slots[c->slot];
          if (v != V_HOLE) { *sp++ = v; break; }
        }
      }
      SYNC();
      THROWIF(global_get(rt, key, ICW(c), &v));
      *sp++ = v;
      break;
    }
    case OP_SETGLOBAL: {
      jatom key = KATOM(rd16(pc));
      ic *c = &ICS[rd16(pc + 2)];
      int strict = pc[4];
      pc += 5;
      jobj *h = c->holder;
      if (h && c->epoch == rt->ic_epoch) {
        shape *s = h->sh;
        if (c->slot < s->n && s->props[c->slot].key == key && (s->props[c->slot].attrs & (P_W | P_ACC)) == P_W && h->slots[c->slot] != V_HOLE) {
          h->slots[c->slot] = sp[-1];
          break;
        }
      }
      SYNC();
      THROWIF(global_set(rt, key, sp[-1], ICW(c), strict));
      break;
    }
    case OP_GETFIELD: case OP_GETFIELD2: {
      jatom key = KATOM(rd16(pc));
      ic *c = &ICS[rd16(pc + 2)];
      pc += 4;
      jsval o = sp[-1];
      if (LIKELY(V_ISOBJ(o))) {
        jobj *ob = O(o);
        if (ob->sh == c->sh) {
          if (!c->holder) { v = ob->slots[c->slot]; goto got_field; }
          shape *hs = c->holder->sh;
          if (hs == c->hsh && c->epoch == rt->ic_epoch &&
              (!(hs->h.flags & SH_DICT) || (c->slot < hs->n && hs->props[c->slot].key == key && !(hs->props[c->slot].attrs & P_ACC)))) {
            v = c->holder->slots[c->slot];
            goto got_field;
          }
        }
      }
      SYNC();
      THROWIF(getfield_slow(rt, o, key, ICW(c), &v));
    got_field:
      if (opc == OP_GETFIELD) sp[-1] = v;
      else { sp[-1] = v; *sp++ = o; }
      break;
    }
    case OP_SETFIELD: {
      jatom key = KATOM(rd16(pc));
      ic *c = &ICS[rd16(pc + 2)];
      pc += 4;
      jsval o = sp[-2], val = sp[-1];
      if (LIKELY(V_ISOBJ(o))) {
        jobj *ob = O(o);
        if (ob->sh == c->sh) {
          if (!c->hsh) { ob->slots[c->slot] = val; sp[-2] = val; sp--; break; }
          if (c->epoch == rt->ic_epoch && (ob->of & OF_EXT)) {
            if (ob->slotcap <= c->slot) obj_slots_room(rt, ob, c->slot + 1);
            ob->sh = c->hsh;
            ob->slots[c->slot] = val;
            sp[-2] = val; sp--;
            break;
          }
        }
      }
      SYNC();
      THROWIF(setfield_slow(rt, o, key, val, ICW(c), STRICT()));
      sp[-2] = val; sp--;
      break;
    }
    case OP_GETLENGTH: {
      jsval o = sp[-1];
      if (V_ISOBJ(o) && O(o)->cls == JC_ARRAY) { sp[-1] = v_rawnum((double)O(o)->u.arr.len); break; }
      if (V_ISSTR(o)) { sp[-1] = v_rawnum((double)S(o)->len); break; }
      SYNC();
      THROWIF(get_prop(rt, o, rt->a_length, &v));
      sp[-1] = v;
      break;
    }
    case OP_GETELEM: case OP_GETELEM2: {
      jsval o = sp[-2], k = sp[-1];
      if (V_ISOBJ(o) && V_ISNUM(k)) {
        jobj *ob = O(o);
        double d = v_num(k);
        uint32_t i;
        if (ob->cls == JC_ARRAY && d_u32(d, &i) && i < ob->u.arr.dlen && ob->u.arr.v[i] != V_HOLE) { v = ob->u.arr.v[i]; goto got_elem; }
      }
      SYNC();
      THROWIF(get_elem(rt, o, k, &v));
    got_elem:
      if (opc == OP_GETELEM) { sp[-2] = v; sp--; }
      else { sp[-2] = v; sp[-1] = o; }
      break;
    }
    case OP_SETELEM: {
      jsval o = sp[-3], k = sp[-2], val = sp[-1];
      if (V_ISOBJ(o) && V_ISNUM(k)) {
        jobj *ob = O(o);
        double d = v_num(k);
        uint32_t i;
        if (ob->cls == JC_ARRAY && d_u32(d, &i) && !(ob->of & OF_ARRMASK)) {
          if (i < ob->u.arr.dlen) { ob->u.arr.v[i] = val; sp[-3] = val; sp -= 2; break; }
          if (i == ob->u.arr.dlen && i == ob->u.arr.len && i < ob->u.arr.cap && (ob->of & OF_EXT)) {
            ob->u.arr.v[i] = val; ob->u.arr.dlen++; ob->u.arr.len++;
            sp[-3] = val; sp -= 2; break;
          }
        }
      }
      SYNC();
      THROWIF(set_elem_ex(rt, o, k, val, STRICT()));
      sp[-3] = val; sp -= 2;
      break;
    }
    case OP_OBJECT: {
      jobj *o = obj_new(rt);
      int n = *pc++;
      if (n) { o->slots = jm_alloc(rt, n * sizeof(jsval)); o->slotcap = n; }
      *sp++ = V_OBJ(o);
      break;
    }
    case OP_ARRAY: {
      uint16_t n = rd16(pc); pc += 2;
      jobj *a = arr_from(rt, sp - n, n);
      sp -= n;
      *sp++ = V_OBJ(a);
      break;
    }
    case OP_DEFFIELD: {
      jatom key = KATOM(rd16(pc));
      ic *c = &ICS[rd16(pc + 2)];
      pc += 4;
      jobj *o = O(sp[-2]);
      /* object literals build the same shapes each time: cache the transition */
      if (o->sh == c->sh && c->hsh) {
        if (o->slotcap <= c->slot) obj_slots_room(rt, o, c->slot + 1);
        o->sh = c->hsh;
        o->slots[c->slot] = sp[-1];
        sp--;
        break;
      }
      if (UNLIKELY(o->cls == JC_ARRAY)) { SYNC(); THROWIF(def_elem(rt, o, atom_val(key), sp[-1], P_DEFAULT)); }
      else {
        shape *old = o->sh;
        int had = shape_find(old, key) >= 0;
        obj_def(rt, o, key, sp[-1], P_DEFAULT);
        if (!had && !(old->h.flags & SH_DICT) && !(o->sh->h.flags & SH_DICT) && o->sh != old && !IC_SHARED(c)) {
          c->sh = old; c->hsh = o->sh; c->slot = o->sh->n - 1;
        }
      }
      sp--;
      break;
    }
    case OP_ARRPUSH: arr_push(rt, O(sp[-2]), sp[-1]); sp--; break;
    case OP_CLOSURE: {
      funcbc *fb = V_PTR(K[rd16(pc)]); pc += 2;
      jobj *fo = closure_new(rt, fb, f->env, NULL);
      if (fb->flags & FB_ARROW) {
        fo->u.fn.thisv = f->thisv;
        fo->u.fn.newtarget = f->newtarget;
        fo->u.fn.home = f->fn ? f->fn->u.fn.home : V_UNDEF;
      }
      *sp++ = V_OBJ(fo);
      break;
    }
    case OP_CALL: case OP_CALLARR: {
      int argc;
      jsval *argv;
      uint16_t namek;
      if (opc == OP_CALL) { argc = rd16(pc); namek = rd16(pc + 2); pc += 4; argv = sp - argc; }
      else {
        namek = rd16(pc); pc += 2;
        jobj *arr = O(sp[-1]);
        sp--;
        uint32_t n = arr->u.arr.len;
        if ((size_t)(rt->stack_end - sp) < (size_t)n + 64) { SYNC(); stack_overflow(rt); goto exception; }
        for (uint32_t i = 0; i < n; i++) sp[i] = i < arr->u.arr.dlen && arr->u.arr.v[i] != V_HOLE ? arr->u.arr.v[i] : V_UNDEF;
        argv = sp; argc = n; sp += n;
      }
      jsval fnv = argv[-2];
    call_again:
      if (LIKELY(V_ISOBJ(fnv))) {
        jobj *fo = O(fnv);
        if (fo->cls == JC_FUNCTION && !(fo->u.fn.fb->flags & (FB_GEN | FB_ASYNC | FB_CLASSCTOR))) {
          f->pc = pc;
          rt->sp = sp;
          gc_maybe(rt);
          if (setup_frame(rt, fo, argv, argc, argv[-1], V_UNDEF, argv - 2, 0) < 0) goto exception;
          f = &rt->frames[rt->nframes - 1];
          LOAD();
          sp = f->sp;
          if (UNLIKELY(--budget <= 0 || rt->over_limit)) return VM_CONTINUE;
          break;
        }
        if (fo->cls == JC_NATIVE) {
          SYNC();
          if (rt->native_depth >= MAX_NATIVE_DEPTH) { stack_overflow(rt); goto exception; }
          rt->new_target = V_UNDEF;
          v = V_UNDEF;
          rt->native_depth++;
          r = fo->u.nat.f(rt, argv[-1], argc, argv, &v, fo->u.nat.data);
          rt->native_depth--;
          THROWIF(r);
          if (UNLIKELY(argc >= 256)) native_work(rt, (size_t)argc >> 4);   /* Math.max(...big) walks every argument */
          sp = argv - 1;
          sp[-1] = v;
          budget--;   /* a call of a built-in counts like a loop edge: the next edge sees a used-up slice */
          break;
        }
        if (fo->cls == JC_BOUND) {
          /* the whole chain of bound functions in one step (bind flattened it) */
          uint32_t nb = fo->u.bound.ba->total;
          if ((size_t)nb + argc > MAX_CALL_ARGS || (size_t)(rt->stack_end - sp) < (size_t)nb + 64) { SYNC(); stack_overflow(rt); goto exception; }
          if (nb) {
            memmove(argv + nb, argv, argc * sizeof(jsval));
            bound_fill(fo->u.bound.ba, argv + nb);
          }
          argv[-1] = fo->u.bound.thisv;
          argv[-2] = fnv = fo->u.bound.callee;
          argc += (int)nb; sp += nb;
          goto call_again;
        }
      }
      SYNC();
      if (!obj_is_callable(fnv)) { throw_not_callable(rt, fnv, K[namek]); goto exception; }
      THROWIF(vm_call(rt, fnv, argv[-1], argc, argv, &v));
      sp = argv - 1;
      sp[-1] = v;
      break;
    }
    case OP_NEW: case OP_NEWARR: {
      int argc;
      jsval *argv;
      if (opc == OP_NEW) { argc = rd16(pc); pc += 2; argv = sp - argc; }
      else {
        jobj *arr = O(sp[-1]);
        sp--;
        uint32_t n = arr->u.arr.len;
        if ((size_t)(rt->stack_end - sp) < (size_t)n + 64) { SYNC(); stack_overflow(rt); goto exception; }
        for (uint32_t i = 0; i < n; i++) sp[i] = i < arr->u.arr.dlen && arr->u.arr.v[i] != V_HOLE ? arr->u.arr.v[i] : V_UNDEF;
        argv = sp; argc = n; sp += n;
      }
      jsval fnv = argv[-2], nt = argv[-1];
      SYNC();
      if (V_ISOBJ(fnv) && O(fnv)->cls == JC_FUNCTION && obj_is_ctor(fnv)) {
        jobj *fo = O(fnv);
        gc_maybe(rt);
        jsval thisv = V_HOLE;
        if (!(fo->u.fn.fb->flags & FB_DERIVED)) {
          jobj *th;
          /* the usual case: prototype is the third slot of a plain function */
          if (fo->sh == rt->func_shape_proto && V_ISOBJ(fo->slots[2])) th = obj_alloc(rt, JC_OBJECT, O(fo->slots[2]));
          else th = obj_create_from_ctor(rt, nt, rt->object_proto, JC_OBJECT);
          if (!th) goto exception;
          thisv = V_OBJ(th);
        }
        argv[-1] = thisv;
        if (setup_frame(rt, fo, argv, argc, thisv, nt, argv - 2, FR_CONSTRUCT) < 0) goto exception;
        f = &rt->frames[rt->nframes - 1];
        LOAD();
        sp = f->sp;
        break;
      }
      if (!obj_is_ctor(fnv)) {
        THROW_TYPE("%s is not a constructor", obj_is_callable(fnv) ? "function" : typeof_str(fnv));
        goto exception;
      }
      THROWIF(vm_construct(rt, fnv, argc, argv, nt, &v));
      sp = argv - 1;
      sp[-1] = v;
      break;
    }
    case OP_RET: v = *--sp; goto do_return;
    case OP_RETUNDEF: v = V_UNDEF; goto do_return;
    case OP_THIS:
      v = f->thisv;
      if (UNLIKELY(v == V_HOLE)) { SYNC(); throw_err(rt, E_REFERENCE, "Must call super constructor in derived class before accessing 'this'"); goto exception; }
      *sp++ = v;
      break;
    case OP_NEWTARGET: *sp++ = f->newtarget; break;
    case OP_CALLEE: *sp++ = V_OBJ(f->fn); break;
    case OP_ADD: {
      jsval a = sp[-2], b = sp[-1];
      if (LIKELY(V_ISNUM(a) && V_ISNUM(b))) { sp[-2] = v_rawnum(v_num(a) + v_num(b)); sp--; break; }
      SYNC();
      if (V_ISSTR(a) && V_ISSTR(b)) {
        jstr *s = str_concat(rt, S(a), S(b));
        if (!s) goto exception;
        sp[-2] = V_STR(s); sp--; break;
      }
      THROWIF(add_slow(rt, a, b, &v));
      sp[-2] = v; sp--;
      break;
    }
    case OP_SUB: case OP_MUL: case OP_DIV: case OP_MOD: case OP_EXP:
    case OP_BAND: case OP_BOR: case OP_BXOR: case OP_SHL: case OP_SAR: case OP_SHR: {
      jsval a = sp[-2], b = sp[-1];
      if (LIKELY(V_ISNUM(a) && V_ISNUM(b))) {
        double x = v_num(a), y = v_num(b), res;
        switch (opc) {
        case OP_SUB: res = x - y; break;
        case OP_MUL: res = x * y; break;
        case OP_DIV: res = x / y; break;
        case OP_MOD:
          if (x >= 0 && y > 0 && x <= 2147483647.0 && y <= 2147483647.0 && x == (int32_t)x && y == (int32_t)y) res = (double)((int32_t)x % (int32_t)y);
          else res = fmod(x, y);
          break;
        case OP_EXP: res = js_pow(x, y); break;
        case OP_BAND: res = to_int32_d(x) & to_int32_d(y); break;
        case OP_BOR: res = to_int32_d(x) | to_int32_d(y); break;
        case OP_BXOR: res = to_int32_d(x) ^ to_int32_d(y); break;
        case OP_SHL: res = (int32_t)((uint32_t)to_int32_d(x) << (to_int32_d(y) & 31)); break;
        case OP_SAR: res = to_int32_d(x) >> (to_int32_d(y) & 31); break;
        default: res = (uint32_t)to_int32_d(x) >> (to_int32_d(y) & 31); break;
        }
        sp[-2] = V_NUM(res); sp--;
        break;
      }
      SYNC();
      THROWIF(arith_slow(rt, opc, a, b, &v));
      sp[-2] = v; sp--;
      break;
    }
    case OP_LT: case OP_LE: case OP_GT: case OP_GE: {
      jsval a = sp[-2], b = sp[-1];
      if (LIKELY(V_ISNUM(a) && V_ISNUM(b))) {
        double x = v_num(a), y = v_num(b);
        int res = opc == OP_LT ? x < y : opc == OP_LE ? x <= y : opc == OP_GT ? x > y : x >= y;
        sp[-2] = V_BOOL(res); sp--;
        break;
      }
      SYNC();
      if (V_ISSTR(a) && V_ISSTR(b)) {
        int c = str_cmp(rt, S(a), S(b));
        int res = opc == OP_LT ? c < 0 : opc == OP_LE ? c <= 0 : opc == OP_GT ? c > 0 : c >= 0;
        sp[-2] = V_BOOL(res); sp--;
        break;
      }
      THROWIF(compare_slow(rt, opc, a, b, &r));
      sp[-2] = V_BOOL(r); sp--;
      break;
    }
    case OP_EQ: case OP_NE: {
      jsval a = sp[-2], b = sp[-1];
      if (V_ISNUM(a) && V_ISNUM(b)) r = v_num(a) == v_num(b);
      else { SYNC(); THROWIF(loose_eq(rt, a, b, &r)); }
      sp[-2] = V_BOOL(opc == OP_EQ ? r : !r); sp--;
      break;
    }
    case OP_SEQ: case OP_SNE: {
      jsval a = sp[-2], b = sp[-1];
      if (V_ISNUM(a) && V_ISNUM(b)) r = v_num(a) == v_num(b);
      else if (V_ISSTR(a) && V_ISSTR(b)) r = str_eq(rt, S(a), S(b));
      else r = a == b;
      sp[-2] = V_BOOL(opc == OP_SEQ ? r : !r); sp--;
      break;
    }
    case OP_NEG: {
      jsval a = sp[-1];
      if (V_ISNUM(a)) { sp[-1] = v_rawnum(-v_num(a)); break; }
      double d; SYNC();
      THROWIF(to_number(rt, a, &d));
      sp[-1] = V_NUM(-d);
      break;
    }
    case OP_PLUS: case OP_TONUMERIC: {
      jsval a = sp[-1];
      if (V_ISNUM(a)) break;
      double d; SYNC();
      THROWIF(to_number(rt, a, &d));
      sp[-1] = V_NUM(d);
      break;
    }
    case OP_INC: case OP_DEC: {
      jsval a = sp[-1];
      double d;
      if (LIKELY(V_ISNUM(a))) d = v_num(a);
      else { SYNC(); THROWIF(to_number(rt, a, &d)); }
      sp[-1] = V_NUM(opc == OP_INC ? d + 1 : d - 1);
      break;
    }
    case OP_NOT: sp[-1] = V_BOOL(!to_bool(sp[-1])); break;
    case OP_TYPEOF: sp[-1] = V_STR(ATOM_STR(typeof_atom(rt, sp[-1]))); break;
    case OP_TOSTR: {
      if (V_ISSTR(sp[-1])) break;
      SYNC();
      jstr *s = to_string(rt, sp[-1]);
      if (!s) goto exception;
      sp[-1] = V_STR(s);
      break;
    }
    case OP_JMP: {
      int32_t off = rd32(pc);
      pc += 4 + off;
      if (off < 0) BACKEDGE();
      break;
    }
    case OP_JF: case OP_JT: {
      int32_t off = rd32(pc);
      pc += 4;
      jsval c = *--sp;
      int t = c == V_TRUE ? 1 : c == V_FALSE ? 0 : to_bool(c);
      if (t == (opc == OP_JT)) {
        pc += off;
        if (off < 0) BACKEDGE();
      }
      break;
    }
    case OP_JLT: case OP_JLE: case OP_JGT: case OP_JGE: case OP_JNLT: case OP_JNLE: case OP_JNGT: case OP_JNGE: {
      int32_t off = rd32(pc);
      pc += 4;
      jsval a = sp[-2], b = sp[-1];
      int t;
      if (LIKELY(V_ISNUM(a) && V_ISNUM(b))) {
        double x = v_num(a), y = v_num(b);
        switch (opc) {
        case OP_JLT: case OP_JNLT: t = x < y; break;
        case OP_JLE: case OP_JNLE: t = x <= y; break;
        case OP_JGT: case OP_JNGT: t = x > y; break;
        default: t = x >= y;
        }
      } else {
        SYNC();
        int base_op = (opc == OP_JLT || opc == OP_JNLT) ? OP_LT : (opc == OP_JLE || opc == OP_JNLE) ? OP_LE : (opc == OP_JGT || opc == OP_JNGT) ? OP_GT : OP_GE;
        if (V_ISSTR(a) && V_ISSTR(b)) {
          int c = str_cmp(rt, S(a), S(b));
          t = base_op == OP_LT ? c < 0 : base_op == OP_LE ? c <= 0 : base_op == OP_GT ? c > 0 : c >= 0;
        } else THROWIF(compare_slow(rt, base_op, a, b, &t));
      }
      sp -= 2;
      if (opc >= OP_JNLT && opc <= OP_JNGE) t = !t;
      if (t) {
        pc += off;
        if (off < 0) BACKEDGE();
      }
      break;
    }
    case OP_JSEQ: case OP_JSNE: case OP_JEQ: case OP_JNE: {
      int32_t off = rd32(pc);
      pc += 4;
      jsval a = sp[-2], b = sp[-1];
      int t;
      if (V_ISNUM(a) && V_ISNUM(b)) t = v_num(a) == v_num(b);
      else if (opc == OP_JSEQ || opc == OP_JSNE) t = V_ISSTR(a) && V_ISSTR(b) ? str_eq(rt, S(a), S(b)) : a == b;
      else { SYNC(); THROWIF(loose_eq(rt, a, b, &t)); }
      sp -= 2;
      if (opc == OP_JSNE || opc == OP_JNE) t = !t;
      if (t) {
        pc += off;
        if (off < 0) BACKEDGE();
      }
      break;
    }
    case OP_GETLOC2: sp[0] = base[rd16(pc)]; sp[1] = base[rd16(pc + 2)]; sp += 2; pc += 4; break;
    case OP_GETLOCF: case OP_GETLOCF2: case OP_GETTHISF: {
      jsval o;
      if (opc == OP_GETTHISF) {
        o = f->thisv;
        if (UNLIKELY(o == V_HOLE)) { SYNC(); throw_err(rt, E_REFERENCE, "Must call super constructor in derived class before accessing 'this'"); goto exception; }
      } else { o = base[rd16(pc)]; pc += 2; }
      jatom key = KATOM(rd16(pc));
      ic *c = &ICS[rd16(pc + 2)];
      pc += 4;
      if (LIKELY(V_ISOBJ(o))) {
        jobj *ob = O(o);
        if (ob->sh == c->sh) {
          if (!c->holder) { v = ob->slots[c->slot]; goto got_lf; }
          shape *hs = c->holder->sh;
          if (hs == c->hsh && c->epoch == rt->ic_epoch &&
              (!(hs->h.flags & SH_DICT) || (c->slot < hs->n && hs->props[c->slot].key == key && !(hs->props[c->slot].attrs & P_ACC)))) {
            v = c->holder->slots[c->slot];
            goto got_lf;
          }
        }
      }
      SYNC();
      THROWIF(getfield_slow(rt, o, key, ICW(c), &v));
    got_lf:
      *sp++ = v;
      if (opc == OP_GETLOCF2) *sp++ = o;
      break;
    }
    case OP_JCMPLK: case OP_JCMPLL: {
      int kind = pc[0];
      jsval a = base[rd16(pc + 1)];
      jsval b = opc == OP_JCMPLK ? K[rd16(pc + 3)] : base[rd16(pc + 3)];
      int32_t off = rd32(pc + 5);
      pc += 9;
      int t;
      if (LIKELY(V_ISNUM(a) && V_ISNUM(b))) {
        double x = v_num(a), y = v_num(b);
        switch (kind & 3) { case 0: t = x < y; break; case 1: t = x <= y; break; case 2: t = x > y; break; default: t = x >= y; }
      } else {
        SYNC();
        static const uint8_t ops[4] = { OP_LT, OP_LE, OP_GT, OP_GE };
        if (V_ISSTR(a) && V_ISSTR(b)) {
          int cm = str_cmp(rt, S(a), S(b));
          switch (kind & 3) { case 0: t = cm < 0; break; case 1: t = cm <= 0; break; case 2: t = cm > 0; break; default: t = cm >= 0; }
        } else THROWIF(compare_slow(rt, ops[kind & 3], a, b, &t));
      }
      if (kind & 4) t = !t;
      if (t) {
        pc += off;
        if (off < 0) BACKEDGE();
      }
      break;
    }
    case OP_ADDLOCL: {
      jsval *slot = &base[rd16(pc)];
      jsval a = *slot, b = base[rd16(pc + 2)];
      pc += 4;
      if (LIKELY(V_ISNUM(a) && V_ISNUM(b))) { *slot = v_rawnum(v_num(a) + v_num(b)); break; }
      SYNC();
      if (V_ISSTR(a) && V_ISSTR(b)) {
        jstr *str = str_concat(rt, S(a), S(b));
        if (!str) goto exception;
        *slot = V_STR(str);
      } else {
        THROWIF(add_slow(rt, a, b, &v));
        base[rd16(pc - 4)] = v;
      }
      break;
    }
    case OP_GETELEMLL: {
      jsval o = base[rd16(pc)], k = base[rd16(pc + 2)];
      pc += 4;
      if (V_ISOBJ(o) && V_ISNUM(k)) {
        jobj *ob = O(o);
        uint32_t i;
        if (ob->cls == JC_ARRAY && d_u32(v_num(k), &i) && i < ob->u.arr.dlen && ob->u.arr.v[i] != V_HOLE) { *sp++ = ob->u.arr.v[i]; break; }
      }
      SYNC();
      THROWIF(get_elem(rt, o, k, &v));
      *sp++ = v;
      break;
    }
    case OP_INCLOC: case OP_DECLOC: {
      jsval *slot = &base[rd16(pc)];
      pc += 2;
      double d;
      if (LIKELY(V_ISNUM(*slot))) d = v_num(*slot);
      else { SYNC(); THROWIF(to_number(rt, *slot, &d)); }
      *slot = v_rawnum(opc == OP_INCLOC ? d + 1 : d - 1);
      break;
    }
    case OP_ADDLOC: {
      jsval *slot = &base[rd16(pc)];
      pc += 2;
      jsval a = *slot, b = sp[-1];
      if (LIKELY(V_ISNUM(a) && V_ISNUM(b))) { *slot = v_rawnum(v_num(a) + v_num(b)); sp--; break; }
      SYNC();
      if (V_ISSTR(a) && V_ISSTR(b)) {
        jstr *str = str_concat(rt, S(a), S(b));
        if (!str) goto exception;
        *slot = V_STR(str);
      } else {
        THROWIF(add_slow(rt, a, b, &v));
        slot = &base[rd16(pc - 2)];
        *slot = v;
      }
      sp--;
      break;
    }
    case OP_JFK: case OP_JTK: {
      int32_t off = rd32(pc);
      pc += 4;
      int t = to_bool(sp[-1]);
      if (t == (opc == OP_JTK)) pc += off; else sp--;
      break;
    }
    case OP_JNNK: {
      int32_t off = rd32(pc);
      pc += 4;
      if (!V_ISNULLISH(sp[-1])) pc += off; else sp--;
      break;
    }
    case OP_JNUL: {
      int extra = *pc++;
      int32_t off = rd32(pc);
      pc += 4;
      if (V_ISNULLISH(sp[-1])) { sp -= 1 + extra; *sp++ = V_UNDEF; pc += off; }
      break;
    }
    case OP_JNOTUNDEF: {
      int32_t off = rd32(pc);
      pc += 4;
      if (sp[-1] != V_UNDEF) pc += off;
      break;
    }

    /* ---- exceptions ---- */
    case OP_TRY: {
      int kind = *pc++;
      int32_t off = rd32(pc);
      pc += 4;
      push_handler(rt, pc + off, sp, f->env, kind);
      break;
    }
    case OP_ENDTRY: rt->nhs--; break;
    case OP_THROW:
      SYNC();
      throw_val(rt, sp[-1]);
      sp--;
      goto exception;
    case OP_ITERNEXT: {
      int32_t off = rd32(pc);
      pc += 4;
      jsval it = sp[-2], nx = sp[-1];
      if (nx == rt->array_iter_next_fn && V_ISOBJ(it) && O(it)->cls == JC_ARRAYITER && O(it)->u.it.kind == 1) {
        jobj *ai = O(it);
        jsval arr = ai->u.it.obj;
        if (V_ISOBJ(arr) && O(arr)->cls == JC_ARRAY) {
          jobj *a = O(arr);
          uint32_t i = ai->u.it.i;
          if (i < a->u.arr.dlen && a->u.arr.v[i] != V_HOLE) { ai->u.it.i++; *sp++ = a->u.arr.v[i]; break; }
          if (i >= a->u.arr.len) { ai->u.it.obj = V_UNDEF; pc += off; break; }
        }
      }
      SYNC();
      int done;
      THROWIF(iter_step(rt, it, nx, &v, &done));
      if (done) pc += off;
      else *sp++ = v;
      break;
    }
    case OP_GENSTART:
      save_gen(rt, f, pc, sp);
      f->g->state = GS_START;
      rt->nframes--;
      *result = V_UNDEF;
      LEAVE_CHARGE();
      return VM_YIELD;
    case OP_YIELD:
      v = *--sp;
      save_gen(rt, f, pc, sp);
      f->g->in_delegate = 0;
      rt->nframes--;
      *result = v;
      LEAVE_CHARGE();
      return VM_YIELD;
    case OP_AWAIT:
      v = *--sp;
      save_gen(rt, f, pc, sp);
      rt->nframes--;
      *result = v;
      LEAVE_CHARGE();
      return VM_AWAIT;
    case OP_YIELDSTAR: {
      int32_t off = rd32(pc);
      pc += 4;
      gen *g = f->g;
      jsval recv = *--sp;
      jsval it = sp[-2], nx = sp[-1];
      int mode = g ? g->delegate_mode : 0;
      if (g) g->delegate_mode = 0;
      SYNC();
      rt->sp = sp + 1;   /* recv is still in sp[0]: a getter for throw or return may run script code */
      if (g && g->kind == 2) { THROW_TYPE("yield* is not supported in async generators"); goto exception; }
      jsval res;
      if (mode == 0) { THROWIF(vm_call(rt, nx, it, 1, &recv, &res)); }
      else {
        jsval m;
        THROWIF(get_prop(rt, it, mode == 1 ? rt->a_throw_ : rt->a_return_, &m));
        if (V_ISNULLISH(m)) {
          if (mode == 1) {
            iter_close(rt, it);
            THROW_TYPE("The iterator does not provide a 'throw' method");
            goto exception;
          }
          g->retval = recv;
          rt->exc = V_GENRET; rt->has_exc = 1;
          goto exception;
        }
        THROWIF(vm_call(rt, m, it, 1, &recv, &res));
      }
      if (!V_ISOBJ(res)) { THROW_TYPE("Iterator result is not an object"); goto exception; }
      jsval d;
      THROWIF(get_prop(rt, res, rt->a_done, &d));
      if (to_bool(d)) {
        THROWIF(get_prop(rt, res, rt->a_value, &v));
        if (mode == 2) { g->retval = v; rt->exc = V_GENRET; rt->has_exc = 1; goto exception; }
        *sp++ = v;
        pc += off;
        break;
      }
      save_gen(rt, f, pc, sp);
      g->in_delegate = 1;
      rt->nframes--;
      *result = res;
      LEAVE_CHARGE();
      return VM_YIELD;
    }
    default: {
      const uint8_t *npc = pc;
      jsval *nsp = sp;
      r = vm_cold(rt, f, &npc, &nsp, opc);
      pc = npc; sp = nsp;
      if (r < 0) goto exception;
      break;
    }
    }
    continue;

  do_return:
    if (UNLIKELY(f->flags & FR_CONSTRUCT) && !V_ISOBJ(v)) {
      if ((f->fb->flags & FB_DERIVED) && v != V_UNDEF) { SYNC(); THROW_TYPE("Derived constructors may only return object or undefined"); goto exception; }
      v = f->thisv;
      if (v == V_HOLE) { SYNC(); throw_err(rt, E_REFERENCE, "Must call super constructor in derived class before returning from derived constructor"); goto exception; }
    }
    rt->nhs = f->hbase;
    if (f->flags & FR_ENTRY) {
      if (f->g) f->g->state = GS_DONE;
      rt->nframes--;
      *result = v;
      LEAVE_CHARGE();
      return VM_RET;
    }
    {
      jsval *ret = f->ret;
      rt->nframes--;
      f = &rt->frames[rt->nframes - 1];
      LOAD();
      *ret = v;
      sp = ret + 1;
    }
    continue;

  exception:
    for (;;) {
      if (rt->nhs > f->hbase) {
        handler *h = &rt->hs[--rt->nhs];
        if (rt->terminating) continue;   /* an uncatchable stop: no catch, no finally */
        if (h->kind == 0 && rt->exc == V_GENRET) continue;
        sp = h->sp;
        f->env = h->env;
        pc = h->pc;
        f->flags &= ~FR_STRICTX;   /* no handler is inside a class: the class was left */
        *sp++ = rt->exc;
        rt->exc = V_UNDEF;
        rt->has_exc = 0;
        break;
      }
      if (f->flags & FR_ENTRY) {
        rt->nhs = f->hbase;
        if (f->g) f->g->state = GS_DONE;
        rt->nframes--;
        LEAVE_CHARGE();
        return -1;
      }
      rt->nframes--;
      f = &rt->frames[rt->nframes - 1];
      LOAD();
    }
  }
}

/* ---- top level ---- */

int vm_run_top(js_rt *rt, funcbc *fb, jsval *ret) {
  jobj *fn = closure_new(rt, fb, NULL, NULL);
  jsval *saved = rt->sp;
  jsval *base = rt->sp;
  base[0] = V_OBJ(fn); /* rooted while it runs */
  base++;
  rt->sp = base;
  if (setup_frame(rt, fn, base, 0, V_OBJ(rt->global), V_UNDEF, NULL, FR_ENTRY) < 0) { rt->sp = saved; return -1; }
  rt->native_depth++;
  int st = vm_exec(rt, 0, ret);
  rt->native_depth--;
  rt->sp = saved;
  return st < 0 ? -1 : 0;
}

/* ---- generators ---- */

static int gen_run(js_rt *rt, gen *g, int mode, jsval v, jsval *out) {
  if (rt->native_depth >= MAX_NATIVE_DEPTH) return stack_overflow(rt);
  if (rt->nframes >= MAX_FRAMES) return stack_overflow(rt);
  funcbc *fb = g->fb;
  jsval *saved = rt->sp;
  jsval *base = rt->sp;
  if (base + fb->nlocals + fb->maxstack + g->nlocals + 2 > rt->stack_end) return stack_overflow(rt);
  if (g->nlocals) memcpy(base, g->vals, g->nlocals * sizeof(jsval));
  jsval *sp = base + g->nlocals;
  frame *f = &rt->frames[rt->nframes++];
  f->fb = fb; f->fn = g->fn;
  f->pc = fb->code + g->pc;
  f->base = base;
  f->env = g->env;
  f->thisv = g->thisv; f->newtarget = g->newtarget;
  f->argv = NULL; f->argc = 0;
  f->ret = NULL;
  f->hbase = rt->nhs;
  f->flags = FR_ENTRY | FR_GEN | g->strictx;
  f->g = g;
  for (uint32_t i = 0; i < g->nhs; i++) {
    push_handler(rt, fb->code + g->hs[i].pc, base + g->hs[i].sp, g->hs[i].env, g->hs[i].kind);
  }
  int throw_first = 0;
  if (g->state == GS_START) {
    /* nothing to deliver: the body starts after GENSTART */
  } else if (g->in_delegate) {
    *sp++ = v;
    g->delegate_mode = mode;
    g->in_delegate = 0;
  } else if (mode == 0) *sp++ = v;
  else if (mode == 1) { rt->exc = v; rt->has_exc = 1; throw_first = 1; }
  else { g->retval = v; rt->exc = V_GENRET; rt->has_exc = 1; throw_first = 1; }
  f->sp = sp;
  rt->sp = sp;
  g->state = GS_RUNNING;
  rt->native_depth++;
  int st = vm_exec(rt, throw_first, out);
  rt->native_depth--;
  rt->sp = saved;
  if (st < 0 && rt->exc == V_GENRET) { st = VM_RET; *out = g->retval; rt->has_exc = 0; rt->exc = V_UNDEF; g->retval = V_UNDEF; }
  if (st == VM_RET || st < 0) { g->state = GS_DONE; g->nlocals = 0; g->nhs = 0; }
  return st;
}

static gen *gen_new(js_rt *rt, jobj *fo, int kind) {
  gen *g = gc_new(rt, sizeof(gen), GT_GENSTATE);
  g->fb = fo->u.fn.fb;
  g->fn = fo;
  g->kind = kind;
  g->thisv = g->newtarget = g->promise = g->resolve = g->reject = g->retval = V_UNDEF;
  return g;
}

/* run a fresh generator or async activation from its first instruction */
static int gen_start(js_rt *rt, gen *g, jsval thisv, int argc, const jsval *argv, jsval *out) {
  jobj *fo = g->fn;
  funcbc *fb = fo->u.fn.fb;
  if (rt->native_depth >= MAX_NATIVE_DEPTH) return stack_overflow(rt);
  jsval *saved = rt->sp;
  jsval *base = rt->sp;
  if ((size_t)(rt->stack_end - base) < (size_t)argc + fb->nlocals + fb->maxstack) return stack_overflow(rt);
  if (argc) memcpy(base, argv, argc * sizeof(jsval));
  rt->sp = base + argc;
  if (setup_frame(rt, fo, base, argc, thisv, V_UNDEF, NULL, FR_ENTRY | FR_GEN) < 0) { rt->sp = saved; return -1; }
  rt->frames[rt->nframes - 1].g = g;
  g->state = GS_RUNNING;
  rt->native_depth++;
  int st = vm_exec(rt, 0, out);
  rt->native_depth--;
  rt->sp = saved;
  if (st == VM_RET || st < 0) g->state = GS_DONE;
  return st;
}

static int gen_call(js_rt *rt, jobj *fo, jsval thisv, int argc, const jsval *argv, jsval *ret) {
  funcbc *fb = fo->u.fn.fb;
  int is_async = (fb->flags & FB_ASYNC) != 0;
  gen *g = gen_new(rt, fo, is_async ? 2 : 0);
  uint32_t m = TMP_MARK(rt);
  tmp_push(rt, V_P(g));
  jsval pv;
  if (get_prop(rt, V_OBJ(fo), rt->a_prototype, &pv) < 0) { TMP_RESET(rt, m); return -1; }
  jobj *go = obj_alloc(rt, JC_GENERATOR, V_ISOBJ(pv) ? O(pv) : (is_async ? rt->async_generator_proto : rt->generator_proto));
  go->u.gen = g;
  tmp_push(rt, V_OBJ(go));
  jsval dummy;
  int st = gen_start(rt, g, thisv, argc, argv, &dummy);
  TMP_RESET(rt, m);
  if (st < 0) return -1;
  g->state = GS_START;
  *ret = V_OBJ(go);
  return 0;
}

/* mode: 0 next, 1 throw, 2 return. *done set. */
int gen_resume(js_rt *rt, jobj *go, int mode, jsval v, jsval *ret, int *done) {
  gen *g = go->u.gen;
  rt->script_calls++;
  if (g->state == GS_RUNNING) return THROW_TYPE("Generator is already running");
  if (g->state == GS_START && mode != 0) g->state = GS_DONE;
  if (g->state == GS_DONE) {
    *done = 1;
    if (mode == 1) return throw_val(rt, v);
    *ret = mode == 2 ? v : V_UNDEF;
    return 0;
  }
  int st = gen_run(rt, g, mode, v, ret);
  if (st < 0) return -1;
  *done = st == VM_RET;
  if (st == VM_YIELD && !*done && g->in_delegate) *done = -1; /* the result object is passed as is */
  return 0;
}

/* ---- async functions ---- */

static void async_after(js_rt *rt, gen *g, int st, jsval v);

static int async_call(js_rt *rt, jobj *fo, jsval thisv, int argc, const jsval *argv, jsval *ret) {
  gen *g = gen_new(rt, fo, 1);
  uint32_t m = TMP_MARK(rt);
  tmp_push(rt, V_P(g));
  jobj *p = promise_new(rt);
  g->promise = V_OBJ(p);
  jsval v;
  int st = gen_start(rt, g, thisv, argc, argv, &v);
  async_after(rt, g, st, v);
  TMP_RESET(rt, m);
  *ret = V_OBJ(p);
  return 0;
}

static void agen_drain(js_rt *rt, gen *g);

static void async_after(js_rt *rt, gen *g, int st, jsval v) {
  if (g->kind == 2) {
    /* async generator */
    if (st == VM_AWAIT) { g->awaiting = 1; async_await(rt, g, NULL, v); return; }
    if (!g->nq) return;
    struct agreq rq = g->q[0];
    memmove(g->q, g->q + 1, (g->nq - 1) * sizeof(struct agreq));
    g->nq--;
    tmp_push(rt, rq.promise);
    if (st < 0) {
      jsval e = rt->exc; rt->exc = V_UNDEF; rt->has_exc = 0;
      promise_settle(rt, O(rq.promise), 1, e);
    } else if (st == VM_RET) {
      promise_resolve_fn(rt, O(rq.promise), V_OBJ(iter_result(rt, v, 1)));
    } else {
      if (V_ISOBJ(v) && O(v)->cls == JC_PROMISE) {
        /* yield of a promise: deliver its value once it settles */
        g->q = jm_realloc(rt, g->q, g->qcap * sizeof(struct agreq), (g->qcap + 1) * sizeof(struct agreq));
        g->qcap++;
        memmove(g->q + 1, g->q, g->nq * sizeof(struct agreq));
        g->q[0] = rq;
        g->nq++;
        g->yield_await = 1;
        g->awaiting = 1;
        tmp_pop(rt, 1);
        async_await(rt, g, NULL, v);
        return;
      }
      promise_resolve_fn(rt, O(rq.promise), V_OBJ(iter_result(rt, v, 0)));
    }
    tmp_pop(rt, 1);
    agen_drain(rt, g);
    return;
  }
  jobj *p = O(g->promise);
  if (st == VM_AWAIT) { async_await(rt, g, NULL, v); return; }
  if (st < 0) {
    jsval e = rt->exc; rt->exc = V_UNDEF; rt->has_exc = 0;
    promise_settle(rt, p, 1, e);
    return;
  }
  promise_resolve_fn(rt, p, v);
}

/* a job: an awaited promise settled */
void async_resume(js_rt *rt, gen *g, int rejected, jsval v) {
  tmp_push(rt, V_P(g));
  if (g->kind == 2) {
    g->awaiting = 0;
    if (g->yield_await) {
      g->yield_await = 0;
      if (!rejected) {
        struct agreq rq = g->q[0];
        memmove(g->q, g->q + 1, (g->nq - 1) * sizeof(struct agreq));
        g->nq--;
        promise_resolve_fn(rt, O(rq.promise), V_OBJ(iter_result(rt, v, 0)));
        agen_drain(rt, g);
        tmp_pop(rt, 1);
        return;
      }
    }
  }
  jsval out;
  int st = gen_run(rt, g, rejected ? 1 : 0, v, &out);
  async_after(rt, g, st, out);
  tmp_pop(rt, 1);
}

static void agen_drain(js_rt *rt, gen *g) {
  while (g->nq && !g->awaiting && g->state != GS_RUNNING) {
    struct agreq rq = g->q[0];
    if (g->state == GS_START && rq.mode != 0) g->state = GS_DONE;
    if (g->state == GS_DONE) {
      memmove(g->q, g->q + 1, (g->nq - 1) * sizeof(struct agreq));
      g->nq--;
      tmp_push(rt, rq.promise);
      if (rq.mode == 1) promise_settle(rt, O(rq.promise), 1, rq.v);
      else promise_resolve_fn(rt, O(rq.promise), V_OBJ(iter_result(rt, rq.mode == 2 ? rq.v : V_UNDEF, 1)));
      tmp_pop(rt, 1);
      continue;
    }
    jsval out;
    int st = gen_run(rt, g, rq.mode, rq.v, &out);
    async_after(rt, g, st, out);
  }
}

/* AsyncGenerator.prototype.next/throw/return */
int agen_request(js_rt *rt, jsval genv, int mode, jsval v, jsval *ret) {
  jobj *p = promise_new(rt);
  *ret = V_OBJ(p);
  if (!V_ISOBJ(genv) || O(genv)->cls != JC_GENERATOR || !O(genv)->u.gen || O(genv)->u.gen->kind != 2) {
    jobj *e = make_error(rt, E_TYPE, str_cstr(rt, "not an async generator"));
    promise_settle(rt, p, 1, V_OBJ(e));
    return 0;
  }
  gen *g = O(genv)->u.gen;
  if (g->nq == g->qcap) {
    uint32_t nc = g->qcap ? g->qcap * 2 : 4;
    g->q = jm_realloc(rt, g->q, g->qcap * sizeof(struct agreq), nc * sizeof(struct agreq));
    g->qcap = nc;
  }
  g->q[g->nq].mode = mode; g->q[g->nq].v = v; g->q[g->nq].promise = V_OBJ(p);
  g->nq++;
  tmp_push(rt, V_OBJ(p));
  agen_drain(rt, g);
  tmp_pop(rt, 1);
  return 0;
}

/* ---- locations and stacks ---- */

int vm_func_line(funcbc *fb, uint32_t pc) {
  int line = 0;
  for (uint32_t i = 0; i < fb->nlines; i++) {
    if (fb->lines[2 * i] > pc) break;
    line = fb->lines[2 * i + 1];
  }
  return line;
}

void current_location(js_rt *rt, jstr **file, int *line, int skip) {
  *file = NULL; *line = 0;
  int i = rt->nframes - 1 - skip;
  if (i < 0) return;
  frame *f = &rt->frames[i];
  uint32_t off = f->pc - f->fb->code;
  *line = vm_func_line(f->fb, off ? off - 1 : 0);
  *file = f->fb->file;
}

jstr *build_stack(js_rt *rt) {
  sb b; sb_init(&b);
  int shown = 0;
  for (int i = rt->nframes - 1; i >= 0 && shown < 10; i--, shown++) {
    frame *f = &rt->frames[i];
    uint32_t off = f->pc - f->fb->code;
    int line = vm_func_line(f->fb, off ? off - 1 : 0);
    if (shown) sb_unit(&b, '\n');
    sb_ascii(&b, "    at ");
    if (f->fb->flags & FB_TOP) sb_ascii(&b, "<script>");
    else if (f->fb->name && f->fb->name->len) sb_str(rt, &b, f->fb->name);
    else sb_ascii(&b, "<anonymous>");
    sb_ascii(&b, " (");
    if (f->fb->file) sb_str(rt, &b, f->fb->file);
    char buf[16];
    snprintf(buf, sizeof buf, ":%d)", line);
    sb_ascii(&b, buf);
  }
  return sb_take(rt, &b);
}

void vm_mark(js_rt *rt) {
  for (int i = 0; i < rt->nframes; i++) {
    frame *f = &rt->frames[i];
    gc_mark(rt, &f->fb->h);
    if (f->fn) gc_mark(rt, &f->fn->h);
    if (f->env) gc_mark(rt, &f->env->h);
    gc_markv(rt, f->thisv);
    gc_markv(rt, f->newtarget);
    if (f->g) gc_mark(rt, &f->g->h);
  }
  for (uint32_t i = 0; i < rt->nhs; i++) if (rt->hs[i].env) gc_mark(rt, &rt->hs[i].env->h);
}
