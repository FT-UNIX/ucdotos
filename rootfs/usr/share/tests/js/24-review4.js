// SPDX-License-Identifier: GPL-2.0-or-later
// Regressions from the fourth review of the engine. The expected values were
// checked against Node.

// ---- bound functions: bind flattens the chain, nothing visible changes ----
(function () {
  var f = function foo(a, b, c) { return [this === undefined ? "u" : String(this)].concat([].slice.call(arguments)); };
  var g = f.bind("t1", 1).bind("t2", 2);
  eq("name and length of a bound bound function", [g.name, g.length], ["bound bound foo", 1]);
  eq("the arguments of every level, innermost first, and the first this", g(3, 4), ["t1", 1, 2, 3, 4]);
  eq("bound with no arguments in between", f.bind("t", 1).bind(null).bind(null, 2).bind(null)(3), ["t", 1, 2, 3]);
  eq("the length never goes below 0", function (a) {}.bind(null, 1, 2, 3).bind(null, 4).length, 0);
  var h = function () {};
  Object.defineProperty(h, "name", { value: 5 });
  eq("a name that is not a string", h.bind(null).name, "bound ");
  function F(a, b) { this.a = a; this.b = b; }
  var B = F.bind(null, 1).bind(null, 2), o = new B();
  eq("new on a bound bound function", [o.a, o.b, o instanceof F, o instanceof B], [1, 2, true, true]);
  var nt;
  function N() { nt = new.target; }
  var B1 = N.bind(null), B2 = B1.bind(null), B3 = B2.bind(null);
  class X {}
  var seen = [];
  new B2(); seen.push(nt === N);
  Reflect.construct(B2, [], B1); seen.push(nt === N);
  Reflect.construct(B2, [], B2); seen.push(nt === N);
  Reflect.construct(B2, [], X); seen.push(nt === X);
  Reflect.construct(B2, [], B3); seen.push(nt === B3);
  eq("new.target: a bound function up the chain becomes the target, others stay", seen, [true, true, true, true, true]);
  var calls = 0;
  Object.defineProperty(B1, Symbol.hasInstance, { value: function () { calls++; return true; } });
  eq("instanceof still asks each level for Symbol.hasInstance", [({}) instanceof B2, calls], [true, 1]);
  var arrow = function () { return 1; }.bind(null);
  var a2 = (() => 1).bind(null).bind(null);
  throws("an arrow bound twice is still not a constructor", function () { new a2(); }, TypeError);
  class K {}
  var k2 = K.bind(null).bind(null);
  throws("a class bound twice still needs new", function () { k2(); }, TypeError);
  eq("a class bound twice with new", new k2() instanceof K, true);
  var deep = function (x, y) { return x + y; };
  for (var i = 0; i < 50000; i++) deep = deep.bind(null);
  var sum = 0;
  for (var i = 0; i < 2000; i++) sum += deep(i, 1);
  eq("a chain of 50,000 binds is called in one step", sum, 2001000);
  var withArgs = function () { return arguments.length; };
  for (var i = 0; i < 1000; i++) withArgs = withArgs.bind(null, i);
  eq("a thousand levels with an argument each", [withArgs(), withArgs(1, 2), arrow()], [1000, 1002, 1]);
  var tooMany = function () {};
  for (var i = 0; i < 20; i++) tooMany = tooMany.bind.apply(tooMany, [null].concat(new Array(60000)));
  throws("more bound arguments than a call can take is a RangeError when called", function () { tooMany(); }, RangeError);
})();

// ---- searching for a long pattern ----
(function () {
  function naive(s, p, from) {
    for (var i = from; i + p.length <= s.length; i++) if (s.substr(i, p.length) === p) return i;
    return -1;
  }
  function naiveLast(s, p, from) {
    for (var i = Math.min(from, s.length - p.length); i >= 0; i--) if (s.substr(i, p.length) === p) return i;
    return -1;
  }
  var seed = 7, bad = [];
  function rnd(n) { seed = (seed * 1103515245 + 12345) % 2147483648; return seed % n; }
  for (var round = 0; round < 60; round++) {
    var alpha = round % 3 === 0 ? "ab" : "abc", s = "", p = "";
    var sl = 100 + rnd(400), pl = 65 + rnd(60);
    for (var i = 0; i < sl; i++) s += alpha[rnd(alpha.length)];
    for (var i = 0; i < pl; i++) p += alpha[rnd(alpha.length)];
    if (round % 2) { var at = rnd(sl - 10); s = s.slice(0, at) + p + s.slice(at); }
    var from = rnd(20), back = s.length - rnd(50);
    if (s.indexOf(p, from) !== naive(s, p, from)) bad.push("indexOf " + round);
    if (s.lastIndexOf(p, back) !== naiveLast(s, p, back)) bad.push("lastIndexOf " + round);
  }
  eq("indexOf and lastIndexOf with patterns over 64 characters agree with a plain search", bad, []);
  var s = "ab".repeat(100) + "c" + "ab".repeat(100), p = "ab".repeat(50) + "c";
  eq("a long pattern found, from both ends, and split on it", [s.indexOf(p), s.lastIndexOf(p), s.includes(p + "x"), s.split(p).length, s.replaceAll(p, "-").length], [100, 100, false, 2, 301]);
  var big = "a".repeat(200000), pat = "a".repeat(5000) + "b";
  eq("the worst case for a plain search ends quickly", [big.indexOf(pat), big.lastIndexOf(pat), big.split(pat).length], [-1, -1, 1]);
  eq("a long pattern at the very end", ("x".repeat(1000) + "y".repeat(100)).indexOf("x" + "y".repeat(100)), 999);
})();

// ---- concat and the 32-bit array length ----
(function () {
  var s = [];
  s.length = 4294967294;
  throws("concat past 2^32 - 1 elements is a RangeError (dense part after a long length)", function () { s.concat([1, 2, 3]); }, RangeError);
  throws("concat past 2^32 - 1 elements is a RangeError (a value that is not spread)", function () { var t = []; t.length = 4294967295; [].concat(t, 7); }, RangeError);
  throws("concat of a length of 2^32 - 1 and one more", function () { [].concat(Object.assign([], { length: 4294967295 }), ["z"]); }, RangeError);
  var r = s.concat(["a"]);
  eq("concat up to exactly 2^32 - 1", [r.length, r[4294967294], Object.keys(r)], [4294967295, "a", ["4294967294"]]);
  var t = [];
  t.length = 10;
  var u = t.concat([1, , 3]);
  eq("a hole after a sparse length stays a hole", [u.length, Object.keys(u)], [13, ["10", "12"]]);
  var big = [];
  big.length = 3e9;
  var v = big.concat([1, , 3]);
  eq("the same after a very long length", [v.length, Object.keys(v)], [3e9 + 3, ["3000000000", "3000000002"]]);
  var w = [];
  w.length = 4294967295;
  throws("push at the largest length", function () { w.push(1); }, RangeError);
  eq("the element is set before the length is refused", [w.length, Object.keys(w)], [4294967295, ["4294967295"]]);
})();

// ---- sloppy direct eval: var and function declarations ----
(function () {
  function f() { eval("var q1 = 1"); return typeof q1; }
  eq("a var of eval is a variable of the calling function", [f(), typeof q1], ["number", "undefined"]);
  function g() { eval("function zz1() { return 5; }"); return [zz1(), typeof zz1]; }
  eq("a function of eval too", [g(), typeof zz1], [[5, "function"], "undefined"]);
  function h() { var k = 3; eval("var k"); return k; }
  eq("a var of eval that the function has is the same variable", h(), 3);
  function p(a) { eval("var a = 9"); return a; }
  eq("a parameter too", p(1), 9);
  var x = 1;
  function sh() { eval("var x = 2"); return x; }
  eq("it hides a variable of an outer function", [sh(), x], [2, 1]);
  function gm() { eval("var Math = 2"); return Math; }
  eq("it hides a global", [gm(), typeof Math], [2, "object"]);
  function early() { function inner() { return typeof q9; } var a = inner(); eval("var q9 = 1"); return [a, inner()]; }
  eq("a closure made before the eval sees the new variable", early(), ["undefined", "number"]);
  function del() { eval("var dv = 1"); var r = delete dv; return [r, typeof dv]; }
  eq("a var of eval can be deleted", del(), [true, "undefined"]);
  function nodel() { var dv = 1; eval(""); return [delete dv, typeof dv]; }
  eq("a declared var cannot", nodel(), [false, "number"]);
  function two() { eval("var a1 = 1"); eval("var a1; a1++"); return a1; }
  eq("two evals share the variable", two(), 2);
  function nested() { eval("var b = 2; eval('var c = b + 1')"); return [b, c]; }
  eq("an eval inside eval code declares in the same function", nested(), [2, 3]);
  function arrow() { var r = (() => { eval("var ar = 1"); return typeof ar; })(); return [r, typeof ar]; }
  eq("in an arrow function the variable is the arrow's", arrow(), ["number", "undefined"]);
  function strict() { eval("'use strict'; var sv = 1"); return typeof sv; }
  eq("strict eval code keeps its vars", strict(), "undefined");
  function* gen() { eval("var gv = 1"); yield gv; gv++; yield gv; }
  eq("in a generator", Array.from(gen()), [1, 2]);
  function upd() { eval("var u = 1"); u++; u += 2; var o = {}; [o.z, u] = [0, u * 2]; return u; }
  eq("updates and destructuring", upd(), 8);
  function fv() { eval("for (var fi = 0; fi < 3; fi++);"); return fi; }
  eq("a for loop var", fv(), 3);
  function lat() { eval("var cv = 4"); return function () { return cv; }; }
  eq("a closure made after the eval", lat()(), 4);
  function ty() { eval("var tq = 's'"); return eval("typeof tq"); }
  eq("typeof in a later eval", ty(), "string");
  function nm() { var f2 = function self() { var r = typeof self; eval("var self = 5"); return [r, typeof self]; }; return f2(); }
  eq("a var of eval hides a function expression's own name", nm(), ["function", "number"]);
  function pd(a, b = eval("var pv = 3; a")) { return [b, typeof pv]; }
  eq("eval in a parameter default", pd(1), [1, "number"]);
  function ab() { { eval("var abv = 2"); } return abv; }
  eq("eval in a block, the var used after it", ab(), 2);
  function cp() { var r; try { throw 1; } catch (e) { eval("var e = 2"); r = [e, typeof e]; } return [r, typeof e]; }
  eq("var e inside catch (e): the parameter gets the value, the function gets the var", cp(), [[2, "number"], "undefined"]);
  function cf() { try { throw 1; } catch (e) { eval("function e() { return 7; }"); return [typeof e]; } }
  eq("a function e inside catch (e) goes to the function", cf(), ["number"]);
  (0, eval)("var gq1 = 1");
  eq("a var of global eval code can be deleted", [delete globalThis.gq1, typeof gq1], [true, "undefined"]);
  globalThis.zzd = 1;
  eq("delete of a global made by assignment deletes it", [(0, eval)("delete zzd"), typeof zzd], [true, "undefined"]);
})();

// ---- sloppy direct eval: a var over a let, const or class is a SyntaxError ----
(function () {
  function t(code, wrap) {
    try { wrap(code); } catch (e) { return e.name; }
    return "no error";
  }
  eq("over a const of the caller", (function () { const cc = 1; try { eval("var cc = 2"); } catch (e) { return [e.name, cc]; } })(), ["SyntaxError", 1]);
  eq("over a let in a block", (function () { { let bl = 1; try { eval("var bl = 2"); } catch (e) { return [e.name, bl]; } } })(), ["SyntaxError", 1]);
  eq("over a let of the function", (function () { let x = 1; try { eval("var x = 2"); } catch (e) { return [e.name, x]; } })(), ["SyntaxError", 1]);
  eq("over a class", (function () { class K {} try { eval("var K = 2"); } catch (e) { return [e.name, typeof K]; } })(), ["SyntaxError", "function"]);
  eq("a function over a let", (function () { let h = 1; try { eval("function h() {}"); } catch (e) { return [e.name, h]; } })(), ["SyntaxError", 1]);
  eq("over a function declared in a block", (function () { { function bg() {} try { eval("var bg = 1"); } catch (e) { return [e.name, typeof bg]; } } })(), ["SyntaxError", "function"]);
  eq("over a let in a switch", (function (x) { switch (x) { case 1: let sl = 1; try { eval("var sl"); } catch (e) { return e.name; } } })(1), "SyntaxError");
  eq("over a destructured catch parameter", (function () { try { throw [1]; } catch ([e]) { try { eval("var e = 2"); } catch (x) { return [x.name, e]; } } })(), ["SyntaxError", 1]);
  eq("nothing is declared when one name fails", (function () { let late = 1; try { eval("var early1 = 1, late = 2"); } catch (e) {} return typeof early1; })(), "undefined");
  eq("over a let in a block at the top level", (0, eval)("{ let tl = 1; try { eval('var tl = 2'); 'no error'; } catch (e) { e.name; } }"), "SyntaxError");
  eq("a let of eval code itself is fine", (function () { var r = eval("let own = 1; var other = own + 1; other"); return [r, typeof own, typeof other]; })(), [2, "undefined", "number"]);
})();

// ---- for await over a sync iterable: return() and throw() ----
(function () {
  function mk(log) {
    var i = 0;
    return { [Symbol.iterator]() { return this; }, next() { return { value: i++, done: i > 5 }; }, return() { log.push("ret:" + arguments.length); return {}; } };
  }
  asyncTest("for await over a sync iterable closes it when the body throws", async function () {
    var l = [];
    try { for await (var x of mk(l)) throw new Error("AW"); } catch (e) { l.unshift(e.message); }
    eq("for await over a sync iterable closes it when the body throws (log)", l, ["AW", "ret:0"]);
  });
  asyncTest("and on break", async function () {
    var l = [];
    for await (var x of mk(l)) { if (x == 2) break; l.push(x); }
    eq("and on break (log)", l, [0, 1, "ret:0"]);
  });
  var sl = [];
  try { for (var y of { [Symbol.iterator]() { return { next() { return { value: 1, done: false }; }, return() { sl.push("r"); return 5; } }; } }) break; } catch (e) { sl.push(e.name); }
  eq("for of: a return() that gives no object is a TypeError", sl, ["r", "TypeError"]);
  asyncTest("an async iterator's return() is awaited on break", async function () {
    var l = [];
    var it = { [Symbol.asyncIterator]() { return { next() { return Promise.resolve({ value: 1, done: false }); }, return() { l.push("r"); return Promise.reject(new Error("RJ")); } }; } };
    try { for await (var x of it) break; } catch (e) { l.push(e.message); }
    eq("an async iterator's return() is awaited on break (log)", l, ["r", "RJ"]);
  });
  asyncTest("a return() that gives no object is a TypeError", async function () {
    var l = [];
    var it = { [Symbol.iterator]() { return { next() { return { value: 1, done: false }; }, return() { l.push("r"); return 5; } }; } };
    try { for await (var x of it) break; } catch (e) { l.push(e.name); }
    eq("a return() that gives no object is a TypeError (log)", l, ["r", "TypeError"]);
  });
})();

// ---- apply and Reflect.apply read holes through the prototype ----
(function () {
  Array.prototype[1] = "P";
  try {
    eq("apply", (function () { return arguments[1]; }).apply(null, [0, , 2]), "P");
    eq("Reflect.apply", Reflect.apply(function () { return arguments[1]; }, null, [0, , 2]), "P");
    eq("without holes nothing changes", (function () { return [].slice.call(arguments); }).apply(null, [0, 1, 2]), [0, 1, 2]);
  } finally { delete Array.prototype[1]; }
  eq("after the property is gone a hole is undefined", (function () { return arguments[1]; }).apply(null, [0, , 2]), undefined);
})();

// ---- a class is strict code, also its heritage and computed keys in a sloppy function ----
(function () {
  throws("assignment to an undeclared name in a computed key", function () { class A { [(zz_un1 = 1, "k")]() {} } }, ReferenceError);
  throws("in the heritage", function () { class A extends (zz_un2 = Object) {} }, ReferenceError);
  throws("in a computed field key", function () { class A { [(zz_un3 = 1, "f")] = 1; } }, ReferenceError);
  var o = Object.freeze({ a: 1 });
  throws("assignment to a frozen property", function () { class A { [(o.a = 2, "k")]() {} } }, TypeError);
  throws("delete of a frozen property", function () { class A { [(delete o.a, "k")]() {} } }, TypeError);
  eq("eval in a computed key is strict", (function () { class A { [(eval("var ev1 = 1"), "k")]() {} } return typeof ev1; })(), "undefined");
  eq("the function is sloppy again after the class", (function () { try { class A { [(zz_un4 = 1, "k")]() {} } } catch (e) {} zz_un5 = 1; return typeof zz_un5; })(), "number");
  eq("and after a class that ended normally", (function () { var C = class { static [(1, "m")]() {} }; zz_un6 = 2; return typeof zz_un6; })(), "number");
  var it = (function* () { class A { [(yield 1, zz_un7 = 1, "k")]() {} } })();
  it.next();
  throws("still strict after a yield in a computed key", function () { it.next(); }, ReferenceError);
  delete globalThis.zz_un5; delete globalThis.zz_un6; 
})();
