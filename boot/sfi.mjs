// SPDX-License-Identifier: GPL-2.0-or-later
// PROTOTYPE (measurement only): software isolation for programs that share one wasm memory.
// rewrite(bytes, opt) takes a program as linked today (addresses from 0, its own memory) and
// returns a module that lives in a region of a shared memory instead:
//   - its memory section is gone; it imports the shared memory as sfi.mem
//   - four mutable i32 globals are appended and exported: __sfi_base (where the region starts),
//     __sfi_pages (what memory.size answers), __sfi_max (how far memory.grow may go) and
//     __sfi_lim (the mask or the limit of the "dyn" variants)
//   - every instruction that touches memory gets code in front of it that turns the program's
//     address (relative to its region) into an address inside the region
//   - memory.size and memory.grow become region-local; memory.copy and memory.fill become calls
//     to checked helpers appended to the module
//   - the data segments are taken out and handed back, for the host to copy into the region
// opt = { mode: 'add' | 'wmask' | 'mask' | 'trap', dyn: bool, sp: bool, size: bytes, guard: bytes }
//   add    add the base only. No isolation. Shows what relocation alone costs.
//   wmask  stores are masked into the region, loads only get the base added.
//   mask   loads and stores are masked: addr = base + (addr & (size - 1)).
//   trap   loads and stores are compared with the region's size; outside is `unreachable`.
//   dyn    the mask or limit is read from __sfi_lim and follows memory.grow, instead of being
//          the constant size of the region.
//   sp     every write of the stack pointer global is checked against its first value.
// Anything the rewriter does not know is refused with an Error: the caller then runs the
// program in a memory of its own, as before.

const W = { 0x28: 4, 0x29: 8, 0x2a: 4, 0x2b: 8, 0x2c: 1, 0x2d: 1, 0x2e: 2, 0x2f: 2, 0x30: 1, 0x31: 1, 0x32: 2, 0x33: 2, 0x34: 4, 0x35: 4,
  0x36: 4, 0x37: 8, 0x38: 4, 0x39: 8, 0x3a: 1, 0x3b: 2, 0x3c: 1, 0x3d: 2, 0x3e: 4 };
// scratch local for the value of a store, by opcode: 1 i32, 2 i64, 3 f32, 4 f64 (0 is the address)
const VT = { 0x36: 1, 0x37: 2, 0x38: 3, 0x39: 4, 0x3a: 1, 0x3b: 1, 0x3c: 2, 0x3d: 2, 0x3e: 2 };

class Out {
  constructor(n = 1024) { this.b = new Uint8Array(n); this.n = 0; }
  need(k) { if (this.n + k > this.b.length) { const nb = new Uint8Array(Math.max(this.b.length * 2, this.n + k)); nb.set(this.b.subarray(0, this.n)); this.b = nb; } }
  u8(v) { this.need(1); this.b[this.n++] = v; }
  put(...vs) { this.need(vs.length); for (const v of vs) this.b[this.n++] = v; }
  raw(a) { this.need(a.length); this.b.set(a, this.n); this.n += a.length; }
  leb(v) { v >>>= 0; this.need(5); do { let c = v & 0x7f; v >>>= 7; if (v) c |= 0x80; this.b[this.n++] = c; } while (v); }
  sleb(v) { v |= 0; this.need(5); for (;;) { const c = v & 0x7f; v >>= 7; if ((v === 0 && !(c & 0x40)) || (v === -1 && (c & 0x40))) { this.b[this.n++] = c; return; } this.b[this.n++] = c | 0x80; } }
  sleb64(v) { v = BigInt(v); this.need(10); for (;;) { const c = Number(v & 0x7fn); v >>= 7n; if ((v === 0n && !(c & 0x40)) || (v === -1n && (c & 0x40))) { this.b[this.n++] = c; return; } this.b[this.n++] = c | 0x80; } }
  name(s) { this.leb(s.length); for (let i = 0; i < s.length; i++) this.u8(s.charCodeAt(i)); }
  done() { return this.b.subarray(0, this.n); }
}
function lebBytes(v) { const o = new Out(8); o.leb(v); return o.done(); }

class In {
  constructor(b, p = 0, e = b.length) { this.b = b; this.p = p; this.e = e; }
  u8() { if (this.p >= this.e) throw new Error('sfi: truncated'); return this.b[this.p++]; }
  leb() { let r = 0, s = 0, c; do { c = this.u8(); r |= (c & 0x7f) << s; s += 7; } while (c & 0x80 && s < 35); if (c & 0x80) throw new Error('sfi: long number'); return r >>> 0; }
  skipLeb() { let c, n = 0; do { c = this.u8(); } while (c & 0x80 && ++n < 10); if (c & 0x80) throw new Error('sfi: long number'); }
  sleb32() { let r = 0, s = 0, c; do { c = this.u8(); r |= (c & 0x7f) << s; s += 7; } while (c & 0x80 && s < 35); if (c & 0x80) throw new Error('sfi: long number'); if (s < 32 && (c & 0x40)) r |= -1 << s; return r | 0; }
  bytes(n) { if (this.p + n > this.e) throw new Error('sfi: truncated'); const a = this.b.subarray(this.p, this.p + n); this.p += n; return a; }
  name() { const n = this.leb(); let s = ''; for (const c of this.bytes(n)) s += String.fromCharCode(c); return s; }
  limits() { const f = this.u8(); if (f > 1) throw new Error('sfi: limits flags ' + f); const min = this.leb(); return { min, max: f ? this.leb() : -1 }; }
}

// Step over one instruction that is not a memory instruction. Returns nothing; throws on
// what it does not know.
function skipImm(r, op) {
  if (op >= 0x45 && op <= 0xc4) return;                  // numeric, no immediate
  switch (op) {
    case 0x00: case 0x01: case 0x05: case 0x0b: case 0x0f: case 0x1a: case 0x1b: case 0xd1: case 0x0a: return;
    case 0x02: case 0x03: case 0x04: blocktype(r); return;
    case 0x0c: case 0x0d: case 0x10: case 0x12: case 0x20: case 0x21: case 0x22: case 0x23: case 0x24: case 0x25: case 0x26:
    case 0xd2: case 0x08: r.skipLeb(); return;
    case 0xd0: { const c = r.u8(); if (c !== 0x70 && c !== 0x6f) throw new Error('sfi: heap type'); return; }
    case 0x0e: { const n = r.leb(); for (let i = 0; i <= n; i++) r.skipLeb(); return; }
    case 0x11: case 0x13: r.skipLeb(); r.skipLeb(); return;
    case 0x1c: { const n = r.leb(); for (let i = 0; i < n; i++) valtype(r); return; }
    case 0x41: case 0x42: r.skipLeb(); return;
    case 0x43: r.bytes(4); return;
    case 0x44: r.bytes(8); return;
    case 0x1f: {                                         // try_table
      blocktype(r);
      const n = r.leb();
      for (let i = 0; i < n; i++) { const k = r.u8(); if (k > 3) throw new Error('sfi: catch kind ' + k); if (k < 2) r.skipLeb(); r.skipLeb(); }
      return;
    }
  }
  throw new Error('sfi: instruction 0x' + op.toString(16) + ' is not known to the rewriter');
}
// Value types the rewriter knows: i32, i64, f32, f64, funcref, externref. Each is one byte.
// Anything else (a vector, or a typed reference, which is followed by more bytes) is refused:
// stepping over it wrongly would let the bytes after it hide a memory instruction.
function valtype(r) { const c = r.u8(); if (!(c >= 0x7c && c <= 0x7f) && c !== 0x70 && c !== 0x6f) throw new Error('sfi: value type 0x' + c.toString(16)); return c; }
function blocktype(r) {
  const c = r.b[r.p];
  if (c === 0x40) { r.p++; return; }
  if (c & 0x80 || c < 0x40) { r.leb(); return; }        // a type index: never negative
  valtype(r);
}

export function rewrite(bytes, opt) {
  const mode = opt.mode, dyn = !!opt.dyn, S = opt.size >>> 0, G = opt.guard >>> 0, optOn = !!opt.opt && opt.mode === 'trap';
  if (!['add', 'wmask', 'mask', 'trap'].includes(mode)) throw new Error('sfi: mode ' + mode);
  if ((mode === 'mask' || mode === 'wmask') && (S & (S - 1))) throw new Error('sfi: a masked region must be a power of two');
  if (S < 65536 || S > 0x80000000 || (S & 0xffff)) throw new Error('sfi: region size');
  const r = new In(bytes);
  if (bytes.length < 8 || r.u8() !== 0 || r.u8() !== 0x61 || r.u8() !== 0x73 || r.u8() !== 0x6d || r.u8() !== 1 || r.u8() !== 0 || r.u8() !== 0 || r.u8() !== 0) throw new Error('sfi: not a wasm module');
  const sec = new Map(), custom = [];
  while (r.p < r.e) {
    const id = r.u8(), n = r.leb(), body = r.bytes(n);
    if (id === 0) custom.push(body);
    else { if (sec.has(id) || id > 13) throw new Error('sfi: section ' + id); sec.set(id, body); }
  }
  if (sec.has(8)) throw new Error('sfi: a start function would run before the region is set');
  for (const id of [1, 3, 5, 6, 7, 10]) if (!sec.has(id)) throw new Error('sfi: no section ' + id);

  // types: how many parameters each has
  const nparams = [];
  let s = new In(sec.get(1));
  const ntypes = s.leb();
  for (let i = 0; i < ntypes; i++) {
    if (s.u8() !== 0x60) throw new Error('sfi: type form');
    const np = s.leb(); for (let j = 0; j < np; j++) valtype(s); nparams.push(np);
    for (let j = s.leb(); j > 0; j--) valtype(s);
  }
  // imports: count functions and globals; no memory may be imported
  let nImpFuncs = 0, nImpGlobals = 0, nImports = 0, nImpTables = 0;
  if (sec.has(2)) {
    s = new In(sec.get(2));
    nImports = s.leb();
    for (let i = 0; i < nImports; i++) {
      const m = s.name(); s.name();
      if (m === 'sfi') throw new Error('sfi: the program imports from sfi');
      const k = s.u8();
      if (k === 0) { s.leb(); nImpFuncs++; }
      else if (k === 1) { valtype(s); s.limits(); nImpTables++; }
      else if (k === 3) { valtype(s); s.u8(); nImpGlobals++; }
      else if (k === 4) { s.u8(); s.leb(); }
      else throw new Error('sfi: import kind ' + k);
    }
  }
  s = new In(sec.get(3));
  const nfuncs = s.leb(), ftype = [];
  for (let i = 0; i < nfuncs; i++) ftype.push(s.leb());
  s = new In(sec.get(5));
  if (s.leb() !== 1) throw new Error('sfi: not exactly one memory');
  const lim = s.limits();
  if (lim.min < 1) throw new Error('sfi: a memory of no pages');
  // globals: count them, and read each first value (the stack pointer's is wanted)
  s = new In(sec.get(6));
  const nglobals = s.leb(), ginit = [];
  for (let i = 0; i < nglobals; i++) {
    valtype(s); s.u8();
    let v = null;
    if (s.b[s.p] === 0x41) { s.p++; v = s.sleb32(); if (s.u8() !== 0x0b) throw new Error('sfi: global initializer'); }
    else { for (;;) { const op = s.u8(); if (op === 0x0b) break; skipImm(s, op); } }
    ginit.push(v);
  }
  const globalsBody = sec.get(6).subarray(lebBytes(nglobals).length);
  const nG = nImpGlobals + nglobals;                    // index of the first appended global
  const gBase = nG, gPages = nG + 1, gMax = nG + 2, gLim = nG + 3, gId = nG + 4, gSel = nG + 5;
  const dual = !!opt.dual;
  // opt.host: memory.grow past __sfi_max asks the host for a larger region, through a function
  // the host puts in a table of one entry appended to the module (exported as __sfi_tab). A
  // table, not an import: an imported function would shift every function index of the program.
  let ntables = 0;
  if (sec.has(4)) ntables = new In(sec.get(4)).leb();
  const tHost = nImpTables + ntables;
  // exports: no name of ours; find the stack pointer
  s = new In(sec.get(7));
  const nexports = s.leb();
  let spIdx = -1;
  for (let i = 0; i < nexports; i++) {
    const name = s.name(), k = s.u8(), idx = s.leb();
    if (name.startsWith('__sfi_')) throw new Error('sfi: the program exports ' + name);
    if (name === '__stack_pointer' && k === 3) spIdx = idx;
  }
  const exportsBody = sec.get(7).subarray(lebBytes(nexports).length);
  let spTop = 0;
  if (spIdx >= nImpGlobals && ginit[spIdx - nImpGlobals] !== null) spTop = ginit[spIdx - nImpGlobals] >>> 0;
  else if (opt.sp) throw new Error('sfi: no stack pointer to check');
  // data: active segments at constant places in memory 0 only; all inside the first pages
  const data = [];
  if (sec.has(11)) {
    s = new In(sec.get(11));
    const n = s.leb();
    for (let i = 0; i < n; i++) {
      const f = s.leb();
      if (f === 2) { if (s.leb() !== 0) throw new Error('sfi: data for another memory'); }
      else if (f !== 0) throw new Error('sfi: a passive data segment');
      if (s.u8() !== 0x41) throw new Error('sfi: data offset');
      const off = s.sleb32() >>> 0;
      if (s.u8() !== 0x0b) throw new Error('sfi: data offset');
      const b = s.bytes(s.leb());
      if (off + b.length > lim.min * 65536) throw new Error('sfi: data outside the memory');
      if (b.length) data.push({ off, bytes: b.slice() });
    }
  }

  const fGrow = nImpFuncs + nfuncs, fCopy = fGrow + 1, fFill = fGrow + 2;
  const stats = { loads: 0, stores: 0, bulk: 0, grow: 0, folded: 0, spsets: 0, skipped: 0 };

  // ---- the code in front of one access. The address is on top of the stack. Returns the
  // offset immediate the access keeps. `la` is the scratch local for an address.
  const base = (o) => { o.u8(0x23); o.leb(gBase); o.u8(0x6a); };   // global.get base; i32.add
  function guardSeq(o, off, w, la, masked, skip) {
    if (skip || mode === 'add' || (mode === 'wmask' && !masked)) { base(o); return off; }
    if (mode === 'mask' || mode === 'wmask') {
      // After the mask the address is below the region's size. The offset immediate and the
      // width may carry the access past it by less than the guard. A larger offset is added
      // before the mask instead.
      if (off + w > G) { o.u8(0x41); o.sleb(off); o.u8(0x6a); off = 0; stats.folded++; }
      if (dyn) { o.u8(0x23); o.leb(gLim); } else { o.u8(0x41); o.sleb(S - 1); }
      o.u8(0x71);
      base(o);
      return off;
    }
    // trap: the access [addr + off, addr + off + w) must end at or before the limit
    const k = off + w;
    if (!dyn) {
      if (k > S) { o.u8(0x00); base(o); return off; }             // can never be inside: unreachable
      o.u8(0x22); o.leb(la); o.u8(0x41); o.sleb(S - k); o.u8(0x4b);
    } else if (k <= 65536) {                                       // the limit is at least one page
      o.u8(0x22); o.leb(la); o.u8(0x23); o.leb(gLim); o.u8(0x41); o.sleb(k); o.u8(0x6b); o.u8(0x4b);
    } else {
      o.u8(0x22); o.leb(la); o.u8(0xad); o.u8(0x42); o.sleb64(k); o.u8(0x7c); o.u8(0x23); o.leb(gLim); o.u8(0xad); o.u8(0x56);
    }
    o.put(0x04, 0x40, 0x00, 0x0b);                                 // if unreachable end
    o.u8(0x20); o.leb(la);
    base(o);
    return off;
  }

  // A table index in the program's code must be one of its own tables: the table appended for
  // the host's function (opt.host) has the next index, and the program must not call through
  // it, read it or write it.
  const tab = (f) => { if (f.leb() >= tHost) throw new Error('sfi: a table the program does not have'); };

  // ---- the code section
  s = new In(sec.get(10));
  if (s.leb() !== nfuncs) throw new Error('sfi: function count');
  const code = new Out(sec.get(10).length * 2 + 4096);
  code.leb(nfuncs + 3);
  const fb = new Out(65536);
  for (let fi = 0; fi < nfuncs; fi++) {
    const size = s.leb(), end = s.p + size;
    const f = new In(s.b, s.p, end);
    s.p = end;
    const ngroups = f.leb();
    let nloc = nparams[ftype[fi]];
    if (nloc === undefined) throw new Error('sfi: function type');
    const lstart = f.p;
    for (let i = 0; i < ngroups; i++) { nloc += f.leb(); valtype(f); if (nloc > 50000) throw new Error('sfi: too many locals'); }
    const ldecl = f.b.subarray(lstart, f.p);
    const la = nloc;                                    // scratch: la i32 address, la+1 i32, la+2 i64, la+3 f32, la+4 f64
    let used = false;
    fb.n = 0;
    let copyFrom = f.p;
    const flush = (upto) => { if (upto > copyFrom) fb.raw(f.b.subarray(copyFrom, upto)); };
    // opt.opt (trap modes): a check is left out when the same local was already checked for at
    // least as many bytes earlier in the same straight run of code. known: local -> K, meaning
    // "this local + K <= the limit" held at an access that did not trap. It stays true while the
    // local is not written (a callee cannot write it) and the limit does not shrink (it never
    // does). It is forgotten at every control instruction, so it is only used on a path that ran
    // through the check. The address is known to be a local only in two shapes:
    //   local.get X; load          and          local.get X; (local.get Y | constant); store
    const known = optOn ? new Map() : null;
    let p1 = -2, p2 = -2, cur = -2;                      // the two instructions before: >= 0 local.get of that local, -1 a constant, -2 other
    while (f.p < end) {
      const at = f.p, op = f.u8();
      p2 = p1; p1 = cur; cur = -2;
      if (op >= 0x28 && op <= 0x3e) {
        const align = f.leb();
        if (align & 0x40) throw new Error('sfi: an access to another memory');
        const off = f.leb(), w = W[op];
        flush(at); copyFrom = f.p; used = true;
        let noff, skip = false, x = -2;
        if (known) {
          x = op < 0x36 ? p1 : (p1 >= -1 ? p2 : -2);
          const K = off + w;
          if (x >= 0 && known.get(x) >= K) { skip = true; stats.skipped++; }
          else if (x >= 0 && K <= (dyn ? 0xffffffff : S)) known.set(x, K);
        }
        if (op < 0x36) { stats.loads++; noff = guardSeq(fb, off, w, la, false, skip); }
        else {
          stats.stores++;
          const lv = la + VT[op];
          fb.u8(0x21); fb.leb(lv);
          noff = guardSeq(fb, off, w, la, true, skip);
          fb.u8(0x20); fb.leb(lv);
        }
        if (!dual) { fb.u8(op); fb.leb(align); fb.leb(noff); }
        else {
          // opt.dual: the region is in sfi.mem or in sfi.mem2, as __sfi_sel says. The same access
          // is written twice, once for each memory, and the global picks one. The address has
          // been checked and has the base added already; it waits in the scratch local.
          const res = op >= 0x36 ? 0x40 : op === 0x2a ? 0x7d : op === 0x2b ? 0x7c : (op === 0x29 || op >= 0x30) ? 0x7e : 0x7f;
          const one = (m) => { fb.u8(0x20); fb.leb(la); if (op >= 0x36) { fb.u8(0x20); fb.leb(la + VT[op]); } fb.u8(op); if (m) { fb.leb(align | 0x40); fb.leb(m); } else fb.leb(align); fb.leb(noff); };
          if (op >= 0x36) fb.u8(0x1a);                                   // the value is in its local already: drop the copy
          fb.u8(0x21); fb.leb(la);
          fb.u8(0x23); fb.leb(gSel); fb.put(0x04, res); one(1); fb.u8(0x05); one(0); fb.u8(0x0b);
        }
      } else if (known && (op === 0x20 || op === 0x21 || op === 0x22)) {
        const x = f.leb();
        if (op === 0x20) cur = x; else known.delete(x);
      } else if (known && op >= 0x41 && op <= 0x44) { cur = -1; skipImm(f, op); }
      else if (known && (op <= 0x0f || op === 0x12 || op === 0x13 || op === 0x1f)) {   // control: a new straight run
        known.clear();
        if (op === 0x13) { f.skipLeb(); tab(f); } else skipImm(f, op);
      } else if (op === 0x3f || op === 0x40) {
        if (f.u8() !== 0) throw new Error('sfi: another memory');
        flush(at); copyFrom = f.p; stats.grow++;
        if (op === 0x3f) { fb.u8(0x23); fb.leb(gPages); } else { fb.u8(0x10); fb.leb(fGrow); }
      } else if (op === 0x23 || op === 0x24) {
        const idx = f.leb();
        if (idx >= nG) throw new Error('sfi: a global the program does not have');
        if (op === 0x24 && opt.sp && idx === spIdx) {
          flush(at); copyFrom = f.p; used = true; stats.spsets++;
          fb.u8(0x22); fb.leb(la); fb.u8(0x24); fb.leb(idx);
          fb.u8(0x20); fb.leb(la); fb.u8(0x41); fb.sleb(spTop); fb.u8(0x4b); fb.put(0x04, 0x40, 0x00, 0x0b);
        }
      } else if (op === 0xfc) {
        const sub = f.leb();
        if (sub <= 7) continue;                          // saturating conversions
        if (sub === 10) { if (f.u8() !== 0 || f.u8() !== 0) throw new Error('sfi: another memory'); flush(at); copyFrom = f.p; fb.u8(0x10); fb.leb(fCopy); stats.bulk++; }
        else if (sub === 11) { if (f.u8() !== 0) throw new Error('sfi: another memory'); flush(at); copyFrom = f.p; fb.u8(0x10); fb.leb(fFill); stats.bulk++; }
        else if (sub === 12) { f.skipLeb(); tab(f); }
        else if (sub === 14) { tab(f); tab(f); }
        else if (sub === 13) f.skipLeb();
        else if (sub >= 15 && sub <= 17) tab(f);
        else throw new Error('sfi: instruction 0xfc ' + sub + ' is not known to the rewriter');
      } else if (op === 0x11 || op === 0x13) { f.skipLeb(); tab(f); }
      else if (op === 0x25 || op === 0x26) tab(f);
      else skipImm(f, op);
    }
    if (f.p !== end) throw new Error('sfi: function body');
    flush(end);
    const groups = used ? 4 : 0;
    const head = new Out(16 + ldecl.length);
    head.leb(ngroups + groups);
    head.raw(ldecl);
    if (used) head.put(2, 0x7f, 1, 0x7e, 1, 0x7d, 1, 0x7c);
    code.leb(head.n + fb.n);
    code.raw(head.done());
    code.raw(fb.done());
  }
  if (s.p !== s.e) throw new Error('sfi: code section');

  // ---- the three helpers
  const fn = (o) => { code.leb(o.n); code.raw(o.done()); };
  { // grow(delta) -> old pages, or -1
    const o = new Out(128);
    const fail = () => o.put(0x41, 0x7f, 0x0f);                    // return -1
    o.put(1, 1, 0x7f);                                             // local 1: new
    o.u8(0x23); o.leb(gPages); o.put(0x20, 0, 0x6a, 0x22, 1);      // new = pages + delta
    o.u8(0x23); o.leb(gPages); o.u8(0x49);                         // new < pages: it wrapped
    o.put(0x04, 0x40); fail(); o.u8(0x0b);
    o.put(0x20, 1); o.u8(0x23); o.leb(gMax); o.u8(0x4b);           // new > max
    o.put(0x04, 0x40);
    if (opt.host) {
      // ask the host: tab[0](id, new) is not 0 when the region now holds `new` pages. The host
      // may have moved the region: it then changed __sfi_base and __sfi_max. Nothing here holds
      // an address across the call, and the limit is read again after it.
      o.u8(0x23); o.leb(gId); o.put(0x20, 1, 0x41, 0); o.u8(0x11); o.leb(ntypes + 2); o.leb(tHost);
      o.put(0x45, 0x04, 0x40); fail(); o.u8(0x0b);
      o.put(0x20, 1); o.u8(0x23); o.leb(gMax); o.u8(0x4b); o.put(0x04, 0x40); fail(); o.u8(0x0b);
    } else fail();
    o.u8(0x0b);
    o.u8(0x23); o.leb(gPages);                                     // the result: the old size
    o.put(0x20, 1); o.u8(0x24); o.leb(gPages);
    if (dyn && (mode === 'mask' || mode === 'wmask')) {            // lim = 0xffffffff >> clz((new << 16) - 1)
      o.put(0x41, 0x7f, 0x20, 1, 0x41, 16, 0x74, 0x41, 1, 0x6b, 0x67, 0x76); o.u8(0x24); o.leb(gLim);
    } else if (dyn && mode === 'trap') {
      o.put(0x20, 1, 0x41, 16, 0x74); o.u8(0x24); o.leb(gLim);
    }
    o.u8(0x0b);
    fn(o);
  }
  // check(x, n): the range [x, x + n) lies inside what the program may touch
  const check = (o, x, n) => {
    const L = () => {
      if (!dyn) { o.u8(0x41); o.sleb(S); }
      else if (mode === 'trap') { o.u8(0x23); o.leb(gLim); }
      else { o.u8(0x23); o.leb(gLim); o.put(0x41, 1, 0x6a); }
    };
    o.put(0x20, n); L(); o.u8(0x4b);
    o.put(0x20, x); L(); o.put(0x20, n, 0x6b, 0x4b);
    o.put(0x72, 0x04, 0x40, 0x00, 0x0b);
  };
  { // copy(d, s, n)
    const o = new Out(128);
    o.u8(0);
    if (mode !== 'add') { check(o, 0, 2); if (mode !== 'wmask') check(o, 1, 2); }
    if (!dual) { o.put(0x20, 0); base(o); o.put(0x20, 1); base(o); o.put(0x20, 2, 0xfc, 0x0a, 0, 0, 0x0b); }
    else { const one = (m) => { o.put(0x20, 0); base(o); o.put(0x20, 1); base(o); o.put(0x20, 2, 0xfc, 0x0a, m, m); };
      o.u8(0x23); o.leb(gSel); o.put(0x04, 0x40); one(1); o.u8(0x05); one(0); o.put(0x0b, 0x0b); }
    fn(o);
  }
  { // fill(d, v, n)
    const o = new Out(128);
    o.u8(0);
    if (mode !== 'add') check(o, 0, 2);
    if (!dual) { o.put(0x20, 0); base(o); o.put(0x20, 1, 0x20, 2, 0xfc, 0x0b, 0, 0x0b); }
    else { const one = (m) => { o.put(0x20, 0); base(o); o.put(0x20, 1, 0x20, 2, 0xfc, 0x0b, m); };
      o.u8(0x23); o.leb(gSel); o.put(0x04, 0x40); one(1); o.u8(0x05); one(0); o.put(0x0b, 0x0b); }
    fn(o);
  }

  // ---- put the module together
  const out = new Out(bytes.length + code.n);
  out.put(0, 0x61, 0x73, 0x6d, 1, 0, 0, 0);
  const section = (id, body) => { out.u8(id); out.leb(body.length); out.raw(body); };
  { const o = new Out(sec.get(1).length + 16);                    // types + (i32)->i32, (i32,i32,i32)->()
    o.leb(ntypes + 3); o.raw(sec.get(1).subarray(lebBytes(ntypes).length));
    o.put(0x60, 1, 0x7f, 1, 0x7f, 0x60, 3, 0x7f, 0x7f, 0x7f, 0, 0x60, 2, 0x7f, 0x7f, 1, 0x7f);
    section(1, o.done()); }
  { const o = new Out((sec.has(2) ? sec.get(2).length : 0) + 16);  // imports + the shared memory
    o.leb(nImports + 1 + (dual ? 1 : 0)); if (sec.has(2)) o.raw(sec.get(2).subarray(lebBytes(nImports).length));
    o.name('sfi'); o.name('mem'); o.put(2, 0, 0);
    if (dual) { o.name('sfi'); o.name('mem2'); o.put(2, 0, 0); }
    section(2, o.done()); }
  { const o = new Out(sec.get(3).length + 16);
    o.leb(nfuncs + 3); o.raw(sec.get(3).subarray(lebBytes(nfuncs).length));
    o.leb(ntypes); o.leb(ntypes + 1); o.leb(ntypes + 1);
    section(3, o.done()); }
  if (!opt.host) { if (sec.has(4)) section(4, sec.get(4)); }
  else { const o = new Out((sec.has(4) ? sec.get(4).length : 0) + 16);   // tables + the host's one entry
    o.leb(ntables + 1); if (sec.has(4)) o.raw(sec.get(4).subarray(lebBytes(ntables).length));
    o.put(0x70, 1, 1, 1);
    section(4, o.done()); }
  if (sec.has(13)) section(13, sec.get(13));
  { const o = new Out(sec.get(6).length + 32);
    o.leb(nglobals + 6); o.raw(globalsBody);
    for (let i = 0; i < 6; i++) o.put(0x7f, 1, 0x41, 0, 0x0b);
    section(6, o.done()); }
  { const o = new Out(sec.get(7).length + 80);
    o.leb(nexports + 6 + (opt.host ? 1 : 0)); o.raw(exportsBody);
    for (const [n, g] of [['__sfi_base', gBase], ['__sfi_pages', gPages], ['__sfi_max', gMax], ['__sfi_lim', gLim], ['__sfi_id', gId], ['__sfi_sel', gSel]]) { o.name(n); o.u8(3); o.leb(g); }
    if (opt.host) { o.name('__sfi_tab'); o.u8(1); o.leb(tHost); }
    section(7, o.done()); }
  if (sec.has(9)) section(9, sec.get(9));
  section(10, code.done());
  for (const c of custom) section(0, c);
  return { bytes: out.done(), data, pages: lim.min, declMax: lim.max, spTop, stats };
}

// The mask a "dyn" masked region starts with: the smallest power of two that holds its pages.
export function maskFor(pages) { return (0xffffffff >>> Math.clz32(pages * 65536 - 1)) >>> 0; }

// The copy shim of a process in a region. Same exports as the shim in host.mjs (i, o, s), and
// the kernel calls it the same way. It imports the kernel's memory (k.mem), the shared memory
// (p.mem) and two of the program's globals: p.base and p.pages. User addresses are relative to
// the region; the range check is against the program's own pages, then the base is added.
export function regionShim() {
  const o = new Out(256);
  o.put(0, 0x61, 0x73, 0x6d, 1, 0, 0, 0);
  o.put(0x01, 0x0c, 0x02, 0x60, 0x03, 0x7f, 0x7f, 0x7f, 0x01, 0x7f, 0x60, 0x00, 0x01, 0x7f);
  const imp = new Out(64);
  imp.leb(4);
  imp.name('k'); imp.name('mem'); imp.put(2, 0, 0);
  imp.name('p'); imp.name('mem'); imp.put(2, 0, 0);
  imp.name('p'); imp.name('base'); imp.put(3, 0x7f, 1);
  imp.name('p'); imp.name('pages'); imp.put(3, 0x7f, 1);
  o.u8(2); o.leb(imp.n); o.raw(imp.done());
  o.put(0x03, 0x04, 0x03, 0x00, 0x00, 0x01);
  o.put(0x07, 0x0d, 0x03, 0x01, 0x69, 0x00, 0x00, 0x01, 0x6f, 0x00, 0x01, 0x01, 0x73, 0x00, 0x02);
  const body = (uaddr, user_is_dst) => {
    const b = new Out(64);
    b.u8(0);
    b.put(0x20, uaddr, 0x45, 0x04, 0x40, 0x41, 0x72, 0x0f, 0x0b);                     // if (uaddr == 0) return -14
    b.put(0x20, uaddr, 0xad, 0x20, 0x02, 0xad, 0x7c);                                 // (i64)uaddr + (i64)len
    b.put(0x23, 0x01, 0xad, 0x42, 0x10, 0x86);                                        // (i64)pages << 16
    b.put(0x56, 0x04, 0x40, 0x41, 0x72, 0x0f, 0x0b);                                  // if (end > size) return -14
    if (user_is_dst) b.put(0x20, 0x00, 0x23, 0x00, 0x6a, 0x20, 0x01, 0x20, 0x02, 0xfc, 0x0a, 0x01, 0x00); // p[base + udst] <- k
    else b.put(0x20, 0x00, 0x20, 0x01, 0x23, 0x00, 0x6a, 0x20, 0x02, 0xfc, 0x0a, 0x00, 0x01);             // k <- p[base + usrc]
    b.put(0x41, 0x00, 0x0b);
    return b.done();
  };
  const i = body(1, false), u = body(0, true), sz = new Uint8Array([0x00, 0x23, 0x01, 0x0b]);
  const c = new Out(256);
  c.leb(3);
  for (const f of [i, u, sz]) { c.leb(f.length); c.raw(f); }
  o.u8(0x0a); o.leb(c.n); o.raw(c.done());
  return o.done().slice();
}

// The function the host puts in a program's __sfi_tab: a wasm function is needed there, so
// this module imports the host's function h.g(id, pages) and exports it again.
export function growThunk() {
  return new Uint8Array([0x00, 0x61, 0x73, 0x6d, 0x01, 0x00, 0x00, 0x00,
    0x01, 0x07, 0x01, 0x60, 0x02, 0x7f, 0x7f, 0x01, 0x7f,
    0x02, 0x07, 0x01, 0x01, 0x68, 0x01, 0x67, 0x00, 0x00,
    0x07, 0x05, 0x01, 0x01, 0x67, 0x00, 0x00]);
}

// Zeroing by scanning: z(start, end) looks at each 4 KiB page of m.mem in [start, end) and
// fills it with zeros only if it holds a non-zero byte. Returns how many pages it filled.
// A page that was never written is only read, so the system does not have to give it memory.
export function zeroScan() {
  const body = [
    0x01, 0x02, 0x7f,                                                 // locals 2 (q), 3 (count)
    0x02, 0x40, 0x03, 0x40,                                           // block done, loop pages
    0x20, 0x00, 0x20, 0x01, 0x4f, 0x0d, 0x01,                         //  start >= end: done
    0x02, 0x40, 0x02, 0x40,                                           //  block skip, block nonzero
    0x20, 0x00, 0x21, 0x02,                                           //   q = start
    0x03, 0x40,                                                       //   loop words
    0x20, 0x02, 0x29, 0x03, 0x00, 0x20, 0x02, 0x29, 0x03, 0x08, 0x84,
    0x20, 0x02, 0x29, 0x03, 0x10, 0x84, 0x20, 0x02, 0x29, 0x03, 0x18, 0x84,
    0x50, 0x45, 0x0d, 0x01,                                           //    non-zero: br nonzero
    0x20, 0x02, 0x41, 0x20, 0x6a, 0x22, 0x02,                         //    q += 32
    0x20, 0x00, 0x41, 0x80, 0x20, 0x6a, 0x49, 0x0d, 0x00,             //    q < start + 4096: again
    0x0b, 0x0c, 0x01,                                                 //   all zero: br skip
    0x0b,
    0x20, 0x00, 0x41, 0x00, 0x41, 0x80, 0x20, 0xfc, 0x0b, 0x00,       //  memory.fill(start, 0, 4096)
    0x20, 0x03, 0x41, 0x01, 0x6a, 0x21, 0x03,                         //  count++
    0x0b,
    0x20, 0x00, 0x41, 0x80, 0x20, 0x6a, 0x21, 0x00,                   //  start += 4096
    0x0c, 0x00, 0x0b, 0x0b,                                           // again; end loop; end block
    0x20, 0x03, 0x0b,
  ];
  return new Uint8Array([0x00, 0x61, 0x73, 0x6d, 0x01, 0x00, 0x00, 0x00,
    0x01, 0x07, 0x01, 0x60, 0x02, 0x7f, 0x7f, 0x01, 0x7f,
    0x02, 0x0a, 0x01, 0x01, 0x6d, 0x03, 0x6d, 0x65, 0x6d, 0x02, 0x00, 0x00,
    0x03, 0x02, 0x01, 0x00, 0x07, 0x05, 0x01, 0x01, 0x7a, 0x00, 0x00,
    0x0a, body.length + 2, 0x01, body.length, ...body]);
}

// Copy without touching what is zero: c(src, dst, bytes) copies each 4 KiB page of s.mem at src
// to d.mem at dst only if it holds a non-zero byte. The target must be zero already. The two
// memories may be the same one. Used for fork's copy of a region: a plain copy would make the
// system give memory to every page of the child, also the ones the parent never wrote.
export function zeroSkipCopy() {
  const body = [
    0x01, 0x02, 0x7f,                                                 // locals 3 (q), 4 (end)
    0x20, 0x00, 0x20, 0x02, 0x6a, 0x21, 0x04,                         // end = src + bytes
    0x02, 0x40, 0x03, 0x40,                                           // block done, loop pages
    0x20, 0x00, 0x20, 0x04, 0x4f, 0x0d, 0x01,                         //  src >= end: done
    0x02, 0x40, 0x02, 0x40,                                           //  block skip, block nonzero
    0x20, 0x00, 0x21, 0x03,                                           //   q = src
    0x03, 0x40,                                                       //   loop words
    0x20, 0x03, 0x29, 0x03, 0x00, 0x20, 0x03, 0x29, 0x03, 0x08, 0x84,
    0x20, 0x03, 0x29, 0x03, 0x10, 0x84, 0x20, 0x03, 0x29, 0x03, 0x18, 0x84,
    0x50, 0x45, 0x0d, 0x01,                                           //    non-zero: br nonzero
    0x20, 0x03, 0x41, 0x20, 0x6a, 0x22, 0x03,                         //    q += 32
    0x20, 0x00, 0x41, 0x80, 0x20, 0x6a, 0x49, 0x0d, 0x00,             //    q < src + 4096: again
    0x0b, 0x0c, 0x01,                                                 //   all zero: br skip
    0x0b,
    0x20, 0x01, 0x20, 0x00, 0x41, 0x80, 0x20, 0xfc, 0x0a, 0x01, 0x00, //  memory.copy d[dst] <- s[src], 4096
    0x0b,
    0x20, 0x00, 0x41, 0x80, 0x20, 0x6a, 0x21, 0x00,                   //  src += 4096
    0x20, 0x01, 0x41, 0x80, 0x20, 0x6a, 0x21, 0x01,                   //  dst += 4096
    0x0c, 0x00, 0x0b, 0x0b, 0x0b,
  ];
  return new Uint8Array([0x00, 0x61, 0x73, 0x6d, 0x01, 0x00, 0x00, 0x00,
    0x01, 0x07, 0x01, 0x60, 0x03, 0x7f, 0x7f, 0x7f, 0x00,
    0x02, 0x13, 0x02, 0x01, 0x73, 0x03, 0x6d, 0x65, 0x6d, 0x02, 0x00, 0x00, 0x01, 0x64, 0x03, 0x6d, 0x65, 0x6d, 0x02, 0x00, 0x00,
    0x03, 0x02, 0x01, 0x00, 0x07, 0x05, 0x01, 0x01, 0x63, 0x00, 0x00,
    0x0a, body.length + 2, 0x01, body.length, ...body]);
}
