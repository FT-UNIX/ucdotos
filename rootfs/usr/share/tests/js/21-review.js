// SPDX-License-Identifier: GPL-2.0-or-later
// Regressions from the review of the engine: private state, stale lengths,
// argument limits, values that must survive a collection, limits on depth.

// One big string passes the collector's threshold, so the next call or loop
// edge collects. Anything the engine forgot to keep alive is gone after it.
function collect() { var s = "x".repeat(4600000); var t = 0; for (var i = 0; i < 3; i++) t += s.length; return t; }
function fresh(tag) { return { tag: tag, pad: [tag, tag + 1] }; }

// ---- engine-private state is not reachable ----
(function () {
  var res, rej;
  var p = new Promise(function (a, b) { res = a; rej = b; });
  eq("resolver has no symbols", Object.getOwnPropertySymbols(res).length, 0);
  eq("rejecter has no symbols", Object.getOwnPropertySymbols(rej).length, 0);
  eq("resolver own keys", Reflect.ownKeys(res).sort(), ["length", "name"]);
  eq("resolver descriptors", Object.keys(Object.getOwnPropertyDescriptors(res)).sort(), ["length", "name"]);
  eq("assign copies nothing private", Reflect.ownKeys(Object.assign({}, res)).length, 0);
  eq("spread copies nothing private", Reflect.ownKeys({ ...res }).length, 0);
  var seen = [];
  for (var k in res) seen.push(k);
  eq("for-in sees nothing private", seen.length, 0);
  eq("JSON sees nothing private", JSON.stringify({ r: res, v: 1 }), '{"v":1}');
  res(7); res(8); rej(9);
  asyncTest("resolver still settles once", function () { return p.then(function (v) { eq("first resolve wins", v, 7); }); });
})();
(function () {
  class A { #x = 1; #m() { return 2; } static has(o) { return #x in o; } get() { return this.#x + this.#m(); } }
  var a = new A();
  eq("class private names are not symbols", Object.getOwnPropertySymbols(a).length, 0);
  eq("class private names are not own keys", Reflect.ownKeys(a).length, 0);
  eq("class private names are not copied", A.has({ ...a }), false);
  eq("class private names still work", [a.get(), A.has(a), A.has({})], [3, true, false]);
})();

// ---- a conversion that changes the array under a built-in ----
(function () {
  var a = Array(200).fill({ x: 1 });
  var r = a.slice({ valueOf() { a.length = 0; return 0; } });
  eq("slice after shrink", [r.length, typeof r[150], a.length], [200, "undefined", 0]);
  a = Array(200).fill(1);
  r = a.splice({ valueOf() { a.length = 0; return 5; } });
  eq("splice after shrink", [r.length, a.length], [195, 5]);
  a = Array(200).fill(1);
  r = a.splice(190, { valueOf() { a.length = 10; return 5; } }, 7, 8);
  eq("splice count after shrink", [r.length, a.length, a[190], a[191]], [5, 197, 7, 8]);
  a = Array(100).fill(1);
  r = a.splice(0, { valueOf() { for (var i = 0; i < 5000; i++) a.push(2); return 50; } });
  eq("splice after growth", [r.length, a.length, a[0], a[49], a[60]], [50, 50, 1, 1, undefined]);
  a = Array(300).fill(3);
  a.fill(4, { valueOf() { a.length = 2; return 1; } });
  eq("fill after shrink", [a.length, a[0], a[1], a[299]], [300, 3, 4, 4]);
  a = Array(300).fill(3);
  eq("indexOf after shrink", a.indexOf(3, { valueOf() { a.length = 0; return 250; } }), -1);
  a = Array(300).fill(3);
  eq("lastIndexOf after shrink", a.lastIndexOf(3, { valueOf() { a.length = 0; return 250; } }), -1);
  a = Array(300).fill(3);
  eq("includes after shrink", a.includes(3, { valueOf() { a.length = 0; return 250; } }), false);
  a = Array(300).fill(3);
  eq("at after shrink", a.at({ valueOf() { a.length = 0; return 250; } }), undefined);
  a = Array(300).fill(3);
  a.copyWithin(0, { valueOf() { a.length = 4; return 200; } });
  eq("copyWithin after shrink", [a.length, 0 in a, 3 in a], [4, false, false]);
  a = Array(300).fill(3);
  eq("join after shrink", a.join({ toString() { a.length = 2; return "-"; } }), "3-3" + "-".repeat(298));
  a = [1, 2, 3];
  eq("concat with a getter that empties", [0].concat({ get [Symbol.isConcatSpreadable]() { a.length = 0; return false; }, k: 1 }, a).length, 2);
})();

// ---- argument lists have a limit and report it ----
throws("Reflect.apply huge length", function () { Reflect.apply(function () {}, null, { length: 2 ** 53 - 1 }); }, RangeError);
throws("Reflect.apply length 2^29", function () { Reflect.apply(function () {}, null, { length: 2 ** 29 }); }, RangeError);
throws("Reflect.construct length 2^29", function () { Reflect.construct(function () {}, { length: 2 ** 29 }); }, RangeError);
throws("apply length 2^29", function () { (function () {}).apply(null, { length: 2 ** 29 }); }, RangeError);
throws("apply length 2^32 + 1", function () { (function () {}).apply(null, { length: 2 ** 32 + 1 }); }, RangeError);
throws("Reflect.apply on a primitive list", function () { Reflect.apply(function () {}, null, 5); }, TypeError);
eq("Reflect.apply array-like", Reflect.apply(function (a, b, c) { return [a, b, c, arguments.length]; }, null, { length: 3, 0: "a", 2: "c" }), ["a", undefined, "c", 3]);
eq("apply holes become undefined", (function () { return [arguments.length, arguments[1]]; }).apply(null, [1, , 3]), [3, undefined]);
eq("apply null list", (function () { return arguments.length; }).apply(null, null), 0);
eq("Reflect.construct list", Reflect.construct(function (a, b) { this.s = a + b; }, [2, 3]).s, 5);
eq("apply survives the list being emptied", (function () { var l = [fresh(1), fresh(2)]; return String.prototype.concat.apply("", [{ toString() { l.length = 0; collect(); return "a"; } }, "b"]); })(), "ab");
eq("a long bound chain is one call", (function () { var f = function () { return arguments.length; }; for (var i = 0; i < 5000; i++) f = f.bind(null, i); return [Reflect.apply(f, null, [1]), f(1, 2)]; })(), [5001, 5002]);
throws("bound chain with more arguments than a call takes", function () { var f = function () { return 1; }; for (var i = 0; i < 300000; i++) f = f.bind(null, 1, 2, 3, 4); Reflect.apply(f, null, []); }, RangeError);

// ---- values held only by the engine survive a collection ----
eq("apply with getters", (function (a, b) { return a.tag + b; }).apply(null, { length: 2, get 0() { return fresh(40); }, get 1() { collect(); return 2; } }), 42);
eq("Reflect.apply with getters", Reflect.apply(function (a, b) { return a.tag + b; }, null, { length: 2, get 0() { return fresh(40); }, get 1() { collect(); return 2; } }), 42);
eq("Reflect.construct with getters", Reflect.construct(function (a, b) { this.v = a.tag + b; }, { length: 2, get 0() { return fresh(40); }, get 1() { collect(); return 2; } }).v, 42);
eq("apply to a native with getters", Array.of.apply(null, { length: 2, get 0() { return fresh(5); }, get 1() { collect(); return 6; } })[0].tag, 5);
eq("native callee collects while it reads its arguments", String.prototype.concat.apply("", { length: 2, get 0() { return { toString() { return "a"; } }; }, get 1() { return { toString() { collect(); return "b"; } }; } }), "ab");
(function () {
  var o = {};
  Object.defineProperty(o, "x", { get get() { return function () { return 42; }; }, get set() { collect(); return undefined; } });
  eq("descriptor fields from getters", o.x, 42);
  var o2 = {};
  Object.defineProperty(o2, "y", { get value() { return fresh(9); }, get writable() { collect(); return true; }, get enumerable() { collect(); return true; } });
  eq("descriptor value from a getter", o2.y.pad, [9, 10]);
  var o3 = {};
  Object.defineProperty(o3, { toString() { return "k" + "ey".repeat(2); } }, { get value() { collect(); return 1; } });
  eq("key made by toString", o3.keyey, 1);
  var o4 = Object.defineProperties({}, { a: { get value() { return fresh(3); }, get enumerable() { collect(); return true; } } });
  eq("defineProperties from getters", o4.a.tag, 3);
  eq("fromEntries from getters", Object.fromEntries([{ get 0() { return "k" + 1; }, get 1() { collect(); return fresh(8); } }]).k1.tag, 8);
})();
(function () {
  var np = Number.prototype;
  Object.defineProperty(np, "length", { get() { return 3; }, configurable: true });
  np[0] = { toString() { collect(); return "a"; } };
  np[1] = "b";
  np[2] = "c";
  var call = function (name) { return Array.prototype[name].call.apply(Array.prototype[name], [5].concat([].slice.call(arguments, 1))); };
  eq("join on a number", call("join", "-"), "a-b-c");
  np[0] = "a";
  Object.defineProperty(np, 1, { get() { collect(); return "b"; }, set(v) { collect(); }, configurable: true });
  eq("indexOf on a number", call("indexOf", "c"), 2);
  eq("lastIndexOf on a number", call("lastIndexOf", "a"), 0);
  eq("includes on a number", call("includes", "c"), true);
  eq("at on a number", [call("at", { valueOf() { collect(); return 2; } }), call("at", 1)], ["c", "b"]);
  eq("slice on a number", call("slice", 0), ["a", "b", "c"]);
  eq("concat on a number", [].concat.call(5, [1]).length, 2);
  eq("map on a number", call("map", function (x) { collect(); return x + x; }), ["aa", "bb", "cc"]);
  eq("filter on a number", call("filter", function (x) { collect(); return x !== "b"; }), ["a", "c"]);
  eq("reduce on a number", call("reduce", function (s, x) { collect(); return s + x; }), "abc");
  eq("find on a number", call("find", function (x) { collect(); return x === "c"; }), "c");
  eq("flat on a number", call("flat"), ["a", "b", "c"]);
  eq("fill on a number", typeof call("fill", 0, { valueOf() { collect(); return 1; } }, 2), "object");
  eq("copyWithin on a number", typeof call("copyWithin", 0, 1), "object");
  eq("reverse on a number", typeof call("reverse"), "object");
  eq("sort on a number", typeof call("sort", function (x, y) { collect(); return x < y ? -1 : 1; }), "object");
  eq("toString on a number", Array.prototype.toString.call(5), "[object Number]");
  delete np.length; delete np[0]; delete np[1]; delete np[2];
})();
(function () {
  var o = { raw: { length: 3, 0: { toString() { delete o.raw; collect(); return "a"; } }, 1: "b", 2: "c" } };
  eq("String.raw after raw is deleted", String.raw(o, 1, 2), "a1b2c");
  eq("String.raw from a getter", String.raw({ get raw() { return { length: 2, 0: "x", get 1() { collect(); return "y"; } }; } }, { toString() { collect(); return "-"; } }), "x-y");
  var str = { toString() { return "a" + "bc".repeat(3); } };
  var arg = { toString() { collect(); return "cb"; } };
  var num = { valueOf() { collect(); return 0; } };
  eq("indexOf with objects", String.prototype.indexOf.call(str, arg, num), 2);
  eq("lastIndexOf with objects", String.prototype.lastIndexOf.call(str, arg, { valueOf() { collect(); return 99; } }), 4);
  eq("includes with objects", String.prototype.includes.call(str, arg, num), true);
  eq("startsWith with objects", String.prototype.startsWith.call(str, { toString() { return "a" + "b"; } }, num), true);
  eq("endsWith with objects", String.prototype.endsWith.call(str, { toString() { return "b" + "c"; } }, { valueOf() { collect(); return 7; } }), true);
  eq("anchor with objects", String.prototype.anchor.call(str, { toString() { collect(); return "n"; } }), '<a name="n">abcbcbc</a>');
  eq("parseInt with objects", parseInt({ toString() { return "1" + "01"; } }, { valueOf() { collect(); return 2; } }), 5);
  eq("hasOwn on a string", Object.hasOwn("abc", { toString() { collect(); return "1"; } }), true);
  eq("propertyIsEnumerable on a string", Object.prototype.propertyIsEnumerable.call("abc", { toString() { collect(); return "1"; } }), true);
  Object.defineProperty(String.prototype, Symbol.toStringTag, { get() { collect(); return "T"; }, configurable: true });
  eq("toString tag on a string", Object.prototype.toString.call("abc"), "[object T]");
  delete String.prototype[Symbol.toStringTag];
  eq("Error toString from getters", Error.prototype.toString.call({ get name() { return "N" + 1; }, get message() { collect(); return "m"; } }), "N1: m");
  eq("RegExp toString from getters", RegExp.prototype.toString.call({ get source() { return "s" + 1; }, get flags() { collect(); return "g"; } }), "/s1/g");
  var m = new Map([{ get 0() { return fresh(1); }, get 1() { collect(); return 2; } }]);
  eq("Map entry from getters", [...m][0][0].tag + [...m][0][1], 3);
  eq("flatMap with a native mapper", [1].flatMap.call({ length: 1, get 0() { return fresh(6); } }, function (x) { collect(); return [x.tag]; }), [6]);
})();

// ---- many property sites in one function ----
(function () {
  var src = "(function () { var o = { a: 1, b: 2 }; var x = o.a; var t = 0;\n";
  for (var i = 0; i < 65536; i++) src += "t += o.a;\n";
  src += "var u = { a: 5 }; u.a = 6; return [o.b, o.b, x, t, u.a, typeof Math.abs]; })";
  var f = eval(src);
  eq("past 65535 cache sites", f(), [2, 2, 1, 65536, 6, "function"]);
  eq("past 65535 cache sites, again", f(), [2, 2, 1, 65536, 6, "function"]);
})();

// ---- long lists ----
eq("array literal of 70000", eval("[" + "1,".repeat(70000) + "]").length, 70000);
eq("array literal of 70000 sum", eval("[" + "1,".repeat(69999) + "5]").reduce(function (a, b) { return a + b; }), 70004);
eq("call with 3000 arguments", eval("(function () { return arguments.length + arguments[2999]; })(" + "1,".repeat(2999) + "7)"), 3007);
eq("new with 3000 arguments", eval("new (function () { this.n = arguments.length; })(" + "1,".repeat(2999) + "7)").n, 3000);
eq("method call with 3000 arguments", eval("({ k: 4, m() { return this.k + arguments.length; } }).m(" + "1,".repeat(2999) + "7)"), 3004);
eq("super call with 3000 arguments", eval("(function () { class A { constructor() { this.n = arguments.length; } } class B extends A { constructor() { super(" + "1,".repeat(2999) + "7); } } return new B().n; })()"), 3000);

// ---- depth limits are errors a script can catch ----
eq("long + chain", eval("1" + "+1".repeat(100000)), 100001);
eq("long string + chain", eval("'a'" + "+'b'".repeat(20000)).length, 20001);
eq("long && chain", eval("1" + "&&1".repeat(50000) + "&&7"), 7);
eq("long || and ?? chain", eval("0" + "||0".repeat(20000) + "||null" + "??null".repeat(0)), null);
eq("mixed chain", eval("2" + "*1+0".repeat(20000)), 2);
eq("chain order of evaluation", (function () { var s = ""; function f(x) { s += x; return x; } var r = f(1) + f(2) * f(3) - f(4) + f(5); return s + ":" + r; })(), "12345:8");
eq("chain with closures", eval("(function () { var a = 1; return (function () { return a" + " + a".repeat(3000) + "; })(); })()"), 3001);
throws("long member chain", function () { eval("var o = {}; o" + ".a".repeat(100000)); }, SyntaxError);
throws("long call chain", function () { eval("f" + "()".repeat(100000)); }, SyntaxError);
throws("long index chain", function () { eval("o" + "[0]".repeat(100000)); }, SyntaxError);
throws("long assignment chain", function () { eval("var x; " + "x=".repeat(100000) + "1"); }, SyntaxError);
throws("long conditional chain", function () { eval("1?1:".repeat(100000) + "1"); }, SyntaxError);
throws("long arrow chain", function () { eval("a=>".repeat(100000) + "1"); }, SyntaxError);
throws("deep parentheses", function () { eval("(".repeat(100000) + "1" + ")".repeat(100000)); }, SyntaxError);
throws("deep arrays", function () { eval("[".repeat(100000) + "]".repeat(100000)); }, SyntaxError);
throws("deep blocks", function () { eval("{".repeat(100000) + "}".repeat(100000)); }, SyntaxError);
throws("deep unary", function () { eval("!".repeat(100000) + "1"); }, SyntaxError);
throws("deep functions", function () { eval("(function(){".repeat(5000) + "})".repeat(5000)); }, SyntaxError);
throws("deep templates", function () { eval("`${".repeat(5000) + "1" + "}`".repeat(5000)); }, SyntaxError);
eq("member chain of 500", eval("var deep = {}; deep.a = deep; deep" + ".a".repeat(500) + " === deep"), true);
eq("call chain of 500", eval("var self = function () { return self; }; self" + "()".repeat(500) + " === self"), true);
eq("assignment chain of 50", eval("var q; " + "q=".repeat(50) + "3"), 3);
eq("conditional chain of 50", eval("0?1:".repeat(50) + "2"), 2);
eq("parentheses 40 deep", eval("(".repeat(40) + "9" + ")".repeat(40)), 9);
throws("regexp groups too deep", function () { new RegExp("(".repeat(50000) + ")".repeat(50000)); }, SyntaxError);
throws("regexp lookaheads too deep", function () { new RegExp("(?=".repeat(5000) + ")".repeat(5000)); }, SyntaxError);
eq("regexp groups 100 deep", new RegExp("(".repeat(100) + "a" + ")".repeat(100)).exec("a").length, 101);
throws("JSON.parse too deep", function () { JSON.parse("[".repeat(100000) + "]".repeat(100000)); }, SyntaxError);
(function () {
  var a = [];
  for (var i = 0; i < 100000; i++) a = [a];
  throws("JSON.stringify too deep", function () { JSON.stringify(a); }, RangeError);
  throws("toString too deep", function () { String(a); }, RangeError);
  throws("flat too deep", function () { a.flat(Infinity); }, RangeError);
})();

// ---- regular expressions ----
eq("many optional atoms compile", new RegExp("a?".repeat(20000)).source.length, 40000);
eq("many optional atoms match", new RegExp("^" + "a?".repeat(300) + "$").test("a".repeat(200)), true);
eq("counted repeats", [/^(?:ab){2,4}$/.test("ababab"), /^(?:ab){2,4}$/.test("ab"), /^a{0,2}b{1,3}?c$/.test("aabbc"), /x(a|b){0,3}y/.exec("xabay")[1]], [true, false, true, "a"]);
eq("nested counted repeats", [/^(?:(?:a{1,2}){1,2}b?){2}$/.test("aaabaa"), /^(a{0,2}){0,2}$/.exec("aaa")[0]], [true, "aaa"]);
throws("pattern grown too large", function () { new RegExp("(?:" + "a{1000}".repeat(30) + "){100}".repeat(1) + "(?:a{1000}){100}".repeat(40)); }, SyntaxError);

// ---- Map and Set iteration while the table is packed ----
(function () {
  var m = new Map();
  for (var i = 0; i < 32; i++) m.set(i, i);
  var seen = [];
  for (var [k] of m) { seen.push(k); if (k < 20) m.delete(k); if (k == 20) for (var j = 100; j < 110; j++) m.set(j, j); }
  eq("map for-of across packing", seen.join(","), Array.from({ length: 32 }, function (x, i) { return i; }).concat([100, 101, 102, 103, 104, 105, 106, 107, 108, 109]).join(","));
  var m2 = new Map();
  for (var i = 0; i < 32; i++) m2.set(i, i);
  var seen2 = [];
  m2.forEach(function (v, k) { seen2.push(k); if (k < 20) m2.delete(k); if (k == 20) for (var j = 100; j < 110; j++) m2.set(j, j); });
  eq("map forEach across packing", seen2.join(","), seen.join(","));
  var s = new Set();
  for (var i = 0; i < 40; i++) s.add(i);
  var seen3 = [];
  for (var x of s) { seen3.push(x); s.delete(x); if (x < 300) s.add(x + 1000); if (seen3.length > 2000) break; }
  eq("set worklist visits each once", [seen3.length, new Set(seen3).size, s.size], [80, 80, 0]);
  var it = new Map([[1, 1], [2, 2], [3, 3]]).keys();
  var mm = new Map();
  for (var i = 0; i < 64; i++) mm.set(i, i);
  var it2 = mm.keys();
  it2.next(); it2.next();
  for (var i = 0; i < 60; i++) mm.delete(i);
  for (var i = 200; i < 240; i++) mm.set(i, i);
  eq("iterator idle across packing", [it2.next().value, it2.next().value, it.next().value], [60, 61, 1]);
  mm.clear();
  mm.set("z", 1);
  eq("iterator after clear", [it2.next().value, it2.next().done], ["z", true]);
})();

// ---- smaller findings ----
throws("push past the largest length", function () { var a = []; a.length = 4294967295; a.push(1); }, RangeError);
eq("push on an array-like past 2^32", Array.prototype.push.call({ length: 4294967296 }, 1), 4294967297);
eq("shortest digits round ties to even", [String(-271688938140869.125), String(791390776634216.25), String(-28716361522674.5625), String(0.5), String(2.5), String(1.005)],
   ["-271688938140869.12", "791390776634216.2", "-28716361522674.562", "0.5", "2.5", "1.005"]);
eq("Date.parse rejects month 13", [isNaN(Date.parse("2020-13-01")), isNaN(Date.parse("2020-00-10")), isNaN(Date.parse("99999999999999999999-01-01")), isNaN(Date.parse("2020-02-30T25:00"))], [true, true, true, true]);
eq("Date.parse still reads the usual forms", [Date.parse("2020-01-01"), Date.parse("2020-02-30"), Date.parse("2020/01/02"), Date.parse("Jan 2, 2020"), Date.parse("2020-1-5") > 0],
   [1577836800000, 1583020800000, 1577923200000, 1577923200000, true]);
eq("radix digits of a huge number", [(1e300).toString(36).length, (255).toString(2), (2 ** 60).toString(16)], [193, "11111111", "1000000000000000"]);
throws("compile error leaves nothing behind", function () { eval("for (;;) { if (a) break; else continue; } label: { break label; } function ("); }, SyntaxError);
eq("console.log of dates and patterns runs no script", (function () {
  var ran = 0, d = new Date(0), r = /a\/b/g, e = new Error("m");
  d.toISOString = function () { ran++; return "x"; };
  r.toString = function () { ran++; return "x"; };
  Object.defineProperty(e, "message", { get() { ran++; return "x"; } });
  delete e.stack;
  var out = [];
  var log = console.log;
  console.log({ d: d, r: r, e: [e] });
  return ran;
})(), 0);
