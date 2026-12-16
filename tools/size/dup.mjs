// SPDX-License-Identifier: GPL-2.0-or-later
// How much of the programs in /bin is the same library code linked again into each one.
// Every function body of every program is given an origin by its name (the name section
// that wasm-ld writes): libc (and crt0), libgfx, libui, or the program itself. The names
// defined by each library come from llvm-nm on the build's archives. Bodies are also
// compared byte for byte (a hash), because the same C function does not always give the
// same bytes: call targets and data addresses differ from program to program.
//   node tools/size/dup.mjs --build=build-NAME [--top=20]
import { readFileSync, existsSync } from 'node:fs';
import { execFileSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import { gzipSync } from 'node:zlib';
import { attribute } from './gzattr.mjs';
import { parse } from './wasm.mjs';

const arg = (k, d) => { const a = process.argv.find((x) => x.startsWith('--' + k + '=')); return a ? a.slice(k.length + 3) : d; };
const B = arg('build', 'build'), TOP = +arg('top', 20);
const fmt = (n) => Math.round(n).toLocaleString('en-US');

function defined(file) { // names of the functions an archive or object defines
  const set = new Set();
  const txt = execFileSync('llvm-nm', ['--defined-only', file], { encoding: 'utf8', maxBuffer: 1 << 26 });
  for (const line of txt.split('\n')) { const m = line.match(/^[0-9a-f]+ ([TtWw]) (.+)$/); if (m) set.add(m[2]); }
  return set;
}
const libs = [['libui', defined(`${B}/libui.a`)], ['libgfx', defined(`${B}/libgfx.a`)], ['libc and crt0', defined(`${B}/libc.a`)]];
libs[2][1].add('_start');
const byName = (name) => { if (!name) return 'no name'; for (const [k, s] of libs) if (s.has(name)) return k; return 'the program itself'; };
// --map=FILE: the output of a build made with ULDFLAGS+=-Wl,--print-map (make prints
// "LINK name" before each map). It names the object file every function came from, which
// is exact; names alone confuse a program's own function with a library one of the same name.
const mapOrigin = new Map(); // "program:file offset of the function" -> origin
if (arg('map', '')) {
  let prog = null, code = 0; // offsets in the map count from the section line, ours from the section payload
  for (const line of readFileSync(arg('map', ''), 'utf8').split('\n')) {
    const l = line.match(/^\s+LINK\s+(\S+)/);
    if (l) { prog = l[1]; continue; }
    const c = line.match(/^\s+-\s+([0-9a-f]+)\s+[0-9a-f]+ CODE$/);
    if (c) { code = parseInt(c[1], 16); continue; }
    const m = line.match(/^\s+-\s+([0-9a-f]+)\s+[0-9a-f]+\s{9}(\S.*):\(([^)]*)\)$/);
    if (!m || !prog) continue;
    const o = /libui\.a\(/.test(m[2]) ? 'libui' : /libgfx\.a\(/.test(m[2]) ? 'libgfx' : /libc\.a\(|crt0_[23]\.o/.test(m[2]) ? 'libc and crt0' : 'the program itself';
    mapOrigin.set(prog + ':' + (parseInt(m[1], 16) - code), o);
  }
}
const origin = (name, prog, at) => mapOrigin.size ? (mapOrigin.get(prog + ':' + at) || 'not in the map') : byName(name);

const tar = readFileSync(`${B}/initrd.tar`);
const gzPath = [`${B}/initrd.tar.gz`, `${B}/dist/initrd.tar.gz`].find(existsSync);
const gz = gzPath ? readFileSync(gzPath) : gzipSync(tar, { level: 9 });
const { bits } = attribute(gz);
const cum = new Float64Array(bits.length + 1);
for (let i = 0; i < bits.length; i++) cum[i + 1] = cum[i] + bits[i];
const gzBytes = (a, b) => (cum[b] - cum[a]) / 8;

const dec = new TextDecoder();
const str = (o, n) => { let e = o; while (e < o + n && tar[e]) e++; return dec.decode(tar.subarray(o, e)); };
const progs = [];
for (let off = 0; off + 512 <= tar.length && tar[off];) {
  const path = ((str(off + 345, 155) ? str(off + 345, 155) + '/' : '') + str(off, 100)).replace(/^\.\//, '');
  const size = parseInt(str(off + 124, 12).trim() || '0', 8);
  if (path.startsWith('bin/') && size > 8 && tar[off + 512] === 0 && tar[off + 513] === 0x61) progs.push({ name: path.slice(4), at: off + 512, size });
  off += 512 + ((size + 511) & ~511);
}

const funcs = []; // every function body of every program
let codeTotal = 0;
for (const p of progs) {
  const b = tar.subarray(p.at, p.at + p.size);
  const w = parse(b);
  const codeAt = w.sections.find((x) => x.name === 'code').start;
  for (const f of w.funcs) {
    const body = b.subarray(f.start, f.start + f.size);
    funcs.push({ prog: p.name, name: f.name, size: f.total, origin: origin(f.name, p.name, f.start + f.size - f.total - codeAt),
      hash: createHash('sha1').update(body).digest('hex'), gz: gzBytes(p.at + f.start + f.size - f.total, p.at + f.start + f.size) });
    codeTotal += f.total;
  }
}
console.log(`${progs.length} programs, ${funcs.length} function bodies, ${fmt(codeTotal)} bytes of function bodies\n`);

// 1. by origin
const byOrigin = new Map();
for (const f of funcs) {
  const o = byOrigin.get(f.origin) || { n: 0, size: 0, gz: 0, names: new Map(), hashes: new Map() };
  o.n++; o.size += f.size; o.gz += f.gz;
  const k = f.origin === 'the program itself' ? f.prog + '/' + f.name : f.name;
  const e = o.names.get(k) || { n: 0, max: 0, gzmax: 0, sum: 0, gzsum: 0 };
  e.n++; e.sum += f.size; e.gzsum += f.gz; if (f.size > e.max) e.max = f.size; if (f.gz > e.gzmax) e.gzmax = f.gz;
  o.names.set(k, e);
  byOrigin.set(f.origin, o);
}
console.log('| Origin | Function bodies | Distinct functions | Bytes in all programs | Bytes of one copy of each | Repeated bytes | Compressed bytes, all | Compressed, costliest copy of each | Compressed bytes spent on repeats |');
console.log('|---|---|---|---|---|---|---|---|---|');
for (const [k, o] of [...byOrigin].sort((a, b) => b[1].size - a[1].size)) {
  let one = 0, gzone = 0;
  for (const e of o.names.values()) { one += e.max; gzone += e.gzmax; }
  console.log(`| ${k} | ${fmt(o.n)} | ${fmt(o.names.size)} | ${fmt(o.size)} | ${fmt(one)} | ${fmt(o.size - one)} | ${fmt(o.gz)} | ${fmt(gzone)} | ${fmt(o.gz - gzone)} |`);
}

// 2. byte-identical bodies across the whole image
const byHash = new Map();
for (const f of funcs) { const e = byHash.get(f.hash) || { n: 0, size: f.size, gz: [], origin: f.origin, name: f.name }; e.n++; e.gz.push(f.gz); byHash.set(f.hash, e); }
let exactRep = 0, exactRepGz = 0, exactRepLib = 0;
for (const e of byHash.values()) {
  if (e.n < 2) continue;
  exactRep += (e.n - 1) * e.size;
  const g = e.gz.reduce((a, x) => a + x, 0) - Math.max(...e.gz);
  exactRepGz += g;
  if (e.origin !== 'the program itself') exactRepLib += (e.n - 1) * e.size;
}
console.log(`\nbyte-identical bodies: ${fmt(byHash.size)} distinct among ${fmt(funcs.length)}; the repeats are ${fmt(exactRep)} bytes (${(100 * exactRep / codeTotal).toFixed(1)}% of all function bodies), of which library code ${fmt(exactRepLib)}; they cost ${fmt(exactRepGz)} compressed bytes`);

// 3. the library functions that are repeated most
const rows = [];
for (const [k, o] of byOrigin) {
  if (k === 'the program itself') continue;
  for (const [name, e] of o.names) rows.push({ lib: k, name, n: e.n, max: e.max, rep: e.sum - e.max, gzrep: e.gzsum - e.gzmax });
}
rows.sort((a, b) => b.rep - a.rep);
console.log(`\n| Library function | From | Linked into | Bytes (largest copy) | Repeated bytes | Compressed bytes spent on repeats |\n|---|---|---|---|---|---|`);
for (const r of rows.slice(0, TOP)) console.log(`| ${r.name} | ${r.lib} | ${r.n} | ${fmt(r.max)} | ${fmt(r.rep)} | ${fmt(r.gzrep)} |`);

// 4. per program: how much of its code is library
console.log('\n| Program | Function bytes | libc and crt0 | libgfx | libui | its own | library share |\n|---|---|---|---|---|---|---|');
const per = new Map();
for (const f of funcs) { const p = per.get(f.prog) || {}; p[f.origin] = (p[f.origin] || 0) + f.size; p.all = (p.all || 0) + f.size; per.set(f.prog, p); }
for (const [k, p] of [...per].sort((a, b) => b[1].all - a[1].all)) {
  const own = (p['the program itself'] || 0) + (p['no name'] || 0);
  console.log(`| ${k} | ${fmt(p.all)} | ${fmt(p['libc and crt0'] || 0)} | ${fmt(p.libgfx || 0)} | ${fmt(p.libui || 0)} | ${fmt(own)} | ${(100 * (p.all - own) / p.all).toFixed(0)}% |`);
}
