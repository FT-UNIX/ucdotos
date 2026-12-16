// SPDX-License-Identifier: GPL-2.0-or-later
// Reads a gzip file and says how many compressed bits each byte of the output cost.
// It is an inflater that keeps accounts: the bits of a literal go to its byte, the bits of
// a match are spread evenly over the bytes it produces, and the bits of a block header
// (the Huffman tables) are spread evenly over the bytes of that block. The gzip header
// and trailer (18 bytes or so) are returned apart.
// attribute(gz) -> { out: Uint8Array, bits: Float64Array (one entry per output byte),
//                    overheadBits }   with sum(bits) + overheadBits == 8 * gz.length
const LBASE = [3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258];
const LEXT = [0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0];
const DBASE = [1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577];
const DEXT = [0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13];
const CLORD = [16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15];

function table(lens) { // canonical Huffman: count[len], symbols in order
  const count = new Uint16Array(16), offs = new Uint16Array(16), sym = new Uint16Array(lens.length);
  for (const l of lens) count[l]++;
  count[0] = 0;
  for (let i = 1; i < 16; i++) offs[i] = offs[i - 1] + count[i - 1];
  for (let s = 0; s < lens.length; s++) if (lens[s]) sym[offs[lens[s]]++] = s;
  return { count, sym };
}

export function attribute(gz, outSize) {
  let p = 10;
  const flg = gz[3];
  if (gz[0] !== 0x1f || gz[1] !== 0x8b || gz[2] !== 8) throw new Error('not gzip');
  if (flg & 4) p += 2 + gz[p] + gz[p + 1] * 256;
  if (flg & 8) { while (gz[p++]); }
  if (flg & 16) { while (gz[p++]); }
  if (flg & 2) p += 2;
  const isize = new DataView(gz.buffer, gz.byteOffset + gz.length - 4, 4).getUint32(0, true);
  const out = new Uint8Array(outSize || isize), bits = new Float64Array(out.length);
  let n = 0, bitpos = p * 8;
  const start = bitpos;
  const bit = () => { const v = (gz[bitpos >> 3] >> (bitpos & 7)) & 1; bitpos++; return v; };
  const take = (k) => { let v = 0; for (let i = 0; i < k; i++) v |= bit() << i; return v; };
  const decode = (t) => {
    let code = 0, first = 0, index = 0;
    for (let len = 1; len < 16; len++) {
      code |= bit();
      const c = t.count[len];
      if (code - c < first) return t.sym[index + (code - first)];
      index += c; first += c; first <<= 1; code <<= 1;
    }
    throw new Error('bad code');
  };
  let fixedL, fixedD;
  for (let final = 0; !final;) {
    const blockBits0 = bitpos, blockOut0 = n;
    final = bit();
    const type = take(2);
    let payloadBits = 0;
    if (type === 0) {
      bitpos = (bitpos + 7) & ~7;
      const len = gz[bitpos >> 3] | (gz[(bitpos >> 3) + 1] << 8);
      bitpos += 32;
      for (let i = 0; i < len; i++) { out[n] = gz[bitpos >> 3]; bits[n++] += 8; bitpos += 8; }
      payloadBits = len * 8;
    } else {
      let L, D;
      if (type === 1) {
        if (!fixedL) {
          const l = new Uint8Array(288);
          l.fill(8, 0, 144); l.fill(9, 144, 256); l.fill(7, 256, 280); l.fill(8, 280, 288);
          fixedL = table(l); fixedD = table(new Uint8Array(30).fill(5));
        }
        L = fixedL; D = fixedD;
      } else {
        const hlit = take(5) + 257, hdist = take(5) + 1, hclen = take(4) + 4;
        const cl = new Uint8Array(19);
        for (let i = 0; i < hclen; i++) cl[CLORD[i]] = take(3);
        const C = table(cl);
        const lens = new Uint8Array(hlit + hdist);
        for (let i = 0; i < hlit + hdist;) {
          const s = decode(C);
          if (s < 16) lens[i++] = s;
          else if (s === 16) { const r = 3 + take(2), v = lens[i - 1]; for (let j = 0; j < r; j++) lens[i++] = v; }
          else if (s === 17) i += 3 + take(3);
          else i += 11 + take(7);
        }
        L = table(lens.subarray(0, hlit)); D = table(lens.subarray(hlit));
      }
      for (;;) {
        const b0 = bitpos;
        const s = decode(L);
        if (s < 256) { out[n] = s; bits[n++] += bitpos - b0; payloadBits += bitpos - b0; continue; }
        if (s === 256) break; // its bits fall into the block overhead below
        const len = LBASE[s - 257] + take(LEXT[s - 257]);
        const ds = decode(D);
        const dist = DBASE[ds] + take(DEXT[ds]);
        const each = (bitpos - b0) / len;
        payloadBits += bitpos - b0;
        for (let i = 0; i < len; i++) { out[n] = out[n - dist]; bits[n++] += each; }
      }
    }
    const over = bitpos - blockBits0 - payloadBits, cnt = n - blockOut0;
    if (cnt) { const each = over / cnt; for (let i = blockOut0; i < n; i++) bits[i] += each; }
    else if (n) bits[n - 1] += over; // an empty block: charge the byte before it
  }
  const used = bitpos - start;
  return { out: out.subarray(0, n), bits, overheadBits: gz.length * 8 - used, isize };
}
