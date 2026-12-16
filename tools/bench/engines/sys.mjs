// SPDX-License-Identifier: GPL-2.0-or-later
// Run a UC.OS benchmark program (sysbench, ubench, lx ...) in several engines alternately
// and print best and median of every row. Like tools/bench/ab.mjs, with the engine as the
// variable instead of the source tree.
//
//   node tools/bench/engines/sys.mjs --engines=node,chromium,node+ib,chromium+nosandbox
//        [--runs=8] [--tree=DIR] [--build=build-eng] [--prog=/bin/sysbench] [--args=--json]
//        [--only=name,name] [--field=value] [--json=FILE] [--any-load] [--timeout=100]
//
// Engines are named as in common.mjs; ENGINE@BUILD uses another build directory of the tree
// for that engine (for example a build made with other compiler flags), ENGINE@TREE:BUILD
// another tree as well (a copy made by variant.mjs), and ENGINE~ARGS
// gives the program extra arguments in that engine only (node~--clock-res 100). node-like engines
// run TREE/tools/run.mjs; chromium opens TREE/BUILD/dist (make B=BUILD dist) with the
// program as init and waits for "System halted". The program must print JSON with a
// "results" array of {name, unit, value}. Printed per row and engine: best, lower quartile
// and median of --field (default value: the program's own best batch) over the runs. The
// order of the engines is reversed every round; naming one twice gives a control. The
// output starts with the load and the other busy processes at start and end.
// If the program prints lines "NAME best_us N first_us N" instead (the guest benchmark of
// bin/lx does), give --lines and every such line becomes a row in milliseconds.
// Set TMPDIR to a build* directory first.
import fs from 'node:fs';
import path from 'node:path';
import { spawnSync } from 'node:child_process';
import { root, parseEngine, nodeCommand, load, stat, fmt, quiet, conditions, roundOrder, tmpInBuild } from './common.mjs';

const args = process.argv.slice(2);
const opt = (n, d) => { const a = args.find((x) => x.startsWith(`--${n}=`)); return a ? a.slice(n.length + 3) : d; };
const tree = path.resolve(opt('tree', root));
const prog = opt('prog', '/bin/sysbench'), pargs = opt('args', '--json');
const only = opt('only', '') ? opt('only', '').split(',') : null;
const field = opt('field', 'value');
const runs = Number(opt('runs', 8));
const timeout = Number(opt('timeout', 100)) * 1000;
const anyLoad = args.includes('--any-load');
const engines = opt('engines', 'node,chromium').split(',').map((full) => {
  const tilde = full.indexOf('~');
  const s = tilde < 0 ? full : full.slice(0, tilde);
  const at = s.lastIndexOf('@');
  const e = parseEngine(at < 0 ? s : s.slice(0, at));
  e.build = at < 0 ? opt('build', 'build-eng') : s.slice(at + 1);
  e.tree = tree;
  if (e.build.includes(':')) { e.tree = path.resolve(e.build.split(':')[0]); e.build = e.build.split(':')[1]; }
  e.spec = full;
  e.pargs = tilde < 0 ? pargs : (pargs + ' ' + full.slice(tilde + 1)).trim();
  return e;
});

function parse(out) {
  if (args.includes('--lines')) {
    const rows = [];
    for (const m of out.matchAll(/^(\w+) best_us (\d+) first_us (\d+)/gm)) rows.push({ name: m[1], unit: 'ms', value: Number(m[2]) / 1000, first_batch: Number(m[3]) / 1000 });
    if (!rows.length) throw new Error('no "NAME best_us N first_us N" lines in:\n' + out.slice(-2000));
    return rows;
  }
  const i = out.indexOf('{'), j = out.lastIndexOf('}');
  if (i < 0 || j < 0) throw new Error('no JSON in:\n' + out.slice(-2000));
  return JSON.parse(out.slice(i, j + 1)).results;
}
async function runOnce(e) {
  if (e.kind === 'chromium') {
    const { withChromium } = await import('./chrome.mjs');
    const page = `/index.html?scale=1&cmdline=${encodeURIComponent(`init=${prog}${e.pargs ? ' -- ' + e.pargs : ''}`)}`;
    return withChromium({ dirs: [path.join(e.tree, e.build, 'dist')], flags: e.chromiumFlags, page }, async (p) => {
      e.label = `${p.version.product}, v8 ${p.version.jsVersion}`;
      const t0 = Date.now();
      for (;;) {
        const text = await p.eval('document.getElementById("log") ? document.getElementById("log").textContent : ""');
        if (text.includes('System halted')) return parse(text);
        if (Date.now() - t0 > timeout) throw new Error('timed out; page log:\n' + text.slice(-1500) + '\n' + p.log.slice(-1500));
        await new Promise((r) => setTimeout(r, 200));
      }
    });
  }
  const c = nodeCommand(e, path.join(e.tree, 'tools/run.mjs'), [`--build=${e.build}`, `--init=${prog}`, `--args=${e.pargs}`]);
  const r = spawnSync(c.file, c.args, { encoding: 'utf8', maxBuffer: 1 << 26, timeout, env: c.env, cwd: e.tree });
  e.label = e.label || spawnSync(c.file, [...c.args.slice(0, c.args.indexOf(path.join(e.tree, 'tools/run.mjs'))), '-p', "(process.versions.electron ? 'electron ' + process.versions.electron : 'node ' + process.version) + ', v8 ' + process.versions.v8"], { encoding: 'utf8', env: c.env }).stdout.trim();
  return parse(r.stdout || '');
}

tmpInBuild();
const data = engines.map(() => ({}));
let env;
await quiet({ maxLoad: anyLoad ? Infinity : 3, who: `opt-engines agent (sys.mjs ${prog} ${engines.map((e) => e.spec).join(' vs ')})` }, async (q) => {
  env = q;
  for (let k = 0; k < runs; k++) {
    for (const i of roundOrder(engines.length, k)) {
      let rows;
      try { rows = await runOnce(engines[i]); } catch (err) { process.stderr.write(`retrying ${engines[i].spec} after: ${String(err.message).slice(0, 400)}\n`); rows = await runOnce(engines[i]); }
      for (const row of rows) {
        if (only && !only.includes(row.name)) continue;
        if (row[field] == null) continue;
        (data[i][row.name] ||= { unit: row.unit, v: [] }).v.push(row[field]);
      }
      q.tick();
    }
    process.stderr.write(`run ${k + 1}/${runs}, load ${load()}\n`);
  }
});
const head = [`${prog} ${pargs}, field "${field}", ${runs} run(s) per engine, order reversed every round${anyLoad ? ' (taken at any load, without the lock: not a timing to quote)' : ''}; ${new Date().toISOString().slice(0, 16).replace('T', ' ')} UTC`, ...conditions(env)];
if (opt('json', '')) fs.writeFileSync(opt('json', ''), JSON.stringify({ prog, pargs, field, engines: engines.map((e) => ({ spec: e.spec, label: e.label, build: e.build })), conditions: head, data }));
console.log(head.join('\n'));
engines.forEach((e, i) => console.log(`  ${String.fromCharCode(65 + i)} = ${e.spec}  (${e.label}, ${path.relative(root, path.join(e.tree, e.build))})`));
const L = (i) => String.fromCharCode(65 + i);
console.log('row'.padEnd(16) + 'unit ' + engines.map((_, i) => `${L(i)} best`.padStart(8) + `${L(i)} q1`.padStart(8) + `${L(i)} med`.padStart(8)).join(' |') + '   med X/A');
for (const name of Object.keys(data[0])) {
  const s = data.map((d) => (d[name] ? stat(d[name].v) : null));
  console.log(name.padEnd(16) + data[0][name].unit.padEnd(5) + s.map((x) => (x ? fmt(x.best).padStart(8) + fmt(x.q1).padStart(8) + fmt(x.median).padStart(8) : ''.padStart(24))).join(' |') +
    '   ' + s.slice(1).map((x) => (x ? (x.median / s[0].median).toFixed(2) : '-')).join(' '));
}
process.exit(0);
