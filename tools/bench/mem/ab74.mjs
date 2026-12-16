// SPDX-License-Identifier: GPL-2.0-or-later
// Node A/B for the web browser fixes (R-067): builds given as NAME=DIR, rounds alternate in a
// rotating order. One boot per build per round runs, in /bin/sh: the js-bench files, jstest on the
// image's tests, and web --bench on the bundled pages and on generated pages of 10,000 and 50,000
// divs. Rows are wall-clock figures the programs print themselves (best of their inner runs).
// State accumulates in STATE (JSON); prints the table at the end.
//   node ab74.mjs STATE ROUNDS name=../dir/build ...
import { execFileSync } from 'node:child_process';
import fs from 'node:fs';
const [state, roundsArg, ...sides] = process.argv.slice(2);
const builds = sides.map((s) => s.split('='));
const W = (process.env.UC_ROOT || process.env.HOME + '/uc-os') + '/.worktrees';
const st = fs.existsSync(state) ? JSON.parse(fs.readFileSync(state, 'utf8')) : { rounds: [] };
const input = [
  "seq 1 10000 | awk '{print \"<div class=i>item \" $1 \" <b>x</b> <a href=#\" $1 \">link</a></div>\"}' > /tmp/d10k.html",
  "seq 1 50000 | awk '{print \"<div class=i>item \" $1 \" <b>x</b> <a href=#\" $1 \">link</a></div>\"}' > /tmp/d50k.html",
  'echo B-JS; js /usr/share/tests/js-bench/bench.js 5; echo E-JS',
  'echo B-SH; js /usr/share/tests/js-bench/shapes.js; echo E-SH',
  'echo B-JT; jstest /usr/share/tests/js; echo E-JT',
  ...['start', 'demo', 'script'].map((p) => `echo B-W-${p}; web --bench /usr/share/web/${p}.html 1024x768 7; echo E-W-${p}`),
  ...['d10k', 'd50k'].map((p) => `echo B-W-${p}; web --bench /tmp/${p}.html 1024x768 3; echo E-W-${p}`),
  'exit', ''].join('\n');
function once(dir) {
  const t0 = Date.now();
  const out = execFileSync('nice', ['-n', '19', 'node', `${W}/opt-pr74h/tools/run.mjs`, `--build=${dir}`, '--init=/bin/sh', `--input=${input}`], { cwd: W, encoding: 'utf8', maxBuffer: 1 << 26, timeout: 600000 });
  const sect = (k) => { const a = out.indexOf('B-' + k + '\n'), b = out.indexOf('E-' + k, a); if (a < 0 || b < 0) throw new Error('no section ' + k + ' in ' + dir + ': ' + out.slice(-500)); return out.slice(a, b); };
  const r = {};
  for (const m of sect('JS').matchAll(/^(.+): best ([\d.]+) ms/gm)) r['js ' + m[1]] = Number(m[2]);
  for (const m of sect('SH').matchAll(/^(\w+) ([\d.]+)$/gm)) r['shapes ' + m[1]] = Number(m[2]);
  const jt = sect('JT'); const pm = /(\d+) passed, (\d+) failed/.exec(jt); r['jstest passed'] = pm ? Number(pm[1]) : -1; r['jstest failed'] = pm ? Number(pm[2]) : -1;
  for (const p of ['start', 'demo', 'script', 'd10k', 'd50k']) {
    const s = sect('W-' + p);
    for (const [k, re] of [['total', /^total\s+([\d.]+)\s+([\d.]+)/m], ['parse', /^parse HTML\s+([\d.]+)\s+([\d.]+)/m], ['cascade', /^cascade\s+([\d.]+)\s+([\d.]+)/m], ['layout', /^layout\s+([\d.]+)\s+([\d.]+)/m], ['paint', /^paint \(one screen\)\s+([\d.]+)\s+([\d.]+)/m]]) {
      const m = re.exec(s); if (!m) throw new Error(`no ${k} for ${p} in ${dir}: ${s.slice(-300)}`);
      r[`web ${p} ${k}`] = Number(m[2]);
      if (k === 'total') r[`web ${p} first`] = Number(m[1]);
    }
  }
  r['boot+all wall'] = Date.now() - t0;
  return r;
}
const n = Number(roundsArg);
for (let i = 0; i < n; i++) {
  const k = st.rounds.length, order = builds.map((_, j) => builds[(j + k) % builds.length]);
  if (k % 2) order.reverse();
  const round = {};
  for (const [name, dir] of order) round[name] = once(dir);
  st.rounds.push({ at: new Date().toISOString(), load: fs.readFileSync('/proc/loadavg', 'utf8').split(' ')[0], r: round });
  fs.writeFileSync(state, JSON.stringify(st));
  console.log(`round ${st.rounds.length} done ${new Date().toTimeString().slice(0, 8)} load ${st.rounds.at(-1).load}`);
}
// table: best of each side, ratio of bests and median of per-round ratios against the first side
const base = builds[0][0], rows = Object.keys(st.rounds[0].r[base]);
const med = (a) => { const s = [...a].sort((x, y) => x - y); return s.length % 2 ? s[(s.length - 1) / 2] : (s[s.length / 2 - 1] + s[s.length / 2]) / 2; };
console.log(`${st.rounds.length} rounds; load ${Math.min(...st.rounds.map((r) => r.load))} to ${Math.max(...st.rounds.map((r) => r.load))}`);
console.log(['row'.padEnd(34), ...builds.map(([b]) => b.padEnd(24))].join(''));
for (const row of rows) {
  const best = (b) => Math.min(...st.rounds.map((r) => r.r[b][row]));
  const line = [row.padEnd(34), String(best(base)).padEnd(24)];
  for (const [b] of builds.slice(1)) {
    const rb = best(b) / best(base), rm = med(st.rounds.map((r) => r.r[b][row] / r.r[base][row]));
    line.push(`${best(b)} (${rb.toFixed(3)} / ${rm.toFixed(3)})`.padEnd(24));
  }
  console.log(line.join(''));
}
