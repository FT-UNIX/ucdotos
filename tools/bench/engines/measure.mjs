// SPDX-License-Identifier: GPL-2.0-or-later
// The measurement itself. The same file runs under Node, under Electron started as Node,
// and inside a Chromium page (prim.mjs loads it in each). It instantiates the modules
// built by build.sh, binds their imports in the shapes UC.OS uses, and times every row.
//
//   measure({ load, only, batchMs, batches, modes }) -> { rows: [...] }
//     load(name)  -> bytes of a built file (prim.wasm, prim-u.wasm, callee.wasm, tramp.wasm,
//                    shim.wasm, and optionally true.wasm: a real UC.OS program)
//     only        regular expression source: run only the rows whose name matches
//     modes       'main' (called from JavaScript on the main stack), 'jspi' (the same loop
//                 entered through WebAssembly.promising, as every UC.OS program is)
//
// Per row: cold = the very first call (baseline code, compiled lazily inside that call),
// then calls until the time is steady, then `batches` batches of about batchMs each
// (Chromium's clock ticks every 0.1 ms, so a batch is hundreds of ticks). All in ns per
// operation, except rows marked us.

import { buildShim } from './shims.mjs';

// ---- a module with two memories, hand-assembled as boot/host.mjs does for its shim:
// clang and wasm-ld cannot link a second memory. Functions take (n, len) and return i32.
function multiMemoryModule() {
  const leb = (v) => { const o = []; do { let b = v & 0x7f; v >>>= 7; if (v) b |= 0x80; o.push(b); } while (v); return o; };
  const str = (s) => [s.length, ...[...s].map((c) => c.charCodeAt(0))];
  const sec = (id, body) => [id, ...leb(body.length), ...body];
  const head = [0x02, 0x40, 0x03, 0x40, 0x20, 0x02, 0x20, 0x00, 0x4f, 0x0d, 0x01];          // block loop; if (i >= n) break
  const tail = [0x20, 0x02, 0x41, 0x01, 0x6a, 0x21, 0x02, 0x0c, 0x00, 0x0b, 0x0b, 0x20, 0x03, 0x0b]; // i++; continue; end end; return s
  const addr = [0x20, 0x02, 0x41, 0x02, 0x74, 0x41, 0xfc, 0xff, 0x00, 0x71];                 // (i << 2) & 0x3ffc
  const memarg = (m) => (m ? [0x42, m, 0x80, 0x80, 0x04] : [0x02, 0x80, 0x80, 0x04]);        // align 4, offset 65536
  const k64k = [0x41, 0x80, 0x80, 0x04], k128k = [0x41, 0x80, 0x80, 0x08];                   // i32.const 65536, 131072
  const fns = {
    load0: [0x20, 0x03, ...addr, 0x28, ...memarg(0), 0x6a, 0x21, 0x03],
    load1: [0x20, 0x03, ...addr, 0x28, ...memarg(1), 0x6a, 0x21, 0x03],
    store0: [...addr, 0x20, 0x02, 0x36, ...memarg(0)],
    store1: [...addr, 0x20, 0x02, 0x36, ...memarg(1)],
    size1: [0x20, 0x03, 0x3f, 0x01, 0x6a, 0x21, 0x03],
    copy00: [...k64k, ...k128k, 0x20, 0x01, 0xfc, 0x0a, 0x00, 0x00],                       // memory.copy within memory 0
    copy10: [...k64k, ...k128k, 0x20, 0x01, 0xfc, 0x0a, 0x01, 0x00],                       // memory 1 <- memory 0
    copy01: [...k64k, ...k128k, 0x20, 0x01, 0xfc, 0x0a, 0x00, 0x01],                       // memory 0 <- memory 1
    copy11: [...k64k, ...k128k, 0x20, 0x01, 0xfc, 0x0a, 0x01, 0x01],
    fill0: [...k64k, 0x20, 0x02, 0x20, 0x01, 0xfc, 0x0b, 0x00],
    fill1: [...k64k, 0x20, 0x02, 0x20, 0x01, 0xfc, 0x0b, 0x01],
  };
  const names = Object.keys(fns);
  const bodies = names.map((n) => { const b = [0x01, 0x02, 0x7f, ...head, ...fns[n], ...tail]; return [...leb(b.length), ...b]; });
  return new Uint8Array([
    0x00, 0x61, 0x73, 0x6d, 0x01, 0x00, 0x00, 0x00,
    ...sec(1, [0x01, 0x60, 0x02, 0x7f, 0x7f, 0x01, 0x7f]),
    ...sec(3, [names.length, ...names.map(() => 0)]),
    ...sec(5, [0x02, 0x00, 0x12, 0x00, 0x12]),                                                // two memories of 18 pages
    ...sec(7, [names.length, ...names.flatMap((n, i) => [...str(n), 0x00, i])]),
    ...sec(10, [names.length, ...bodies.flat()]),
  ]);
}

export async function measure({ load, only = '', batchMs = 30, batches = 5, modes = ['main', 'jspi'] }) {
  const want = new RegExp(only);
  const now = () => performance.now();
  const bytes = async (name) => new Uint8Array(await load(name));
  const compile = async (name) => WebAssembly.compile(await bytes(name));
  const [primMod, primUMod, primNojtMod, calleeMod, trampMod, shimMod] = await Promise.all(['prim.wasm', 'prim-u.wasm', 'prim-nojt.wasm', 'callee.wasm', 'tramp.wasm', 'shim.wasm'].map(compile));
  let trueBytes = null;
  try { trueBytes = await bytes('true.wasm'); } catch { /* optional */ }
  const mmMod = await WebAssembly.compile(multiMemoryModule());
  const inst = (mod, imports = {}) => new WebAssembly.Instance(mod, imports).exports;
  const callee = inst(calleeMod);
  const pid = new WebAssembly.Global({ value: 'i32', mutable: false }, 1);
  const tramp = inst(trampMod, { k: { sys: callee.sys }, p: { pid } });
  const wasmX = { f2: callee.f2, sys7: tramp.c, sys8: callee.sys, now: callee.one, block: callee.nop };
  const prim = (x, mod = primMod) => inst(mod, { x: { ...wasmX, ...x } });
  const P = prim({}), PU = prim({}, primUMod), PN = prim({}, primNojtMod);
  const mm = inst(mmMod);
  // the copy shim between P's memory (the "kernel" side) and a separate 18-page memory
  const umem = new WebAssembly.Memory({ initial: 18 });
  const shim = inst(shimMod, { k: { mem: P.memory }, p: { mem: umem } });
  const table = P.__indirect_function_table;
  const slot = table.grow(4);
  table.set(slot, shim.i); table.set(slot + 1, shim.o); table.set(slot + 2, shim.s); table.set(slot + 3, callee.f2);
  P.shim_set(slot);
  // experimental shims (shims.mjs), each on its own instance of prim so that rows do not share call sites
  const withShim = (o) => {
    const Q = prim({}), t = Q.__indirect_function_table, sl = t.grow(3);
    const x = inst(new WebAssembly.Module(buildShim(o)), { k: { mem: Q.memory }, p: { mem: umem } });
    t.set(sl, x.i); t.set(sl + 1, x.o); t.set(sl + 2, x.s);
    if (o.check) Q.shim2_set(sl); else Q.shim_set(sl);
    return Q;
  };
  const Qloop = withShim({ loop: true }), Qchk = withShim({ check: true }), Qboth = withShim({ check: true, loop: true });
  const resolved = Promise.resolve();

  const rows = [];
  const W = (name, fn, args = [], o = {}) => rows.push({ name, fn, args, per: o.per || 1, cold: o.cold || 100000, modes: o.modes || modes });
  W('loop: xorshift32, 6 integer ops', P.t_loop);
  W('64-bit shifts, xor, multiply, rotate', P.t_i64);
  W('64-bit divide, unsigned + signed', P.t_i64div);
  W('load i32, memory 0', P.t_load32);
  W('store i32, memory 0', P.t_store32);
  W('load i32, address from the last load', P.t_load_chain);
  W('load byte + store byte', P.t_byte_copy);
  W('load i32, memory 0 (hand-assembled)', mm.load0, [0]);
  W('load i32, memory 1', mm.load1, [0]);
  W('store i32, memory 0 (hand-assembled)', mm.store0, [0]);
  W('store i32, memory 1', mm.store1, [0]);
  W('memory.size, memory 1', mm.size1, [0]);
  W('call, same instance (small callee)', P.t_call);
  W('call, recursive fib(15) and fib(16), per call', P.t_fib, [], { per: 2583, cold: 100 });
  W('call, recursive fib(23) and fib(24), per call', P.t_fibdeep, [], { per: 121392, cold: 2 });
  W('call_indirect, 4 targets in turn', P.t_call_indirect);
  W('call_indirect, 1 target', P.t_call_indirect1);
  W('call into another instance (import)', P.t_import);
  W('call into another instance, 8 arguments', P.t_sys8);
  W('call through the trampoline (2 instances)', P.t_sys7);
  W('call_indirect into another instance', P.t_table_f2, [slot + 3]);
  {
    const C = prim({ now: performance.now.bind(performance) });
    W('trampoline call, instance with a JavaScript clock import (not called)', C.t_sys7);
    W('trampoline call + the clock import on every 256th call', C.t_sys7_clock);
  }
  for (const len of [16, 64, 4096]) W(`memcpy ${len} B, lib/mem.s (call + memory.copy)`, P.t_memcpy, [len], { cold: len > 64 ? 20000 : 100000 });
  for (const len of [16, 64, 4096]) W(`memset ${len} B, lib/mem.s (call + memory.fill)`, P.t_memset, [len], { cold: len > 64 ? 20000 : 100000 });
  for (const len of [8, 16, 64]) W(`memcpy ${len} B, lib/umem.s`, PU.t_memcpy, [len]);
  for (const len of [8, 16, 64]) W(`memset ${len} B, lib/umem.s`, PU.t_memset, [len]);
  for (const len of [16, 64, 256, 1024]) W(`copy ${len} B, loop of 8-byte loads and stores in C`, P.t_wcopy, [len], { cold: len > 64 ? 20000 : 100000 });
  for (const len of [16, 64, 256, 1024]) W(`fill ${len} B, loop of 8-byte stores in C`, P.t_wfill, [len], { cold: len > 64 ? 20000 : 100000 });
  for (const len of [256, 1024]) W(`memcpy ${len} B, lib/mem.s (call + memory.copy)`, P.t_memcpy, [len], { cold: 20000 });
  for (const len of [256, 1024]) W(`memset ${len} B, lib/mem.s (call + memory.fill)`, P.t_memset, [len], { cold: 20000 });
  W('copy 16 B, length known to clang', P.t_memcpy16c);
  for (const len of [16, 64, 4096]) W(`memory.copy ${len} B, memory 0 to 0, in the loop`, mm.copy00, [len], { cold: len > 64 ? 20000 : 100000 });
  for (const len of [16, 64, 4096]) W(`memory.copy ${len} B, memory 0 to 1, in the loop`, mm.copy10, [len], { cold: len > 64 ? 20000 : 100000 });
  for (const len of [64]) W(`memory.copy ${len} B, memory 1 to 0, in the loop`, mm.copy01, [len]);
  for (const len of [16, 64, 4096]) W(`memory.fill ${len} B, memory 0, in the loop`, mm.fill0, [len], { cold: len > 64 ? 20000 : 100000 });
  for (const len of [64]) W(`memory.fill ${len} B, memory 1, in the loop`, mm.fill1, [len]);
  W('shim s(): memory.size of the other memory', P.t_shim_size);
  for (const len of [16, 64, 4096]) W(`shim i(): copy ${len} B in from the other memory`, P.t_shim_in, [len], { cold: len > 64 ? 20000 : 100000 });
  W('shim o(): copy 64 B out to the other memory', P.t_shim_out, [64]);
  W('copy_to_user 64 B (s() + range check + o())', P.t_copy_to_user, [64]);
  for (const len of [16, 64, 256]) {
    W(`copy_to_user ${len} B, real shim (2 calls)`, P.t_copy_to_user, [len]);
    W(`copy_to_user ${len} B, shim with a load/store loop up to 64 B`, Qloop.t_copy_to_user, [len]);
    W(`copy_to_user ${len} B, range check inside the shim (1 call)`, Qchk.t_copy_to_user2, [len]);
    W(`copy_to_user ${len} B, check inside + load/store loop`, Qboth.t_copy_to_user2, [len]);
  }
  W('interpreter: br_table, registers in memory, per instruction', P.t_interp, [], { cold: 200000 });
  W('interpreter built with -fno-jump-tables, per instruction', PN.t_interp, [], { cold: 200000 });
  W('switch on a byte stream (br_table alone)', P.t_switch);
  W('switch built with -fno-jump-tables (compares)', PN.t_switch);
  W('call a JavaScript import: (a, b) => a', prim({ f2: (a, b) => a }).t_import, [], { cold: 20000 });
  W('call a JavaScript import: function () {} with no arguments used', prim({ now() { return 1; } }).t_now, [], { cold: 20000 });
  W('clock: performance.now.bind(performance)', prim({ now: performance.now.bind(performance) }).t_now, [], { cold: 20000 });
  W('clock: () => performance.now()', prim({ now: () => performance.now() }).t_now, [], { cold: 20000 });
  W('clock: Date.now', prim({ now: Date.now }).t_now, [], { cold: 20000 });
  if (typeof WebAssembly.Suspending === 'function') {
    W('JSPI: suspend + resume, import is async () => {}', prim({ block: new WebAssembly.Suspending(async () => {}) }).t_block, [], { cold: 2000, modes: ['jspi'] });
    W('JSPI: suspend + resume, import returns a resolved promise', prim({ block: new WebAssembly.Suspending(() => resolved) }).t_block, [], { cold: 2000, modes: ['jspi'] });
    W('JSPI: Suspending import that returns no promise', prim({ block: new WebAssembly.Suspending(() => 0) }).t_block, [], { cold: 2000, modes: ['jspi'] });
  }
  // rows done in JavaScript: fn(count) does the thing count times; microseconds each
  const J = (name, one) => rows.push({ name, js: true, fn: (n) => { for (let i = 0; i < n; i++) one(i); }, args: [], per: 1, cold: 20, modes: ['js'] });
  J('new WebAssembly.Memory, 18 pages (us)', () => new WebAssembly.Memory({ initial: 18 }));
  J('new WebAssembly.Memory, 1 page (us)', () => new WebAssembly.Memory({ initial: 1 }));
  J('new WebAssembly.Memory, 256 pages (us)', () => new WebAssembly.Memory({ initial: 256 }));
  J('instantiate the trampoline (us)', () => new WebAssembly.Instance(trampMod, { k: { sys: callee.sys }, p: { pid } }));
  J('instantiate the shim (us)', () => new WebAssembly.Instance(shimMod, { k: { mem: P.memory }, p: { mem: umem } }));
  J('instantiate callee.wasm: 3 functions, own 17-page memory (us)', () => new WebAssembly.Instance(calleeMod, {}));
  J('instantiate the two-memory module: 2 x 18 pages (us)', () => new WebAssembly.Instance(mmMod, {}));
  if (trueBytes) {
    const trueMod = await WebAssembly.compile(trueBytes);
    const imports = { host: { syscall: tramp.c, block: () => {} } };
    J('instantiate /bin/true (us)', () => new WebAssembly.Instance(trueMod, imports));
  }
  if (typeof WebAssembly.Suspending === 'function') {
    J('new WebAssembly.Suspending (us)', () => new WebAssembly.Suspending(async () => {}));
    J('WebAssembly.promising(export) (us)', () => WebAssembly.promising(callee.nop));
  }

  const out = [];
  for (const r of rows) {
    if (!want.test(r.name)) continue;
    let first = true;
    for (const mode of r.modes) {
      // run(n): one batch of n operations; returns elapsed milliseconds
      let run;
      if (mode === 'jspi') { const p = WebAssembly.promising(r.fn); run = async (n) => { const t0 = now(); await p(n, ...r.args); return now() - t0; }; }
      else run = async (n) => { const t0 = now(); r.fn(n, ...r.args); return now() - t0; };
      const scale = r.js ? 1e3 : 1e6;   // ms -> us or ns
      let n = r.cold, cold = null;
      let t = await run(n);
      if (first) cold = t * scale / (n * r.per);
      first = false;
      // warm up: at least 6 calls and 3 batch lengths of running, so optimised code is in place
      let spent = t, calls = 1;
      while (calls < 6 || spent < 3 * batchMs) {
        if (t < batchMs / 2) n = Math.min(n * 2, 2 ** 31 - 1);
        t = await run(n); spent += t; calls++;
      }
      if (t > 0) n = Math.max(1, Math.min(Math.round(n * batchMs / t), 2 ** 31 - 1));
      const v = [];
      for (let i = 0; i < batches; i++) v.push((await run(n)) * scale / (n * r.per));
      const s = [...v].sort((a, b) => a - b);
      out.push({ name: r.name, mode, unit: r.js ? 'us' : 'ns', n, cold, best: s[0], median: s[s.length >> 1], worst: s[s.length - 1] });
    }
  }
  return { rows: out };
}
