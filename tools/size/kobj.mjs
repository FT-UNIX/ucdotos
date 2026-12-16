// SPDX-License-Identifier: GPL-2.0-or-later
// What one kernel object costs, measured: boots /bin/kobj as init (bin/kobj.c), which makes
// N objects of one kind, and reads the kernel heap from outside at its three marks.
//   node --import ./tools/size/memhook.mjs tools/size/kobj.mjs --build=build-NAME WHAT N [BYTES]
//   WHAT: pipe file pty sock sockio proc wfile     (all: every kind with default counts)
import fs from 'node:fs';
import { boot } from '../../boot/host.mjs';
import { findImage, walk, touched } from './kmem.mjs';

const args = process.argv.slice(2);
const opt = (n, d) => { const a = args.find((x) => x.startsWith(`--${n}=`)); return a ? a.slice(n.length + 3) : d; };
const build = opt('build', 'build');
const pos = args.filter((a) => !a.startsWith('--'));
const fmt = (n) => Math.round(n).toLocaleString('en-US');
const kernel = fs.readFileSync(`${build}/kernel.wasm`), initrd = fs.readFileSync(`${build}/initrd.tar`);

async function run(what, n, bytes) {
  let sys, base, text = '';
  const snaps = {};
  const snap = () => {
    if (base === undefined) base = findImage(sys.memory, initrd) - 8;
    const h = walk(sys.memory, base);
    const procMem = [...globalThis.ucosMem.procs.values()].filter((p) => sys.procs.has(p.pid)).reduce((a, p) => a + p.memory.buffer.byteLength, 0);
    return { size: sys.memory.buffer.byteLength, used: h.used, free: h.free, nfree: h.nfree, largest: h.largestFree, touched: touched(sys.memory), nprocs: sys.procs.size, procMem };
  };
  await new Promise((done) => {
    boot({ kernel, initrd, cmdline: `init=/bin/kobj -- ${what} ${n} ${bytes || ''}`, screen: null,
      log: (s) => { text += s; const m = s.match(/KOBJ (\w+)( \d+)?/); if (m) { snaps[m[1]] = snap(); if (m[2]) snaps.count = +m[2]; } },
      onIdle: done }).then((s) => { sys = s; });
  });
  if (!snaps.before || !snaps.made || !snaps.closed) throw new Error('kobj did not finish: ' + text);
  const c = snaps.count, b = snaps.before, m = snaps.made, z = snaps.closed;
  console.log(`| ${what}${bytes ? ' ' + fmt(bytes) + ' bytes each' : ''} | ${c} | ${fmt(m.used - b.used)} | ${fmt((m.used - b.used) / c)} | ${fmt(m.size - b.size)} | ${fmt(m.touched - b.touched)} | ${fmt(z.used - b.used)} | ${fmt(z.size - b.size)} | ${fmt(z.free)} in ${z.nfree} (largest ${fmt(z.largest)}) |${what === 'proc' ? ' processes held ' + fmt((m.procMem - b.procMem) / c) + ' bytes of their own memory each |' : ''}`);
  return snaps;
}
console.log('| Object | Made | Kernel heap in use: change | per object | Kernel memory size: change | Pages holding data: change | Heap in use after closing all | Memory size after closing | Free in the heap after closing |\n|---|---|---|---|---|---|---|---|---|');
if (pos[0] === 'all') {
  for (const [w, n, b] of [['file', 16], ['pipe', 16], ['pty', 16], ['sock', 16], ['sockio', 16, 2097152], ['proc', 16], ['wfile', 1, 4096], ['wfile', 1, 1048576], ['wfile', 1, 5000000], ['wfile', 8, 1048576]]) await run(w, n, b);
} else await run(pos[0], +pos[1], +pos[2] || 0);
process.exit(0);
