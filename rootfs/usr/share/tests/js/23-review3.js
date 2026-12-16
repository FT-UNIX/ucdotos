// SPDX-License-Identifier: GPL-2.0-or-later
// Regressions from the third review of the engine. The expected values were
// checked against Node (with TZ=UTC for the dates).

// ---- a class is in scope for its own static fields and blocks ----
(function () {
  class A { static x = 1; static y = A.x + 1; }
  eq("static field uses the class name", A.y, 2);
  var E = class B { static y = B.name; };
  eq("static field uses the inner name of a class expression", E.y, "B");
  class C { static m() { return C.name; } static z = this.name; static { C.w = C.z + "!"; } }
  eq("static block uses the class name", [C.m(), C.z, C.w], ["C", "C", "C!"]);
  class D { static first = D.later(); static later() { return 5; } }
  eq("static fields run after every method is defined", D.first, 5);
  throws("the name is still unset while a computed key is evaluated", function () { class F { static [F.name] = 1; } }, ReferenceError);
  var n = 0;
  class G { [(n++, "k" + n)] = 1; static [(n++, "s" + n)] = 2; ["m" + (n++)]() { return 3; } }
  new G(); new G();
  eq("a computed field key is evaluated once, in order", [n, Object.keys(new G()), G.s2, typeof G.prototype.m2], [3, ["k1"], 2, "function"]);
  class H { static #p = 3; static q = H.#p + 1; #i = 1; static make() { return new H().#i; } static r = H.make(); }
  eq("static private field and instance made in a static field", [H.q, H.r], [4, 1]);
})();

// ---- assignment with a receiver that is not the object looked at ----
(function () {
  var a = [1, 2], r = {};
  eq("Reflect.set on an array index writes the receiver", [Reflect.set(a, 0, "x", r), a, r], [true, [1, 2], { 0: "x" }]);
  a = [1, 2]; r = {};
  eq("Reflect.set past the end of an array writes the receiver", [Reflect.set(a, 5, "x", r), a.length, r], [true, 2, { 5: "x" }]);
  a = [1, 2]; r = {};
  eq("Reflect.set of an array length writes the receiver", [Reflect.set(a, "length", 0, r), a.length, r], [true, 2, { length: 0 }]);
  var s = new String("ab"); r = {};
  eq("Reflect.set past the end of a String object writes the receiver", [Reflect.set(s, 9, "w", r), s[9], r], [true, undefined, { 9: "w" }]);
  var p = [9, 9];
  var o = { __proto__: p, m() { super[0] = "z"; return this; } };
  o.m();
  eq("super[0] = v leaves the array prototype alone", [Object.keys(o), p[0]], [["0", "m"], 9]);
  class B {}
  class C extends B { m() { super[3] = "q"; return this; } }
  eq("super[index] = v on a class instance", Object.keys(new C().m()), ["3"]);
  var arr = [1, 2];
  eq("Reflect.set with the array itself as receiver", [Reflect.set(arr, 1, 7, arr), Reflect.set(arr, 4, 8, arr), arr.length, arr[4]], [true, true, 5, 8]);
  var got = [];
  var sp = { set v(x) { got.push(this === r2, x); } }, r2 = {};
  eq("a setter runs with the receiver", [Reflect.set(sp, "v", 3, r2), got], [true, [true, 3]]);
  var acc = {}; Object.defineProperty(acc, "k", { get() { return 1; }, configurable: true });
  eq("Reflect.set refuses a receiver that has an accessor there", Reflect.set({}, "k", 2, acc), false);
  throws("a TypeError from a setter is not swallowed by Reflect.set", function () { Reflect.set({ set v(x) { throw new TypeError("mine"); } }, "v", 1); }, TypeError);
  eq("Reflect.set on a primitive receiver", Reflect.set({}, "k", 1, 5), false);
})();

// ---- String objects, and what sloppy code does when an assignment is refused ----
(function () {
  var s = new String("ab");
  s.length = 5; s[0] = "z";
  eq("sloppy writes to a String object are ignored", [s.length, s[0]], [2, "a"]);
  throws("strict write to the length of a String object", function () { "use strict"; new String("ab").length = 5; }, TypeError);
  throws("strict write to a character of a String object", function () { "use strict"; new String("ab")[0] = "z"; }, TypeError);
  s[7] = 1; s["8"] = 2;
  eq("indices past the end are ordinary properties", [s[7], s[8], Object.keys(s)], [1, 2, ["0", "1", "7", "8"]]);
  eq("Reflect.set on a String object", [Reflect.set(s, "length", 3), Reflect.set(s, 0, "q"), Reflect.set(s, 5, "q"), s[5]], [false, false, true, "q"]);
  var r = {};
  eq("Reflect.set on a String object with a receiver", [Reflect.set(s, "length", 3, r), r.length, Reflect.set(s, 0, "q", r), r[0]], [false, undefined, false, undefined]);
  var o = Object.create(new String("abc"));
  o[1] = "z"; o[5] = "q"; o.length = 9;
  eq("a String object as prototype keeps its characters read-only", [o[1], o[5], o.length, Object.keys(o)], ["b", "q", 3, ["5"]]);
  throws("strict write through a String object prototype", function () { "use strict"; Object.create(new String("abc"))[1] = "z"; }, TypeError);
  throws("strict write to an index of a string", function () { "use strict"; "ab"[5] = 1; }, TypeError);
  throws("strict write to the length of a string", function () { "use strict"; "ab".length = 1; }, TypeError);
  var t = "ab"; t[5] = 1; t.length = 1; t.foo = 2;
  eq("sloppy writes to a string are ignored", [t.length, t[5], t.foo], [2, undefined, undefined]);
  throws("push onto a String object", function () { Array.prototype.push.call(new String("ab"), "c"); }, TypeError);
  throws("Object.assign onto a character", function () { Object.assign(new String("ab"), { 0: 1 }); }, TypeError);
  var seen;
  Object.defineProperty(String.prototype, "5", { set(v) { seen = [typeof this, v]; }, configurable: true });
  var w = new String("ab"); w[5] = "S";
  var seen1 = seen;
  (function () { "use strict"; "ab"[5] = "T"; })();
  delete String.prototype[5];
  eq("a setter on String.prototype sees index writes", [seen1, seen], [["object", "S"], ["object", "T"]]);
  function sloppyThis() { return typeof this; }
  function strictThis() { "use strict"; return typeof this; }
  Number.prototype.kind = sloppyThis; Number.prototype.skind = strictThis;
  var kinds = [sloppyThis.call("a"), sloppyThis.call(1), sloppyThis.call(true), sloppyThis.call(Symbol()), sloppyThis.call(null) === "object", strictThis.call("a"), strictThis.call(null), (5).kind(), (5).skind(), [1].map(sloppyThis, "x")[0]];
  delete Number.prototype.kind; delete Number.prototype.skind;
  eq("a sloppy function gets a primitive this wrapped, a strict one gets it as it is", kinds, ["object", "object", "object", "object", true, "string", "object", "object", "number", "object"]);
  eq("big keys on a String object", (function () { var b = new String("ab"); b[4294967295] = 1; b[4294967294] = 2; return Object.keys(b); })(), ["0", "1", "4294967294", "4294967295"]);

  // sloppy code: a refused assignment or delete does nothing; strict code throws
  var fr = Object.freeze({ a: 1 }), ne = Object.preventExtensions({ a: 1 }), go = { get g() { return 1; } };
  var ro = Object.defineProperty({}, "x", { value: 1 }), fa = Object.freeze([1, 2]);
  fr.a = 2; fr.b = 3; ne.b = 3; go.g = 5; ro.x = 2; fa[0] = 9; fa[5] = 9; fa.length = 0;
  var child = Object.create(ro); child.x = 3;
  eq("sloppy assignments that are refused change nothing", [fr, ne, go.g, ro.x, fa, fa.length, child.x, Object.keys(child)], [{ a: 1 }, { a: 1 }, 1, 1, [1, 2], 2, 1, []]);
  eq("sloppy delete of what cannot go is false", [delete fr.a, delete ro.x, delete fa[0], delete [].length, delete "ab"[0], delete "ab".length, delete fr.zz], [false, false, false, false, false, false, true]);
  throws("strict write to a frozen object", function () { "use strict"; fr.a = 2; }, TypeError);
  throws("strict add to an object that is not extensible", function () { "use strict"; ne.b = 3; }, TypeError);
  throws("strict write where there is only a getter", function () { "use strict"; go.g = 5; }, TypeError);
  throws("strict write over a read-only property of the prototype", function () { "use strict"; Object.create(ro).x = 3; }, TypeError);
  throws("strict write to a frozen array", function () { "use strict"; fa[0] = 9; }, TypeError);
  throws("strict delete of a property that cannot go", function () { "use strict"; delete ro.x; }, TypeError);
  throws("strict delete of a character", function () { "use strict"; delete "ab"[0]; }, TypeError);
  eq("Reflect.deleteProperty reports instead of throwing", [Reflect.deleteProperty(ro, "x"), Reflect.deleteProperty(fa, 0), Reflect.deleteProperty({ a: 1 }, "a")], [false, false, true]);
  undefined = 1; NaN = 2; Infinity = 3;
  eq("sloppy writes to the read-only globals are ignored", [undefined, NaN, Infinity], [void 0, 0 / 0, 1 / 0]);
  var ext = Object.preventExtensions([1, , 3]);
  ext[1] = 2; ext[3] = 4; ext[0] = 0;
  eq("an array that is not extensible gains no element, in a hole or past the end", [ext.length, 1 in ext, ext[0]], [3, false, 0]);
  var sealed = Object.seal([1, 2, 3]);
  sealed.length = 1;
  eq("a sealed array keeps its elements when its length is assigned", sealed, [1, 2, 3]);
  var part = [1, 2, 3, 4];
  Object.defineProperty(part, 1, { value: "stay", configurable: false });
  part.length = 0;
  eq("length stops above an element that cannot be deleted", [part.length, part[1]], [2, "stay"]);
  var lr = [1, 2, 3];
  Object.defineProperty(lr, "length", { writable: false });
  lr[0] = "w"; lr[3] = 4; lr.length = 0;
  var pushErr;
  try { lr.push(5); } catch (e) { pushErr = e.name; }
  eq("a read-only length keeps the elements writable and the array from growing", [lr, pushErr, Object.getOwnPropertyDescriptor(lr, "length").writable, Object.isFrozen(lr)], [["w", 2, 3], "TypeError", false, false]);
})();

// ---- an error while an entry is read closes the iterator ----
(function () {
  function source(value, log) {
    return { [Symbol.iterator]() { return { next() { return { done: false, value: value }; }, return() { log.push("closed"); return {}; } }; } };
  }
  var bad = { get 0() { throw new RangeError("k"); } }, bad1 = { 0: 1, get 1() { throw new RangeError("v"); } };
  [["Map", function (it) { new Map(it); }], ["WeakMap", function (it) { new WeakMap(it); }], ["Object.fromEntries", function (it) { Object.fromEntries(it); }]].forEach(function (c) {
    var log = [], e1, e2, e3;
    try { c[1](source(bad, log)); } catch (e) { e1 = e.name; }
    try { c[1](source(bad1, log)); } catch (e) { e2 = e.name; }
    try { c[1](source(5, log)); } catch (e) { e3 = e.name; }
    eq(c[0] + " closes the iterator when an entry cannot be read", [e1, e2, e3, log], ["RangeError", "RangeError", "TypeError", ["closed", "closed", "closed"]]);
  });
  var log = [], name;
  var S2 = class extends Set { add() { throw new RangeError("a"); } };
  try { new S2(source(1, log)); } catch (e) { name = e.name; }
  eq("Set closes the iterator when add throws", [name, log.slice(-1)], ["RangeError", ["closed"]]);
})();

// ---- private names ----
(function () {
  function syntax(src) { try { (0, eval)(src); return "ok"; } catch (e) { return e.name + ": " + e.message; } }
  eq("a private name nobody declares", syntax("class A9 { m() { return this.#y; } }"), "SyntaxError: Private field '#y' must be declared in an enclosing class");
  eq("a private name outside any class", syntax("this.#z"), "SyntaxError: Private field '#z' must be declared in an enclosing class");
  eq("#name in with no class around", syntax("class P7 { static h(o) { return #zz in o; } }"), "SyntaxError: Private field '#zz' must be declared in an enclosing class");
  eq("delete of a private field", syntax("class A13 { #x; m() { delete this.#x; } }"), "SyntaxError: Private fields can not be deleted");
  eq("delete of a private field in parentheses", syntax("class A14 { #x; m() { delete (this.#x); } }"), "SyntaxError: Private fields can not be deleted");
  eq("delete of a private field in an optional chain", syntax("class A15 { #x; m(o) { delete o?.#x; } }"), "SyntaxError: Private fields can not be deleted");
  class A8 { #x = 7; m() { return eval("this.#x"); } static has(o) { return eval("#x in o"); } w(v) { eval("this.#x = v"); return this.#x; } }
  eq("a direct eval reads the private names of its class", [new A8().m(), A8.has(new A8()), A8.has({}), new A8().w(9)], [7, true, false, 9]);
  throws("a direct eval cannot name a private field nobody declares", function () { class Q { #x = 1; m() { return eval("this.#nope"); } } new Q().m(); }, SyntaxError);
})();

// ---- direct eval sees the place it is called from ----
(function () {
  var x = 1; let y = 2; const z = 3;
  eq("eval reads the variables around it", eval("x + y + z"), 6);
  eval("x = 5; y = 6");
  eq("eval writes the variables around it", [x, y], [5, 6]);
  throws("eval cannot assign a constant", function () { eval("z = 4"); }, TypeError);
  eq("eval sees parameters and arguments", (function (a, b) { return eval("a + b + arguments.length"); })(1, 2), 5);
  eq("eval sees this", (function () { return eval("this.v"); }).call({ v: 7 }), 7);
  eq("a function made by eval keeps the scope", (function () { var k = 1; var f = eval("(function () { return ++k; })"); f(); f(); return k; })(), 3);
  eq("eval in a loop sees the round's variable", (function () { var r = []; for (let i = 0; i < 3; i++) r.push(eval("i * 2")); return r; })(), [0, 2, 4]);
  throws("eval sees a let before its declaration as unset", function () { eval("late"); let late = 1; }, ReferenceError);
  eq("let in eval stays in eval", (function () { eval("let w = 1"); return typeof w; })(), "undefined");
  eq("var in eval names the caller's variable when there is one", (function () { var q = 1; eval("var q = 5"); return q; })(), 5);
  eq("the value of eval is the last statement's", [eval("1; 2; 3"), eval("var u1 = 1"), eval("if (true) { 4 } else { 5 }"), eval(""), eval(5)], [3, undefined, 4, undefined, 5]);
  var gx = "local";
  eq("an indirect eval sees only the global scope", [typeof (0, eval)("typeof gx"), (0, eval)("typeof gx"), eval("gx")], ["string", "undefined", "local"]);
  eq("a function named eval is just called", (function (eval) { return eval("gx"); })(function (s) { return "mine:" + s; }), "mine:gx");
  eq("strict eval keeps its var", (function () { "use strict"; eval("var sv = 1"); return typeof sv; })(), "undefined");
  eq("new.target and super in eval", (function () {
    function F() { this.t = eval("new.target === F"); }
    class A { m() { return "A"; } }
    class B extends A { m() { return eval("super.m()") + "B"; } }
    return [new F().t, new B().m()];
  })(), [true, "AB"]);
  eq("eval in an arrow sees the outer this", (function () { return (() => eval("this.v"))(); }).call({ v: 8 }), 8);
  eq("eval sees a catch parameter and a function's own name", [(function () { try { throw 9; } catch (err) { return eval("err + 1"); } })(), (function fact(n) { return n < 2 ? 1 : n * eval("fact")(n - 1); })(5)], [10, 120]);
  eq("eval in a generator", (function () { function* g() { var a = 1; yield eval("a"); a = 2; yield eval("a"); } return [...g()]; })(), [1, 2]);
  eq("eval in a class field", (function () { class F { a = 1; b = eval("this.a + 1"); } return new F().b; })(), 2);
  throws("a syntax error in eval", function () { eval("var ;"); }, SyntaxError);
  var ie = eval;
  var lex = [ie("let q1 = 1; q1"), typeof q1, ie("class IA {} typeof IA"), ie("class IA { static n = 2 } IA.n"), typeof IA];
  var glob = [ie("var gv1 = 2; function gf1() { return 3; } gv1 + gf1()"), typeof gv1, typeof gf1, ie("this") === globalThis, ie("'use strict'; var sv2 = 1; typeof sv2"), typeof sv2];
  delete globalThis.gv1; delete globalThis.gf1;
  eq("an indirect eval keeps its let, const and class to itself", lex, [1, "undefined", "function", 2, "undefined"]);
  eq("an indirect eval makes its var and function declarations global", glob, [5, "number", "function", true, "number", "undefined"]);
})();

// ---- Promise.resolve and the rest, on other constructors ----
(function () {
  var names = ["resolve", "reject", "all", "allSettled", "race", "any"];
  eq("the Promise statics refuse a receiver that is not a constructor", names.map(function (n) { try { Promise[n].call({}, []); return "no"; } catch (e) { return e.name; } }), names.map(function () { return "TypeError"; }));
  throws("Promise.resolve on a primitive", function () { Promise.resolve.call(5, 1); }, TypeError);
  throws("Promise.reject on an arrow function", function () { Promise.reject.call(() => 1, 1); }, TypeError);
  throws("a constructor that never calls the executor", function () { Promise.resolve.call(function () {}, 1); }, TypeError);
  function C(ex) { var s = this; ex(function (v) { s.v = v; }, function (e) { s.e = e; }); }
  var p = Promise.resolve.call(C, 5), q = Promise.reject.call(C, 6);
  eq("Promise.resolve and reject construct the receiver", [p instanceof C, p.v, q instanceof C, q.e], [true, 5, true, 6]);
  throws("an executor called twice", function () { Promise.resolve.call(function (ex) { ex(function () {}, function () {}); ex(function () {}, function () {}); }, 1); }, TypeError);
  class MyP extends Promise { constructor(ex) { super(ex); this.mine = 1; } }
  var m = MyP.resolve(1), r = MyP.reject(1);
  r.catch(function () {});
  eq("a subclass is constructed by resolve, reject, then and all", [m instanceof MyP, m.mine, MyP.resolve(m) === m, Promise.resolve(m) === m, r.mine, m.then(function () {}).mine, MyP.all([1]).mine, new Promise(function () {}).then() instanceof MyP], [true, 1, true, false, 1, 1, 1, false]);
  class Q extends Promise { static get [Symbol.species]() { return Promise; } }
  eq("then follows Symbol.species", [Q.resolve(1).then() instanceof Q, Promise[Symbol.species] === Promise], [false, true]);
  throws("then with a species that is not a constructor", function () { var x = Promise.resolve(1); x.constructor = { [Symbol.species]: 5 }; x.then(); }, TypeError);
  asyncTest("a chain on a subclass settles in order", function () {
    var log = [];
    return MyP.resolve(3).then(function (v) { log.push("a" + v); return v + 1; }).then(function (v) { log.push("b" + v); throw new Error("x"); })
      .catch(function (e) { log.push("c" + e.message); return 9; }).finally(function () { log.push("f"); })
      .then(function (v) { log.push("d" + v); eq("order of the subclass chain", log, ["a3", "b4", "cx", "f", "d9"]); });
  });
  asyncTest("all on a subclass", function () { return MyP.all([1, MyP.resolve(2), Promise.resolve(3)]).then(function (v) { eq("values of all on a subclass", v, [1, 2, 3]); }); });
})();

// ---- deleting from a big object, and its keys afterwards ----
(function () {
  var o = { length: 0 }, i;
  for (i = 0; i < 20000; i++) Array.prototype.push.call(o, i);
  var sum = 0;
  while (o.length > 5) sum += Array.prototype.pop.call(o);
  eq("popping an array-like object", [sum, Object.keys(o)], [199989990, ["0", "1", "2", "3", "4", "length"]]);
  var d = {};
  for (i = 0; i < 3000; i++) d["k" + i] = i;
  for (i = 0; i < 3000; i += 2) delete d["k" + i];
  for (i = 0; i < 20; i++) d["n" + i] = -i;
  var keys = Object.keys(d), ok = keys.length === 1520 && keys[0] === "k1" && keys[1499] === "k2999" && keys[1500] === "n0";
  for (i = 1; i < 3000 && ok; i += 2) ok = d["k" + i] === i && !("k" + (i - 1) in d);
  check("deletes leave the other properties, in order", ok);
  for (i = 1; i < 3000; i += 2) delete d["k" + i];
  eq("after every delete", [Object.keys(d).length, d.n19, JSON.stringify(d).length], [20, -19, 180]);
  var q = {}, head = 0, tail = 0, total = 0;
  for (i = 0; i < 30000; i++) { q[tail++] = i; if (i % 3) { total += q[head]; delete q[head++]; } }
  eq("an object used as a queue", [total, Object.keys(q).length, Object.keys(q)[0]], [199990000, 10000, "20000"]);
  function P() {}
  P.prototype.a = 1;
  var inst = new P();
  function read(x) { return x.a; }
  read(inst); read(inst);
  delete P.prototype.a;
  eq("a delete on a prototype reaches the caches", read(inst), undefined);
})();

// ---- a function with very many variables ----
(function () {
  var n = 5000, src = "(function (";
  for (var i = 0; i < n; i++) src += (i ? "," : "") + "p" + i;
  src += ") { var ";
  for (i = 0; i < n; i++) src += (i ? "," : "") + "v" + i + " = p" + i + " + " + i;
  src += "; let t = 0; t += v0 + v" + (n - 1) + " + p" + (n >> 1) + "; return (function () { return t + v7 + p9; })(); })";
  var args = [];
  for (i = 0; i < n; i++) args.push(i);
  eq("thousands of parameters and locals", (0, eval)(src).apply(null, args), 0 + (2 * n - 2) + (n >> 1) + 14 + 9);
  throws("a duplicate among many declarations", function () { var s = "let a0"; for (var j = 1; j < 600; j++) s += ", a" + j; (0, eval)("(function () { " + s + "; let a300; })"); }, SyntaxError);
})();

// ---- bound functions bound again and again ----
(function () {
  var f = function () { return arguments.length; }, i;
  for (i = 0; i < 20000; i++) f = f.bind(null, i);
  eq("a long chain with arguments is one call", [f(1, 2), Reflect.apply(f, null, [1]), [1].map(f)[0]], [20002, 20001, 20003]);
  var g = function () { return this; };
  for (i = 0; i < 20000; i++) g = g.bind(i);
  function K() {}
  var kb = K;
  for (i = 0; i < 40000; i++) kb = kb.bind(null);
  eq("the innermost this wins, and instanceof and new follow the chain", [g(), new K() instanceof kb, new kb() instanceof K, ({}) instanceof kb], [0, true, true, false]);
  var deep = [];
  for (i = 0; i < 70; i++) deep = [deep, i];
  eq("join of arrays nested 70 deep", String(deep).length, 200);
  var loop = [1]; loop.push(loop, 2);
  eq("an array that holds itself", String(loop), "1,,2");
})();

// ---- the loose date parser reads what browsers read ----
(function () {
  var table = [
    ["2020-06-15T10:20:30.123Z", 1592216430123], ["2020-06-15", 1592179200000], ["2020-06-15T10:20", 1592216400000], ["+275760-09-13T00:00:00Z", 8640000000000000],
    ["2020-06-5", 1591315200000], ["-000000-01-01", 978307200000], ["2020-06-15 10:20:30 +0200", 1592209230000], ["2020-06-15Z", 1592179200000], ["10000-01-01", 253402300800000],
    ["Tue, 01 Dec 2026 10:00:00 GMT", 1796119200000], ["Tue Dec 01 2026 10:00:00 GMT+0100 (Central European Standard Time)", 1796115600000], ["December 1, 2026", 1796083200000],
    ["Dec 1, 2026 10:00 PM", 1796162400000], ["Dec 1, 2026 12:00 AM", 1796083200000], ["Dec 1, 2026 10:00:00.5", 1796119200500], ["Dec 1 2026 EST", 1796101200000], ["Dec 1 2026 PDT", 1796108400000],
    ["Dec 1 2026 10:00 GMT+02:30", 1796110200000], ["Dec 1 2026 10:00+0200", 1796112000000], ["Dec 1 2026 10:00 Z+1", 1796115600000], ["Jan 1", 978307200000], ["1 Jan 2000 10:20:30:40", 946722030040],
    ["1 Jan 2000 23:60", 946767600000], ["1-Jan-2000", 946684800000], ["12/25", 1009238400000], ["12/25/20", 1608854400000], ["12/25/99", 946080000000], ["12.25.2020", 1608854400000], ["2020/12/25 10:20", 1608891600000],
    ["0", 946684800000], ["1", 978307200000], ["12", 1007164800000], ["123", -58285699200000], ["2020 06 15", 1592179200000], ["1 2 3", 1041465600000], ["1.5", 978652800000], ["abc 2020", 1577836800000],
    ["2000-01-01 (x)", 946684800000], ["2000-01-01 10:20:30 PM", 946765230000], ["Jan 1 2000 GMT EST", 946702800000], ["50-01-01", -631152000000], ["2000//01", 946684800000],
    ["31 Dec 2000 23:59:59.9999999", 978307199999], ["2020-06-15 10:20:30.123 Z", 1592216430123], ["Feb 30 2000", 951868800000], ["Sept 9 2000", 968457600000], ["(comment) Jan 1 2000", 946684800000], ["6/15decZ\u2028 dec99", 1449360000000]
  ];
  var nan = ["", "x", "2020-06-15T10:20:30,5", "2020-06-15T10:20:30+24:00", "2020-06-15T25:00", "2020-06-15T24:00:01", "2020-13-01T00:00", "Dec 1, 2026 13:00 PM", "Dec 1 2026 CET", "Dec 1 2026 10:00 GMT+12345",
    "Jan 32 2000", "1 Jan 2000 24:01", "1 Jan 2000 10 20 30", "12/25/2020T10:20", "12/25/2020 10 PM", "Jan 1 2000 foo", "Jan 1 foo 2000", "Jan 1 2000 )", "Jan 1 2000 5 PM", "Jan 1 2000 +1", "Jan 1 2000 Zulu",
    "2000/01/01T00:00:00", "31 Dec 2000 23.59.59", "Dec 31st 2000", "the 31 of Dec 2000", "Dec 31 2000 Wed", " 2020-06-15T10:20:30.123Z", "2020-06-15T10:20:30.123Z ", "99999999999999999999-01-01"];
  var wrong = [];
  table.forEach(function (c) { var t = Date.parse(c[0]); if (t !== c[1]) wrong.push(c[0] + " gave " + t); });
  nan.forEach(function (s) { var t = Date.parse(s); if (t === t) wrong.push(s + " gave " + t); });
  eq("Date.parse on a table of forms", wrong, []);
  eq("the Date constructor reads text the same way", [new Date("Dec 25, 1995 13:30 GMT+2").toISOString(), new Date("12/25").getTime(), new Date("Jan 1 2000 foo").getTime()], ["1995-12-25T11:30:00.000Z", 1009238400000, NaN]);
})();

// ---- other things the third review turned up ----
(function () {
  eq("a character zero in a URI component", [encodeURIComponent("a\0b"), encodeURI("\0"), decodeURIComponent("a%00b").length], ["a%00b", "%00", 3]);
  // a property added to a prototype that only setPrototypeOf made one
  function F() {}
  var D = { x: "D" }, C = {};
  Object.setPrototypeOf(C, D);
  Object.setPrototypeOf(F.prototype, C);
  function get(o) { return o.x; }
  var o = new F(), r = [get(o), get(o), get(o)];
  C.x = "C";
  r.push(get(o));
  eq("a cached lookup sees a property added to a prototype in the middle", r, ["D", "D", "D", "C"]);
  var it = { [Symbol.iterator]() { var n = 0; return { next() { return { done: false, value: n++ }; }, return() { it.closed = true; return {}; } }; } };
  throws("an entry of Object.fromEntries that is not an object", function () { Object.fromEntries(it); }, TypeError);
  eq("and its iterator was closed", it.closed, true);
  // methods of object literals are sloppy code unless the code around them is strict; classes are strict
  var lit = { m() { return typeof this; }, w() { litUndeclared = 3; return litUndeclared; }, get g() { return typeof this; } };
  class K { m() { return typeof this; } n() { return (function () { return this; })(); } static s = function () { return this; }; }
  eq("object literal methods are sloppy, class code is strict", [lit.m.call(5), lit.w(), Object.getOwnPropertyDescriptor(lit, "g").get.call("x"), K.prototype.m.call(5), K.prototype.n(), K.s()], ["object", 3, "object", "number", undefined, undefined]);
  delete globalThis.litUndeclared;
  throws("a class name may not be a reserved word of strict code", function () { (0, eval)("class let {}"); }, SyntaxError);
  eq("names strict code may not declare", ["var let = 1", "function f(eval) {}", "let arguments", "var public", "function yield() {}", "class C { m(static) {} }"].map(function (src) { try { (0, eval)("'use strict'; " + src); return "ok"; } catch (e) { return e.name; } }), ["SyntaxError", "SyntaxError", "SyntaxError", "SyntaxError", "SyntaxError", "SyntaxError"]);
  eq("sloppy code may", (0, eval)("var let = 1, static = 2, public = 3; function g(eval, arguments) { return eval + arguments; } let + static + public + g(1, 2)"), 9);
  eq("a sloppy function after a class is still sloppy", (function () { class Z {} return (function () { return typeof this; }).call(1); })(), "object");
  // an exception that leaves the body of a for-of loop closes the iterator
  var flog = [];
  function fsrc(nextThrows, retThrows) {
    return { [Symbol.iterator]() { var n = 0; return { next() { if (nextThrows && n == 1) throw new Error("next"); return { done: n > 3, value: n++ }; }, return() { flog.push("closed"); if (retThrows) throw new Error("ret"); return {}; } }; } };
  }
  function fr(f) { try { f(); return "none"; } catch (e) { return e.message; } }
  flog.push(fr(function () { for (var x of fsrc()) throw new Error("body"); }));
  flog.push(fr(function () { for (var x of fsrc(false, true)) throw new Error("body2"); }));
  flog.push(fr(function () { for (var { p = (function () { throw new Error("bind"); })() } of fsrc()) ; }));
  flog.push(fr(function () { for (var x of fsrc(true)) ; }));
  flog.push(fr(function () { for (var x of fsrc()) { try { throw new Error("inner"); } catch (e) {} } }));
  flog.push(fr(function () { for (var x of fsrc()) { for (var y of fsrc()) throw new Error("nested"); } }));
  function* fg() { for (var x of fsrc()) yield x; }
  var fit = fg(); fit.next(); flog.push(JSON.stringify(fit.return(9)));
  function* fg2() { for (var x of fsrc(false, true)) yield x; }
  var fit2 = fg2(); fit2.next(); flog.push(fr(function () { fit2.return(9); }));
  flog.push(fr(function () { for (let x of fsrc()) { (function () { return x; }); throw new Error("let"); } }));
  eq("for-of closes its iterator on an exception", flog, ["closed", "body", "closed", "body2", "closed", "bind", "next", "none", "closed", "closed", "nested", "closed", "{\"value\":9,\"done\":true}", "closed", "ret", "closed", "let"]);
  var dlog = [];
  var dit = { [Symbol.iterator]() { return { next() { return { done: false, value: undefined }; }, return() { dlog.push("closed"); return {}; } }; } };
  try { var [db = (function () { throw 1; })()] = dit; } catch (e) { dlog.push("caught " + e); }
  try { var [dc, dd] = dit; dlog.push("ok2"); } catch (e) { dlog.push("caught2"); }
  try { [db = (function () { throw 3; })()] = dit; } catch (e) { dlog.push("caught3 " + e); }
  function df([dx = (function () { throw 4; })()]) {} try { df(dit); } catch (e) { dlog.push("caught4 " + e); }
  var nthrow = { [Symbol.iterator]() { return { next() { throw 5; }, return() { dlog.push("wrongly closed"); return {}; } }; } };
  try { var [dz] = nthrow; } catch (e) { dlog.push("caught5 " + e); }
  eq("array destructuring closes its iterator on an exception", dlog, ["closed", "caught 1", "closed", "ok2", "closed", "caught3 3", "closed", "caught4 4", "caught5 5"]);
})();

// ---- arrays with huge lengths and few elements: the methods skip the holes ----
(function () {
  var AP = Array.prototype;
  function huge() { var a = []; a[5] = "five"; a[4000000000] = "far"; a.length = 4294967295; return a; }
  var a = []; a.length = 4294967294; a.unshift(1);
  eq("unshift on a huge empty array", [a.length, a[0]], [4294967295, 1]);
  a = huge(); a.length = 4294967290; a.unshift(1, 2);
  eq("unshift moves the far element", [a.length, a[0], a[7], a[4000000002], Object.keys(a)], [4294967292, 1, "five", "far", ["0", "1", "7", "4000000002"]]);
  a = huge();
  eq("shift on a huge sparse array", [a.shift(), a.length, a[4], a[3999999999], Object.keys(a)], [undefined, 4294967294, "five", "far", ["4", "3999999999"]]);
  a = huge();
  eq("splice on a huge sparse array", [a.splice(1, 2, "q").length, a.length, Object.keys(a)], [2, 4294967294, ["1", "4", "3999999999"]]);
  a = huge();
  eq("searches on a huge sparse array", [a.indexOf("far"), a.indexOf("no"), a.lastIndexOf("five"), a.lastIndexOf("no"), a.includes("far"), a.includes("no", 6), a.includes(undefined)], [4000000000, -1, 5, -1, true, false, true]);
  var seen = [];
  a.forEach(function (v, i) { seen.push(i); });
  var m = a.map(function (v) { return v.length; });
  eq("callbacks see only the elements", [seen, m.length, Object.keys(m), a.filter(function () { return true; }), a.some(function (v) { return v == "z"; }), a.every(function (v) { return v; })], [[5, 4000000000], 4294967295, ["5", "4000000000"], ["five", "far"], false, true]);
  eq("reduce on a huge sparse array", [a.reduce(function (x, v) { return x + v; }), a.reduceRight(function (x, v) { return x + v; })], ["fivefar", "farfive"]);
  throws("reduce of nothing but holes", function () { var e = []; e.length = 4294967295; e.reduce(function (x, v) { return x + v; }); }, TypeError);
  a = huge(); a.sort();
  eq("sort gathers the elements at the front", [a.length, Object.keys(a), a[0]], [4294967295, ["0", "1"], "far"]);
  a = huge(); a.reverse();
  eq("reverse on a huge sparse array", [a.length, Object.keys(a)], [4294967295, ["294967294", "4294967289"]]);
  a = huge();
  var s = a.slice(3, 4100000000);
  eq("slice on a huge sparse array", [s.length, Object.keys(s)], [4099999997, ["2", "3999999997"]]);
  eq("join and flat on a huge sparse array", [a.join(""), a.flat()], ["fivefar", ["five", "far"]]);
  throws("join with a separator is too long", function () { huge().join(); }, RangeError);
  a = huge(); a.copyWithin(100, 0, 4294967000);
  eq("copyWithin on a huge sparse array", Object.keys(a), ["5", "105", "4000000100"]);
  var like = { length: 9007199254740991, 5: "a", 4294967296: "b", 9007199254740990: "c" };
  seen = [];
  AP.forEach.call(like, function (v, i) { seen.push(i); });
  eq("an array-like object with a huge length", [AP.indexOf.call(like, "b"), AP.indexOf.call(like, "c"), AP.lastIndexOf.call(like, "a"), AP.includes.call(like, "c"), seen], [4294967296, 9007199254740990, 5, true, [5, 4294967296, 9007199254740990]]);
  // an element that appears while the method runs is still found
  a = huge();
  Object.defineProperty(a, 800, { get() { a[150000] = "late"; return "g"; }, configurable: true, enumerable: true });
  seen = [];
  a.forEach(function (v, i) { seen.push(i); if (i == 150000) a[3000000000] = "later"; });
  eq("elements added during the walk are visited", [seen, a.indexOf("later")], [[5, 800, 150000, 3000000000, 4000000000], 3000000000]);
  AP[500] = "P";
  a = huge();
  var viaProto = [a.indexOf("P"), a.includes("P"), a.join("").length, a.reduce(function (x, v) { return x + v; })];
  a.shift();
  var afterShift = Object.keys(a);
  delete AP[500];
  eq("an element of the prototype counts", [viaProto, afterShift], [[500, true, 8, "fivePfar"], ["4", "499", "3999999999"]]);
  var many = [];
  for (var i = 0; i < 3000; i++) many[i * 1000000] = i;
  var cnt = 0;
  many.forEach(function () { cnt++; });
  eq("thousands of far elements", [many.indexOf(2999), many.lastIndexOf(0), cnt, many.length], [2999000000, 0, 3000, 2999000001]);
  many.shift();
  eq("shift moves every far element down", [many[999999], many[2998999999], Object.keys(many).length], [1, 2999, 2999]);
})();

// ---- an index property on a prototype (last: from here on arrays take the careful path) ----
(function () {
  var before = [];
  before[3] = "set early";
  // the log is not an array: an array would run the setter it is logging (Node too)
  var hits = Object.create(null); hits.length = 0;
  Object.defineProperty(Array.prototype, 1, { set(v) { hits[hits.length++] = ["set", v]; }, get() { return "proto"; }, configurable: true });
  var a = [0, , 2];
  a[1] = "x";
  eq("a hole over a setter on the prototype calls the setter", [Array.from(hits), a[1], 1 in a, Object.keys(a)], [[["set", "x"]], "proto", true, ["0", "2"]]);
  var b = [0];
  b.push("y");
  b[1] = "z";
  eq("push past the end over a setter calls it too", [hits.length, b.length, Object.keys(b)], [3, 2, ["0"]]);
  var lit = [5, 6, 7], spread = [...lit], mapped = lit.map(function (v) { return v * 2; }), sliced = lit.slice(0), cat = lit.concat([8]), from = Array.from(lit), split = "a,b,c".split(",");
  eq("literals and the results of built-ins define their elements", [lit, spread, mapped, sliced, cat, from, split, hits.length], [[5, 6, 7], [5, 6, 7], [10, 12, 14], [5, 6, 7], [5, 6, 7, 8], [5, 6, 7], ["a", "b", "c"], 3]);
  before[1] = "w";
  eq("an array made before the prototype changed", [hits.length, before[1]], [4, "proto"]);
  var c = [9, 9, 9];
  c[1] = 1; c.length = 0; c.push(1); c.push(2);
  eq("an own element is still written directly", [c.length, 1 in c, hits.length], [2, true, 5]);
  delete Array.prototype[1];
  Object.defineProperty(Object.prototype, 2, { value: "ro", writable: false, configurable: true });
  var d = [1, 2];
  d[2] = 3;
  var pushErr2;
  try { d.push(4); } catch (e) { pushErr2 = e.name; }
  var strictErr;
  try { (function () { "use strict"; [1, 2][2] = 3; })(); } catch (e) { strictErr = e.name; }
  delete Object.prototype[2];
  eq("a read-only index on Object.prototype refuses the element", [d.length, d[2], pushErr2, strictErr], [2, undefined, "TypeError", "TypeError"]);
  var e = [1, 2];
  e[2] = 3; e[5] = 6; e.push(7); e.unshift(0); e.splice(1, 1); e.reverse(); e.sort(); e.fill(1, 0, 2);
  eq("arrays work as before once the properties are gone", [e, e.length], [[1, 1, 3, 6, 7, null, null], 7]);
  var args = (function () { return arguments; })(1, 2, 3);
  delete args[1]; args[1] = "back"; args[7] = "far";
  eq("arguments objects too", [args[1], args[7], args.length], ["back", "far", 3]);
})();
