// SPDX-License-Identifier: GPL-2.0-or-later
// Compact table from an ab3.mjs state file: one line per row, per side the best value and,
// against the first side, the ratio of bests and the median of the per-round ratios.
//   node tools/bench/ab3-table.mjs STATE.json [--md] [--load-below=N]
import fs from 'node:fs';
const st = JSON.parse(fs.readFileSync(process.argv[2], 'utf8'));
const md = process.argv.includes('--md');
const lb = Number((process.argv.find((a) => a.startsWith('--load-below=')) || '').slice(13)) || Infinity; // keep only rounds that started below this load
const keep = st.rounds.map((_, i) => st.loads[i] < lb);
const sides = JSON.parse(st.key).sides.map((s) => s.name), R = st.rounds.filter((_, i) => keep[i]), ref = sides[0];
st.loads = st.loads.filter((_, i) => keep[i]);
const sorted = (v) => [...v].sort((x, y) => x - y);
const med = (v) => { const s = sorted(v), i = (s.length - 1) / 2; return (s[Math.floor(i)] + s[Math.ceil(i)]) / 2; };
const f = (x) => (x >= 100 ? x.toFixed(0) : x >= 10 ? x.toFixed(1) : x.toFixed(2));
if (!R.length) { console.log('no rounds'); process.exit(0); }
console.log(`${R.length} rounds${lb < Infinity ? ` (of ${keep.length}, those that started below load ${lb})` : ''}; load ${Math.min(...st.loads)} to ${Math.max(...st.loads)}; per side: best (ratio of bests / median of per-round ratios against ${ref})`);
const sep = md ? ' | ' : '  ';
console.log((md ? '| ' : '') + ['row', ...sides].map((s, i) => (i ? s.padEnd(22) : s.padEnd(14))).join(sep) + (md ? ' |' : ''));
if (md) console.log('|' + ['row', ...sides].map(() => '---').join('|') + '|');
for (const name of Object.keys(R[0][ref])) {
  const col = (s) => R.map((r) => r[s][name].value);
  const a = col(ref);
  const cells = sides.map((s) => {
    const v = col(s);
    return s === ref ? f(Math.min(...v)).padEnd(22) : `${f(Math.min(...v))} (${(Math.min(...v) / Math.min(...a)).toFixed(3)} / ${med(v.map((x, i) => x / a[i])).toFixed(3)})`.padEnd(22);
  });
  console.log((md ? '| ' : '') + [name.padEnd(14), ...cells].join(sep) + (md ? ' |' : ''));
}
