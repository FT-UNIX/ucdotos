// SPDX-License-Identifier: GPL-2.0-or-later
// A/B benchmark driver, second version. Same inputs and child commands as ab.mjs, with what
// a control of main against itself showed to be needed (8 pairs in A,B order gave median
// ratios of 0.95 to 1.15 for two identical builds):
//   - pairs run in the order A B, B A, A B, ... so neither side is always second;
//   - 16 pairs by default;
//   - each side is summarised by its best and its lower quartile, not only its median:
//     a run that lost its core to something else is slow on every row, and the fast runs
//     are the ones that say what the code can do;
//   - the ratio of each pair (B over A, runs taken next to each other) is kept, and the
//     median of those ratios is printed: it cancels slow drift of the machine;
//   - --cpu=LIST pins every run with taskset (for example --cpu=3,7: both threads of core 3).
//
//   node tools/bench/ab2.mjs --a=TREE[:BUILD] --b=TREE[:BUILD] [--runs=16] [--mode=node|browser]
//                            [--prog=/bin/sysbench] [--args=--json] [--query=scale=1]
//                            [--only=name,name] [--cpu=LIST] [--raw]
//
// Use --a and --b on the same build for a control: it shows what this method cannot resolve
// on this machine today. Report it next to every comparison.
import { spawnSync } from 'node:child_process';
import fs from 'node:fs';
import path from 'node:path';

const args = process.argv.slice(2);
const opt = (n, d) => { const a = args.find((x) => x.startsWith(`--${n}=`)); return a ? a.slice(n.length + 3) : d; };
const here = path.dirname(new URL(import.meta.url).pathname);
const side = (s) => { const [tree, build = 'build'] = s.split(':'); return { tree: path.resolve(tree), build }; };
const A = side(opt('a', '.')), B = side(opt('b', '.'));
const runs = Number(opt('runs', 16));
const mode = opt('mode', 'node');
const prog = opt('prog', '/bin/sysbench');
const pargs = opt('args', '--json');
const only = opt('only', '') ? opt('only', '').split(',') : null;
const cpu = opt('cpu', '');
const load = () => fs.readFileSync('/proc/loadavg', 'utf8').split(' ')[0];
// Processes using 20% of a core or more right now (second frame of top), so that a pass
// disturbed by someone else's work says so itself. Our own benchmark is not running yet
// when this is called, so whatever it lists is not ours.
function busy() {
  const r = spawnSync('top', ['-b', '-n', '2', '-d', '0.5', '-w', '200'], { encoding: 'utf8' });
  const frames = (r.stdout || '').split(/\n(?=top - )/);
  const rows = (frames[frames.length - 1] || '').split('\n');
  const h = rows.findIndex((l) => /^\s*PID\s/.test(l));
  if (h < 0) return ['(top gave no table)'];
  const out = [];
  for (const l of rows.slice(h + 1)) {
    const c = l.trim().split(/\s+/);
    if (c.length >= 12 && Number(c[8]) >= 20) out.push(`${c.slice(11).join(' ').slice(0, 40)} ${c[8]}% ni ${c[3]}`);
  }
  return out;
}

function runOnce(s) {
  let cmd;
  if (mode === 'node') {
    cmd = ['node', path.join(s.tree, 'tools/run.mjs'), `--build=${s.build}`, `--init=${prog}`, `--args=${pargs}`];
  } else {
    const q = `${opt('query', 'scale=1')}&cmdline=${encodeURIComponent(`init=${prog} -- ${pargs}`)}`;
    // page-log.mjs is taken from the tree under test: this file may live outside it
    cmd = ['node', path.join(s.tree, 'tools/browser.mjs'), `--build=${s.build}`, `--query=${q}`, `--script=${path.join(s.tree, 'tools/bench/page-log.mjs')}`];
  }
  if (cpu) cmd = ['taskset', '-c', cpu, ...cmd];
  const r = spawnSync(cmd[0], cmd.slice(1), { encoding: 'utf8', timeout: 600000, cwd: s.tree });
  const out = r.stdout || '';
  const i = out.indexOf('{'), j = out.lastIndexOf('}');
  if (i < 0 || j < 0) throw new Error(`no JSON from ${s.tree}:\n${out}\n${r.stderr}`);
  return JSON.parse(out.slice(i, j + 1)).results;
}
const retry = (s) => { try { return runOnce(s); } catch (e) { process.stderr.write(`retrying after: ${e.message.slice(0, 300)}\n`); return runOnce(s); } };

const data = [{}, {}];
const loads = [];
const busyStart = busy();
for (let k = 0; k < runs; k++) {
  const order = k % 2 ? [[1, B], [0, A]] : [[0, A], [1, B]];
  loads.push(Number(load()));
  for (const [n, s] of order) {
    for (const row of retry(s)) {
      if (only && !only.includes(row.name)) continue;
      (data[n][row.name] ||= { unit: row.unit, v: [] }).v.push(row.value);
    }
  }
  process.stderr.write(`pair ${k + 1}/${runs}\n`);
}
loads.push(Number(load()));
const busyEnd = busy();

const sorted = (v) => [...v].sort((x, y) => x - y);
const q = (s, p) => { const i = (s.length - 1) * p, lo = Math.floor(i), hi = Math.ceil(i); return s[lo] + (s[hi] - s[lo]) * (i - lo); };
const f = (x) => (x >= 100 ? x.toFixed(0) : x >= 10 ? x.toFixed(1) : x.toFixed(2));
const p = (x, n) => String(x).padStart(n);
console.log(`mode ${mode}, ${runs} pairs in the order A B, B A, ...${cpu ? `, pinned to cpu ${cpu}` : ''}. A=${A.tree}:${A.build}  B=${B.tree}:${B.build}`);
console.log(`load average (1 minute) before each pair and at the end: lowest ${Math.min(...loads)}, highest ${Math.max(...loads)}`);
console.log(`other processes at 20% of a core or more: at the start ${busyStart.length ? busyStart.join('; ') : 'none'}; at the end ${busyEnd.length ? busyEnd.join('; ') : 'none'}`);
console.log('row'.padEnd(16) + 'unit  ' + p('A best', 8) + p('A q25', 8) + p('A med', 8) + '  |' + p('B best', 8) + p('B q25', 8) + p('B med', 8) +
  '  |' + p('best', 7) + p('q25', 7) + p('med', 7) + p('pairs', 7) + '   (ratios B/A; pairs = median of the per-pair ratios)');
for (const name of Object.keys(data[0])) {
  if (!data[1][name]) continue;
  const av = data[0][name].v, bv = data[1][name].v, a = sorted(av), b = sorted(bv);
  const pr = sorted(av.map((x, i) => bv[i] / x));
  console.log(name.padEnd(16) + data[0][name].unit.padEnd(6) + p(f(a[0]), 8) + p(f(q(a, 0.25)), 8) + p(f(q(a, 0.5)), 8) + '  |' +
    p(f(b[0]), 8) + p(f(q(b, 0.25)), 8) + p(f(q(b, 0.5)), 8) + '  |' +
    p((b[0] / a[0]).toFixed(3), 7) + p((q(b, 0.25) / q(a, 0.25)).toFixed(3), 7) + p((q(b, 0.5) / q(a, 0.5)).toFixed(3), 7) + p(q(pr, 0.5).toFixed(3), 7));
}
if (args.includes('--raw')) console.log(JSON.stringify(data));
