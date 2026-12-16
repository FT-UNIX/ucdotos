// SPDX-License-Identifier: GPL-2.0-or-later
// Time every workload on several allocator builds, alternating (A, B, C, A, B, C, ...) so
// that all of them see the same machine load. Follows the machine rules of this project:
// it refuses to start above --maxload (default 3), takes the quiet lock for the length of
// the run (at most 10 minutes) and writes the load next to the results.
//
//   node tools/bench/alloc/time.mjs --builds=base:build-ab-base,bt:build-ab-bt,... [--rounds=8] [--runs=3]
//        [--mode=node|browser] [--native=build-native/abench-glibc] [--traces=build-alloc-traces/set]
//        [--out=FILE.json] [--maxload=N, 3 at most]
//
// Build directories come from tools/bench/alloc/mkimage.sh (browser mode uses their dist/).
// Each run starts abench once (--runs replays of every workload in one process) and, when
// the image has it, ubench's malloc row. Per workload and build the table shows the best
// and the median, over the rounds, of the best replay of each run, in milliseconds; and the
// median of the cold first replays. --native adds the host's allocator (Node mode only).
import { spawnSync } from 'node:child_process';
import fs from 'node:fs';
import path from 'node:path';

const args = process.argv.slice(2);
const opt = (n, d) => { const a = args.find((x) => x.startsWith(`--${n}=`)); return a ? a.slice(n.length + 3) : d; };
const root = new URL('../../..', import.meta.url).pathname;
const mode = opt('mode', 'node');
const rounds = Number(opt('rounds', 8)), runs = Number(opt('runs', 3)), maxload = Math.min(3, Number(opt('maxload', 3)));   // the limit can be lowered, not raised
const builds = opt('builds', '').split(',').filter(Boolean).map((s) => { const [name, dir] = s.split(':'); return { name, dir: dir || name }; });
const native = opt('native', '');
const traces = path.resolve(root, opt('traces', 'build-alloc-traces/set'));
if (native && mode === 'node') builds.push({ name: 'glibc', native: path.resolve(root, native) });
const load = () => Number(fs.readFileSync('/proc/loadavg', 'utf8').split(' ')[0]);
const LOCK = (process.env.UC_ROOT || process.env.HOME + '/uc-os') + '/.track/bench.lock';
const env = { ...process.env, TMPDIR: path.join(root, 'build-tmp') };

function json(text) {
  const i = text.indexOf('{'), j = text.lastIndexOf('}');
  if (i < 0 || j < 0) throw new Error('no JSON in: ' + text.slice(-300));
  return JSON.parse(text.slice(i, j + 1)).results;
}
function program(b, prog, pargs) {
  if (b.native) {
    if (prog !== '/bin/abench') return [];
    const files = fs.readdirSync(traces).filter((f) => f.endsWith('.atr')).map((f) => path.join(traces, f));
    return json(spawnSync('nice', ['-n', '19', b.native, ...pargs.split(' '), ...files], { encoding: 'utf8', timeout: 60000 }).stdout || '');
  }
  let r;   // every run at nice 19 and at most 60 seconds (machine rules)
  if (mode === 'node') r = spawnSync('nice', ['-n', '19', 'node', path.join(root, 'tools/run.mjs'), `--build=${b.dir}`, `--init=${prog}`, `--args=${pargs}`], { encoding: 'utf8', timeout: 60000 });
  else {
    const q = `scale=1&cmdline=${encodeURIComponent(`init=${prog} -- ${pargs}`)}`;
    r = spawnSync('nice', ['-n', '19', 'node', path.join(root, 'tools/browser.mjs'), `--build=${b.dir}`, `--query=${q}`, `--script=${path.join(root, 'tools/bench/page-log.mjs')}`], { encoding: 'utf8', timeout: 60000, cwd: root, env });
  }
  return json(r.stdout || '');
}

const l0 = load();
if (l0 >= maxload) { console.error(`load is ${l0}, at or above ${maxload}: not measuring. Run again when the machine is quiet.`); process.exit(3); }
let locked = false;
try { fs.mkdirSync(LOCK); } catch { console.error(`${LOCK} exists: someone else is measuring. Not starting.`); process.exit(3); }
locked = true;
fs.writeFileSync(path.join(LOCK, 'owner'), `opt-alloc (tools/bench/alloc/time.mjs, ${mode}) until ${new Date(Date.now() + 10 * 60000).toTimeString().slice(0, 5)}\n`);
const unlock = () => { if (locked) { locked = false; try { fs.unlinkSync(path.join(LOCK, 'owner')); } catch {} try { fs.rmdirSync(LOCK); } catch {} } };
process.on('exit', unlock);
for (const s of ['SIGINT', 'SIGTERM']) process.on(s, () => { unlock(); process.exit(1); });

const data = {};   // workload -> build -> { best: [], med: [], first: [] }
const loads = [];
const t0 = Date.now();
const hasUbench = builds.some((b) => !b.native && fs.existsSync(path.join(root, b.dir, 'bin/ubench')));
for (let k = 0; k < rounds; k++) {
  if (Date.now() - t0 > 9 * 60000) { console.error(`stopping after ${k} rounds: the lock allows 10 minutes`); break; }
  for (const b of builds) {
    loads.push(load());
    let rows;
    try { rows = program(b, '/bin/abench', `--json --runs ${runs}`); if (hasUbench && !b.native) rows = rows.concat(program(b, '/bin/ubench', '--json --only malloc --runs 5').map((r) => ({ ...r, name: 'ubench-' + r.name }))); }
    catch (e) { console.error(`round ${k + 1}, ${b.name}: ${e.message.slice(0, 200)}`); continue; }
    for (const r of rows) {
      const d = ((data[r.name] ||= {})[b.name] ||= { best: [], med: [], first: [] });
      d.best.push(r.value); d.med.push(r.median); d.first.push(r.first_batch);
    }
  }
  process.stderr.write(`round ${k + 1}/${rounds}, load ${load()}\n`);
}
unlock();
const sorted = (v) => [...v].sort((x, y) => x - y);
const med = (v) => { const s = sorted(v); return s.length % 2 ? s[(s.length - 1) / 2] : (s[s.length / 2 - 1] + s[s.length / 2]) / 2; };
const f = (x) => (x >= 100 ? x.toFixed(0) : x >= 10 ? x.toFixed(1) : x.toFixed(2));
const lmin = Math.min(...loads), lmax = Math.max(...loads);
console.log(`mode ${mode}, ${rounds} rounds, ${runs} replays per run, alternating; load average ${lmin} to ${lmax} during the run; ${new Date().toISOString()}`);
console.log('milliseconds per replay: best / median over the rounds (of the best replay of each run), then the median cold first replay; x = median against ' + builds[0].name);
console.log('workload'.padEnd(18) + builds.map((b) => b.name.padStart(28)).join(''));
for (const w of Object.keys(data).sort()) {
  const base = data[w][builds[0].name];
  console.log(w.padEnd(18) + builds.map((b) => {
    const d = data[w][b.name];
    if (!d) return ''.padStart(28);
    return `${f(sorted(d.best)[0])} / ${f(med(d.best))} c${f(med(d.first))} x${base ? (med(d.best) / med(base.best)).toFixed(2) : '?'}`.padStart(28);
  }).join(''));
}
if (opt('out', '')) fs.writeFileSync(path.resolve(root, opt('out', '')), JSON.stringify({ mode, rounds, runs, loadMin: lmin, loadMax: lmax, when: new Date().toISOString(), builds: builds.map((b) => b.name), data }, null, 1));
