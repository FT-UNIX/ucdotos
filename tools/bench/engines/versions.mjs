// SPDX-License-Identifier: GPL-2.0-or-later
// Print what the two engines are: versions, and facts a page can observe about its engine.
//
//   TMPDIR=$PWD/build-tmp node tools/bench/engines/versions.mjs [--flags='--js-flags=...']
import os from 'node:os';
import { withChromium } from './chrome.mjs';

const args = process.argv.slice(2);
const extra = args.filter((a) => a.startsWith('--flags=')).map((a) => a.slice(8));

// Facts visible from inside: evaluated the same way in both.
const probe = `(async () => {
  const out = {};
  out.userAgent = typeof navigator === 'object' ? navigator.userAgent : 'node';
  out.crossOriginIsolated = typeof crossOriginIsolated === 'boolean' ? crossOriginIsolated : null;
  out.hardwareConcurrency = typeof navigator === 'object' ? navigator.hardwareConcurrency : null;
  out.jspi = typeof WebAssembly.Suspending === 'function';
  // smallest step of performance.now() seen in 2 ms
  let min = Infinity, last = performance.now(); const end = last + 20;
  for (;;) { const t = performance.now(); if (t > last) { if (t - last < min) min = t - last; last = t; } if (t > end) break; }
  out.clockStepMs = min;
  // largest wasm memory that can be created (pages), probing downward
  for (const pages of [65536, 32768, 16384]) { try { new WebAssembly.Memory({ initial: 1, maximum: pages }); out.maxPagesDeclared = pages; break; } catch { /* next */ } }
  return out;
})()`;

console.log('machine:', os.cpus()[0].model, '/', os.cpus().length, 'threads / load', os.loadavg()[0].toFixed(2));
console.log('node:', process.version, 'v8', process.versions.v8);
console.log('node probe:', JSON.stringify(await eval(probe)));
await withChromium({ flags: extra }, async (page) => {
  console.log('chromium:', page.version.product, 'v8', page.version.jsVersion);
  console.log('chromium probe:', JSON.stringify(await page.eval(probe)));
});
process.exit(0);
