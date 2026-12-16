// SPDX-License-Identifier: GPL-2.0-or-later
// Print tables from one or more `ccbench --json` outputs (files, or stdin with -).
// With several files (several whole runs of the program) the best is the best of all,
// the median is the median of the per-file medians, the first is the worst first run.
//
//   node tools/bench/cc/report.mjs [--ref=o2] [--base=cc] [--what=best|median|first] FILE.json ...
//
// Columns: milliseconds for --ref, then every other variant as a ratio to --ref. With
// --base, a second block gives every variant as a ratio to --base (candidate against
// the unchanged compiler: below 1.00 is faster).
import fs from 'node:fs';

const args = process.argv.slice(2);
const opt = (n, d) => { const a = args.find((x) => x.startsWith(`--${n}=`)); return a ? a.slice(n.length + 3) : d; };
const files = args.filter((a) => !a.startsWith('--'));
const ref = opt('ref', 'o2'), base = opt('base', ''), what = opt('what', 'best');
const data = {}; // kernel -> variant -> {best:[], median:[], first:[]}
const kernels = [], variants = [];
for (const f of files) {
  const text = fs.readFileSync(f === '-' ? 0 : f, 'utf8');
  const i = text.indexOf('{'), j = text.lastIndexOf('}');
  if (i < 0) { console.error(`${f}: no JSON`); process.exit(1); }
  for (const r of JSON.parse(text.slice(i, j + 1)).results) {
    const [k, v] = r.name.split('.');
    if (!kernels.includes(k)) kernels.push(k);
    if (!variants.includes(v)) variants.push(v);
    const e = ((data[k] ||= {})[v] ||= { best: [], median: [], first: [] });
    e.best.push(r.value); e.median.push(r.median); e.first.push(r.first_batch);
  }
}
const med = (a) => { const s = [...a].sort((x, y) => x - y); return s.length % 2 ? s[(s.length - 1) / 2] : (s[s.length / 2 - 1] + s[s.length / 2]) / 2; };
const val = (k, v) => { const e = data[k][v]; return what === 'best' ? Math.min(...e.best) : what === 'median' ? med(e.median) : Math.max(...e.first); };
const pad = (s, n) => String(s).padStart(n);
function block(r) {
  const others = variants.filter((v) => v !== r);
  console.log(`${what}, ${files.length} run(s) of the program; ms for ${r}, the others as a ratio to ${r}`);
  console.log('kernel'.padEnd(10) + pad(r + ' ms', 10) + others.map((v) => pad(v, 8)).join(''));
  const geo = others.map(() => 0);
  for (const k of kernels) {
    const a = val(k, r);
    console.log(k.padEnd(10) + pad(a.toFixed(2), 10) + others.map((v, i) => { const x = val(k, v) / a; geo[i] += Math.log(x); return pad(x.toFixed(2), 8); }).join(''));
  }
  console.log('geomean'.padEnd(10) + pad('', 10) + geo.map((g) => pad(Math.exp(g / kernels.length).toFixed(2), 8)).join(''));
}
block(ref);
if (base) { console.log(''); block(base); }
