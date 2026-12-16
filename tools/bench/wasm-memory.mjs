// SPDX-License-Identifier: GPL-2.0-or-later
// What a WebAssembly memory costs the machine, measured from the outside (resident memory,
// /proc/self/status), under Node. The facts behind docs/syscalls/memory.md section 3.
//   node --expose-gc tools/bench/wasm-memory.mjs
// Linux only (reads /proc). Chromium uses the same engine; it was not measured there.
import fs from 'node:fs';
import { SHIM, ZCOPY } from '../../boot/host.mjs';

if (typeof globalThis.gc !== 'function') { console.error('run with node --expose-gc'); process.exit(2); }
const rss = () => +/VmRSS:\s+(\d+)/.exec(fs.readFileSync('/proc/self/status', 'utf8'))[1] / 1024;
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const gc = async () => { for (let i = 0; i < 4; i++) { globalThis.gc(); await sleep(20); } };
const MiB = 1 << 20, PAGE = 65536;
const touch = (u8, from, to) => { for (let i = from; i < to; i += 4096) u8[i] = 1; };

// (module (memory (export "m") 1 65536) (func (export "f") (param i32 i32)
//   local.get 0 i32.const 0 local.get 1 memory.fill))
const fillMod = new WebAssembly.Module(new Uint8Array([0, 97, 115, 109, 1, 0, 0, 0, 1, 6, 1, 96, 2, 127, 127, 0, 3, 2, 1, 0,
  5, 6, 1, 1, 1, 128, 128, 4, 7, 9, 2, 1, 109, 2, 0, 1, 102, 0, 0, 10, 13, 1, 11, 0, 32, 0, 65, 0, 32, 1, 252, 11, 0, 11]));
// (module (import "s" "mem" (memory 0)) (import "d" "mem" (memory 0)) (func (export "c") (param i32)
//   i32.const 0 i32.const 0 local.get 0 memory.copy 1 0)): one plain copy of all of memory, what
//   the clone primitive did before it skipped zero pages (ZCOPY in boot/host.mjs, since #40)
const copyMod = new WebAssembly.Module(new Uint8Array([0, 97, 115, 109, 1, 0, 0, 0, 1, 5, 1, 96, 1, 127, 0,
  2, 19, 2, 1, 115, 3, 109, 101, 109, 2, 0, 0, 1, 100, 3, 109, 101, 109, 2, 0, 0, 3, 2, 1, 0, 7, 5, 1, 1, 99, 0, 0,
  10, 14, 1, 12, 0, 65, 0, 65, 0, 32, 0, 252, 10, 1, 0, 11]));

console.log('1. Resident memory of one wasm memory');
await gc();
let base = rss();
const line = (s) => console.log(`   ${s.padEnd(56)} +${(rss() - base).toFixed(1)} MiB`);
let m = new WebAssembly.Memory({ initial: 1, maximum: 65536 });
m.grow(256 * MiB / PAGE - 1); line('grown to 256 MiB, never touched');
let u8 = new Uint8Array(m.buffer);
touch(u8, 0, 128 * MiB); line('first 128 MiB touched (one byte per 4 KiB)');
u8.fill(0, 0, 128 * MiB); line('those 128 MiB written back to zero');
u8 = null; m = null;
await gc(); line('memory dropped, then garbage collection');

console.log('2. memory.fill (best of 5, on pages already touched)');
const { m: fm, f } = new WebAssembly.Instance(fillMod).exports;
fm.grow(288 * MiB / PAGE - 1);
const fu = new Uint8Array(fm.buffer);
touch(fu, 0, 256 * MiB);
f(0, 16 * MiB); f(0, 16 * MiB);
for (const size of [64 << 10, MiB, 16 * MiB, 64 * MiB]) {
  let best = 1e9;
  for (let r = 0; r < 5; r++) { fu.fill(1, 32 * MiB, 32 * MiB + size); const t = performance.now(); f(32 * MiB, size); best = Math.min(best, performance.now() - t); }
  console.log(`   ${String(size >> 10).padStart(6)} KiB: ${(best * 1e3).toFixed(1).padStart(7)} us, ${(size / best / 1e6).toFixed(1)} GB/s`);
}
base = rss(); f(256 * MiB, 32 * MiB);
console.log(`   zero-filling 32 MiB that were never touched:             +${(rss() - base).toFixed(1)} MiB`);

console.log('3. Copying a memory of 256 MiB with 8 MiB touched into a fresh one');
const src = new WebAssembly.Memory({ initial: 4096, maximum: 65536 });
const su = new Uint8Array(src.buffer);
touch(su, 0, 8 * MiB);
const zcopyMod = new WebAssembly.Module(ZCOPY);
for (const how of ['zcopy', 'plain', 'live']) {
  const dst = new WebAssembly.Memory({ initial: 4096, maximum: 65536 });
  base = rss();
  const t = performance.now();
  if (how === 'zcopy') new WebAssembly.Instance(zcopyMod, { s: { mem: src }, d: { mem: dst } }).exports.c(256 * MiB);
  else if (how === 'plain') new WebAssembly.Instance(copyMod, { s: { mem: src }, d: { mem: dst } }).exports.c(256 * MiB);
  else new Uint8Array(dst.buffer).set(su.subarray(0, 8 * MiB));
  const label = { zcopy: 'skipping zero pages (as pclone does)', plain: 'one plain memory.copy of all', live: 'only the 8 MiB touched' }[how];
  console.log(`   ${label.padEnd(38)} ${(performance.now() - t).toFixed(1).padStart(6)} ms, +${(rss() - base).toFixed(1)} MiB`);
}

console.log('4. memory.grow');
const g = new WebAssembly.Memory({ initial: 1, maximum: 65536 });
let t = performance.now();
for (let k = 0; k < 4096; k++) g.grow(1);
console.log(`   one page at a time:    ${((performance.now() - t) * 1e3 / 4096).toFixed(2)} us per call`);
t = performance.now(); g.grow(4096);
console.log(`   4096 pages at once:    ${((performance.now() - t) * 1e3).toFixed(1)} us`);

console.log('5. MADV_DONTNEED: the copy shim\'s z() (scan, then zero only non-zero 4 KiB pages) against memory.fill');
{
  const k = new WebAssembly.Memory({ initial: 1 });
  const pm = new WebAssembly.Memory({ initial: 1, maximum: 65536 });
  pm.grow(600 * MiB / PAGE - 1);
  const { z } = new WebAssembly.Instance(new WebAssembly.Module(SHIM), { k: { mem: k }, p: { mem: pm } }).exports;
  const { f: fill2 } = new WebAssembly.Instance(new WebAssembly.Module(new Uint8Array([0, 97, 115, 109, 1, 0, 0, 0, 1, 6, 1, 96, 2, 127, 127, 0,
    2, 10, 1, 1, 112, 3, 109, 101, 109, 2, 0, 0, 3, 2, 1, 0, 7, 5, 1, 1, 102, 0, 0, 10, 13, 1, 11, 0, 32, 0, 65, 0, 32, 1, 252, 11, 0, 11])),
  { p: { mem: pm } }).exports; // (import "p" "mem" (memory 0)) f(a, n) = memory.fill a, 0, n
  const pu = new Uint8Array(pm.buffer);
  base = rss(); let t = performance.now(); z(64 * MiB, 256 * MiB);
  console.log(`   z() over 256 MiB never touched:       ${(performance.now() - t).toFixed(1).padStart(6)} ms, +${(rss() - base).toFixed(1)} MiB`);
  base = rss(); t = performance.now(); fill2(320 * MiB, 256 * MiB);
  console.log(`   memory.fill over 256 MiB never touched: ${(performance.now() - t).toFixed(1).padStart(6)} ms, +${(rss() - base).toFixed(1)} MiB`);
  for (const size of [64 << 10, MiB, 16 * MiB]) {
    let bz = 1e9, bd = 1e9, bf = 1e9;
    for (let r = 0; r < 7; r++) {
      t = performance.now(); z(320 * MiB, size); bz = Math.min(bz, performance.now() - t);
      pu.fill(7, 320 * MiB, 320 * MiB + size); t = performance.now(); z(320 * MiB, size); bd = Math.min(bd, performance.now() - t);
      pu.fill(7, 320 * MiB, 320 * MiB + size); t = performance.now(); fill2(320 * MiB, size); bf = Math.min(bf, performance.now() - t);
    }
    console.log(`   ${String(size >> 10).padStart(6)} KiB, best of 7: z() on zeros ${(bz * 1e3).toFixed(1)} us, z() on data ${(bd * 1e3).toFixed(1)} us, memory.fill ${(bf * 1e3).toFixed(1)} us`);
  }
}
