// SPDX-License-Identifier: GPL-2.0-or-later
// A very small WebAssembly binary writer for the memory experiments. It writes the same kind
// of hand-assembled modules as boot/host.mjs (SHIM, TRAMPOLINE), only with less counting of
// bytes by hand. Nothing here is used by the running system.

export const uleb = (v) => { v = BigInt(v); const o = []; do { let b = Number(v & 0x7fn); v >>= 7n; if (v) b |= 0x80; o.push(b); } while (v); return o; };
export const sleb = (v) => {
  v = BigInt(v); const o = [];
  for (;;) { const b = Number(v & 0x7fn); v >>= 7n; const done = (v === 0n && !(b & 0x40)) || (v === -1n && (b & 0x40)); o.push(done ? b : b | 0x80); if (done) return o; }
};
const str = (s) => { const b = [...new TextEncoder().encode(s)]; return [...uleb(b.length), ...b]; };
const vec = (items) => [...uleb(items.length), ...items.flat()];
const section = (id, items) => { if (!items.length) return []; const b = vec(items); return [id, ...uleb(b.length), ...b]; };

export const T = { i32: 0x7f, i64: 0x7e, f32: 0x7d, f64: 0x7c, v128: 0x7b, i8: 0x78, i16: 0x77, refnull: (t) => [0x63, ...uleb(t)], ref: (t) => [0x64, ...uleb(t)] };
// limits: { min, max, shared, i64 }
export const limits = ({ min, max, shared = false, i64 = false }) => {
  const flag = (max !== undefined ? 1 : 0) | (shared ? 2 : 0) | (i64 ? 4 : 0);
  return [flag, ...uleb(min), ...(max !== undefined ? uleb(max) : [])];
};
// Types: func: { params: [...], results: [...] } or array: { array: storageType(bytes), mut }
const encType = (t) => t.array !== undefined
  ? [0x5e, ...[t.array].flat(), t.mut ? 1 : 0]
  : [0x60, ...vec((t.params || []).map((x) => [x].flat())), ...vec((t.results || []).map((x) => [x].flat()))];

// module({ types, imports, funcs, tables, mems, exports })
//   imports: { mod, name, func: typeIdx } | { mod, name, mem: limits } | { mod, name, table: [reftype, limits] }
//   funcs:   { type, locals: [[count, valtype], ...], code: [...] }   (code without the final end)
//   tables:  { ref: reftypeBytes, limits }
//   mems:    limits objects
//   exports: { name, func | mem | table: index }
export function module({ types = [], imports = [], funcs = [], tables = [], mems = [], exports = [] }) {
  const imp = imports.map((i) => [...str(i.mod), ...str(i.name), ...(i.func !== undefined ? [0x00, ...uleb(i.func)] : i.mem ? [0x02, ...limits(i.mem)] : [0x01, ...[i.table[0]].flat(), ...limits(i.table[1])])]);
  const code = funcs.map((f) => { const body = [...vec((f.locals || []).map(([n, t]) => [...uleb(n), ...[t].flat()])), ...f.code, 0x0b]; return [...uleb(body.length), ...body]; });
  const exp = exports.map((e) => [...str(e.name), ...(e.func !== undefined ? [0x00, ...uleb(e.func)] : e.mem !== undefined ? [0x02, ...uleb(e.mem)] : [0x01, ...uleb(e.table)])]);
  return new Uint8Array([
    0x00, 0x61, 0x73, 0x6d, 0x01, 0x00, 0x00, 0x00,
    ...section(1, types.map(encType)),
    ...section(2, imp),
    ...section(3, funcs.map((f) => uleb(f.type))),
    ...section(4, tables.map((t) => [...[t.ref].flat(), ...limits(t.limits)])),
    ...section(5, mems.map(limits)),
    ...section(7, exp),
    ...section(10, code),
  ]);
}

// Instructions used by the experiments (only what is needed).
const mem = (op, align, off = 0, idx = 0) => idx ? [op, align | 0x40, idx, ...uleb(off)] : [op, align, ...uleb(off)];
export const I = {
  get: (i) => [0x20, ...uleb(i)], set: (i) => [0x21, ...uleb(i)], tee: (i) => [0x22, ...uleb(i)],
  i32: (v) => [0x41, ...sleb(v)], i64c: (v) => [0x42, ...sleb(v)],
  add: [0x6a], sub: [0x6b], mul: [0x6c], shl: [0x74], shru: [0x76], and: [0x71], or: [0x72], ltu: [0x49], geu: [0x4f], eqz: [0x45], ne: [0x47],
  i64or: [0x84], i64xor: [0x85], i64eqz: [0x50],
  block: [0x02, 0x40], loop: [0x03, 0x40], if_: [0x04, 0x40], else_: [0x05], end: [0x0b], br: (d) => [0x0c, d], brif: (d) => [0x0d, d], ret: [0x0f], drop: [0x1a],
  call: (f) => [0x10, ...uleb(f)],
  i64load: (off = 0, m = 0) => mem(0x29, 3, off, m), i64store: (off = 0, m = 0) => mem(0x37, 3, off, m),
  i32load: (off = 0, m = 0) => mem(0x28, 2, off, m), i32store: (off = 0, m = 0) => mem(0x36, 2, off, m),
  load8u: (off = 0, m = 0) => mem(0x2d, 0, off, m), store8: (off = 0, m = 0) => mem(0x3a, 0, off, m),
  v128load: (off = 0, m = 0) => [0xfd, ...mem(0x00, 4, off, m)], v128store: (off = 0, m = 0) => [0xfd, ...mem(0x0b, 4, off, m)],
  v128or: [0xfd, ...uleb(80)], v128xor: [0xfd, ...uleb(81)], v128anytrue: [0xfd, ...uleb(83)],
  memcopy: (d = 0, s = 0) => [0xfc, 0x0a, d, s], memfill: (m = 0) => [0xfc, 0x0b, m], memsize: (m = 0) => [0x3f, m], memgrow: (m = 0) => [0x40, m],
  tget: (t = 0) => [0x25, ...uleb(t)], tset: (t = 0) => [0x26, ...uleb(t)],
  anew: (t) => [0xfb, 0x07, ...uleb(t)], aget: (t) => [0xfb, 0x0b, ...uleb(t)], agetu: (t) => [0xfb, 0x0d, ...uleb(t)], aset: (t) => [0xfb, 0x0e, ...uleb(t)],
  alen: [0xfb, 0x0f], afill: (t) => [0xfb, 0x10, ...uleb(t)], acopy: (d, s) => [0xfb, 0x11, ...uleb(d), ...uleb(s)],
  refnull: (t) => [0xd0, ...uleb(t)],
};
// for (i = 0; i < n; i += step) body;  i and n are local indices
export const forLoop = (i, n, step, body) => [
  ...I.i32(0), ...I.set(i),
  ...I.block, ...I.loop,
  ...I.get(i), ...I.get(n), ...I.geu, ...I.brif(1),
  ...body,
  ...I.get(i), ...I.i32(step), ...I.add, ...I.set(i), ...I.br(0),
  ...I.end, ...I.end,
];
