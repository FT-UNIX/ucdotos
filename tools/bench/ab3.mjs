// SPDX-License-Identifier: GPL-2.0-or-later
// Several builds against one reference, by the method of ab2.mjs: every round runs each side
// once, the order rotates and reverses from round to round, and each side is summarised by
// its best, lower quartile and median. Rounds accumulate in a state file, so a comparison can
// be spread over several short timing windows (--budget stops before the window ends).
// Name the reference twice (for example ref=T:B,ctl=T:B,...) to carry a control in the same
// rounds: what the control shows is what this method cannot resolve.
//
//   node tools/bench/ab3.mjs --sides=NAME=TREE[:BUILD],NAME=TREE[:BUILD],... --state=FILE.json
//        [--rounds=16] [--budget=SECONDS] [--mode=node|browser] [--prog=/bin/sysbench]
//        [--args=--json] [--args-NAME=...] [--query=scale=1] [--query-NAME=...] [--cpu=LIST] [--report]
//        [--mode=shot --script=FILE]   tools/shot.mjs with FILE as its script (prog is the init)
//        [--mode=browser --script=FILE --prog=]   FILE instead of page-log.mjs; an empty prog
//                                                  boots the desktop (no cmdline)
// A script prints one JSON object {"results":[{name, unit, value}...]} on stdout, as sysbench does.
//
// The first side is the reference. --report prints the table from the state file and runs nothing.
import { spawnSync } from 'node:child_process';
import fs from 'node:fs';
import path from 'node:path';

const args = process.argv.slice(2);
const opt = (n, d) => { const a = args.find((x) => x.startsWith(`--${n}=`)); return a ? a.slice(n.length + 3) : d; };
const sides = opt('sides', '').split(',').filter(Boolean).map((s) => {
  const [name, where] = s.split('='); const [tree, build = 'build'] = where.split(':');
  return { name, tree: path.resolve(tree), build };
});
if (sides.length < 2) { console.error('need --sides=NAME=TREE:BUILD,NAME=TREE:BUILD,...'); process.exit(2); }
const rounds = Number(opt('rounds', 16));
const budget = Number(opt('budget', 0));
const mode = opt('mode', 'node');
const prog = opt('prog', '/bin/sysbench');
const pargs = opt('args', '--json');
const cpu = opt('cpu', '');
const sargs = (s) => opt(`args-${s.name}`, pargs); // --args-NAME=... gives one side its own arguments
const stateFile = opt('state', '');
if (!stateFile) { console.error('need --state=FILE.json'); process.exit(2); }
const script = opt('script', '');
const bargs = args.filter((x) => x.startsWith('--browser-arg=')).map((x) => x.slice(14)); // --browser-arg=X (repeatable) goes to tools/browser.mjs as X
const squery = (s) => opt(`query-${s.name}`, opt('query', 'scale=1')); // --query-NAME=... gives one side its own page query
const ownq = sides.map((s) => opt(`query-${s.name}`, '') + opt(`cmdline-${s.name}`, '') + opt(`env-${s.name}`, '')).join('|');
// --cmdline-NAME=... is put before init= in one side's kernel command line (browser mode);
// --env-NAME=K=V[,K=V] sets environment variables for one side's run (node and shot modes).
const key = JSON.stringify({ sides, mode, prog, pargs, cpu, own: sides.map((s) => opt(`args-${s.name}`, '')).join('|') || undefined, script: script || undefined, ownq: ownq.replace(/\|/g, '') ? ownq : undefined, bargs: bargs.length ? bargs : undefined });
let state = { key, rounds: [], loads: [], busy: [] };
if (fs.existsSync(stateFile)) {
  state = JSON.parse(fs.readFileSync(stateFile, 'utf8'));
  if (state.key !== key) { console.error(`${stateFile} holds another comparison: use a new state file`); process.exit(2); }
}
const load = () => Number(fs.readFileSync('/proc/loadavg', 'utf8').split(' ')[0]);
function busy() { // other processes at 20% of a core or more (second frame of top)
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
    cmd = ['node', path.join(s.tree, 'tools/run.mjs'), `--build=${s.build}`, `--init=${prog}`, `--args=${sargs(s)}`];
  } else if (mode === 'shot') {
    cmd = ['node', path.join(s.tree, 'tools/shot.mjs'), `--build=${s.build}`, `--init=${prog}`, '--size=1280x720', '--quiet', `--script=${path.resolve(script)}`];
  } else {
    const q = squery(s) + (prog ? `&cmdline=${encodeURIComponent(`${opt(`cmdline-${s.name}`, '') ? opt(`cmdline-${s.name}`, '') + ' ' : ''}init=${prog} -- ${sargs(s)}`)}` : '');
    cmd = ['node', path.join(s.tree, 'tools/browser.mjs'), `--build=${s.build}`, `--query=${q}`, `--script=${script ? path.resolve(script) : path.join(s.tree, 'tools/bench/page-log.mjs')}`, ...bargs];
  }
  if (cpu) cmd = ['taskset', '-c', cpu, ...cmd];
  const env = { ...process.env };
  for (const kv of opt(`env-${s.name}`, '').split(',').filter(Boolean)) { const i = kv.indexOf('='); env[kv.slice(0, i)] = kv.slice(i + 1); }
  const r = spawnSync(cmd[0], cmd.slice(1), { encoding: 'utf8', timeout: 120000, cwd: s.tree, env });
  const out = r.stdout || '';
  const i = out.indexOf('{'), j = out.lastIndexOf('}');
  if (i < 0 || j < 0) throw new Error(`no JSON from ${s.name}:\n${out.slice(-400)}\n${(r.stderr || '').slice(-400)}`);
  const o = {};
  for (const row of JSON.parse(out.slice(i, j + 1)).results) o[row.name] = { unit: row.unit, value: row.value };
  return o;
}
const retry = (s) => { try { return runOnce(s); } catch (e) { process.stderr.write(`retrying after: ${e.message.slice(0, 300)}\n`); return runOnce(s); } };

if (!args.includes('--report')) {
  const t0 = Date.now();
  let longest = 0;
  state.busy.push({ at: new Date().toTimeString().slice(0, 8), what: 'start', list: busy() });
  while (state.rounds.length < rounds) {
    if (budget && (Date.now() - t0) / 1000 + longest * 1.15 > budget) break; // the next round would not fit
    if (load() >= Number(opt('max-load', 3.5))) { process.stderr.write(`stopped before round ${state.rounds.length + 1}: load ${load()}\n`); break; }
    const k = state.rounds.length, n = sides.length;
    let order = sides.map((_, i) => (i + k) % n);
    if (k % 2) order = order.reverse();
    const tr = Date.now(), round = {}, l = load();
    for (const i of order) round[sides[i].name] = retry(sides[i]);
    state.rounds.push(round); state.loads.push(l);
    longest = Math.max(longest, (Date.now() - tr) / 1000);
    fs.writeFileSync(stateFile, JSON.stringify(state));
    process.stderr.write(`round ${k + 1}/${rounds} (${((Date.now() - tr) / 1000).toFixed(0)} s, load before it ${l})\n`);
  }
  state.busy.push({ at: new Date().toTimeString().slice(0, 8), what: 'end', list: busy() });
  fs.writeFileSync(stateFile, JSON.stringify(state));
}

const sorted = (v) => [...v].sort((x, y) => x - y);
const q = (s, p) => { const i = (s.length - 1) * p, lo = Math.floor(i), hi = Math.ceil(i); return s[lo] + (s[hi] - s[lo]) * (i - lo); };
const f = (x) => (x >= 100 ? x.toFixed(0) : x >= 10 ? x.toFixed(1) : x.toFixed(2));
const p = (x, n) => String(x).padStart(n);
const R = state.rounds;
console.log(`mode ${mode}, ${prog}, ${R.length} of ${rounds} rounds, order rotated and reversed each round${cpu ? `, pinned to cpu ${cpu}` : ''}`);
for (const s of sides) console.log(`  ${s.name.padEnd(8)} ${s.tree}:${s.build}`);
if (R.length) console.log(`load average (1 minute) before each round: lowest ${Math.min(...state.loads)}, highest ${Math.max(...state.loads)}`);
for (const b of state.busy) console.log(`other processes at 20% of a core or more, ${b.what} ${b.at}: ${b.list.length ? b.list.join('; ') : 'none'}`);
if (!R.length) process.exit(0);
const ref = sides[0].name;
console.log(`per side: best / median, then against ${ref}: ratio of bests, ratio of medians, median of the per-round ratios`);
for (const name of Object.keys(R[0][ref])) {
  const col = (side) => R.map((r) => r[side][name]?.value).filter((x) => typeof x === 'number');
  const a = col(ref), as = sorted(a);
  if (!a.length) continue;
  console.log(`${name} (${R[0][ref][name].unit})`);
  for (const s of sides) {
    const v = col(s.name), vs = sorted(v);
    if (v.length !== a.length) { console.log(`  ${s.name.padEnd(8)} incomplete`); continue; }
    let line = `  ${s.name.padEnd(8)}${p(f(vs[0]), 8)} /${p(f(q(vs, 0.5)), 7)}`;
    if (s.name !== ref) line += `   ${(vs[0] / as[0]).toFixed(3)}  ${(q(vs, 0.5) / q(as, 0.5)).toFixed(3)}  ${q(sorted(v.map((x, i) => x / a[i])), 0.5).toFixed(3)}`;
    console.log(line);
  }
}
