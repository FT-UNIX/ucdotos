// SPDX-License-Identifier: GPL-2.0-or-later
// Record call-level allocation traces of the real programs. The image must be built with
// the trace hook:   make B=build-alloc-trace MALLOC=trace
// Every process then keeps a list of its malloc/free/realloc/calloc calls in its own memory
// (libc/alloc/trace.c). This tool boots the system through tools/run.mjs or tools/shot.mjs,
// remembers every program instance the host makes, and when the run ends writes one file
// per process that made at least --min calls:
//
//   node tools/bench/alloc/record.mjs --runner=shot --build=build-alloc-trace --name=vi
//        --script=tools/bench/alloc/scenarios.mjs [--tracedir=build-alloc-traces] [--min=200]
//   node tools/bench/alloc/record.mjs --runner=run --build=build-alloc-trace --name=shtests
//        --init=/bin/sh --input='sh /usr/share/tests/sh-tests.sh\nexit\n'
//
// Every other option is passed on to the runner. Output: TRACEDIR/NAME.PROGRAM.PID.atr
// File format (little endian u32): 'ATR1', number of operations, number of slots, then one
// pair per operation: (slot << 2 | op), size.   op 0 malloc, 1 free, 2 realloc, 3 calloc.
// A slot is a number that stands for one live block; a replayer keeps a table of pointers.
// realloc(NULL, n) is written as malloc, realloc(p, 0) as free; free(NULL) is left out.
import fs from 'node:fs';
import path from 'node:path';

const args = process.argv.slice(2);
const opt = (n, d) => { const a = args.find((x) => x.startsWith(`--${n}=`)); return a ? a.slice(n.length + 3) : d; };
const root = new URL('../../..', import.meta.url).pathname;
const build = opt('build', 'build-alloc-trace');
const outDir = path.resolve(root, opt('tracedir', 'build-alloc-traces'));
const name = opt('name', 'trace');
const minOps = Number(opt('min', 200));
fs.mkdirSync(outDir, { recursive: true });

// Program names: the host compiles each program from its bytes; map module -> name by size.
const bySize = new Map();
for (const f of fs.readdirSync(path.join(root, build, 'bin'))) {
  const p = path.join(root, build, 'bin', f);
  if (fs.statSync(p).isFile()) bySize.set(fs.statSync(p).size, f);
}
const names = new WeakMap();
const compile = WebAssembly.compile;
WebAssembly.compile = async (bytes) => { const m = await compile(bytes); names.set(m, bySize.get(bytes.byteLength) || 'unknown'); return m; };
const insts = [];
const instantiate = WebAssembly.instantiate;
WebAssembly.instantiate = async (mod, imports) => {
  const r = await instantiate(mod, imports);
  if (mod instanceof WebAssembly.Module && r.exports && typeof r.exports.__alloc_trace === 'function')
    insts.push({ inst: r, prog: names.get(mod) || 'unknown', pid: imports && imports.host && imports.host.syscall ? insts.length + 1 : 0 });
  return r;
};

function convert(inst) {
  const e = inst.exports, mem = new Uint32Array(e.memory.buffer);
  const tr = e.__alloc_trace() >>> 2;
  let chunk = mem[tr];
  const total = mem[tr + 2], lost = mem[tr + 3];
  const out = new Uint32Array(3 + 2 * (total + 8));
  let n = 0, nslots = 0, liveBytes = 0, peakLive = 0;
  const slotOf = new Map(), freeSlots = [], sizeOf = [];
  const stats = { malloc: 0, free: 0, realloc: 0, calloc: 0, reallocMoved: 0, reallocGrow: 0, bytes: 0 };
  const newSlot = (ptr, size) => {
    const s = freeSlots.length ? freeSlots.pop() : nslots++;
    slotOf.set(ptr, s); sizeOf[s] = size; liveBytes += size; if (liveBytes > peakLive) peakLive = liveBytes;
    return s;
  };
  const dropSlot = (ptr) => {
    const s = slotOf.get(ptr);
    if (s === undefined) return -1;
    slotOf.delete(ptr); freeSlots.push(s); liveBytes -= sizeOf[s];
    return s;
  };
  const put = (op, slot, size) => { out[3 + 2 * n] = (slot << 2 | op) >>> 0; out[4 + 2 * n] = size; n++; };
  let unknown = 0;
  while (chunk) {
    const c = chunk >>> 2, cnt = mem[c + 1];
    for (let i = 0; i < cnt; i++) {
      const r = c + 4 + 4 * i, op = mem[r], arg = mem[r + 1], size = mem[r + 2], res = mem[r + 3];
      if (op === 1 || op === 4) {            // malloc, calloc
        if (!res) continue;
        if (op === 1) stats.malloc++; else stats.calloc++;
        stats.bytes += size;
        put(op === 1 ? 0 : 3, newSlot(res, size), size);
      } else if (op === 2) {                 // free
        const s = dropSlot(arg);
        if (s < 0) { unknown++; continue; }
        stats.free++;
        put(1, s, 0);
      } else if (op === 3) {                 // realloc
        if (!arg) { if (res) { stats.malloc++; stats.bytes += size; put(0, newSlot(res, size), size); } continue; }
        if (!size) { const s = dropSlot(arg); if (s < 0) unknown++; else { stats.free++; put(1, s, 0); } continue; }
        if (!res) continue;
        const s = slotOf.get(arg);
        if (s === undefined) { unknown++; continue; }
        stats.realloc++;
        if (size > sizeOf[s]) stats.reallocGrow++;
        if (res !== arg) { stats.reallocMoved++; slotOf.delete(arg); slotOf.set(res, s); }
        liveBytes += size - sizeOf[s]; sizeOf[s] = size; if (liveBytes > peakLive) peakLive = liveBytes;
        put(2, s, size);
      }
    }
    chunk = mem[c];
  }
  out[0] = 0x31525441; out[1] = n; out[2] = nslots;
  return { data: new Uint8Array(out.buffer, 0, 4 * (3 + 2 * n)), n, nslots, peakLive, liveAtEnd: liveBytes, stillLive: slotOf.size, lost, unknown, stats, memBytes: e.memory.buffer.byteLength };
}

let dumped = false;
function dump() {
  if (dumped) return;
  dumped = true;
  const summary = [];
  insts.forEach((x, i) => {
    let c;
    try { c = convert(x.inst); } catch (err) { console.error(`[record] ${x.prog} #${i}: ${err.message}`); return; }
    if (c.n < minOps) return;
    const file = `${name}.${x.prog}.${i}.atr`;
    fs.writeFileSync(path.join(outDir, file), c.data);
    const row = { file, ops: c.n, slots: c.nslots, peakLiveBytes: c.peakLive, liveBytesAtEnd: c.liveAtEnd, blocksLiveAtEnd: c.stillLive, memBytes: c.memBytes, lost: c.lost, unknownPointers: c.unknown, ...c.stats };
    summary.push(row);
    console.error(`[record] ${file}: ${c.n} ops, ${c.nslots} slots, peak live ${c.peakLive} B, memory ${c.memBytes} B` + (c.lost || c.unknown ? `, LOST ${c.lost}, unknown pointers ${c.unknown}` : ''));
  });
  fs.writeFileSync(path.join(outDir, `${name}.summary.json`), JSON.stringify(summary, null, 1));
}
globalThis.__allocRecord = { dump, insts };
process.on('exit', dump);
await import(opt('runner', 'shot') === 'run' ? '../../run.mjs' : '../../shot.mjs');
