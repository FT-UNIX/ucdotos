var THROWN = 1;
// Getters on shared prototypes that run script code (and collect), then every native with plain arguments.
var JN = 0, THROW = typeof THROWN !== 'undefined';
function junk() { var g = []; for (var i = 0; i < 40; i++) g.push({ a: i, b: 'x' + i }); if (THROW && ++JN % 11 == 0) throw new Error('boom'); return g.length; }
var poll = ['then', 'constructor', 'toJSON', 'groups', 'index', 'flags', 'lastIndex', 'raw', 'done', 'value', 'next', 'return', 'get', 'set', 'enumerable', 'configurable', 'writable', 'length', 'name', 'message', 'cause', 'stack', 'source', 'global', 'unicode', 'sticky', 'input', '0', '1', '2', '3', '7', 'prototype', 'join', 'toString', 'valueOf', 'size', 'has', 'add', 'callee', 'x', 'a'];
var installed = [];
function install() {
  [Object.prototype, Array.prototype, String.prototype, Number.prototype, Function.prototype, RegExp.prototype, Map.prototype, Set.prototype, Promise.prototype, Error.prototype, Date.prototype, Boolean.prototype].forEach(function (P) {
    poll.forEach(function (k) {
      if (Object.getOwnPropertyDescriptor(P, k)) return;
      try { Object.defineProperty(P, k, { configurable: true, get() { junk(); return undefined; }, set(v) { junk(); } }); installed.push([P, k]); } catch (e) {}
    });
    [Symbol.iterator, Symbol.toPrimitive, Symbol.toStringTag, Symbol.species, Symbol.isConcatSpreadable, Symbol.match, Symbol.replace, Symbol.split, Symbol.search, Symbol.hasInstance].forEach(function (s) {
      if (Object.getOwnPropertyDescriptor(P, s)) return;
      try { Object.defineProperty(P, s, { configurable: true, get() { junk(); return undefined; } }); installed.push([P, s]); } catch (e) {}
    });
  });
}
function uninstall() { installed.forEach(function (x) { delete x[0][x[1]]; }); installed = []; }
var targets = [];
[Object, Array, String, Number, Boolean, Symbol, Math, JSON, Date, RegExp, Map, Set, WeakMap, WeakSet, Promise, Reflect, Error, TypeError, Function].forEach(function (C) {
  Object.getOwnPropertyNames(C).forEach(function (n) { var d = Object.getOwnPropertyDescriptor(C, n); if (d && typeof d.value === 'function') targets.push([C, n, d.value, true]); });
  if (C.prototype) Object.getOwnPropertyNames(C.prototype).forEach(function (n) { var d = Object.getOwnPropertyDescriptor(C.prototype, n); if (d && typeof d.value === 'function' && n !== 'constructor') targets.push([C, n, d.value, false]); if (d && d.get) targets.push([C, n + '.get', d.get, false]); });
});
function argsets() {
  return [[], [1, 2, 3], ['a', 'b'], [function (a, b) { junk(); return { r: a }; }, {}], [/a(?<n>b)?/g, function () { junk(); return 'z'; }], [[1, [2, [3]]], 2], [{ a: 1, b: { c: 2 } }, ['a']], ['x(y)', 'g'], [[['k', 'v'], ['k2', { v: 2 }]]], [{ get: function () { return 1; } }]];
}
function receivers(C) {
  return [[3, 1, 2, , 'b', { v: 1 }], 'abcab', 42, { a: 1, b: 'two', length: 2, 0: 'z' }, new Map([[1, 2]]), new Set([1, 'a']), /x(y)?/g, new Date(0), Promise.resolve(1), function f(a) { return a; }, new Error('m'), true, Symbol('s'), new String('st'), new Number(5)];
}
var count = 0;
install();
targets.forEach(function (t) {
  var as = argsets();
  as.forEach(function (args) {
    var recvs = t[3] ? [t[0]] : receivers();
    recvs.forEach(function (r) {
      try { var out = t[2].apply(r, args); count++; if (out && typeof out === 'object') { try { JSON.stringify(out); String(out); } catch (e) {} } } catch (e) {}
      if (t[3]) { try { new t[2](args[0], args[1]); } catch (e) {} }
    });
  });
});
uninstall();
console.log('calls', count, 'targets', targets.length);
