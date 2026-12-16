// SPDX-License-Identifier: GPL-2.0-or-later
// What a TrueType font file is made of, and what a subset would weigh.
//   node tools/size/font.mjs FILE.ttf                      tables, glyph counts, coverage by block
//   node tools/size/font.mjs FILE.ttf --have=CPS           which of these code points the font maps
//   node tools/size/font.mjs FILE.ttf --subset=CPS --out=NEW.ttf   write a subset (see below)
// CPS is a comma list of code points and ranges in hex: 20-7e,2500-259f,276f
// The subset keeps only what libgfx/ttf.c reads: head, hhea, maxp, hmtx, loca, glyf, cmap
// (one format 12 subtable). Glyphs are renumbered; components of composite glyphs are kept.
import { readFileSync, writeFileSync } from 'node:fs';
import { gzipSync } from 'node:zlib';

export function parseCps(s) {
  const out = new Set();
  for (const part of s.split(',')) {
    if (!part) continue;
    const [a, b] = part.split('-').map((x) => parseInt(x, 16));
    for (let c = a; c <= (b === undefined ? a : b); c++) out.add(c);
  }
  return [...out].sort((x, y) => x - y);
}

export function open(buf) {
  const d = new DataView(buf.buffer, buf.byteOffset, buf.length);
  const n = d.getUint16(4);
  const tables = new Map();
  for (let i = 0; i < n; i++) {
    const r = 12 + i * 16;
    tables.set(String.fromCharCode(buf[r], buf[r + 1], buf[r + 2], buf[r + 3]), { off: d.getUint32(r + 8), len: d.getUint32(r + 12) });
  }
  const T = (t) => tables.get(t);
  const head = T('head').off, hhea = T('hhea').off, maxp = T('maxp').off;
  const f = { buf, d, tables, numGlyphs: d.getUint16(maxp + 4), locaLong: d.getInt16(head + 50) !== 0,
    numHMetrics: d.getUint16(hhea + 34), unitsPerEm: d.getUint16(head + 18) };
  f.glyphRange = (g) => {
    const l = T('loca').off;
    const a = f.locaLong ? d.getUint32(l + g * 4) : d.getUint16(l + g * 2) * 2;
    const b = f.locaLong ? d.getUint32(l + g * 4 + 4) : d.getUint16(l + g * 2 + 2) * 2;
    return [T('glyf').off + a, b - a];
  };
  // cmap: pick the subtable the way libgfx/ttf.c does, and expand it to a Map(cp -> glyph)
  const cmap = T('cmap').off;
  let best = 0, sub = 0, fmt = 0;
  for (let i = 0; i < d.getUint16(cmap + 2); i++) {
    const r = cmap + 4 + i * 8, plat = d.getUint16(r), enc = d.getUint16(r + 2), so = cmap + d.getUint32(r + 4), fm = d.getUint16(so);
    let rank = 0;
    if (fm === 12) rank = plat === 3 && enc === 10 ? 6 : plat === 0 && (enc === 4 || enc === 6) ? 5 : plat === 0 ? 4 : 0;
    if (fm === 4) rank = plat === 3 && enc === 1 ? 3 : plat === 0 ? 2 : plat === 3 && enc === 0 ? 1 : 0;
    if (rank > best) { best = rank; sub = so; fmt = fm; }
  }
  f.cmapFormat = fmt;
  f.map = new Map();
  if (fmt === 12) {
    for (let i = 0, ng = d.getUint32(sub + 12); i < ng; i++) {
      const g = sub + 16 + i * 12, s = d.getUint32(g), e = d.getUint32(g + 4), gid = d.getUint32(g + 8);
      for (let c = s; c <= e; c++) if (gid + c - s < f.numGlyphs && gid + c - s) f.map.set(c, gid + c - s);
    }
  } else if (fmt === 4) {
    const segx2 = d.getUint16(sub + 6), ends = sub + 14, starts = sub + 16 + segx2, deltas = starts + segx2, ranges = deltas + segx2;
    for (let i = 0; i < segx2 / 2; i++) {
      const e = d.getUint16(ends + i * 2), s = d.getUint16(starts + i * 2), delta = d.getUint16(deltas + i * 2), ro = d.getUint16(ranges + i * 2);
      for (let c = s; c <= e && c < 0xffff; c++) {
        let g;
        if (!ro) g = (c + delta) & 0xffff;
        else { g = d.getUint16(ranges + i * 2 + ro + 2 * (c - s)); if (g) g = (g + delta) & 0xffff; }
        if (g && g < f.numGlyphs) f.map.set(c, g);
      }
    }
  }
  // the glyphs a glyph needs: itself and, for a composite, its components (recursively)
  f.components = (g) => {
    const [o, len] = f.glyphRange(g);
    const out = [];
    if (len < 10 || d.getInt16(o) >= 0) return out;
    for (let p = o + 10; ;) {
      const flags = d.getUint16(p);
      out.push({ at: p + 2, glyph: d.getUint16(p + 2) });
      p += 4 + (flags & 1 ? 4 : 2) + (flags & 8 ? 2 : flags & 0x40 ? 4 : flags & 0x80 ? 8 : 0);
      if (!(flags & 0x20)) break;
    }
    return out;
  };
  f.closure = (glyphs) => {
    const keep = new Set([0]);
    const walk = (g) => { if (keep.has(g) && g) return; keep.add(g); for (const c of f.components(g)) walk(c.glyph); };
    for (const g of glyphs) walk(g);
    return [...keep].sort((a, b) => a - b);
  };
  return f;
}

// Build a font holding only the given code points (those the font maps).
export function subset(f, cps) {
  const { d, buf } = f;
  const want = cps.filter((c) => f.map.has(c));
  const glyphs = f.closure(want.map((c) => f.map.get(c))); // old ids, ascending; glyph 0 first
  const newId = new Map(glyphs.map((g, i) => [g, i]));
  const n = glyphs.length;
  // glyf and loca (long offsets, glyphs padded to 4 bytes)
  const parts = [], loca = new DataView(new ArrayBuffer(4 * (n + 1)));
  let at = 0;
  glyphs.forEach((g, i) => {
    const [o, len] = f.glyphRange(g);
    const copy = new Uint8Array((len + 3) & ~3);
    copy.set(buf.subarray(o, o + len));
    const cd = new DataView(copy.buffer);
    for (const c of f.components(g)) cd.setUint16(c.at - o, newId.get(c.glyph));
    loca.setUint32(i * 4, at);
    parts.push(copy); at += copy.length;
  });
  loca.setUint32(n * 4, at);
  const glyf = new Uint8Array(at);
  at = 0;
  for (const p of parts) { glyf.set(p, at); at += p.length; }
  // hmtx: one full record per glyph
  const hm = f.tables.get('hmtx').off, hmtx = new DataView(new ArrayBuffer(4 * n));
  glyphs.forEach((g, i) => {
    const k = g < f.numHMetrics ? g : f.numHMetrics - 1;
    hmtx.setUint16(i * 4, d.getUint16(hm + k * 4));
    hmtx.setInt16(i * 4 + 2, g < f.numHMetrics ? d.getInt16(hm + g * 4 + 2) : d.getInt16(hm + f.numHMetrics * 4 + (g - f.numHMetrics) * 2));
  });
  // cmap: one format 12 subtable, platform 3 encoding 10; runs of consecutive code points and glyphs
  const groups = [];
  for (const c of want) {
    const g = newId.get(f.map.get(c)), last = groups[groups.length - 1];
    if (last && c === last[1] + 1 && g === last[2] + (c - last[0])) last[1] = c; else groups.push([c, c, g]);
  }
  const cmap = new DataView(new ArrayBuffer(12 + 16 + 12 * groups.length));
  cmap.setUint16(2, 1); cmap.setUint16(4, 3); cmap.setUint16(6, 10); cmap.setUint32(8, 12);
  cmap.setUint16(12, 12); cmap.setUint32(16, 16 + 12 * groups.length); cmap.setUint32(24, groups.length);
  groups.forEach(([s, e, g], i) => { cmap.setUint32(28 + i * 12, s); cmap.setUint32(32 + i * 12, e); cmap.setUint32(36 + i * 12, g); });
  // head, hhea, maxp: copied, with the three fields that change
  const copyTable = (t) => { const { off, len } = f.tables.get(t); return new DataView(buf.slice(off, off + len).buffer); };
  const head = copyTable('head'), hhea = copyTable('hhea'), maxp = copyTable('maxp');
  head.setInt16(50, 1); hhea.setUint16(34, n); maxp.setUint16(4, n);
  const out = [['cmap', cmap], ['glyf', new DataView(glyf.buffer)], ['head', head], ['hhea', hhea], ['hmtx', hmtx], ['loca', loca], ['maxp', maxp]];
  let size = 12 + 16 * out.length;
  for (const [, t] of out) size += (t.byteLength + 3) & ~3;
  const file = new Uint8Array(size), fd = new DataView(file.buffer);
  fd.setUint32(0, 0x00010000); fd.setUint16(4, out.length);
  let off = 12 + 16 * out.length;
  out.forEach(([tag, t], i) => {
    const r = 12 + i * 16;
    for (let k = 0; k < 4; k++) file[r + k] = tag.charCodeAt(k);
    fd.setUint32(r + 8, off); fd.setUint32(r + 12, t.byteLength);
    file.set(new Uint8Array(t.buffer, t.byteOffset, t.byteLength), off);
    off += (t.byteLength + 3) & ~3;
  });
  return { file, glyphs: n, mapped: want.length, missing: cps.filter((c) => !f.map.has(c)) };
}

const BLOCKS = [[0x20, 0x7e, 'ASCII'], [0xa0, 0x24f, 'Latin-1 and Latin Extended'], [0x250, 0x36f, 'IPA, modifiers, combining marks'],
  [0x370, 0x3ff, 'Greek'], [0x400, 0x52f, 'Cyrillic'], [0x530, 0x1fff, 'other scripts up to U+1FFF'],
  [0x2000, 0x20cf, 'punctuation, super and subscripts, currency'], [0x20d0, 0x21ff, 'letterlike, number forms, arrows'],
  [0x2200, 0x23ff, 'mathematical operators, technical'], [0x2400, 0x24ff, 'control pictures, enclosed'],
  [0x2500, 0x257f, 'box drawing'], [0x2580, 0x259f, 'block elements'], [0x25a0, 0x27bf, 'geometric shapes, symbols, dingbats'],
  [0x27c0, 0x2bff, 'arrows, braille, more mathematics'], [0x2c00, 0xdfff, 'other scripts, CJK'],
  [0xe000, 0xe09f, 'private use: Pomicons, Seti and others below powerline'], [0xe0a0, 0xe0d7, 'private use: powerline'],
  [0xe0d8, 0xf8ff, 'private use: Nerd Font icons'], [0xf900, 0xffff, 'compatibility forms, specials'],
  [0x10000, 0xeffff, 'supplementary planes (emoji, legacy computing)'], [0xf0000, 0x10ffff, 'private use planes: Material Design icons']];

if (process.argv[1] && process.argv[1].endsWith('font.mjs')) {
  const arg = (k) => { const a = process.argv.find((x) => x.startsWith('--' + k + '=')); return a ? a.slice(k.length + 3) : null; };
  const path = process.argv[2];
  const buf = new Uint8Array(readFileSync(path));
  const f = open(buf);
  const fmt = (x) => Math.round(x).toLocaleString('en-US');
  if (arg('have')) {
    const cps = parseCps(arg('have'));
    const miss = cps.filter((c) => !f.map.has(c));
    console.log(`${path}: maps ${cps.length - miss.length} of ${cps.length}; missing: ${miss.map((c) => 'U+' + c.toString(16).toUpperCase().padStart(4, '0')).join(' ') || 'none'}`);
  } else if (arg('subset')) {
    const r = subset(f, parseCps(arg('subset')));
    writeFileSync(arg('out'), r.file);
    console.log(`${arg('out')}: ${fmt(r.file.length)} bytes (gzip -9: ${fmt(gzipSync(r.file, { level: 9 }).length)}), ${r.glyphs} glyphs for ${r.mapped} code points; ${r.missing.length} asked for and not in the font`);
  } else {
    console.log(`${path}: ${fmt(buf.length)} bytes (gzip -9 alone: ${fmt(gzipSync(buf, { level: 9 }).length)}), ${f.numGlyphs} glyphs, ${f.map.size} code points mapped (cmap format ${f.cmapFormat}), ${f.unitsPerEm} units per em, loca ${f.locaLong ? 'long' : 'short'}, ${f.numHMetrics} hmtx records\n`);
    const used = new Set(['head', 'hhea', 'maxp', 'hmtx', 'loca', 'glyf', 'cmap']);
    console.log('| Table | Bytes | Share | gzip -9 alone | Read by libgfx/ttf.c |\n|---|---|---|---|---|');
    let need = 0;
    for (const [t, { off, len }] of [...f.tables].sort((a, b) => b[1].len - a[1].len)) {
      console.log(`| ${t} | ${fmt(len)} | ${(100 * len / buf.length).toFixed(1)}% | ${fmt(gzipSync(buf.subarray(off, off + len), { level: 9 }).length)} | ${used.has(t) ? 'yes' : t === 'OS/2' ? 'only if hhea has no ascender' : 'no'} |`);
      if (used.has(t)) need += len;
    }
    console.log(`| table directory | ${12 + 16 * f.tables.size} | | | yes |`);
    console.log(`\ntables the rasterizer reads: ${fmt(need)} bytes; the rest: ${fmt(buf.length - need)} bytes\n`);
    // glyph bytes by block: a glyph is charged to the first block that maps it, with its components
    const charged = new Set();
    let simple = 0, composite = 0, empty = 0;
    for (let g = 0; g < f.numGlyphs; g++) { const [o, len] = f.glyphRange(g); if (!len) empty++; else if (f.d.getInt16(o) < 0) composite++; else simple++; }
    console.log(`glyphs: ${simple} simple, ${composite} composite, ${empty} empty\n`);
    console.log('| Block | Code points mapped | Glyphs (with components, not counted before) | glyf bytes |\n|---|---|---|---|');
    let tot = 0;
    for (const [a, b, name] of BLOCKS) {
      const cps = [...f.map.keys()].filter((c) => c >= a && c <= b);
      if (!cps.length) continue;
      let bytes = 0, ng = 0;
      for (const g of f.closure(cps.map((c) => f.map.get(c)))) { if (charged.has(g)) continue; charged.add(g); ng++; bytes += f.glyphRange(g)[1]; }
      tot += bytes;
      console.log(`| U+${a.toString(16).toUpperCase().padStart(4, '0')} to U+${b.toString(16).toUpperCase().padStart(4, '0')} ${name} | ${cps.length} | ${ng} | ${fmt(bytes)} |`);
    }
    let rest = 0, nrest = 0;
    for (let g = 0; g < f.numGlyphs; g++) if (!charged.has(g)) { rest += f.glyphRange(g)[1]; nrest++; }
    console.log(`| glyphs no code point reaches (ligatures, alternates, unmapped) | | ${nrest} | ${fmt(rest)} |`);
  }
}
