// SPDX-License-Identifier: GPL-2.0-or-later
// Print a wasm module's own memory limits (pages of 64 KiB) and its data size.
//   node wasm-mem.mjs FILE...
import fs from 'node:fs';
for (const f of process.argv.slice(2)) {
  const b = fs.readFileSync(f); let p = 8, out = { file: f, bytes: b.length };
  const leb = () => { let r = 0, s = 0, x; do { x = b[p++]; r |= (x & 0x7f) << s; s += 7; } while (x & 0x80); return r >>> 0; };
  while (p < b.length) {
    const id = b[p++], n = leb(), end = p + n;
    if (id === 5) { leb(); const fl = leb(); out.minPages = leb(); if (fl & 1) out.maxPages = leb(); }
    if (id === 2) { // an imported memory (--import-memory): its limits are in the import section
      const cnt = leb();
      for (let i = 0; i < cnt; i++) {
        p += leb(); p += leb(); // module and field names
        const kind = b[p++];
        if (kind === 0) leb();
        else if (kind === 1) { p++; const fl = leb(); leb(); if (fl & 1) leb(); }
        else if (kind === 2) { const fl = leb(); out.minPages = leb(); if (fl & 1) out.maxPages = leb(); out.imported = true; }
        else if (kind === 3) p += 2;
        else if (kind === 4) { p++; leb(); }
      }
    }
    if (id === 11) { out.dataBytes = n; }
    p = end;
  }
  console.log(JSON.stringify(out));
}
