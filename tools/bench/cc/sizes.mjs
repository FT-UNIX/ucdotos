// SPDX-License-Identifier: GPL-2.0-or-later
// Code size of every kernel of kernels.c, per code generator: the bytes of the function
// bodies in the object file (body size field, locals and code), helpers counted with
// the kernel that uses them (clang -O2 inlines most of them, our cc inlines none).
// Sizes come from `llvm-objdump -t`. In an object file every relocated field (call
// target, data address, global index) is a 5-byte padded LEB128 for all compilers.
//
//   node tools/bench/cc/sizes.mjs OBJDIR [variant ...]     (default: o2 o0 cc)
//   reads OBJDIR/k.VARIANT.o, as tools/bench/cc/build.sh writes them
import { spawnSync } from 'node:child_process';
import fs from 'node:fs';
import path from 'node:path';

const [dir, ...rest] = process.argv.slice(2);
if (!dir) { console.error('usage: sizes.mjs OBJDIR [variant ...]'); process.exit(2); }
const variants = rest.length ? rest : ['o2', 'o0', 'cc'];
const here = path.dirname(new URL(import.meta.url).pathname);
const kernels = [...fs.readFileSync(path.join(here, 'kernels.h'), 'utf8').matchAll(/^\s*X\((\w+),/gm)].map((m) => m[1]);
const helper = {
  isort: 'sort', qsort_u: 'sort', fibr: 'fib', is_space: 'token', is_idstart: 'token', is_idchar: 'token',
  my_strlen: 'strscan', my_strcmp: 'strscan', my_strchr: 'strscan', my_memcmp: 'strscan', keyword_index: 'strscan',
  tree_insert: 'tree', tree_find: 'tree', tree_walk: 'tree', vm_run: 'interp', u64_digits: 'int64',
  imin: 'calls', imax: 'calls', clampi: 'calls', iabs: 'calls', vb_put: 'calls', vb_get: 'calls', rotl: 'calls', mixstep: 'calls',
  clamp255: 'blend', parse_uint: 'outparam', fmt_uint: 'outparam', pt_add: 'outparam', divmod: 'outparam',
};
const table = {};
for (const v of variants) {
  const r = spawnSync('llvm-objdump', ['-t', path.join(dir, `k.${v}.o`)], { encoding: 'utf8' });
  if (r.status !== 0) { console.error(r.stderr); process.exit(1); }
  const per = {};
  for (const line of r.stdout.split('\n')) {
    const m = line.match(/^[0-9a-f]+ \S+\s+F CODE\s+([0-9a-f]+)\s+(?:\.hidden\s+)?(\S+)$/);
    if (!m) continue;
    let name = m[2];
    if (name.startsWith(v + '_')) name = name.slice(v.length + 1);
    const k = kernels.includes(name) ? name : helper[name];
    if (!k) { console.error(`sizes: ${v}: function ${m[2]} belongs to no kernel`); continue; }
    (per[k] ||= { bytes: 0, funcs: 0 }).bytes += parseInt(m[1], 16);
    per[k].funcs++;
  }
  table[v] = per;
}
const pad = (s, n) => String(s).padStart(n);
console.log('kernel'.padEnd(10) + variants.map((v) => pad(v + ' bytes', 12) + pad('funcs', 6)).join('') + variants.slice(1).map((v) => pad(`${v}/${variants[0]}`, 9)).join(''));
const tot = variants.map(() => 0);
for (const k of kernels) {
  let line = k.padEnd(10);
  variants.forEach((v, i) => { const e = table[v][k] || { bytes: 0, funcs: 0 }; tot[i] += e.bytes; line += pad(e.bytes, 12) + pad(e.funcs, 6); });
  for (const v of variants.slice(1)) line += pad(((table[v][k]?.bytes || 0) / table[variants[0]][k].bytes).toFixed(2), 9);
  console.log(line);
}
console.log('total'.padEnd(10) + tot.map((t) => pad(t, 12) + pad('', 6)).join('') + tot.slice(1).map((t) => pad((t / tot[0]).toFixed(2), 9)).join(''));
