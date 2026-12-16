function t(n, f) { try { console.log(n, JSON.stringify(f())); } catch (e) { console.log(n, 'threw', e && e.name, e && e.message); } }
function mk(log, opts) {
  opts = opts || {};
  var i = 0;
  return { [Symbol.iterator]() { return this; },
    next() { if (opts.nextThrows && i == 1) throw new Error('next'); return { value: i++, done: i > 5 }; },
    return() { log.push('ret'); if (opts.retThrows) throw new Error('ret'); return {}; } };
}
t('throw in body closes (expect [E,ret])', function () { var log = []; try { for (var x of mk(log)) { throw new Error('E'); } } catch (e) { log.unshift(e.message); } return log; });
t('next throws: no close (expect [next])', function () { var log = []; try { for (var x of mk(log, { nextThrows: 1 })) {} } catch (e) { log.unshift(e.message); } return log; });
t('return throws on throw: original wins (expect [E,ret])', function () { var log = []; try { for (var x of mk(log, { retThrows: 1 })) { throw new Error('E'); } } catch (e) { log.unshift(e.message); } return log; });
t('return throws on break: propagates (expect [ret,ret])', function () { var log = []; try { for (var x of mk(log, { retThrows: 1 })) { break; } } catch (e) { log.unshift(e.message); } return log; });
t('continue outer closes inner (expect 2 rets)', function () { var log = []; outer: for (var y of [1, 2]) { for (var x of mk(log)) { continue outer; } } return log; });
t('gen.return closes inner (expect ret)', function () { var log = []; function* g() { for (var x of mk(log)) yield x; } var it = g(); it.next(); it.return(9); return log; });
t('gen.throw closes inner (expect [T,ret])', function () { var log = []; function* g() { for (var x of mk(log)) yield x; } var it = g(); it.next(); try { it.throw(new Error('T')); } catch (e) { log.unshift(e.message); } return log; });
t('gen.return, inner return throws (expect ret thrown)', function () { var log = []; function* g() { for (var x of mk(log, { retThrows: 1 })) yield x; } var it = g(); it.next(); try { it.return(9); } catch (e) { log.unshift(e.message); } return log; });
t('destructuring default throws closes (expect [D,ret])', function () { var log = []; try { var [a, b = (function () { throw new Error('D') })()] = { [Symbol.iterator]() { var i = 0; return { next() { return i++ ? { done: false, value: undefined } : { done: false, value: 1 }; }, return() { log.push('ret'); return {}; } }; } }; } catch (e) { log.unshift(e.message); } return log; });
t('destructuring next throws no close (expect [N])', function () { var log = []; try { var [a] = { [Symbol.iterator]() { return { next() { throw new Error('N'); }, return() { log.push('ret'); return {}; } }; } }; } catch (e) { log.unshift(e.message); } return log; });
t('nested throw closes both (expect [E,ret,ret])', function () { var log = []; try { for (var a of mk(log)) for (var b of mk(log)) throw new Error('E'); } catch (e) { log.unshift(e.message); } return log; });
t('values after loop', function () { var r = []; for (var x of [1, 2, 3]) { try { if (x == 2) throw 1; r.push(x); } catch (e) { r.push('c'); } } return r; });
t('try/finally in body + throw', function () { var log = []; try { for (var x of mk(log)) { try { throw new Error('E'); } finally { log.push('fin'); } } } catch (e) { log.unshift(e.message); } return log; });
t('yield in body then resume many', function () { function* g() { var s = 0; for (var x of [1, 2, 3]) { s += yield x; } return s; } var it = g(); it.next(); it.next(10); it.next(20); return it.next(30); });
t('stack after many caught throws', function () { var c = 0; for (var k = 0; k < 10000; k++) { try { for (var x of [1]) throw k; } catch (e) { c++; } } return c; });
var log2 = [];
(async function () { try { for (var x of mk(log2)) { await null; throw new Error('A'); } } catch (e) { log2.unshift(e.message); } console.log('async (expect [A,ret])', JSON.stringify(log2)); })();
(async function () { var l = []; try { for await (var x of mk(l)) { throw new Error('AW'); } } catch (e) { l.unshift(e.message); } console.log('for await (expect [AW,ret])', JSON.stringify(l)); })();
t('array spread of iterator throwing in next', function () { var log = []; try { [...mk(log, { nextThrows: 1 })]; } catch (e) { log.unshift(e.message); } return log; });
t('Array.from mapfn throws closes (expect [M,ret])', function () { var log = []; try { Array.from(mk(log), function () { throw new Error('M'); }); } catch (e) { log.unshift(e.message); } return log; });
t('Map ctor adder throws closes', function () { var log = []; var M = class extends Map { set() { throw new Error('S'); } }; try { new M({ [Symbol.iterator]() { return { next() { return { done: false, value: [1, 2] }; }, return() { log.push('ret'); return {}; } }; } }); } catch (e) { log.unshift(e.message); } return log; });
t('Promise.all iterator', function () { var log = []; var p = Promise.all({ [Symbol.iterator]() { var i = 0; return { next() { return { done: i++ > 2, value: i }; }, return() { log.push('ret'); return {}; } }; } }); return [typeof p, log]; });
