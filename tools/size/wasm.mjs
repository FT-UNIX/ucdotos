// SPDX-License-Identifier: GPL-2.0-or-later
// A small reader of WebAssembly binaries for the size study: sections, function bodies,
// function names, data segments, memory limits. No dependencies.
export const SECTION_NAMES = ['custom', 'type', 'import', 'function', 'table', 'memory', 'global', 'export',
  'start', 'element', 'code', 'data', 'datacount', 'tag'];

export function leb(b, p) { // unsigned LEB128 -> [value, next offset]
  let v = 0, s = 0, x;
  do { x = b[p++]; v += (x & 0x7f) * 2 ** s; s += 7; } while (x & 0x80);
  return [v, p];
}
function sleb(b, p) { // signed LEB128 (33 bits is enough here)
  let v = 0, s = 0, x;
  do { x = b[p++]; v += (x & 0x7f) * 2 ** s; s += 7; } while (x & 0x80);
  if (x & 0x40) v -= 2 ** s;
  return [v, p];
}
const dec = new TextDecoder();
function name(b, p) { const [n, q] = leb(b, p); return [dec.decode(b.subarray(q, q + n)), q + n]; }

// Returns { sections: [{id, name, start, size, total}], funcs: [{index, start, size, name}],
//           nimports, memory: {min, max}, data: [{offset, size}], globals: [...], exports }
export function parse(b) {
  if (b[0] !== 0 || b[1] !== 0x61 || b[2] !== 0x73 || b[3] !== 0x6d) throw new Error('not wasm');
  const out = { sections: [], funcs: [], nimports: 0, memory: null, data: [], names: new Map(), exports: [], globals: [] };
  let p = 8;
  while (p < b.length) {
    const id = b[p];
    const [size, q] = leb(b, p + 1);
    const sec = { id, name: SECTION_NAMES[id] || 'id' + id, start: q, size, total: q + size - p };
    if (id === 0) { const [n, r] = name(b, q); sec.name = 'custom:' + n; sec.payload = r; }
    out.sections.push(sec);
    const end = q + size;
    if (id === 2) { // imports: count the functions
      let [n, r] = leb(b, q);
      for (let i = 0; i < n; i++) {
        let s; [s, r] = name(b, r); [s, r] = name(b, r);
        const kind = b[r++];
        if (kind === 0) { out.nimports++; [, r] = leb(b, r); }
        else if (kind === 1) { r++; const f = b[r++]; [, r] = leb(b, r); if (f & 1) [, r] = leb(b, r); }
        else if (kind === 2) { const f = b[r++]; let mn, mx; [mn, r] = leb(b, r); if (f & 1) [mx, r] = leb(b, r); out.memory = { min: mn, max: mx, imported: true }; }
        else if (kind === 3) { r += 2; }
      }
    } else if (id === 5) {
      let [n, r] = leb(b, q);
      if (n) { const f = b[r++]; let mn, mx; [mn, r] = leb(b, r); if (f & 1) [mx, r] = leb(b, r); out.memory = { min: mn, max: mx }; }
    } else if (id === 6) {
      let [n, r] = leb(b, q);
      for (let i = 0; i < n; i++) {
        const type = b[r++], mut = b[r++];
        let v = null;
        if (b[r] === 0x41) { [v, r] = sleb(b, r + 1); r++; } else { while (b[r] !== 0x0b) r++; r++; }
        out.globals.push({ type, mut, value: v });
      }
    } else if (id === 7) {
      let [n, r] = leb(b, q);
      for (let i = 0; i < n; i++) { let s; [s, r] = name(b, r); const kind = b[r++]; let idx; [idx, r] = leb(b, r); out.exports.push({ name: s, kind, index: idx }); }
    } else if (id === 10) {
      let [n, r] = leb(b, q);
      for (let i = 0; i < n; i++) {
        const [sz, s] = leb(b, r);
        out.funcs.push({ index: out.nimports + i, start: s, size: sz, total: s + sz - r });
        r = s + sz;
      }
    } else if (id === 11) {
      let [n, r] = leb(b, q);
      for (let i = 0; i < n; i++) {
        let flag; [flag, r] = leb(b, r);
        let off = null;
        if (flag === 2) [, r] = leb(b, r);
        if (flag === 0 || flag === 2) { if (b[r] === 0x41) { [off, r] = sleb(b, r + 1); r++; } else { while (b[r] !== 0x0b) r++; r++; } }
        let sz; [sz, r] = leb(b, r);
        out.data.push({ offset: off, size: sz, start: r });
        r += sz;
      }
    } else if (id === 0 && sec.name === 'custom:name') {
      let r = sec.payload;
      while (r < end) {
        const sub = b[r]; let [sz, s] = leb(b, r + 1);
        if (sub === 1) {
          let [n, t] = leb(b, s);
          for (let i = 0; i < n; i++) { let idx, nm; [idx, t] = leb(b, t); [nm, t] = name(b, t); out.names.set(idx, nm); }
        }
        r = s + sz;
      }
    }
    p = end;
  }
  for (const f of out.funcs) f.name = out.names.get(f.index) || null;
  return out;
}
