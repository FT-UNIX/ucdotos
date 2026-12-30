// SPDX-License-Identifier: GPL-2.0-or-later
// The image, byte by byte: every file of initrd.tar with its raw size, the room it takes in
// the archive (header and padding) and the exact number of compressed bytes it costs in
// initrd.tar.gz (see gzattr.mjs), then the same summed by category and by wasm section.
//   node tools/size/image.mjs --build=build-NAME [--files] [--sections] [--json=FILE]
// It makes initrd.tar.gz in memory (zlib level 9) when the build has none.
import { readFileSync, existsSync, writeFileSync } from 'node:fs';
import { gzipSync } from 'node:zlib';
import { attribute } from './gzattr.mjs';
import { parse } from './wasm.mjs';

const arg = (k, d) => { const a = process.argv.find((x) => x.startsWith('--' + k + '=')); return a ? a.slice(k.length + 3) : d; };
const flag = (k) => process.argv.includes('--' + k);
const B = arg('build', 'build');
const tar = readFileSync(`${B}/initrd.tar`);
const gzPath = [`${B}/initrd.tar.gz`, `${B}/dist/initrd.tar.gz`].find(existsSync);
const gz = gzPath ? readFileSync(gzPath) : gzipSync(tar, { level: 9 });
const { out, bits, overheadBits } = attribute(gz);
if (out.length !== tar.length || Buffer.compare(Buffer.from(out), tar)) throw new Error('the .gz does not unpack to initrd.tar');
const cum = new Float64Array(bits.length + 1);
for (let i = 0; i < bits.length; i++) cum[i + 1] = cum[i] + bits[i];
const gzBytes = (a, b) => (cum[b] - cum[a]) / 8;

const TESTS = new Set(['ktest', 'kfuzz', 'libctest', 'kbench', 'sysbench', 'ubench']);
const DEMOS = new Set(['fbdemo', 'uidemo']);
function category(path, type) {
  if (type === '5') return 'directories (archive headers only)';
  if (path.startsWith('bin/')) {
    const n = path.slice(4);
    if (n === 'doom') return 'programs: doom';
    if (n === 'cc' || n === 'ld') return 'programs: cc and ld';
    if (TESTS.has(n)) return 'programs: tests and benchmarks';
    if (DEMOS.has(n)) return 'programs: demos (fbdemo, uidemo)';
    return 'programs: system and tools';
  }
  if (path.startsWith('usr/share/fonts/')) return 'fonts';
  if (path.startsWith('usr/share/man/')) return 'manual pages';
  if (path.startsWith('usr/share/themes/')) return 'themes';
  if (path.startsWith('usr/share/games/')) return 'game data';
  if (path.startsWith('usr/share/tests/')) return 'test scripts';
  if (path.startsWith('usr/share/licenses/')) return 'licence texts';
  if (path.startsWith('usr/include/') || path.startsWith('usr/lib/')) return 'compiler sysroot (headers, libraries, crt0)';
  if (path.startsWith('home/user/unix_club/')) return 'club pages';
  return 'dotfiles, configuration, launcher entries';
}

const entries = [];
const dec = new TextDecoder();
const str = (o, n) => { let e = o; while (e < o + n && tar[e]) e++; return dec.decode(tar.subarray(o, e)); };
let off = 0;
while (off + 512 <= tar.length && tar[off]) {
  const prefix = str(off + 345, 155);
  let path = (prefix ? prefix + '/' : '') + str(off, 100);
  path = path.replace(/^\.\//, '').replace(/\/$/, '');
  const size = parseInt(str(off + 124, 12).trim() || '0', 8);
  const type = String.fromCharCode(tar[off + 156] || 48);
  const end = off + 512 + ((size + 511) & ~511);
  entries.push({ path: path || '.', type, size, hdr: off, data: off + 512, end,
    tarBytes: end - off, gz: gzBytes(off, end), gzData: gzBytes(off + 512, off + 512 + size), cat: category(path, type) });
  off = end;
}
const tail = { path: '(end of archive: zero blocks)', type: 'z', size: 0, hdr: off, data: off, end: tar.length,
  tarBytes: tar.length - off, gz: gzBytes(off, tar.length), gzData: 0, cat: 'end of archive (zero blocks)' };
entries.push(tail);

const fmt = (n) => Math.round(n).toLocaleString('en-US');
const pct = (n, d) => (100 * n / d).toFixed(1) + '%';
console.log(`image ${B}/initrd.tar: ${fmt(tar.length)} bytes; gzip ${fmt(gz.length)} bytes (${gzPath || 'made in memory, zlib level 9'})`);
console.log(`gzip header and trailer: ${overheadBits / 8} bytes\n`);

const cats = new Map();
for (const e of entries) {
  const c = cats.get(e.cat) || { files: 0, size: 0, tarBytes: 0, gz: 0 };
  c.files++; c.size += e.size; c.tarBytes += e.tarBytes; c.gz += e.gz;
  cats.set(e.cat, c);
}
console.log('| Category | Files | File bytes | In the archive (header, padding) | Share of the archive | Compressed bytes | Share of the gzip | Ratio |');
console.log('|---|---|---|---|---|---|---|---|');
let tf = 0, ts = 0, tt = 0, tg = 0;
for (const [k, c] of [...cats].sort((a, b) => b[1].tarBytes - a[1].tarBytes)) {
  console.log(`| ${k} | ${c.files} | ${fmt(c.size)} | ${fmt(c.tarBytes)} | ${pct(c.tarBytes, tar.length)} | ${fmt(c.gz)} | ${pct(c.gz, gz.length)} | ${(c.gz / c.tarBytes).toFixed(2)} |`);
  tf += c.files; ts += c.size; tt += c.tarBytes; tg += c.gz;
}
console.log(`| total | ${tf} | ${fmt(ts)} | ${fmt(tt)} | 100% | ${fmt(tg + overheadBits / 8)} | 100% | ${(gz.length / tar.length).toFixed(2)} |`);
const padding = entries.reduce((a, e) => a + (e.tarBytes - e.size), 0);
console.log(`\narchive overhead (headers, padding to 512, end blocks): ${fmt(padding)} bytes raw`);

if (flag('files')) {
  console.log('\n| File | Bytes | Compressed bytes | Ratio |\n|---|---|---|---|');
  for (const e of [...entries].sort((a, b) => b.gz - a.gz)) if (e.type !== '5') console.log(`| ${e.path} | ${fmt(e.size)} | ${fmt(e.gz)} | ${e.size ? (e.gz / e.tarBytes).toFixed(2) : ''} |`);
}

// Programs by wasm section, raw and compressed.
const secs = new Map();
const progRows = [];
for (const e of entries) {
  if (!e.path.startsWith('bin/') || e.type === '5') continue;
  const b = tar.subarray(e.data, e.data + e.size);
  let w;
  try { w = parse(b); } catch { continue; }
  const row = { name: e.path.slice(4), size: e.size, gz: e.gz, s: {} };
  let covered = 8;
  const add = (k, raw, g) => { const s = secs.get(k) || { raw: 0, gz: 0 }; s.raw += raw; s.gz += g; secs.set(k, s); row.s[k] = (row.s[k] || 0) + raw; row.s[k + ':gz'] = (row.s[k + ':gz'] || 0) + g; };
  add('header (8 bytes)', 8, gzBytes(e.data, e.data + 8));
  for (const s of w.sections) {
    const a = e.data + s.start + s.size - s.total;
    const key = s.name.startsWith('custom:') ? s.name : (s.name === 'code' || s.name === 'data') ? s.name : 'tables (type, import, function, table, memory, global, export, element)';
    add(key, s.total, gzBytes(a, a + s.total));
    covered += s.total;
  }
  add('archive header and padding', e.tarBytes - e.size, e.gz - e.gzData);
  if (covered !== e.size) throw new Error('sections do not add up for ' + e.path);
  progRows.push(row);
}
let pr = 0, pg = 0;
for (const s of secs.values()) { pr += s.raw; pg += s.gz; }
console.log(`\nprograms (${progRows.length} wasm files in /bin) by section:\n`);
console.log('| Section | Bytes | Share | Compressed bytes | Share |\n|---|---|---|---|---|');
for (const [k, s] of [...secs].sort((a, b) => b[1].raw - a[1].raw)) console.log(`| ${k} | ${fmt(s.raw)} | ${pct(s.raw, pr)} | ${fmt(s.gz)} | ${pct(s.gz, pg)} |`);
console.log(`| total | ${fmt(pr)} | 100% | ${fmt(pg)} | 100% |`);

if (flag('sections')) {
  console.log('\n| Program | Bytes | code | data | name | producers + target_features | Compressed |\n|---|---|---|---|---|---|---|');
  for (const r of progRows.sort((a, b) => b.size - a.size))
    console.log(`| ${r.name} | ${fmt(r.size)} | ${fmt(r.s.code || 0)} | ${fmt(r.s.data || 0)} | ${fmt(r.s['custom:name'] || 0)} | ${fmt((r.s['custom:producers'] || 0) + (r.s['custom:target_features'] || 0))} | ${fmt(r.gz)} |`);
}
const j = arg('json', '');
if (j) writeFileSync(j, JSON.stringify({ tar: tar.length, gz: gz.length, entries: entries.map(({ path, type, size, tarBytes, gz, cat }) => ({ path, type, size, tarBytes, gz, cat })), cats: Object.fromEntries(cats), secs: Object.fromEntries(secs) }, null, 1));
