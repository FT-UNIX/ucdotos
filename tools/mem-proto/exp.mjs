// SPDX-License-Identifier: GPL-2.0-or-later
// Memory experiments for docs/MEMORY.md. Each one runs in Chromium (chrome.mjs) and Node (node.mjs).
// run(name, args, { gc, pss, env }) returns a JSON-able object.
import { module, I, T, forLoop } from './wasm.mjs';

const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const MiB = 1 << 20;
const best = (a) => Math.min(...a);
const med = (a) => { const s = [...a].sort((x, y) => x - y); return s.length % 2 ? s[(s.length - 1) / 2] : (s[s.length / 2 - 1] + s[s.length / 2]) / 2; };
const r3 = (x) => Math.round(x * 1000) / 1000;

const exps = {};

// ---- A. How many live memories can a page hold, and does the declaration change it? ----
function makeMemory(variant) {
  switch (variant) {
    case 'js32': return new WebAssembly.Memory({ initial: 1 });
    case 'js32max1': return new WebAssembly.Memory({ initial: 1, maximum: 1 });
    case 'js32max65536': return new WebAssembly.Memory({ initial: 1, maximum: 65536 });
    case 'shared32max1': return new WebAssembly.Memory({ initial: 1, maximum: 1, shared: true });
    case 'shared32max16384': return new WebAssembly.Memory({ initial: 1, maximum: 16384, shared: true });
    case 'js64max1': return new WebAssembly.Memory({ initial: 1n, maximum: 1n, address: 'i64' });
    case 'js64max16384': return new WebAssembly.Memory({ initial: 1n, maximum: 16384n, address: 'i64' });
    case 'js64': return new WebAssembly.Memory({ initial: 1n, address: 'i64' });
    default: throw new Error('variant ' + variant);
  }
}
exps.count = async ({ variant = 'js32', cap = 20000 }, { gc, pss }) => {
  await gc();
  const p0 = await pss();
  const keep = [];
  let err = null;
  const t0 = performance.now();
  try { for (let i = 0; i < cap; i++) keep.push(makeMemory(variant)); } catch (e) { err = String(e && e.message || e); }
  const t1 = performance.now();
  const p1 = await pss();
  const n = keep.length;
  keep.length = 0;
  const gcms = await gc();
  // after dropping and collecting, can we make the same number again?
  let again = 0;
  try { for (let i = 0; i < n; i++) { keep.push(makeMemory(variant)); again++; } } catch { /* counted */ }
  keep.length = 0;
  await gc();
  return { variant, count: n, error: err, ms: r3(t1 - t0), pssKiB: [p0, p1], gcms: r3(gcms), againAfterGc: again };
};

// What happens to the count when dropped memories are not collected: churn without forced gc.
exps.churn = async ({ variant = 'js32', total = 2000, live = 0 }, { gc, pss }) => {
  await gc();
  const keep = [];
  for (let i = 0; i < live; i++) keep.push(makeMemory(variant));
  let fail = 0, firstFail = -1;
  const t0 = performance.now();
  for (let i = 0; i < total; i++) {
    try { makeMemory(variant); } catch { fail++; if (firstFail < 0) firstFail = i; }
  }
  const ms = performance.now() - t0;
  keep.length = 0;
  await gc();
  return { variant, total, live, fail, firstFail, msPerCreate: r3(ms / total) };
};

// ---- Memory-control probe and resizable buffer probe ----
exps.probe = async () => {
  const out = {};
  const m = new WebAssembly.Memory({ initial: 2, maximum: 4 });
  out.memoryProto = Object.getOwnPropertyNames(WebAssembly.Memory.prototype);
  out.discardMethod = typeof m.discard;
  // memory.discard as the Firefox prototype encodes it: 0xfc 0x12 memidx, [i32 i32] -> []
  out.discardOpcodeValid = WebAssembly.validate(module({
    types: [{ params: [T.i32, T.i32], results: [] }], mems: [{ min: 1 }],
    funcs: [{ type: 0, code: [...I.get(0), ...I.get(1), 0xfc, 0x12, 0x00] }],
  }));
  if (typeof m.toResizableBuffer === 'function') {
    const rb = m.toResizableBuffer();
    out.resizable = { byteLength: rb.byteLength, maxByteLength: rb.maxByteLength };
    try { rb.resize(65536); out.resizable.shrink = 'allowed: ' + rb.byteLength; } catch (e) { out.resizable.shrink = 'refused: ' + e.message; }
    try { rb.resize(3 * 65536); out.resizable.grow = 'allowed: ' + rb.byteLength; } catch (e) { out.resizable.grow = 'refused: ' + e.message; }
  }
  out.gcTypesValid = WebAssembly.validate(module({ types: [{ array: T.i8, mut: true }] }));
  out.jspi = typeof WebAssembly.Suspending === 'function';
  out.deviceMemory = globalThis.navigator ? navigator.deviceMemory : undefined;
  out.measureUserAgentSpecificMemory = typeof globalThis.performance?.measureUserAgentSpecificMemory;
  out.performanceMemory = globalThis.performance && performance.memory ? { limit: performance.memory.jsHeapSizeLimit } : null;
  return out;
};

// ---- C2/C4. Copying file data between linear memory and (a) GC arrays, (b) JS ArrayBuffers ----
// One module with a 4 MiB memory (exported), a table of 4096 i64 arrays, one of v128 arrays,
// one of i8 arrays. Each copy function copies n bytes between memory[ptr] and array slot s
// at byte offset off, `iters` times (so one call from JS is a long batch, as PERFORMANCE.md
// section 4 asks). Kinds: 'mm' memory.copy (today's in-kernel or shim copy), 'i64' / 'v128' /
// 'i8' loops over array elements, 'js' a call into JavaScript that does typed-array set
// (the ArrayBuffer-held-by-the-host option), 'acopy' array.copy between two i64 arrays.
let copyMod = null;
function copyModule(jsImports) {
  // types: 0 array i64, 1 array v128, 2 array i8, 3 (i32 i32 i32 i32 i32)->(), 4 (i32 i32)->(), 5 (i32 i32 i32 i32)->()
  const A64 = 0, A128 = 1, A8 = 2;
  const types = [{ array: T.i64, mut: true }, { array: T.v128, mut: true }, { array: T.i8, mut: true },
    { params: [T.i32, T.i32, T.i32, T.i32, T.i32], results: [] }, { params: [T.i32, T.i32], results: [] }, { params: [T.i32, T.i32, T.i32, T.i32], results: [] }];
  // params of a copy function: 0 slot, 1 off(bytes), 2 ptr, 3 n(bytes), 4 iters; locals 5 i, 6 k, 7 ref
  const L = (refType) => [[2, T.i32], [1, T.refnull(refType)]];
  const outer = (body) => forLoop(6, 4, 1, body);
  // linear -> array (write into a "file") and array -> linear (read)
  // u: elements per loop turn (unrolled); n must be a multiple of elem * u
  const rep = (u, f) => Array.from({ length: u }, (_, j) => f(j)).flat();
  const toArr = (tab, at, elem, shift, load, u = 1) => [...I.get(0), ...I.tget(tab), ...I.set(7), ...outer(forLoop(5, 3, elem * u, rep(u, (j) => [
    ...I.get(7), ...I.get(1), ...I.get(5), ...I.add, ...I.i32(shift), ...I.shru, ...(j ? [...I.i32(j), ...I.add] : []), // index = ((off + i) >> shift) + j
    ...I.get(2), ...I.get(5), ...I.add, ...load(j * elem), ...I.aset(at)])))];
  const fromArr = (tab, at, elem, shift, store, get, u = 1) => [...I.get(0), ...I.tget(tab), ...I.set(7), ...outer(forLoop(5, 3, elem * u, rep(u, (j) => [
    ...I.get(2), ...I.get(5), ...I.add,
    ...I.get(7), ...I.get(1), ...I.get(5), ...I.add, ...I.i32(shift), ...I.shru, ...(j ? [...I.i32(j), ...I.add] : []), ...get(at), ...store(j * elem)])))];
  const funcs = [
    // 0 put_i64, 1 get_i64, 2 put_v128, 3 get_v128, 4 put_i8, 5 get_i8
    { type: 3, locals: L(A64), code: toArr(0, A64, 8, 3, I.i64load) },
    { type: 3, locals: L(A64), code: fromArr(0, A64, 8, 3, I.i64store, I.aget) },
    { type: 3, locals: L(A128), code: toArr(1, A128, 16, 4, I.v128load) },
    { type: 3, locals: L(A128), code: fromArr(1, A128, 16, 4, I.v128store, I.aget) },
    { type: 3, locals: L(A8), code: toArr(2, A8, 1, 0, I.load8u) },
    { type: 3, locals: L(A8), code: fromArr(2, A8, 1, 0, I.store8, I.agetu) },
    // 6 mm_in: memory.copy(ptr + 2 MiB + off, ptr, n) (the destination stands in for another place)
    { type: 3, locals: [[2, T.i32]], code: outer([...I.get(2), ...I.i32(2 * MiB), ...I.add, ...I.get(1), ...I.add, ...I.get(2), ...I.get(3), ...I.memcopy()]) },
    // 7 js_in: call the imported JS copier (slot, off, ptr, n) iters times
    { type: 3, locals: [[2, T.i32]], code: outer([...I.get(0), ...I.get(1), ...I.get(2), ...I.get(3), ...I.call(0)]) },
    // 8 alloc(slot, bytes): i64, v128 and i8 arrays of that many bytes in slot
    { type: 4, code: [...I.get(0), ...I.get(1), ...I.i32(3), ...I.shru, ...I.anew(A64), ...I.tset(0),
      ...I.get(0), ...I.get(1), ...I.i32(4), ...I.shru, ...I.anew(A128), ...I.tset(1),
      ...I.get(0), ...I.get(1), ...I.anew(A8), ...I.tset(2)] },
    // 9 free(slot): null all three
    { type: 4, code: [...I.get(0), ...I.refnull(A64), ...I.tset(0), ...I.get(0), ...I.refnull(A128), ...I.tset(1), ...I.get(0), ...I.refnull(A8), ...I.tset(2)] },
    // 10 acopy(slot, slot2, n, iters): array.copy between two i64 arrays
    { type: 5, locals: [[2, T.i32]], code: forLoop(5, 3, 1, [...I.get(1), ...I.tget(0), ...I.i32(0), ...I.get(0), ...I.tget(0), ...I.i32(0), ...I.get(2), ...I.i32(3), ...I.shru, ...I.acopy(A64, A64)]) },
    // 11 alloc64(slot, bytes): only an i64 array, filled with the byte pattern (to commit it)
    { type: 4, code: [...I.get(0), ...I.get(1), ...I.i32(3), ...I.shru, ...I.anew(A64), ...I.tset(0),
      ...I.get(0), ...I.tget(0), ...I.i32(0), ...I.i64c(0x0101010101010101n), ...I.get(1), ...I.i32(3), ...I.shru, ...I.afill(A64)] },
    // 12 put_v128x4, 13 get_v128x4: the v128 loops unrolled four times
    { type: 3, locals: L(A128), code: toArr(1, A128, 16, 4, I.v128load, 4) },
    { type: 3, locals: L(A128), code: fromArr(1, A128, 16, 4, I.v128store, I.aget, 4) },
  ];
  // functions get indices after the one import (index 0), so exported function k is k + 1
  const names = ['put_i64', 'get_i64', 'put_v128', 'get_v128', 'put_i8', 'get_i8', 'mm', 'js', 'alloc', 'free', 'acopy', 'alloc64', 'put_v128x4', 'get_v128x4'];
  const bytes = module({
    types, imports: [{ mod: 'js', name: 'copy', func: 5 }],
    funcs, tables: [{ ref: T.refnull(A64), limits: { min: 4096 } }, { ref: T.refnull(A128), limits: { min: 4096 } }, { ref: T.refnull(A8), limits: { min: 4096 } }],
    mems: [{ min: 64 }],
    exports: [...names.map((n, k) => ({ name: n, func: k + 1 })), { name: 'memory', mem: 0 }],
  });
  return new WebAssembly.Instance(new WebAssembly.Module(bytes), { js: { copy: jsImports.copy } }).exports;
}

exps.copy = async ({ sizes = [64, 4096, MiB], batches = 15, budgetMs = 20 }) => {
  const bufs = [];
  let u8 = null;
  // The JavaScript side of the "ArrayBuffer per file" option: copy n bytes of buffer `slot`
  // at off into wasm memory at ptr. (A real kernel would also need the other direction.)
  const ex = copyModule({ copy: (slot, off, ptr, n) => { u8.set(new Uint8Array(bufs[slot], off, n), ptr); } });
  u8 = new Uint8Array(ex.memory.buffer);
  const out = [];
  for (const n of sizes) {
    ex.alloc(0, n); ex.alloc(1, n);
    bufs[0] = new ArrayBuffer(n);
    const kinds = { mm: ex.mm, js: ex.js, put_i64: ex.put_i64, get_i64: ex.get_i64, put_v128: ex.put_v128, get_v128: ex.get_v128, put_v128x4: ex.put_v128x4, get_v128x4: ex.get_v128x4, put_i8: ex.put_i8, get_i8: ex.get_i8 };
    const row = { bytes: n };
    for (const [k, f] of Object.entries(kinds)) {
      // calibrate iterations so that one batch takes about budgetMs
      let iters = 1, t;
      for (;;) { const t0 = performance.now(); f(0, 0, 0, n, iters); t = performance.now() - t0; if (t > budgetMs / 4 || iters > 1e8) break; iters *= 4; }
      iters = Math.max(1, Math.round(iters * budgetMs / Math.max(t, 0.01)));
      const per = [];
      for (let b = 0; b < batches; b++) { const t0 = performance.now(); f(0, 0, 0, n, iters); per.push((performance.now() - t0) * 1e6 / iters); }
      row[k] = { bestNs: r3(best(per)), medNs: r3(med(per)), firstNs: r3(per[0]) };
    }
    { // array.copy between two i64 arrays of n bytes
      const f = (it) => ex.acopy(0, 1, n, it);
      let iters = 1, t;
      for (;;) { const t0 = performance.now(); f(iters); t = performance.now() - t0; if (t > budgetMs / 4 || iters > 1e8) break; iters *= 4; }
      iters = Math.max(1, Math.round(iters * budgetMs / Math.max(t, 0.01)));
      const per = [];
      for (let b = 0; b < batches; b++) { const t0 = performance.now(); f(iters); per.push((performance.now() - t0) * 1e6 / iters); }
      row.acopy = { bestNs: r3(best(per)), medNs: r3(med(per)) };
    }
    out.push(row);
    ex.free(0); ex.free(1);
  }
  return out;
};

// When does the engine give back the memory of dropped GC arrays (or of a dropped wasm
// memory, or of dropped ArrayBuffers)? Allocate `mb` MiB as `what`, write all of it, drop it,
// then read PSS/RSS every 500 ms for `waitMs` while doing `activity`, then force a collection.
// what: 'arrays' (1 MiB i64 GC arrays), 'memory' (one wasm memory), 'buffers' (1 MiB ArrayBuffers)
// activity: 'idle' | 'js' (allocate about 20 MB/s of short-lived JS objects) | 'arrays' (allocate
// and drop 1 MiB GC arrays at 10 per 500 ms) | 'memories' (create, write 16 MiB, drop a wasm memory every 500 ms)
function fillHold(hold, what, mb) {
  if (what === 'memory') { const m = new WebAssembly.Memory({ initial: mb * 16 }); new Uint8Array(m.buffer).fill(1); hold.push(m); }
  else if (what === 'buffers') for (let i = 0; i < mb; i++) hold.push(new Uint8Array(MiB).fill(1));
}
function nudge(mb) { const t = performance.now(); new WebAssembly.Memory({ initial: mb * 16 }); return performance.now() - t; }
exps.release = async ({ what = 'arrays', mb = 256, waitMs = 10000, activity = 'idle', nudgeMb = 1024 }, { gc, pss }) => {
  const nudges = [];
  const ex = copyModule({ copy: () => {} });
  await gc();
  const base = await pss();
  const hold = [];
  const t0 = performance.now();
  if (what === 'arrays') for (let i = 0; i < mb; i++) ex.alloc64(100 + i, MiB);
  else fillHold(hold, what, mb); // in a separate function: a suspended async function keeps stale registers alive
  const allocMs = performance.now() - t0;
  const held = await pss();
  if (what === 'arrays') for (let i = 0; i < mb; i++) ex.free(100 + i);
  hold.length = 0;
  const series = [];
  const tEnd = performance.now() + waitMs;
  let junk = null;
  while (performance.now() < tEnd) {
    if (activity === 'js') { for (let i = 0; i < 20; i++) { junk = new Array(50000).fill({ a: i }); } }
    if (activity === 'arrays') for (let i = 0; i < 10; i++) { ex.alloc64(3000, MiB); ex.free(3000); }
    if (activity === 'memories') fillHold([], 'memory', 16);
    if (activity === 'nudge') nudges.push(nudge(nudgeMb)); // an untouched memory: costs no RAM, may count as external memory
    await sleep(500);
    series.push(Math.round(((await pss()) - base) / 1024));
  }
  junk = null;
  const gcms = await gc();
  const afterGc = [];
  for (const wait of [0, 250, 750, 1000]) { await sleep(wait); afterGc.push(Math.round(((await pss()) - base) / 1024)); }
  return { what, mb, activity, allocMs: r3(allocMs), heldMiB: Math.round((held - base) / 1024), everyHalfSecondMiB: series, forcedGcMs: r3(gcms), afterGcMiB_at_0_250_1000_2000ms: afterGc, nudgeMs: nudges.map(r3) };
};

// Repeated migrations without forced collection: make a written memory of `mb` MiB, drop it,
// `rounds` times, `gapMs` apart. Does memory stay bounded? (V8 counts wasm memory as external
// memory and starts collections when it grows; this measures whether that is enough.)
exps.churnbig = async ({ mb = 64, rounds = 20, gapMs = 200 }, { gc, pss }) => {
  await gc();
  const base = await pss();
  const series = [];
  for (let i = 0; i < rounds; i++) {
    fillHold([], 'memory', mb);
    await sleep(gapMs);
    series.push(Math.round(((await pss()) - base) / 1024));
  }
  await gc();
  return { mb, rounds, gapMs, liveMiBAfterEachRound: series, afterGcMiB: Math.round(((await pss()) - base) / 1024) };
};

// A collection nudge: after dropping a written memory of `mb` MiB, create one untouched memory of
// `nudgeMb` MiB (dropped at once) and watch PSS. Also measure the longest gap between event-loop
// ticks (MessageChannel ping-pong) for 1.5 s, which shows any main-thread pause the collection causes.
exps.nudge = async ({ mb = 256, nudgeMb = 1024, rounds = 1 }, { gc, pss }) => {
  await gc();
  await sleep(300);
  const base = await pss();
  const out = [];
  for (let r = 0; r < rounds; r++) {
    fillHold([], 'memory', mb);
    await sleep(300);
    const held = Math.round(((await pss()) - base) / 1024);
    // event-loop gap monitor
    const ch = new MessageChannel();
    let last = performance.now(), maxGap = 0, running = true, ticks = 0;
    ch.port1.onmessage = () => { const t = performance.now(); maxGap = Math.max(maxGap, t - last); last = t; ticks++; if (running) ch.port2.postMessage(0); };
    ch.port2.postMessage(0);
    await sleep(200);
    const gapBefore = maxGap; maxGap = 0;
    const t0 = performance.now();
    const nudgeMs = nudgeMb ? nudge(nudgeMb) : 0;
    const series = [];
    for (const at of [0, 50, 100, 250, 500, 1000, 1500]) { while (performance.now() - t0 < at) await sleep(10); series.push([at, Math.round(((await pss()) - base) / 1024)]); }
    running = false; ch.port1.close();
    out.push({ heldMiB: held, nudgeMs: r3(nudgeMs), maxLoopGapBeforeMs: r3(gapBefore), maxLoopGapAfterMs: r3(maxGap), ticks, pssMiBAtMs: series });
    await gc();
  }
  return { mb, nudgeMb, out };
};

// ---- B. Pre-copy migration: how long is the final pause if the new memory is made and filled early? ----
// Module importing the old memory "s" (0) and the new memory "d" (1), like host.mjs's ZCOPY:
//   copy(at, n)      memory.copy d[at..] <- s[at..]
//   fill(at, n)      memory.fill d[at..] with 0 (touches the pages: the OS commits them)
//   cmpcopy(at, n)   for each 4 KiB page, compare s and d (v128) and copy the page if it differs; returns pages copied
let pcMod = null;
function precopyModule() {
  if (pcMod) return pcMod;
  const types = [{ params: [T.i32, T.i32], results: [] }, { params: [T.i32, T.i32], results: [T.i32] }];
  // cmpcopy locals: 2 end, 3 p, 4 q, 5 count, 6 acc(v128)
  const cmp = [
    ...I.get(0), ...I.get(1), ...I.add, ...I.set(2),
    ...I.get(0), ...I.set(3),
    ...I.block, ...I.loop,
    ...I.get(3), ...I.get(2), ...I.geu, ...I.brif(1),
    // q = p; acc = 0; for 4096 bytes in steps of 64: acc |= (s[q..] ^ d[q..]) x4
    ...I.get(3), ...I.set(4),
    0xfd, 0x0c, ...new Array(16).fill(0), ...I.set(6), // v128.const 0
    ...I.block, ...I.loop,
    ...[0, 16, 32, 48].flatMap((o) => [...I.get(6), ...I.get(4), ...I.v128load(o, 0), ...I.get(4), ...I.v128load(o, 1), ...I.v128xor, ...I.v128or, ...I.set(6)]),
    ...I.get(4), ...I.i32(64), ...I.add, ...I.tee(4),
    ...I.get(3), ...I.i32(4096), ...I.add, ...I.ltu, ...I.brif(0),
    ...I.end, ...I.end,
    ...I.get(6), ...I.v128anytrue, ...I.if_,
    ...I.get(3), ...I.get(3), ...I.i32(4096), ...I.memcopy(1, 0),
    ...I.get(5), ...I.i32(1), ...I.add, ...I.set(5),
    ...I.end,
    ...I.get(3), ...I.i32(4096), ...I.add, ...I.set(3), ...I.br(0),
    ...I.end, ...I.end,
    ...I.get(5),
  ];
  const bytes = module({
    types,
    imports: [{ mod: 's', name: 'mem', mem: { min: 0 } }, { mod: 'd', name: 'mem', mem: { min: 0 } }],
    funcs: [
      { type: 0, code: [...I.get(0), ...I.get(0), ...I.get(1), ...I.memcopy(1, 0)] },
      { type: 0, code: [...I.get(0), ...I.i32(0), ...I.get(1), ...I.memfill(1)] },
      { type: 1, locals: [[4, T.i32], [1, T.v128]], code: cmp },
    ],
    exports: [{ name: 'copy', func: 0 }, { name: 'fill', func: 1 }, { name: 'cmpcopy', func: 2 }],
  });
  pcMod = new WebAssembly.Module(bytes);
  return pcMod;
}
const timed = (f) => { const t = performance.now(); const r = f(); return [performance.now() - t, r]; };
function makeSource(live) {
  const bytes = live * MiB;
  const S = new WebAssembly.Memory({ initial: live * 16 + 16 });
  const s8 = new Uint8Array(S.buffer);
  for (let i = 0; i < bytes; i += 4096) s8.fill((i >> 12) & 255 | 1, i, i + 4096); // every page written, distinct contents
  return S;
}
const mkPc = (S, D) => new WebAssembly.Instance(precopyModule(), { s: { mem: S }, d: { mem: D } }).exports;
// 1. today: a fresh memory, one copy of everything (the whole pause)
function coldRound(S, live) {
  const D = new WebAssembly.Memory({ initial: live * 16 + 16 });
  return r3(timed(() => mkPc(S, D).copy(0, live * MiB))[0]);
}
// 2. pre-fault in slices, pre-copy in slices, change dirtyPct of the pages, then the final passes
function warmRound(S, live, sliceMiB, dirtyPct) {
  const bytes = live * MiB, res = {};
  const D = new WebAssembly.Memory({ initial: live * 16 + 16 });
  const e = mkPc(S, D), s8 = new Uint8Array(S.buffer);
  const slice = sliceMiB * MiB, fillT = [], copyT = [];
  for (let a = 0; a < bytes; a += slice) fillT.push(timed(() => e.fill(a, Math.min(slice, bytes - a)))[0]);
  for (let a = 0; a < bytes; a += slice) copyT.push(timed(() => e.copy(a, Math.min(slice, bytes - a)))[0]);
  const st = (v) => ({ best: r3(best(v)), med: r3(med(v)), worst: r3(Math.max(...v)), total: r3(v.reduce((x, y) => x + y, 0)) });
  res.prefaultSliceMs = st(fillT); res.precopySliceMs = st(copyT);
  const pages = bytes / 4096, nd = Math.round(pages * dirtyPct / 100);
  for (let k = 0; k < nd; k++) { const p = Math.floor(Math.random() * pages) * 4096; s8[p + 17] ^= 0x5a; }
  const [cmpMs, copied] = timed(() => e.cmpcopy(0, bytes));
  res.finalCompareCopyMs = r3(cmpMs); res.pagesCopiedByCompare = copied; res.pagesDirtied = nd;
  res.finalFullCopyWarmMs = r3(timed(() => e.copy(0, bytes))[0]);
  res.finalCompareCleanMs = r3(timed(() => e.cmpcopy(0, bytes))[0]); // nothing changed since: pure compare cost
  return res;
}
exps.precopy = async ({ live = 64, sliceMiB = 1, dirtyPct = 1, rounds = 3 }, { gc }) => {
  const out = [];
  let S = makeSource(live);
  for (let r = 0; r < rounds; r++) {
    await gc();
    const cold = coldRound(S, live);
    await gc();
    out.push({ coldCopyMs: cold, ...warmRound(S, live, sliceMiB, dirtyPct) });
  }
  S = null;
  await gc();
  const pick = (k) => out.map((o) => o[k]);
  return { live, sliceMiB, dirtyPct, coldCopyMs: pick('coldCopyMs'), finalFullCopyWarmMs: pick('finalFullCopyWarmMs'), finalCompareCopyMs: pick('finalCompareCopyMs'),
    finalCompareCleanMs: pick('finalCompareCleanMs'), pagesCopiedByCompare: pick('pagesCopiedByCompare'), pagesDirtied: pick('pagesDirtied'),
    prefaultSliceMs: out[out.length - 1].prefaultSliceMs, precopySliceMs: out[out.length - 1].precopySliceMs };
};

export async function run(name, args, ctx) {
  if (!exps[name]) throw new Error('no experiment ' + name + '; have ' + Object.keys(exps).join(' '));
  return exps[name](args, ctx);
}
export { exps, sleep, MiB, best, med, r3 };
