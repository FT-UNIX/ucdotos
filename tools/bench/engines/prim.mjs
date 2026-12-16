// SPDX-License-Identifier: GPL-2.0-or-later
// The primitive-cost table (measure.mjs) in one engine, or in several engines alternately.
//
//   node tools/bench/engines/prim.mjs --engines=node,chromium [--runs=8] [--only=REGEX]
//        [--batch-ms=30] [--batches=5] [--modes=main,jspi] [--dir=build-engines]
//        [--json=FILE]   also write every run's rows to FILE
//        [--any-load]    do not wait for a quiet machine and do not take the quiet lock
//                        (the output then says so; not a timing to quote)
//
// Engines are named as in common.mjs (node, chromium, an Electron path, +ib, +nosandbox,
// +v8=..., +cr=...). The engines run in turn, --runs times (A, B, A, B, ...), each run in a
// fresh process; the order of the engines is reversed every round. Printed per row and
// engine: best = the fastest batch of any run; q1 and med = lower quartile and median over
// the runs of each run's median batch; cold = the fastest first call of any run. ns per
// operation unless the row says us. Naming an engine twice gives a control (same against
// same). The output starts with the load and the other busy processes at start and end.
// Build first: sh tools/bench/engines/build.sh ; set TMPDIR to a build* directory.
import fs from 'node:fs';
import path from 'node:path';
import { spawnSync } from 'node:child_process';
import { here, root, parseEngine, nodeCommand, load, stat, fmt, quiet, conditions, roundOrder, tmpInBuild } from './common.mjs';

const args = process.argv.slice(2);
const opt = (n, d) => { const a = args.find((x) => x.startsWith(`--${n}=`)); return a ? a.slice(n.length + 3) : d; };
const dir = path.resolve(opt('dir', path.join(root, 'build-engines')));
const mopts = { only: opt('only', ''), batchMs: Number(opt('batch-ms', 30)), batches: Number(opt('batches', 5)), modes: opt('modes', 'main,jspi').split(',') };
const self = new URL(import.meta.url).pathname;

if (args.includes('--child')) {
  const { measure } = await import('./measure.mjs');
  const result = await measure({ ...mopts, load: async (name) => fs.promises.readFile(path.join(dir, name)) });
  result.engine = `${process.versions.electron ? 'electron ' + process.versions.electron : 'node ' + process.version}, v8 ${process.versions.v8}`;
  process.stdout.write('RESULT' + JSON.stringify(result) + '\n');
  process.exit(0);
}

async function runOnce(e) {
  if (e.kind === 'chromium') {
    const { withChromium } = await import('./chrome.mjs');
    return withChromium({ dirs: [dir, here], flags: e.chromiumFlags }, async (page) => {
      const r = await page.eval(`import('/measure.mjs').then((m) => m.measure({ ...${JSON.stringify(mopts)}, load: async (name) => { const r = await fetch('/' + name); if (!r.ok) throw new Error(name); return r.arrayBuffer(); } }))`, 110000);
      r.engine = `${page.version.product}, v8 ${page.version.jsVersion}`;
      return r;
    });
  }
  const c = nodeCommand(e, self, ['--child', ...args.filter((a) => /^--(only|batch-ms|batches|modes|dir)=/.test(a))]);
  const r = spawnSync(c.file, c.args, { encoding: 'utf8', maxBuffer: 1 << 26, timeout: 110000, env: c.env });
  const line = (r.stdout || '').split('\n').find((l) => l.startsWith('RESULT'));
  if (!line) throw new Error(`no result from ${e.spec}:\n${r.stdout}\n${r.stderr}`);
  return JSON.parse(line.slice(6));
}

const engines = opt('engines', opt('engine', 'node')).split(',').map(parseEngine);
const runs = Number(opt('runs', 1));
const anyLoad = args.includes('--any-load');
tmpInBuild();
const all = engines.map(() => []);
let env;
await quiet({ maxLoad: anyLoad ? Infinity : 3, who: `opt-engines agent (prim.mjs ${engines.map((e) => e.spec).join(' vs ')})` }, async (q) => {
  env = q;
  for (let k = 0; k < runs; k++) {
    for (const i of roundOrder(engines.length, k)) {
      const r = await runOnce(engines[i]);
      engines[i].label = r.engine;
      all[i].push(r.rows);
      q.tick();
    }
    process.stderr.write(`run ${k + 1}/${runs}, load ${load()}\n`);
  }
});
const head = [`${runs} run(s) per engine, order reversed every round${anyLoad ? ' (taken at any load, without the lock: not a timing to quote)' : ''}; ${new Date().toISOString().slice(0, 16).replace('T', ' ')} UTC`, ...conditions(env)];
if (opt('json', '')) fs.writeFileSync(opt('json', ''), JSON.stringify({ engines: engines.map((e) => ({ spec: e.spec, label: e.label })), conditions: head, runs: all }));

console.log(head.join('\n'));
engines.forEach((e, i) => console.log(`  ${String.fromCharCode(65 + i)} = ${e.spec}  (${e.label})`));
const L = (i) => String.fromCharCode(65 + i);
const cols = engines.map((_, i) => `${L(i)} cold`.padStart(8) + `${L(i)} best`.padStart(8) + `${L(i)} q1`.padStart(8) + `${L(i)} med`.padStart(8)).join(' |');
console.log('row'.padEnd(60) + ' mode ' + cols + (engines.length > 1 ? '  med X/A' : ''));
const key = (r) => r.name + '\0' + r.mode;
for (const r0 of all[0][0]) {
  const cells = engines.map((_, i) => {
    const rs = all[i].map((rows) => rows.find((r) => key(r) === key(r0))).filter(Boolean);
    if (!rs.length) return null;
    const cold = rs.map((r) => r.cold).filter((x) => x != null);
    const m = stat(rs.map((r) => r.median));
    return { cold: cold.length ? Math.min(...cold) : null, best: Math.min(...rs.map((r) => r.best)), q1: m.q1, median: m.median };
  });
  const line = r0.name.padEnd(60).slice(0, 60) + ' ' + r0.mode.padEnd(5) + cells.map((c) => (c ? fmt(c.cold).padStart(8) + fmt(c.best).padStart(8) + fmt(c.q1).padStart(8) + fmt(c.median).padStart(8) : ''.padStart(32))).join(' |');
  console.log(line + (cells.length > 1 && cells[0] ? '  ' + cells.slice(1).map((c) => (c ? (c.median / cells[0].median).toFixed(2) : '-')).join(' ') : ''));
}
process.exit(0);
