// SPDX-License-Identifier: GPL-2.0-or-later
// Memory figures of every workload for one or more allocator builds. Each workload runs in
// a fresh process (abench --mem --only NAME), so the heap starts empty. Nothing is timed:
// this can run on a busy machine (it still waits while the load is 5 or more).
//
//   node tools/bench/alloc/mem.mjs --builds=base:build-ab-basehooks,bt:build-ab-bt,... [--out=FILE.json] [--only=NAME,NAME]
//
// Build directories come from tools/bench/alloc/mkimage.sh. Columns, in KiB:
//   live    most bytes the workload held at one time (what it asked for)
//   heap    size of the heap when the workload ends: wasm memory minus __heap_base. Memory never shrinks, so this is the peak
//   high    highest address the allocator handed out, above __heap_base: what was written to at most
//   gap     largest difference between heap and live bytes seen at any moment
//   end     live bytes when the workload ends (before the replayer frees them)
//   copy    what a migration would copy at that moment: heap minus the free blocks of 64 KiB or more
//   frees   free blocks in the allocator: most seen, and the mean of 200 samples (the slab layer's free slots are not counted)
//   grows   how many times the memory size changed between two calls of the workload (memory.grow calls)
import { spawnSync } from 'node:child_process';
import fs from 'node:fs';
import path from 'node:path';

const args = process.argv.slice(2);
const opt = (n, d) => { const a = args.find((x) => x.startsWith(`--${n}=`)); return a ? a.slice(n.length + 3) : d; };
const root = new URL('../../..', import.meta.url).pathname;
const builds = opt('builds', 'base:build-ab-basehooks').split(',').map((s) => { const [name, dir] = s.split(':'); return { name, dir: dir || name }; });
// Machine rules: every run at nice 19, at most 60 seconds, and none is started while the load is 5 or more.
const load = () => Number(fs.readFileSync('/proc/loadavg', 'utf8').split(' ')[0]);
const pause = (ms) => Atomics.wait(new Int32Array(new SharedArrayBuffer(4)), 0, 0, ms);
const run = (dir, a) => {
  while (load() >= 5) pause(10000);
  return spawnSync('nice', ['-n', '19', 'node', path.join(root, 'tools/run.mjs'), `--build=${dir}`, '--init=/bin/abench', `--args=${a}`], { encoding: 'utf8', timeout: 60000 }).stdout || '';
};
let names = run(builds[0].dir, '--list').split('\n').filter((l) => /^[st]-/.test(l));
if (opt('only', '')) names = names.filter((n) => opt('only', '').split(',').includes(n));
const out = {};
const K = (x) => (x / 1024).toFixed(0);
console.log('workload'.padEnd(16) + 'alloc'.padEnd(7) + ['live', 'heap', 'high', 'gap', 'end', 'copy', 'frees max', 'mean', 'heap/live', 'grows'].map((h) => h.padStart(10)).join(''));
for (const w of names) {
  for (const b of builds) {
    const text = run(b.dir, `--mem --only ${w}`);
    const line = text.split('\n').find((l) => l.startsWith('{"name"'));
    if (!line) { console.log(`${w.padEnd(16)}${b.name.padEnd(7)} failed: ${text.slice(-200)}`); continue; }
    const r = JSON.parse(line);
    (out[w] ||= {})[b.name] = r;
    const copy = r.hooks ? K(r.heap - r.big_holes_end) : 'n/a';
    console.log(w.padEnd(16) + b.name.padEnd(7) + [K(r.peak_live), K(r.heap), K(r.high_water), K(r.max_gap), K(r.live_end), copy, r.free_blocks_max, r.free_blocks_mean, (r.heap / r.peak_live).toFixed(2), r.grows].map((v) => String(v).padStart(10)).join('') + (r.fails ? `  ${r.fails} FAILED ALLOCATIONS` : ''));
  }
}
if (opt('out', '')) fs.writeFileSync(opt('out', ''), JSON.stringify(out, null, 1));
