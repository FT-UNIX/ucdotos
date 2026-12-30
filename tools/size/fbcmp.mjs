// SPDX-License-Identifier: GPL-2.0-or-later
// Compares two screenshots written by tools/shot.mjs (8-bit RGBA PNG, no filtering) pixel by
// pixel: how many differ and inside which rectangle.   node tools/size/fbcmp.mjs A.png B.png
import fs from 'node:fs';
import zlib from 'node:zlib';
function load(p) {
  const b = fs.readFileSync(p), w = b.readUInt32BE(16), h = b.readUInt32BE(20);
  const idat = [];
  for (let o = 8; o < b.length;) { const len = b.readUInt32BE(o), type = b.toString('latin1', o + 4, o + 8); if (type === 'IDAT') idat.push(b.subarray(o + 8, o + 8 + len)); o += 12 + len; }
  const raw = zlib.inflateSync(Buffer.concat(idat));
  return { w, h, px: (x, y) => raw.readUInt32BE(y * (w * 4 + 1) + 1 + x * 4), filter: (y) => raw[y * (w * 4 + 1)] };
}
const [a, b] = process.argv.slice(2).map(load);
if (a.w !== b.w || a.h !== b.h) { console.log('sizes differ'); process.exit(1); }
let n = 0, x0 = a.w, y0 = a.h, x1 = -1, y1 = -1;
for (let y = 0; y < a.h; y++) {
  if (a.filter(y) || b.filter(y)) throw new Error('filtered PNG rows are not supported');
  for (let x = 0; x < a.w; x++) if (a.px(x, y) !== b.px(x, y)) { n++; if (x < x0) x0 = x; if (x > x1) x1 = x; if (y < y0) y0 = y; if (y > y1) y1 = y; }
}
console.log(n ? `${n} pixels differ, inside x ${x0}..${x1}, y ${y0}..${y1} (of ${a.w}x${a.h})` : `identical (${a.w}x${a.h})`);
