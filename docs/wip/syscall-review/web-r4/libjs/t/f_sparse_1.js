var SEED=1, ROUNDS=1500;
var seed = typeof SEED !== 'undefined' ? SEED : 7;
function rnd(n) { seed = (seed * 1103515245 + 12345) % 2147483648; return seed % n; }
var IDX = [0, 1, 2, 3, 5, 100, 4095, 4096, 5000, 65535, 1e6, 2**26 - 1, 2**26, 2**31 - 1, 2**31, 2**32 - 3, 2**32 - 2, 2**32 - 1, 2**32, -1, 1.5, '07', 'x'];
function pick(a) { return a[rnd(a.length)]; }
function junk() { var g = []; for (var i = 0; i < 50; i++) g.push({ a: i, s: 'x' + i }); return g.length; }
function mkArr() {
  var a = [];
  var k = rnd(6);
  for (var i = 0; i < k; i++) { try { a[pick(IDX)] = rnd(3) ? i : { o: i }; } catch (e) {} }
  if (rnd(4) == 0) try { for (var i = 0; i < rnd(40); i++) a.push(i); } catch (e) {}
  switch (rnd(12)) {
    case 0: Object.freeze(a); break;
    case 1: Object.seal(a); break;
    case 2: Object.preventExtensions(a); break;
    case 3: try { Object.defineProperty(a, 'length', { writable: false }); } catch (e) {} break;
    case 4: try { Object.defineProperty(a, pick(IDX), { get() { junk(); return 7; }, set(v) { junk(); }, configurable: rnd(2) == 0 }); } catch (e) {} break;
    case 5: try { Object.defineProperty(a, pick(IDX), { value: 9, writable: false, configurable: rnd(2) == 0 }); } catch (e) {} break;
    case 6: try { a.length = pick(IDX); } catch (e) {} break;
  }
  return a;
}
var VALS = [undefined, 0, -1, 1, 2, 3, 2**32, 2**32 - 1, 1e9, -1e9, Infinity, NaN, '1', { valueOf() { junk(); return rnd(5); } }, function (x, y) { junk(); return rnd(3) - 1; }];
var M = ['push', 'pop', 'shift', 'unshift', 'splice', 'reverse', 'copyWithin', 'slice', 'concat', 'join', 'indexOf', 'lastIndexOf', 'includes', 'forEach', 'map', 'filter', 'some', 'every', 'find', 'findIndex', 'findLast', 'findLastIndex', 'reduce', 'reduceRight', 'sort', 'flat', 'flatMap', 'at', 'keys', 'entries', 'values', 'toString', 'toSorted', 'toReversed'];
var protoIdx = false;
for (var round = 0; round < (typeof ROUNDS !== 'undefined' ? ROUNDS : 3000); round++) {
  if (round == ((typeof ROUNDS !== 'undefined' ? ROUNDS : 3000) >> 1) && !protoIdx) { protoIdx = true; Object.defineProperty(Array.prototype, 7, { get() { junk(); return 'P'; }, set(v) {}, configurable: true }); }
  var a = mkArr();
  for (var s = 0; s < 4; s++) {
    var m = pick(M);
    var args = [pick(VALS), pick(VALS), pick(VALS)].slice(0, rnd(4));
    var t0 = Date.now();
    try { var r = Array.prototype[m].apply(rnd(5) == 0 ? { length: pick(IDX), 0: 1, 5000: 2 } : a, args); if (r && r.length > 0 && r.length < 100) String(r); } catch (e) {}
    var dt = Date.now() - t0; if (dt > 2000) console.log('slow', m, dt, JSON.stringify(args.map(String)));
    try { if (rnd(3) == 0) { a[pick(IDX)] = s; delete a[pick(IDX)]; } } catch (e) {}
    try { var l = a.length; if (!(l >= 0 && l <= 4294967295 && l === Math.floor(l))) console.log('BAD LENGTH', l, m); } catch (e) {}
    try { var ks = Object.keys(a); for (var q = 0; q < ks.length; q++) { var n = +ks[q]; if (String(n >>> 0) === ks[q] && n !== 4294967295 && n >= a.length) { console.log('KEY PAST LENGTH', ks[q], a.length, m); break; } } } catch (e) {}
  }
}
delete Array.prototype[7];
console.log('fuzz done', seed);
