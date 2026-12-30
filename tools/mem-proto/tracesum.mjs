// SPDX-License-Identifier: GPL-2.0-or-later
// Summary of a memory trace from tools/mem-proto/trace.mjs: per process, the two numbers that
// matter, SIZE (the wasm memory, only grows) and LIVE (size minus free malloc blocks), at their
// peaks and at the end, and what a move at the end would return (the free blocks of 64 KiB or more).
//   node tools/mem-proto/tracesum.mjs TRACE.json [--timeline=PID]
import fs from 'node:fs';
const [file, ...rest] = process.argv.slice(2);
const t = JSON.parse(fs.readFileSync(file, 'utf8'));
const M = (x) => (x / 2 ** 20).toFixed(2);
const by = new Map();
for (const s of t.samples) { const k = s[1] + ':' + s[2]; if (!by.has(k)) by.set(k, []); by.get(k).push(s); }
console.log('pid:name'.padEnd(12) + 'from-to (ms)'.padEnd(16) + 'size peak/end (MiB)'.padEnd(22) + 'live peak/end'.padEnd(18) + 'free end  reclaimable end');
for (const [k, v] of by) {
  const last = v[v.length - 1];
  const sizePeak = Math.max(...v.map((s) => s[3])), livePeak = Math.max(...v.map((s) => s[3] - s[5]));
  console.log(k.padEnd(12) + `${v[0][0]}-${last[0]}`.padEnd(16) + `${M(sizePeak)}/${M(last[3])}`.padEnd(22) + `${M(livePeak)}/${M(last[3] - last[5])}`.padEnd(18) + `${M(last[5])}`.padEnd(10) + M(last[6]));
}
console.log(`kernel memory size: ${M(t.kernel[0][1])} -> ${M(t.kernel[t.kernel.length - 1][1])} MiB`);
console.log('marks: ' + t.marks.map(([ms, l]) => `${ms} ${l}`).join('; '));
const tl = rest.find((a) => a.startsWith('--timeline='));
if (tl) {
  const pid = Number(tl.slice(11));
  let prev = '';
  for (const s of t.samples) if (s[1] === pid) { const line = `size ${M(s[3])} live ${M(s[3] - s[5])}`; if (line !== prev) { console.log(`${s[0]} ms ${s[2]}: ${line}`); prev = line; } }
}
