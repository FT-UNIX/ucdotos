// SPDX-License-Identifier: GPL-2.0-or-later
// Run build-engines/ibcost (native code, see ibcost.c) alternately with the default
// speculation setting and with Chromium's renderer setting (through specwrap), and print
// best and median of each row.
//
//   node tools/bench/engines/ibcost.mjs [--runs=8] [--any-load]
import path from 'node:path';
import { spawnSync } from 'node:child_process';
import { root, stat, fmt, quiet, conditions, roundOrder } from './common.mjs';

const args = process.argv.slice(2);
const runs = Number((args.find((a) => a.startsWith('--runs=')) || '--runs=8').slice(7));
const bin = path.join(root, 'build-engines/ibcost'), wrap = path.join(root, 'build-engines/specwrap');
const sides = [['default (as Node runs)', [bin]], ['indirect branch speculation disabled (as a Chromium renderer runs)', [wrap, 'ib', bin]]];
const data = sides.map(() => ({}));
let env;
await quiet({ maxLoad: args.includes('--any-load') ? Infinity : 3, who: 'opt-engines agent (ibcost)' }, async (q) => {
  env = q;
  for (let k = 0; k < runs; k++) for (const i of roundOrder(sides.length, k)) {
    const out = spawnSync('nice', ['-n', '19', ...sides[i][1]], { encoding: 'utf8' }).stdout;
    for (const m of out.matchAll(/^ {2}(.+?)\s+([0-9.]+)$/gm)) (data[i][m[1]] ||= []).push(Number(m[2]));
  }
});
console.log(`native code, ns per iteration, ${runs} runs per side, order reversed every round`);
console.log(conditions(env).join('\n'));
sides.forEach((s, i) => console.log(`  ${String.fromCharCode(65 + i)} = ${s[0]}`));
console.log('row'.padEnd(54) + '  A best   A med |  B best   B med   med B/A');
for (const name of Object.keys(data[0])) {
  const a = stat(data[0][name]), b = stat(data[1][name]);
  console.log(name.padEnd(54) + fmt(a.best).padStart(8) + fmt(a.median).padStart(8) + ' |' + fmt(b.best).padStart(8) + fmt(b.median).padStart(8) + '   ' + (b.median / a.median).toFixed(2));
}
