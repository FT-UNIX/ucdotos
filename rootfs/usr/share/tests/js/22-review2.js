// SPDX-License-Identifier: GPL-2.0-or-later
// Regressions from the second review of the engine: values a built-in holds
// only in C while a getter, a conversion or a callback runs script code, and
// a few limits and errors.

// One big string passes the collector's threshold, so the next call or loop
// edge collects. Anything the engine forgot to keep alive is gone after it.
function collect() { var s = "x".repeat(4600000); var t = 0; for (var i = 0; i < 3; i++) t += s.length; return t; }
// Fill the freed blocks again, so that a stale pointer reads something else.
function churn() { var g = []; for (var i = 0; i < 3000; i++) g.push({ a: i, b: "y" + i, c: [i] }); return g.length; }
function fresh(tag) { return { tag: tag, pad: [tag, tag + 1] }; }
// A constructor whose "prototype" is read through a getter that collects.
// A bound function has no prototype of its own, so the lookup reaches
// Function.prototype; the getter is removed again after the call.
function with_proto_getter(proto, fn) {
  Object.defineProperty(Function.prototype, "prototype", { configurable: true, get() { collect(); churn(); return proto; } });
  try { return fn(function () {}.bind(null)); } finally { delete Function.prototype.prototype; }
}

// ---- reduce and reduceRight: the accumulator while the next element is read ----
(function () {
  var o = { length: 3, 0: 1 };
  Object.defineProperty(o, 1, { get() { collect(); churn(); return 2; } });
  Object.defineProperty(o, 2, { get() { collect(); churn(); return 3; } });
  var r = Array.prototype.reduce.call(o, function (acc, v) { return { sum: (acc.sum || acc) + v, pad: fresh(v) }; });
  eq("reduce keeps the accumulator across a getter", [r.sum, r.pad.tag], [6, 3]);
  var p = { length: 2 };
  Object.defineProperty(p, 0, { get() { return fresh(40); } });
  Object.defineProperty(p, 1, { get() { collect(); churn(); return 2; } });
  eq("reduce keeps a first element that came from a getter", Array.prototype.reduce.call(p, function (acc, v) { return acc.tag + acc.pad[1] + v; }), 83);
  var q = { length: 3, 2: 1 };
  Object.defineProperty(q, 1, { get() { collect(); churn(); return 2; } });
  Object.defineProperty(q, 0, { get() { collect(); churn(); return 3; } });
  var s = Array.prototype.reduceRight.call(q, function (acc, v) { return { sum: (acc.sum || acc) + v, pad: fresh(v) }; });
  eq("reduceRight keeps the accumulator across a getter", [s.sum, s.pad.tag], [6, 3]);
  eq("reduce with an initial value", [1, 2, 3].reduce(function (a, v) { return a + v; }, 10), 16);
  throws("reduce of nothing still throws", function () { [].reduce(function (a) { return a; }); }, TypeError);
})();

// ---- constructors called with a new.target whose prototype is a getter ----
(function () {
  // constructs C with a new.target whose prototype getter collects; gives the object and whether it got that prototype
  function hostile(C, args) {
    var proto = Object.create(C.prototype);
    var o = with_proto_getter(proto, function (nt) { return Reflect.construct(C, args(), nt); });
    churn();
    return [o, Object.getPrototypeOf(o) === proto];
  }
  var r = hostile(RegExp, function () { return ["a+" + churn()]; });
  eq("RegExp survives the prototype getter", [String(r[0]), r[1], r[0].test("xaa3000")], ["/a+3000/", true, true]);
  var s = hostile(String, function () { return [{ toString() { var t = ""; for (var i = 0; i < 50; i++) t += "abcdefgh" + i; return t; } }]; });
  eq("String survives the prototype getter", [s[0].length, s[0].slice(0, 10), s[1]], [490, "abcdefgh0a", true]);
  var e = hostile(Error, function () { return ["m" + churn()]; }), d = hostile(Date, function () { return [5]; });
  var m = hostile(Map, function () { return [[[1, fresh(2)]]]; }), st = hostile(Set, function () { return [[1, fresh(3)]]; });
  var a = hostile(Array, function () { return [fresh(4), 2]; }), n = hostile(Number, function () { return [{ valueOf() { return 6; } }]; });
  var b = hostile(Boolean, function () { return [1]; }), o = hostile(Object, function () { return []; });
  var p = hostile(Promise, function () { return [function (res) { res(fresh(8)); }]; });
  eq("other built-ins survive the prototype getter", [e[0].message, d[0].getTime(), m[0].get(1).tag, st[0].has(1), a[0][0].tag, a[0].length, n[0].valueOf(), b[0].valueOf()],
     ["m3000", 5, 2, true, 4, 2, 6, true]);
  eq("and they get the prototype it returned", [e[1], d[1], m[1], st[1], a[1], n[1], b[1], o[1], p[1]], Array(9).fill(true));
  asyncTest("a promise made that way resolves", function () { return p[0].then(function (v) { eq("its value", v.tag, 8); }); });
  Object.defineProperty(Function.prototype, "prototype", { configurable: true, get() { throw new RangeError("no prototype"); } });
  var threw = [];
  [RegExp, String, Number, Array, Map, Error, Date, Promise].forEach(function (C) {
    try { Reflect.construct(C, [function () {}], function () {}.bind(null)); threw.push("none"); } catch (e) { threw.push(e.message); }
  });
  delete Function.prototype.prototype;
  eq("a throwing prototype getter reaches the caller", threw.join(), Array(8).fill("no prototype").join());
  eq("nothing is left pending after it", (function () { try { return 1; } finally { } })(), 1);
})();

// ---- new.target is read before a conversion runs other calls ----
(function () {
  var s = new String({ toString() { [].push(1); new Map(); return "plain"; } });
  eq("new String with a busy toString makes an object", [typeof s, s.length, s + "!"], ["object", 5, "plain!"]);
  var n = new Number({ valueOf() { [].push(1); new Map(); return 5; } });
  eq("new Number with a busy valueOf makes an object", [typeof n, n + 1], ["object", 6]);
  function Foo() {}
  eq("String without new still gives a string", typeof String({ toString() { new Foo(); return "plain"; } }), "string");
  eq("Number without new still gives a number", typeof Number({ valueOf() { new Foo(); new Set(); return 3; } }), "number");
})();

// ---- matchAll with a pattern that is not a RegExp ----
(function () {
  var it = "abcb".matchAll({ toString() { collect(); churn(); return "b"; } });
  var all = [...it];
  eq("matchAll keeps its flags across the conversion", [all.length, all[0].index, all[1].index], [2, 1, 3]);
  eq("match with a converted pattern", "abcb".match({ toString() { collect(); churn(); return "c"; } }).index, 2);
  eq("search with a converted pattern", "abcb".search({ toString() { collect(); churn(); return "c"; } }), 2);
  var re = new RegExp({ toString() { collect(); churn(); return "b+"; } }, { toString() { collect(); churn(); return "g"; } });
  eq("RegExp with converted pattern and flags", [re.source, re.flags, "abbb".replace(re, "-")], ["b+", "g", "a-"]);
})();

// ---- Promise.resolve on another constructor ----
// (the third review: the constructor is called with new, as the standard says)
(function () {
  function C(ex) { collect(); churn(); var self = this; ex(function (v) { collect(); self.v = v; }, function (e) { self.e = e; }); self.pad = fresh(7); }
  var p = Promise.resolve.call(C, 5);
  churn();
  eq("Promise.resolve keeps the new object across a constructor that collects", [p instanceof C, p.v, p.pad.tag], [true, 5, 7]);
  throws("an object that is not a constructor is refused", function () { Promise.resolve.call({ get prototype() { collect(); return { tag: 1 }; } }, 5); }, TypeError);
  throws("a throwing constructor reaches the caller", function () { Promise.resolve.call(function () { throw new RangeError("x"); }, 1); }, RangeError);
})();

// ---- regular expressions that would be huge ----
throws("a nested count that passes 32 bits is refused", function () { new RegExp("(?:(?:a{100000}){0,21475})"); }, SyntaxError);
throws("a nested count that is plainly too big is refused", function () { new RegExp("(?:a{100000}){3}"); }, SyntaxError);
throws("alternatives are bounded together", function () { new RegExp([1, 2, 3].map(function () { return "a{100000}".repeat(9); }).join("|")); }, SyntaxError);
eq("a large count that fits still works", new RegExp("^a{100000}$").test("a".repeat(100000)), true);
eq("a small alternation still works", /^(?:a{3}|b{2,4}|c)$/.test("bbb"), true);

// ---- an index past the end of a String object ----
(function () {
  var s = new String("ab");
  s[5] = 1;
  eq("index past the length of a String object", [s[5], s.length, Object.keys(s)], [1, 2, ["0", "1", "5"]]);
  var t = Object.assign(new String("ab"), { 7: 1, x: 2 });
  eq("Object.assign onto a String object", [t[7], t.x, t.length], [1, 2, 2]);
  throws("push onto a string cannot change its length", function () { Array.prototype.push.call("hi", 1); }, TypeError);
  throws("an index inside a String object stays read-only", function () { "use strict"; new String("ab")[1] = "x"; }, TypeError);
  var u = "ab"; u[5] = 1;
  eq("a primitive string ignores the write", [u[5], u.length], [undefined, 2]);
  var a = arguments; a[9] = 3;
  eq("arguments still take a far index", a[9], 3);
  var arr = [1]; arr[5000] = 2;
  eq("arrays still take a far index", [arr.length, arr[5000]], [5001, 2]);
})();

// ---- private names that no class declares ----
throws("reading an undeclared private name", function () { eval("class A { #x; m() { return this.#y; } }"); }, SyntaxError);
throws("writing an undeclared private name", function () { eval("class A { #x; m() { this.#y = 1; } }"); }, SyntaxError);
throws("calling an undeclared private name", function () { eval("class A { m() { return this.#y(); } }"); }, SyntaxError);
throws("an undeclared private name in a nested function", function () { eval("class A { #x; m() { return () => function () { return this.#y; }; } }"); }, SyntaxError);
throws("a private name outside any class", function () { eval("var o = {}; o.#z;"); }, SyntaxError);
throws("an undeclared private name with in", function () { eval("class A { static t(o) { return #q in o; } }"); }, SyntaxError);
eq("declared private names still compile", (function () {
  class B { m() { return this.#late + this.#f() + B.#s; } #late = 4; #f() { return 2; } static #s = 1; set(v) { this.#late = v; return this; } }
  class Outer { #o = 5; make() { return class Inner { #i = 6; sum(x) { return x.#o + this.#i; } }; } }
  var I = new Outer().make();
  return [new B().m(), new B().set(10).m(), new I().sum(new Outer())];
})(), [7, 13, 11]);

// ---- array methods on array-likes whose accessors run script code ----
(function () {
  function like(n, onset) {
    var len = n, o = {};
    Object.defineProperty(o, "length", { get() { return len; }, set(v) { len = v; onset(); } });
    return o;
  }
  var gone = function () { collect(); churn(); };
  var o = like(2, gone);
  Object.defineProperty(o, 1, { configurable: true, get() { return fresh(21); } });
  var r = Array.prototype.pop.call(o);
  churn();
  eq("pop keeps its result across a length setter", [r.tag, r.pad[1], o.length], [21, 22, 1]);
  o = like(2, gone);
  var first;
  Object.defineProperty(o, 0, { configurable: true, get() { return first === undefined ? fresh(31) : first; }, set(v) { first = v; } });
  o[1] = 5;
  r = Array.prototype.shift.call(o);
  churn();
  eq("shift keeps its result across a length setter", [r.tag, r.pad[1], o.length, o[0]], [31, 32, 1, 5]);
  o = like(3, gone);
  o[0] = 1; o[2] = 3;
  var mid;
  Object.defineProperty(o, 1, { configurable: true, get() { return mid === undefined ? fresh(41) : mid; }, set(v) { mid = v; } });
  r = Array.prototype.splice.call(o, 1, 1);
  churn();
  eq("splice keeps the removed elements across a length setter", [r.length, r[0].tag, r[0].pad[1], o.length, o[1]], [1, 41, 42, 2, 3]);
  o = { length: 2 };
  var got = [];
  Object.defineProperty(o, 0, { get() { return fresh(51); }, set(v) { collect(); churn(); got[0] = v; } });
  Object.defineProperty(o, 1, { get() { collect(); churn(); return fresh(61); }, set(v) { collect(); churn(); got[1] = v; } });
  Array.prototype.reverse.call(o);
  churn();
  eq("reverse keeps both values across getters and setters", [got[0].tag, got[0].pad[1], got[1].tag, got[1].pad[1]], [61, 62, 51, 52]);
  var h = { length: 6, 0: "a", 1: "b", 4: "e" };
  Array.prototype.copyWithin.call(h, 2, 0, 3);
  eq("copyWithin on an array-like with holes", [h[2], h[3], 4 in h, h[0]], ["a", "b", false, "a"]);
  eq("empty arrays", [[].unshift(), [].splice(0).length, [].splice(0, 0).length, [].reverse().length, [].shift(), [].pop()], [0, 0, 0, 0, undefined, undefined]);
})();

// ---- conversions of two operands, and keys ----
(function () {
  var a = { toString() { return "a" + churn(); } }, b = { toString() { collect(); churn(); return "b"; } };
  eq("less-than keeps the first converted operand", [a < b, b > a, a >= b, b <= a], [true, true, false, false]);
  eq("plus keeps the first converted operand", a + b, "a3000b");
  var d = Object.getOwnPropertyDescriptor("abc", { toString() { collect(); churn(); return "1"; } });
  eq("getOwnPropertyDescriptor keeps the wrapper across the key conversion", [d.value, d.writable, d.enumerable], ["b", false, true]);
  d = Object.getOwnPropertyDescriptor(12, { toString() { collect(); churn(); return "x"; } });
  eq("getOwnPropertyDescriptor of a number", d, undefined);
})();

// ---- yield* hands the sent value to a method found through a getter ----
(function () {
  function delegate() {
    return { [Symbol.iterator]() { return this; }, next() { return { value: 1, done: false }; },
             get return() { collect(); churn(); return function (v) { return { value: v, done: true }; }; },
             get throw() { collect(); churn(); return function (e) { return { value: e, done: true }; }; } };
  }
  function* outer(d) { var r = yield* d; return r; }
  var it = outer(delegate());
  it.next();
  var r = it.return(fresh(71));
  churn();
  eq("return through yield* keeps the value", [r.value.tag, r.value.pad[1], r.done], [71, 72, true]);
  it = outer(delegate());
  it.next();
  r = it.throw(fresh(81));
  churn();
  eq("throw through yield* keeps the value", [r.value.tag, r.value.pad[1], r.done], [81, 82, true]);
})();

// ---- super[key]: the prototype read before the key is converted stays alive ----
(function () {
  var A = { x: fresh(1) };
  var B = { m() { return super[{ toString() { Object.setPrototypeOf(B, { x: fresh(2) }); A = null; collect(); churn(); return "x"; } }]; },
            w(v) { super[{ toString() { Object.setPrototypeOf(B, {}); collect(); churn(); return "y"; } }] = v; return this.y; } };
  Object.setPrototypeOf(B, A);
  var r = B.m();
  churn();
  eq("super[key] when the key conversion drops the prototype", [r.tag, r.pad[1]], [1, 2]);
  var C = { set y(q) { this.seen = fresh(q); } };
  Object.setPrototypeOf(B, C);
  C = null;
  B.w(9);
  churn();
  eq("super[key] = v when the key conversion drops the prototype", [B.seen.tag, B.seen.pad[1]], [9, 10]);
})();
