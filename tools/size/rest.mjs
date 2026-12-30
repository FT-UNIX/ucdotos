// SPDX-License-Identifier: GPL-2.0-or-later
// Memory at rest: boots the desktop headless under Node and prints, for the kernel and for
// every process, how big its memory is and what is in it.
//   node --import ./tools/size/memhook.mjs tools/shot.mjs --build=build-NAME --quiet \
//        --script=tools/size/rest.mjs [--terms=N] [--theme] [--blocks] [--map=build-tmp/build-map.log] [--json=FILE]
// --terms=N opens N more terminals first (Alt+Enter); --theme switches to the other theme (Alt+t).
// --map is the output of a build made with ULDFLAGS+=-Wl,--print-map: it gives each
// program's static data size, which is where its heap starts.
import fs from 'node:fs';
import { parse } from './wasm.mjs';
import { findImage, walk, touched, sha } from './kmem.mjs';

const args = process.argv.slice(2);
const opt = (n, d) => { const a = args.find((x) => x.startsWith(`--${n}=`)); return a ? a.slice(n.length + 3) : d; };
const build = opt('build', 'build');
const fmt = (n) => Math.round(n).toLocaleString('en-US');
const KiB = (n) => (n / 1024).toFixed(0);

function heapBases(mapPath) { // program name -> address of the end of .bss (its heap starts there, rounded up to 16)
  const out = new Map();
  if (!mapPath || !fs.existsSync(mapPath)) return out;
  let name = null, end = 0;
  for (const line of fs.readFileSync(mapPath, 'utf8').split('\n')) {
    const l = line.match(/^\s+LINK\s+(\S+)/);
    if (l) { name = l[1]; end = 0; continue; }
    const m = line.match(/^\s*([0-9a-f]+)\s+[0-9a-f]+\s+([0-9a-f]+) \.(rodata|data|bss)$/);
    if (m && name) { end = Math.max(end, parseInt(m[1], 16) + parseInt(m[2], 16)); out.set(name, end); }
  }
  return out;
}

export async function report(t, label) {
  const M = globalThis.ucosMem;
  if (!M) throw new Error('run with: node --import ./tools/size/memhook.mjs tools/shot.mjs ...');
  const image = fs.readFileSync(`${build}/initrd.tar`);
  const names = new Map();
  for (const f of fs.readdirSync(`${build}/root/bin`)) names.set(sha(fs.readFileSync(`${build}/root/bin/${f}`)), f);
  const bases = heapBases(opt('map', 'build-tmp/build-map.log'));
  const res = { label, kernel: {}, procs: [] };

  // ---- kernel ----
  const km = t.sys.memory, imgAt = findImage(km, image), h = walk(km, imgAt - 8);
  const f = t.sys.frame(), fbBytes = f.width * f.height * 4;
  const cls = new Map();
  const add = (k, b) => { const c = cls.get(k) || { n: 0, bytes: 0, touched: 0 }; c.n++; c.bytes += b.size; c.touched += touched(km, b.at, b.at + b.size); cls.set(k, c); };
  for (const b of h.blocks) {
    if (!b.used) { add('free blocks', b); continue; }
    const pay = b.size - 8;
    if (b.at === imgAt - 8) add('boot image (initrd.tar, kept for ever)', b);
    else if (b.at + 8 === f.addr) add(`framebuffer ${f.width}x${f.height}`, b);
    else if (pay >= 512 * 1024 && pay < 512 * 1024 + 16) add('socket buffers (512 KiB each)', b);
    else if (pay >= 65536 && pay < 65536 + 16) add('64 KiB blocks: argument blob of each spawned process, pty output buffers, pipe buffers', b);
    else if (b.size === 144) add('inodes (136 bytes + header = 144)', b);
    else if (b.size === 32) add('32-byte blocks (open files, small strings)', b);
    else if (pay >= 4096) add('other blocks of 4 KiB and more (written files, argument blobs)', b);
    else add('other small blocks', b);
  }
  const total = km.buffer.byteLength;
  console.log(`\n## ${label}: kernel memory ${fmt(total)} bytes (${total / 65536} pages, ${(total / 1048576).toFixed(2)} MiB)\n`);
  console.log('| Part | Count | Bytes | Share | Of which in pages that hold data |\n|---|---|---|---|---|');
  const row = (k, n, b, tb) => console.log(`| ${k} | ${n} | ${fmt(b)} | ${(100 * b / total).toFixed(1)}% | ${fmt(tb)} |`);
  row('kernel stack (reserved)', 1, 262144, touched(km, 0, 262144));
  row('kernel data and tables (.rodata, .data, .bss)', 1, h.base - 262144, touched(km, 262144, h.base));
  for (const [k, c] of [...cls].sort((a, b) => b[1].bytes - a[1].bytes)) row(k, c.n, c.bytes, c.touched);
  console.log(`| total | | ${fmt(total)} | 100% | ${fmt(touched(km))} |`);
  console.log(`\nheap: ${fmt(h.used)} bytes in use, ${fmt(h.free)} free in ${h.nfree} blocks (largest ${fmt(h.largestFree)})`);
  res.kernel = { total, used: h.used, free: h.free, touched: touched(km), classes: Object.fromEntries(cls), base: h.base };

  // ---- processes ----
  console.log(`\n## ${label}: processes\n`);
  console.log('| pid | Program | Memory (pages) | Bytes | First size (pages) | Stack pages used | Data and bss: bytes (of which the crt0 buffer 65,536) / used | Heap: size / in use / free | In pages that hold data | Never written |\n|---|---|---|---|---|---|---|---|---|---|');
  let sumSize = 0, sumTouched = 0;
  const bigNotes = [];
  for (const pid of [...t.sys.procs.keys()].sort((a, b) => a - b)) {
    const P = M.procs.get(pid);
    if (!P) continue;
    const name = names.get(sha(P.bytes)) || '?';
    const w = parse(P.bytes);
    const size = P.memory.buffer.byteLength, stackTop = w.globals[0].value;
    const end = bases.get(name) || 0, hb = (end + 15) & ~15;
    let heap = null;
    if (end) { try { heap = walk(P.memory, hb); } catch (e) { heap = null; } }
    const tAll = touched(P.memory), tStack = touched(P.memory, 0, stackTop), tData = end ? touched(P.memory, stackTop, end) : 0;
    console.log(`| ${pid} | ${name} | ${size / 65536} | ${fmt(size)} | ${w.memory.min} | ${fmt(tStack)} | ${end ? fmt(end - stackTop) + ' / ' + fmt(tData) : '?'} | ${heap ? fmt(size - hb) + ' / ' + fmt(heap.used) + ' / ' + fmt(heap.free) : '?'} | ${fmt(tAll)} | ${fmt(size - tAll)} |`);
    if (heap && args.includes('--blocks')) { // the large blocks of this heap, in address order
      const big = heap.blocks.filter((b) => b.size >= 131072).map((b) => `${fmt(b.size)}${b.used ? '' : ' (free)'}`);
      if (big.length) bigNotes.push(`pid ${pid} ${name}: blocks of 128 KiB and more: ${big.join(', ')}`);
    }
    sumSize += size; sumTouched += tAll;
    res.procs.push({ pid, name, size, first: w.memory.min, stack: tStack, static: end - stackTop, staticTouched: tData, heap: heap && { size: size - hb, used: heap.used, free: heap.free }, touched: tAll });
  }
  console.log(`| | all processes | ${sumSize / 65536} | ${fmt(sumSize)} | | | | | ${fmt(sumTouched)} | ${fmt(sumSize - sumTouched)} |`);
  for (const n of bigNotes) console.log('\n' + n);
  console.log(`\nwhole system: ${fmt(total + sumSize)} bytes of WebAssembly memory (${((total + sumSize) / 1048576).toFixed(2)} MiB), ${fmt(touched(km) + sumTouched)} bytes in pages that hold data; Node process RSS ${fmt(process.memoryUsage().rss)}`);
  res.sum = { size: sumSize, touched: sumTouched };
  return res;
}

export default async (t) => {
  await t.sleep(3000);
  const out = [];
  out.push(await report(t, 'desktop after boot'));
  const n = +opt('terms', 0);
  for (let i = 0; i < n; i++) { await t.tap('Enter', { alt: true }); await t.sleep(1500); }
  if (n) out.push(await report(t, `after opening ${n} more terminals`));
  if (args.includes('--theme')) { await t.tap('KeyT', { alt: true }); await t.sleep(2500); out.push(await report(t, 'after switching theme (Alt+t)')); }
  t.shot('rest');
  const j = opt('json', '');
  if (j) fs.writeFileSync(j, JSON.stringify(out, null, 1));
};
