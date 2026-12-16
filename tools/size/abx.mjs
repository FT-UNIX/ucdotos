// SPDX-License-Identifier: GPL-2.0-or-later
// A/B timing in small pieces, for a shared machine. One call runs ONE pair (one build, then
// the other; the order flips with --index) and appends the raw rows to a JSON-lines file
// with the load average read just before each run. A pair is skipped when the load is 3 or
// more. --summary reads the file back and prints best, median and worst of every row.
//   node tools/size/abx.mjs --a=build-A --b=build-B --what=sysbench|ubench|boot|PROGRAM --mode=node|browser --index=K --out=FILE.jsonl [--args='--json --only a,b']
// PROGRAM is any /bin program that prints {"results": [{name, unit, value}]} when given the arguments (default --json).
//   node tools/size/abx.mjs --summary --out=FILE.jsonl
import { spawnSync } from 'node:child_process';
import fs from 'node:fs';

const args = process.argv.slice(2);
const opt = (n, d) => { const a = args.find((x) => x.startsWith(`--${n}=`)); return a ? a.slice(n.length + 3) : d; };
const out = opt('out', 'build-tmp/abx.jsonl');
const load = () => +fs.readFileSync('/proc/loadavg', 'utf8').split(' ')[0];
const stat = (v) => { const s = [...v].sort((x, y) => x - y); return { best: s[0], med: s.length % 2 ? s[(s.length - 1) / 2] : (s[s.length / 2 - 1] + s[s.length / 2]) / 2, worst: s[s.length - 1], n: s.length }; };
const f = (x) => (x >= 100 ? x.toFixed(0) : x >= 10 ? x.toFixed(1) : x.toFixed(2));

if (args.includes('--summary')) {
  const rows = fs.readFileSync(out, 'utf8').trim().split('\n').map((l) => JSON.parse(l));
  const groups = new Map();
  for (const r of rows) { const k = `${r.what} ${r.mode} ${r.pair || ''}`; (groups.get(k) || groups.set(k, []).get(k)).push(r); }
  for (const [k, rs] of groups) {
    const A = rs.filter((r) => r.side === 'a'), B = rs.filter((r) => r.side === 'b');
    const loads = rs.map((r) => r.load);
    console.log(`\n${k}: A=${A[0].build} (${A.length} runs), B=${B[0].build} (${B.length} runs), load ${Math.min(...loads).toFixed(2)} to ${Math.max(...loads).toFixed(2)}\n`);
    console.log('| Row | Unit | A best / median / worst | B best / median / worst | B/A best | B/A median | Spread of A (worst/best) | Outside the spread |\n|---|---|---|---|---|---|---|---|');
    for (const name of Object.keys(A[0].values)) {
      const a = stat(A.map((r) => r.values[name]).filter((x) => x !== undefined)), b = stat(B.map((r) => r.values[name]).filter((x) => x !== undefined));
      if (!b.n) continue;
      // "outside the spread": every run of one side is beyond the median of the other, in the same direction
      const clear = b.worst < a.best ? 'B faster in every run' : b.best > a.worst ? 'B slower in every run' : b.med < a.best ? 'B median below A best' : b.best > a.med && b.med > a.worst ? 'B median above A worst' : '';
      console.log(`| ${name} | ${A[0].units[name] || ''} | ${f(a.best)} / ${f(a.med)} / ${f(a.worst)} | ${f(b.best)} / ${f(b.med)} / ${f(b.worst)} | ${(b.best / a.best).toFixed(2)} | ${(b.med / a.med).toFixed(2)} | ${(a.worst / a.best).toFixed(2)} | ${clear} |`);
    }
  }
  process.exit(0);
}

const what = opt('what', 'sysbench'), mode = opt('mode', 'node'), index = +opt('index', 0), pargs = opt('args', '--json');
const builds = { a: opt('a'), b: opt('b') };
function once(side) {
  const build = builds[side], l = load();
  let r, values = {}, units = {};
  const env = { ...process.env };
  if (what === 'boot') {
    r = spawnSync('node', ['tools/browser.mjs', `--build=${build}`, '--query=scale=1', '--script=tools/bench/boot.mjs'], { encoding: 'utf8', timeout: 60000, env });
    const line = (r.stdout || '').split('\n').find((x) => x.startsWith('RESULT '));
    if (!line) throw new Error('no result: ' + r.stdout + r.stderr);
    const b = JSON.parse(line.slice(7));
    values = { 'fetch (page script start to kernel and image fetched)': b.fetched - b.script, 'kernel start (fetched to kmain returned)': b.kernelUp - b.fetched, 'kernel up to first frame': b.firstFrame - b.kernelUp, 'first frame since navigation': b.firstFrame };
    for (const k of Object.keys(values)) units[k] = 'ms';
  } else {
    if (mode === 'node') r = spawnSync('node', ['tools/run.mjs', `--build=${build}`, `--init=/bin/${what}`, `--args=${pargs}`], { encoding: 'utf8', timeout: 60000, env });
    else r = spawnSync('node', ['tools/browser.mjs', `--build=${build}`, `--query=scale=1&cmdline=${encodeURIComponent(`init=/bin/${what} -- ${pargs}`)}`, '--script=tools/bench/page-log.mjs'], { encoding: 'utf8', timeout: 60000, env });
    const o = r.stdout || '', i = o.indexOf('{'), j = o.lastIndexOf('}');
    if (i < 0 || j < 0) throw new Error('no JSON: ' + o.slice(0, 400) + r.stderr);
    for (const row of JSON.parse(o.slice(i, j + 1)).results) {
      values[row.name] = row.value; units[row.name] = row.unit;
      if (row.first_batch !== undefined) { values[row.name + ' (first batch)'] = row.first_batch; units[row.name + ' (first batch)'] = row.unit; }
    }
  }
  fs.appendFileSync(out, JSON.stringify({ what, mode, side, build, pair: builds.a + ' against ' + builds.b, index, load: l, at: new Date().toISOString(), values, units }) + '\n');
}
if (load() >= 3) { console.log(`skipped: load ${load()}`); process.exit(3); }
for (const side of index % 2 ? ['b', 'a'] : ['a', 'b']) once(side);
console.log(`pair ${index} done (${what}, ${mode}), load now ${load()}`);
