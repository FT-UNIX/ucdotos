// SPDX-License-Identifier: GPL-2.0-or-later
// Reads the kernel's heap from outside (kernel/klib.c: blocks of { u32 size | in use,
// next_free }, 8-byte header, from the first block to the end of memory) and counts the
// 4 KiB pages of a memory that hold anything but zeros.
// The first block of the kernel heap is the boot image (the host's first boot_alloc), so
// the heap starts 8 bytes before the place where the image is found in kernel memory.
import { createHash } from 'node:crypto';

export function findImage(mem, image) {
  const u = new Uint8Array(mem.buffer), probe = Buffer.from(image.subarray(0, 512));
  const at = Buffer.from(u.buffer, u.byteOffset, u.length).indexOf(probe);
  if (at < 0) throw new Error('boot image not found in kernel memory');
  return at;
}
// -> { base, end, blocks: [{ at, size, used }], used, free, nfree, largestFree }
export function walk(mem, base) {
  const d = new DataView(mem.buffer), end = mem.buffer.byteLength;
  const blocks = [];
  let used = 0, free = 0, nfree = 0, largestFree = 0;
  for (let p = base; p + 8 <= end;) {
    const raw = d.getUint32(p, true), size = raw & ~1;
    if (size < 16 || p + size > end) throw new Error(`heap walk lost at ${p} (size ${size})`);
    const inUse = raw & 1;
    blocks.push({ at: p, size, used: inUse });
    if (inUse) used += size; else { free += size; nfree++; if (size > largestFree) largestFree = size; }
    p += size;
  }
  return { base, end, blocks, used, free, nfree, largestFree };
}
// Bytes of [from, to) that lie in 4 KiB pages holding any non-zero byte. A page that was
// written with zeros only counts as untouched, so this is a lower bound of what the
// machine committed. The page map is computed once per memory size and reused briefly.
let cache = { buf: null, map: null };
export function pageMap(mem) {
  if (cache.buf === mem.buffer && cache.fresh) return cache.map;
  const w = new Uint32Array(mem.buffer, 0, mem.buffer.byteLength >> 2), n = mem.buffer.byteLength >> 12;
  const map = new Uint8Array(n);
  for (let p = 0; p < n; p++) { const a = p << 10; for (let i = a; i < a + 1024; i++) if (w[i]) { map[p] = 1; break; } }
  cache = { buf: mem.buffer, map, fresh: true };
  queueMicrotask(() => { cache.fresh = false; });
  return map;
}
export function touched(mem, from = 0, to = mem.buffer.byteLength) {
  const map = pageMap(mem);
  let bytes = 0;
  for (let p = from >> 12; (p << 12) < to; p++) if (map[p]) bytes += Math.min(to, (p + 1) << 12) - Math.max(from, p << 12);
  return bytes;
}
export const sha = (bytes) => createHash('sha1').update(bytes).digest('hex');
