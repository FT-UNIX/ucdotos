// SPDX-License-Identifier: GPL-2.0-or-later
// Branch mispredictions per operation of one primitive loop of prim.wasm, under Node, with
// the default speculation setting and with Chromium's renderer setting. Uses the native
// helpers brmiss and specwrap (build.sh makes them). Each side runs the loop with N and
// with 5N operations in fresh processes; the difference divided by 4N is the loop's own
// count, start-up and warm-up cancel.
//
//   node tools/bench/engines/brmiss.mjs [--n=20000000] ROW...
//   rows: t_switch  t_interp  t_memcpy:64  t_memset:64  t_import  t_sys7  t_call_indirect  t_copy_to_user:64  t_fibdeep ...
//         (an exported loop of prim.c, with its second argument after a colon; @nojt after
//         the name uses prim-nojt.wasm)
import fs from 'node:fs';
import path from 'node:path';
import { spawnSync } from 'node:child_process';
import { root } from './common.mjs';

const dir = path.join(root, 'build-engines');
if (process.argv[2] === '--child') {
  const [, , , file, fn, arg, n] = process.argv;
  const inst = (f, imports = {}) => new WebAssembly.Instance(new WebAssembly.Module(fs.readFileSync(path.join(dir, f))), imports).exports;
  const callee = inst('callee.wasm');
  const tramp = inst('tramp.wasm', { k: { sys: callee.sys }, p: { pid: new WebAssembly.Global({ value: 'i32', mutable: false }, 1) } });
  const P = inst(file, { x: { f2: callee.f2, sys7: tramp.c, sys8: callee.sys, now: callee.one, block: callee.nop } });
  const umem = new WebAssembly.Memory({ initial: 18 });
  const shim = inst('shim.wasm', { k: { mem: P.memory }, p: { mem: umem } });
  const t = P.__indirect_function_table, slot = t.grow(3);
  t.set(slot, shim.i); t.set(slot + 1, shim.o); t.set(slot + 2, shim.s);
  P.shim_set(slot);
  const f = P[fn], a = Number(arg);
  for (let i = 0; i < 400; i++) f(50000, a);          // warm up: the same in every run
  await new Promise((r) => setTimeout(r, 300));       // let the optimising compiler finish
  const per = 1000000;
  for (let done = 0; done < Number(n); done += per) f(per, a);
  process.exit(0);
}
const args = process.argv.slice(2);
const N = Number((args.find((a) => a.startsWith('--n=')) || '--n=20000000').slice(4));
const rows = args.filter((a) => !a.startsWith('--'));
const self = new URL(import.meta.url).pathname;
const count = (wrap, file, fn, arg, n) => {
  const r = spawnSync('nice', ['-n', '19', ...wrap, path.join(dir, 'brmiss'), process.execPath, self, '--child', file, fn, String(arg), String(n)], { encoding: 'utf8' });
  const m = r.stderr.match(/brmiss: branches (\d+) misses (\d+)/);
  if (!m) throw new Error(r.stderr);
  return { branches: Number(m[1]), misses: Number(m[2]) };
};
console.log(`per operation, from the difference between ${N} and ${5 * N} operations (Node ${process.version}); load ${fs.readFileSync('/proc/loadavg', 'utf8').split(' ')[0]}`);
console.log('row'.padEnd(26) + 'default: branches  mispredicted | renderer setting: branches  mispredicted');
for (const row of rows) {
  const [name, arg = '0'] = row.split(':');
  const [fn, variant] = name.split('@');
  const file = variant === 'nojt' ? 'prim-nojt.wasm' : variant === 'u' ? 'prim-u.wasm' : 'prim.wasm';
  const out = [];
  for (const wrap of [[], [path.join(dir, 'specwrap'), 'ib']]) {
    const a = count(wrap, file, fn, arg, N), b = count(wrap, file, fn, arg, 5 * N);
    out.push(((b.branches - a.branches) / (4 * N)).toFixed(2).padStart(17) + ((b.misses - a.misses) / (4 * N)).toFixed(3).padStart(14));
  }
  console.log(row.padEnd(26) + out.join(' |        '));
}
