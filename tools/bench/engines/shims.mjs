// SPDX-License-Identifier: GPL-2.0-or-later
// Experimental variants of the per-process copy shim of boot/host.mjs, hand-assembled the
// same way (two imported memories: k = kernel, p = process). For measurement only.
//
//   buildShim({ check, loop, limit }) -> Uint8Array
//     check: i(kdst, usrc, len) and o(udst, ksrc, len) test the process-side address (not
//            0) and range against the process memory's size themselves and return 0 or -14
//            (-EFAULT), as user_ok() in kernel/proc.c does, so the
//            kernel needs one call per copy instead of two. Without it they return nothing,
//            as the real shim, and the module is a drop-in replacement for it.
//     loop:  lengths up to `limit` (default 64) are copied with 8-byte and 1-byte loads and
//            stores; only longer ones use memory.copy (which V8 compiles to a call out of
//            the generated code).
//   s() -> pages is always exported.
//
//   node tools/bench/engines/shims.mjs OUTDIR     writes shim-loop.wasm, shim-chk.wasm, shim-chk-loop.wasm
//   node tools/bench/engines/shims.mjs --js loop  prints the bytes as a JavaScript array (to paste into a copy of host.mjs)
const leb = (v) => { const o = []; do { let b = v & 0x7f; v >>>= 7; if (v) b |= 0x80; o.push(b); } while (v); return o; };
const sleb = (v) => { const o = []; for (;;) { const b = v & 0x7f; v >>= 7; if ((v === 0 && !(b & 0x40)) || (v === -1 && (b & 0x40))) { o.push(b); return o; } o.push(b | 0x80); } };
const str = (s) => [s.length, ...[...s].map((c) => c.charCodeAt(0))];
const sec = (id, body) => [id, ...leb(body.length), ...body];
const get = (i) => [0x20, i], set = (i) => [0x21, i];
const i32c = (v) => [0x41, ...sleb(v)];
const memarg = (m) => (m ? [0x40, m, 0x00] : [0x00, 0x00]);   // align 1, offset 0, memory m

// body of a copy function: params 0 = dst, 1 = src, 2 = len; dm, sm = memory of dst, src;
// um = which parameter is the process-side address (0 or 1)
function copyBody({ check, loop, limit }, dm, sm, um) {
  const b = [];
  if (check) b.push(
    ...get(um), 0x45, 0x04, 0x40, ...i32c(-14), 0x0f, 0x0b, // if (uaddr == 0) return -14
    ...get(um), 0xad, ...get(2), 0xad, 0x7c,          // (i64)uaddr + (i64)len
    0x3f, 0x01, 0xad, 0x42, 0x10, 0x86,               // (i64)memory.size(p) << 16
    0x56, 0x04, 0x40, ...i32c(-14), 0x0f, 0x0b);      // if (>) return -14
  if (loop) b.push(
    ...get(2), ...i32c(limit), 0x4d, 0x04, 0x40,      // if (len <= limit)
    0x02, 0x40, 0x03, 0x40,                           //   block loop
    ...get(2), ...i32c(8), 0x49, 0x0d, 0x01,          //     if (len < 8) break
    ...get(0), ...get(1), 0x29, ...memarg(sm), 0x37, ...memarg(dm), // dst[0..8) = src[0..8)
    ...get(0), ...i32c(8), 0x6a, ...set(0), ...get(1), ...i32c(8), 0x6a, ...set(1), ...get(2), ...i32c(8), 0x6b, ...set(2),
    0x0c, 0x00, 0x0b, 0x0b,                           //   continue; end end
    0x02, 0x40, 0x03, 0x40,                           //   block loop
    ...get(2), 0x45, 0x0d, 0x01,                      //     if (len == 0) break
    ...get(0), ...get(1), 0x2d, ...memarg(sm), 0x3a, ...memarg(dm), // one byte
    ...get(0), ...i32c(1), 0x6a, ...set(0), ...get(1), ...i32c(1), 0x6a, ...set(1), ...get(2), ...i32c(1), 0x6b, ...set(2),
    0x0c, 0x00, 0x0b, 0x0b,
    ...(check ? i32c(0) : []), 0x0f, 0x0b);           //   return; end if
  b.push(...get(0), ...get(1), ...get(2), 0xfc, 0x0a, dm, sm);
  if (check) b.push(...i32c(0));
  b.push(0x0b);
  return [0x00, ...b];                                 // no extra locals
}
export function buildShim({ check = false, loop = false, limit = 64 } = {}) {
  const o = { check, loop, limit };
  const bodies = [copyBody(o, 0, 1, 1), copyBody(o, 1, 0, 0), [0x00, 0x3f, 0x01, 0x0b]].map((b) => [...leb(b.length), ...b]);
  return new Uint8Array([
    0x00, 0x61, 0x73, 0x6d, 0x01, 0x00, 0x00, 0x00,
    ...sec(1, [0x02, 0x60, 0x03, 0x7f, 0x7f, 0x7f, ...(check ? [0x01, 0x7f] : [0x00]), 0x60, 0x00, 0x01, 0x7f]),
    ...sec(2, [0x02, ...str('k'), ...str('mem'), 0x02, 0x00, 0x00, ...str('p'), ...str('mem'), 0x02, 0x00, 0x00]),
    ...sec(3, [0x03, 0x00, 0x00, 0x01]),
    ...sec(7, [0x03, ...str('i'), 0x00, 0x00, ...str('o'), 0x00, 0x01, ...str('s'), 0x00, 0x02]),
    ...sec(10, [0x03, ...bodies.flat()]),
  ]);
}

if (typeof process === 'object' && process.argv[1] && process.argv[1].endsWith('shims.mjs')) {
  const fs = await import('node:fs');
  if (process.argv[2] === '--js') {
    const b = buildShim({ check: process.argv[3].includes('chk'), loop: process.argv[3].includes('loop') });
    console.log('[' + [...b].map((x) => '0x' + x.toString(16).padStart(2, '0')).join(', ') + ']');
  } else {
    const out = process.argv[2];
    for (const [name, o] of [['shim-loop', { loop: true }], ['shim-chk', { check: true }], ['shim-chk-loop', { check: true, loop: true }]]) {
      const b = buildShim(o);
      if (!WebAssembly.validate(b)) throw new Error(name + ' does not validate');
      fs.writeFileSync(`${out}/${name}.wasm`, b);
    }
  }
}
