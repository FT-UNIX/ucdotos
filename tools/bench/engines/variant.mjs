// SPDX-License-Identifier: GPL-2.0-or-later
// Make a private copy of the tree with one experimental change, inside a build directory,
// and build it there. The shared tree is never edited. For measurement only.
//
//   node tools/bench/engines/variant.mjs NAME [PROGS]     -> build-var/NAME/ (a tree with build-eng/ inside;
//                                                           VARIANT_ROOT names another directory than build-var)
//
//   shimloop     host only: the copy shim copies up to 64 bytes with loads and stores
//   shimchk      kernel + host: the shim checks the range itself, one call per copy
//   shimchkloop  both
//   noslice      kernel only: no time slice check in syscall_pid (breaks preemption; to
//                find what the check costs, nothing else)
//   kumem        kernel only: the kernel links lib/umem.s (short copies without
//                bulk-memory instructions) instead of lib/mem.s
//   kmem         kernel only: the kernel's memcpy and memset handle lengths up to 64 bytes
//                with a loop of 8-byte and 1-byte loads and stores (lib/kmem.s, written by
//                this script into the copy); longer ones, and every memmove, stay single
//                bulk-memory instructions
// PROGS may be the word "suites": every single-file program plus sh and bc, which is what
// the kernel, C library and shell suites need (then: sh tools/test.sh build-eng in the copy).
// Then: node tools/bench/engines/sys.mjs --tree=build-var/NAME ... , or name the variant's
// build in tools/bench/callcost.mjs --tree=build-var/NAME:build-eng
import fs from 'node:fs';
import path from 'node:path';
import { spawnSync } from 'node:child_process';
import { root } from './common.mjs';
import { buildShim } from './shims.mjs';

const name = process.argv[2];
let progs = process.argv[3] || 'sysbench ubench kbench true sh init';
if (progs === 'suites') progs = [...fs.readdirSync(path.join(root, 'bin')).filter((f) => f.endsWith('.c')).map((f) => f.slice(0, -2)), 'sh', 'bc'].join(' ');
const dst = path.join(root, process.env.VARIANT_ROOT || 'build-var', name);
fs.mkdirSync(dst, { recursive: true });
for (const d of ['abi', 'kernel', 'lib', 'libc', 'libgfx', 'libui', 'boot', 'rootfs', 'Makefile']) fs.cpSync(path.join(root, d), path.join(dst, d), { recursive: true });
fs.mkdirSync(path.join(dst, 'tools'), { recursive: true });
for (const f of ['run.mjs', 'test.sh']) fs.cpSync(path.join(root, 'tools', f), path.join(dst, 'tools', f));
fs.mkdirSync(path.join(dst, 'bin'), { recursive: true });
for (const p of progs.split(' ')) {
  const single = path.join(root, 'bin', p + '.c');
  if (fs.existsSync(single)) fs.cpSync(single, path.join(dst, 'bin', p + '.c'));
  else fs.cpSync(path.join(root, 'bin', p), path.join(dst, 'bin', p), { recursive: true });
}
const edit = (file, from, to) => {
  const f = path.join(dst, file);
  const s = fs.readFileSync(f, 'utf8');
  if (!s.includes(from)) throw new Error(`${file}: text to replace not found: ${from.slice(0, 60)}`);
  fs.writeFileSync(f, s.replace(from, to));
};
const setShim = (o) => {
  const f = path.join(dst, 'boot/host.mjs');
  const s = fs.readFileSync(f, 'utf8');
  const m = s.match(/const SHIM = new Uint8Array\(\[[\s\S]*?\]\);/);
  if (!m) throw new Error('SHIM not found in host.mjs');
  fs.writeFileSync(f, s.replace(m[0], `const SHIM = new Uint8Array([${[...buildShim(o)].join(', ')}]); // experimental: ${JSON.stringify(o)}`));
};
const kernelChecks = () => {
  edit('kernel/kernel.h', 'typedef void (*copy_fn)(u32 dst, u32 src, u32 len);', 'typedef int (*copy_fn)(u32 dst, u32 src, u32 len); /* experimental: 0 or -EFAULT */');
  edit('kernel/proc.c', '  if (!user_ok(usrc, len)) return -EFAULT;\n  cur->copy_in((u32)(usize)kdst, usrc, len);\n  return 0;', '  return cur->copy_in((u32)(usize)kdst, usrc, len);');
  edit('kernel/proc.c', '  if (!user_ok(udst, len)) return -EFAULT;\n  cur->copy_out(udst, (u32)(usize)ksrc, len);\n  return 0;', '  return cur->copy_out(udst, (u32)(usize)ksrc, len);');
};
if (name === 'shimloop') setShim({ loop: true });
else if (name === 'shimchk') { kernelChecks(); setShim({ check: true }); }
else if (name === 'shimchkloop') { kernelChecks(); setShim({ check: true, loop: true }); }
else if (name === 'noslice') edit('kernel/syscall.c', '  if (__builtin_expect((++p->nsys & 255) == 0, 0) && slice_over()) return preempt();\n', '  ++p->nsys; /* experimental: no slice check */\n');
else if (name === 'kumem') edit('Makefile', 'lib/string.c lib/fmt.c lib/mem.s\n', 'lib/string.c lib/fmt.c lib/umem.s\n');
else if (name === 'kmem') {
  const loop = (body) => `\tblock\n\tloop\n${body}\tbr\t0\n\tend_loop\n\tend_block\n`;
  const step = (v, n, op) => `\tlocal.get\t${v}\n\ti32.const\t${n}\n\ti32.${op}\n\tlocal.set\t${v}\n`;
  const kmem = `# SPDX-License-Identifier: GPL-2.0-or-later
# Experimental (tools/bench/engines/variant.mjs kmem): the kernel's memcpy and memset with
# a loop of plain loads and stores for lengths up to 64 bytes. memcpy takes the bulk
# instruction whenever the destination starts inside the source range, so it stays correct
# for the overlaps memory.copy allowed. memmove is unchanged.
\t.text
\t.globl\tmemcpy
\t.type\tmemcpy,@function
memcpy:
\t.functype\tmemcpy (i32, i32, i32) -> (i32)
\t.local\ti32, i32
\tblock
\tlocal.get\t2
\ti32.const\t64
\ti32.gt_u
\tbr_if\t0
\tlocal.get\t0
\tlocal.get\t1
\ti32.sub
\tlocal.get\t2
\ti32.lt_u
\tbr_if\t0
\tlocal.get\t0
\tlocal.set\t3
\tlocal.get\t1
\tlocal.set\t4
${loop(`\tlocal.get\t2\n\ti32.const\t8\n\ti32.lt_u\n\tbr_if\t1\n\tlocal.get\t3\n\tlocal.get\t4\n\ti64.load\t0:p2align=0\n\ti64.store\t0:p2align=0\n${step(3, 8, 'add')}${step(4, 8, 'add')}${step(2, 8, 'sub')}`)}${loop(`\tlocal.get\t2\n\ti32.eqz\n\tbr_if\t1\n\tlocal.get\t3\n\tlocal.get\t4\n\ti32.load8_u\t0\n\ti32.store8\t0\n${step(3, 1, 'add')}${step(4, 1, 'add')}${step(2, 1, 'sub')}`)}\tlocal.get\t0
\treturn
\tend_block
\tlocal.get\t0
\tlocal.get\t1
\tlocal.get\t2
\tmemory.copy\t0, 0
\tlocal.get\t0
\tend_function

\t.globl\tmemmove
\t.type\tmemmove,@function
memmove:
\t.functype\tmemmove (i32, i32, i32) -> (i32)
\tlocal.get\t0
\tlocal.get\t1
\tlocal.get\t2
\tmemory.copy\t0, 0
\tlocal.get\t0
\tend_function

\t.globl\tmemset
\t.type\tmemset,@function
memset:
\t.functype\tmemset (i32, i32, i32) -> (i32)
\t.local\ti32, i64
\tblock
\tlocal.get\t2
\ti32.const\t64
\ti32.gt_u
\tbr_if\t0
\tlocal.get\t0
\tlocal.set\t3
\tlocal.get\t1
\ti64.extend_i32_u
\ti64.const\t255
\ti64.and
\ti64.const\t72340172838076673
\ti64.mul
\tlocal.set\t4
${loop(`\tlocal.get\t2\n\ti32.const\t8\n\ti32.lt_u\n\tbr_if\t1\n\tlocal.get\t3\n\tlocal.get\t4\n\ti64.store\t0:p2align=0\n${step(3, 8, 'add')}${step(2, 8, 'sub')}`)}${loop(`\tlocal.get\t2\n\ti32.eqz\n\tbr_if\t1\n\tlocal.get\t3\n\tlocal.get\t4\n\ti64.store8\t0\n${step(3, 1, 'add')}${step(2, 1, 'sub')}`)}\tlocal.get\t0
\treturn
\tend_block
\tlocal.get\t0
\tlocal.get\t1
\tlocal.get\t2
\tmemory.fill\t0
\tlocal.get\t0
\tend_function
`;
  fs.writeFileSync(path.join(dst, 'lib/kmem.s'), kmem);
  edit('Makefile', 'lib/string.c lib/fmt.c lib/mem.s\n', 'lib/string.c lib/fmt.c lib/kmem.s\n');
} else if (name !== 'plain') throw new Error('unknown variant ' + name);
const r = spawnSync('nice', ['-n', '19', 'make', 'B=build-eng', `PROGS=${progs}`, 'dist'], { cwd: dst, encoding: 'utf8' });
process.stdout.write(r.stdout.split('\n').slice(-4).join('\n') + r.stderr);
if (r.status) process.exit(1);
console.log(`built ${dst}/build-eng`);
