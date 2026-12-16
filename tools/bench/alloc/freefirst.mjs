// SPDX-License-Identifier: GPL-2.0-or-later
// Derive a trace in which a program frees a large buffer before it allocates the
// replacement, from a trace in which it allocated first:
//   node tools/bench/alloc/freefirst.mjs IN.atr OUT.atr [MINBYTES=65536]
// Every malloc or calloc of at least MINBYTES that is followed directly by the free of
// another block of at least MINBYTES is swapped with that free. This is what "free the old
// window buffer, then allocate the new one" does to a recording made with the other order
// (libui's resize_buffer on main allocates first). The result is a derived workload, not a
// recording: it shows how much of an allocator's peak comes from that order.
import fs from 'node:fs';
const [inFile, outFile, minArg] = process.argv.slice(2);
const min = Number(minArg || 65536);
const b = fs.readFileSync(inFile);
const u = new Uint32Array(b.buffer.slice(b.byteOffset, b.byteOffset + b.length));
const n = u[1], size = [];
let swapped = 0;
for (let i = 0; i < n; i++) {
  const w = u[3 + 2 * i], s = u[4 + 2 * i], op = w & 3, slot = w >>> 2;
  if ((op === 0 || op === 3) && s >= min && i + 1 < n) {
    const w2 = u[5 + 2 * i], slot2 = w2 >>> 2;
    if ((w2 & 3) === 1 && slot2 !== slot && size[slot2] >= min) {
      u[3 + 2 * i] = w2; u[4 + 2 * i] = 0; u[5 + 2 * i] = w; u[6 + 2 * i] = s;
      size[slot2] = 0; size[slot] = s;
      swapped++; i++;
      continue;
    }
  }
  if (op === 1) size[slot] = 0; else size[slot] = s;
}
fs.writeFileSync(outFile, Buffer.from(u.buffer));
console.error(`${swapped} pairs swapped -> ${outFile}`);
