// SPDX-License-Identifier: GPL-2.0-or-later
// Table from the lines icount-spawn.sh writes: instructions per process start, per side.
//   node tools/bench/spawn/icount-table.mjs FILE
// Per pass and side: (instructions at the larger N minus instructions at the smaller N) / (their
// difference). The two values of N are the ones found in the file for that program.
import fs from 'node:fs';
const rows = {}; // side -> prog -> N -> [instructions per pass]
const secs = {};
let bad = 0;
for (const l of fs.readFileSync(process.argv[2], 'utf8').split('\n')) {
  const m = l.match(/^(\S+) (\S+) (\d+) instructions (\d+) seconds ([\d.]+) exit (-?\d+)/);
  if (!m) { if (l.trim()) bad++; continue; }
  if (m[6] !== '0') { bad++; continue; }
  ((rows[m[1]] ??= {})[m[2]] ??= {})[m[3]] ??= [];
  rows[m[1]][m[2]][m[3]].push(Number(m[4]));
  (((secs[m[1]] ??= {})[m[2]] ??= {})[m[3]] ??= []).push(Number(m[5]));
}
const extra = {}; // side -> prog -> N -> { minflt: [], utime: [], stime: [] }
for (const l of fs.readFileSync(process.argv[2], 'utf8').split('\n')) {
  const m = l.match(/^(\S+) (\S+) (\d+) instructions \d+ seconds [\d.]+ exit 0 minflt (\d+) majflt (\d+) utime ([\d.]+) stime ([\d.]+)/);
  if (!m) continue;
  const e = (((extra[m[1]] ??= {})[m[2]] ??= {})[m[3]] ??= { minflt: [], majflt: [], utime: [], stime: [] });
  e.minflt.push(Number(m[4])); e.majflt.push(Number(m[5])); e.utime.push(Number(m[6])); e.stime.push(Number(m[7]));
}
const med = (v) => { const s = [...v].sort((a, b) => a - b), i = (s.length - 1) / 2; return (s[Math.floor(i)] + s[Math.ceil(i)]) / 2; };
const sides = Object.keys(rows), ref = sides[0];
if (bad) console.log(`${bad} lines not usable (a run that did not exit 0, or not a result line)`);
const ends = (prog) => { const k = Object.keys(rows[ref][prog]).map(Number).sort((x, y) => x - y); return [String(k[0]), String(k[k.length - 1]), k[k.length - 1] - k[0]]; };
for (const prog of Object.keys(rows[ref])) {
  const [LO, HI, DIV] = ends(prog);
  console.log(`\n${prog}: user-space instructions per unit, (N=${HI} minus N=${LO}) / ${DIV}`);
  console.log('side     passes     lowest     median    highest   spread   against ' + ref + ' (median)   more per unit   seconds per unit (median, not a timing)');
  let refMed = 0;
  for (const s of sides) {
    const a = rows[s][prog]?.[LO] ?? [], b = rows[s][prog]?.[HI] ?? [];
    const n = Math.min(a.length, b.length); if (!n) continue;
    const per = []; for (let i = 0; i < n; i++) per.push((b[i] - a[i]) / DIV);
    const sa = secs[s][prog][LO], sb = secs[s][prog][HI];
    const sp = []; for (let i = 0; i < n; i++) sp.push((sb[i] - sa[i]) / DIV * 1e6);
    const m = med(per); if (s === ref) refMed = m;
    const f = (x) => Math.round(x).toLocaleString('en-US').padStart(10);
    console.log(`${s.padEnd(8)} ${String(n).padStart(4)} ${f(Math.min(...per))} ${f(m)} ${f(Math.max(...per))}  ${((Math.max(...per) / Math.min(...per) - 1) * 100).toFixed(2).padStart(5)}%   ${(m / refMed).toFixed(4).padStart(8)}             ${f(m - refMed)}      ${med(sp).toFixed(1)} us`);
  }
}
if (Object.keys(extra).length) for (const prog of Object.keys(extra[ref])) {
  const [LO, HI, DIV] = ends(prog);
  console.log(`\n${prog}: per unit from wait4, (N=${HI} minus N=${LO}) / ${DIV}, median of the passes (processor times are not timings of the system: they move with the machine's state)`);
  console.log('side     passes   minor faults   against ' + ref + '   major faults (whole runs)   user us   system us   system against ' + ref);
  let r0 = null;
  for (const s of sides) {
    const a = extra[s]?.[prog]?.[LO], b = extra[s]?.[prog]?.[HI]; if (!a || !b) continue;
    const n = Math.min(a.minflt.length, b.minflt.length);
    const d = (k, sc) => { const v = []; for (let i = 0; i < n; i++) v.push((b[k][i] - a[k][i]) / DIV * sc); return med(v); };
    const f = d('minflt', 1), u = d('utime', 1e6), st = d('stime', 1e6), mj = b.majflt.reduce((x, y) => x + y, 0) + a.majflt.reduce((x, y) => x + y, 0);
    r0 ??= { f, st };
    console.log(`${s.padEnd(8)} ${String(n).padStart(4)}   ${f.toFixed(2).padStart(10)}     ${(f / r0.f).toFixed(4)}   ${String(mj).padStart(8)}                   ${u.toFixed(1).padStart(7)}   ${st.toFixed(1).padStart(7)}     ${r0.st >= 1 ? (st / r0.st).toFixed(3) : 'n/a (under 1 us)'}`);
  }
}
