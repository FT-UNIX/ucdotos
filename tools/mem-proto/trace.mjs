// SPDX-License-Identifier: GPL-2.0-or-later
// Record memory traces of the real programs (docs/MEMORY.md, section E). Boots the system
// headless through tools/shot.mjs and samples every process every 100 ms: its memory size and,
// when the program was built with UCOS_MEM_TRACE (libc/src/malloc.c), its heap statistics
// from the export __mem_stats. Also the kernel memory size.
//
//   make B=build-trace WARN='-Wall -Wextra -Wno-unused-parameter -DUCOS_MEM_TRACE'
//   node tools/mem-proto/trace.mjs --build=build-trace --script=tools/mem-proto/scenarios.mjs --trace=FILE.json (SCENARIO=name in the environment)
//
// The scenario script gets t (as in shot.mjs) plus t.mark(label) to put a label in the trace.
// Output: { samples: [[ms, pid, name, memBytes, heapEnd, free, bigFree, top], ...], kernel: [[ms, bytes]], marks: [[ms, label]] }
import fs from 'node:fs';
import path from 'node:path';

const args = process.argv.slice(2);
const opt = (n, d) => { const a = args.find((x) => x.startsWith(`--${n}=`)); return a ? a.slice(n.length + 3) : d; };
const root = new URL('../..', import.meta.url).pathname;
const build = opt('build', 'build-trace');
const outFile = opt('trace', path.join(root, build, 'trace.json'));

// Program names: the host compiles each program from its bytes; map module -> name by size.
const bySize = new Map();
for (const f of fs.readdirSync(path.join(root, build, 'bin'))) {
  const p = path.join(root, build, 'bin', f);
  if (fs.statSync(p).isFile()) bySize.set(fs.statSync(p).size, f);
}
const names = new WeakMap();
const compile = WebAssembly.compile;
WebAssembly.compile = async (bytes) => { const m = await compile(bytes); names.set(m, bySize.get(bytes.byteLength || bytes.length) || 'kernel?'); return m; };

const t0 = performance.now();
const trace = { samples: [], kernel: [], marks: [] };
globalThis.__memTrace = {
  start(sys) {
    const tick = () => {
      const ms = Math.round(performance.now() - t0);
      trace.kernel.push([ms, sys.k.memory.buffer.byteLength]);
      for (const [pid, P] of sys.procs) {
        if (!P.inst || P.dead) continue;
        const e = P.inst.exports, mem = e.memory.buffer.byteLength;
        let s = [0, 0, 0, 0, 0];
        if (typeof e.__mem_stats === 'function') {
          const a = e.__mem_stats() >>> 0, u = new Uint32Array(e.memory.buffer, a, 8);
          s = [u[1], u[3], u[4], u[5], u[6]];
        }
        trace.samples.push([ms, pid, names.get(P.mod) || '?', mem, ...s]);
      }
    };
    tick();
    this.timer = setInterval(tick, 100);
  },
  mark(label) { trace.marks.push([Math.round(performance.now() - t0), label]); },
  stop() { clearInterval(this.timer); fs.writeFileSync(outFile, JSON.stringify(trace)); console.error(`[trace] ${trace.samples.length} samples -> ${outFile}`); },
};
// hand over to shot.mjs (it reads process.argv itself)
await import('../shot.mjs');
