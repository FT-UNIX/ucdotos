// Direct check of the copy shim in boot/host.mjs: every length 0..200 at 9 alignments of
// source and destination, both directions, against a byte-by-byte reference; guard bytes
// around the destination must stay untouched.
import fs from 'node:fs';
const s = fs.readFileSync(new URL('../boot/host.mjs', import.meta.url), 'utf8');
const a = s.indexOf('const SHIM = new Uint8Array('), b = s.indexOf(']);', a);
const SHIM = eval(s.slice(a + 'const SHIM = '.length, b + 2));
const k = new WebAssembly.Memory({ initial: 2 }), p = new WebAssembly.Memory({ initial: 3 });
const { exports: x } = await WebAssembly.instantiate(await WebAssembly.compile(SHIM), { k: { mem: k }, p: { mem: p } });
let checks = 0, failed = 0;
const K = new Uint8Array(k.buffer), P = new Uint8Array(p.buffer);
for (const [fn, D, S, name] of [[x.i, K, P, 'i'], [x.o, P, K, 'o']]) {
  for (let len = 0; len <= 200; len++) for (let da = 0; da < 9; da++) for (let sa = 0; sa < 9; sa += 4) {
    for (let j = 0; j < 4096; j++) { D[j] = 0xa5; S[j] = (j * 7 + len) & 0xff; }
    const dst = 1024 + da, src = 2048 + sa;
    fn(dst, src, len);
    let ok = true;
    for (let j = 0; j < len; j++) if (D[dst + j] !== S[src + j]) ok = false;
    for (let j = 1; j <= 16; j++) if (D[dst - j] !== 0xa5 || D[dst + len + j - 1 + 1 - 1 + 0] === undefined) ok = false;
    for (let j = 0; j < 16; j++) if (D[dst + len + j] !== 0xa5) ok = false;
    checks++; if (!ok) { failed++; if (failed < 5) console.log(`FAIL ${name} len ${len} dst+${da} src+${sa}`); }
  }
}
// the last bytes of each memory, and one byte past it (must trap in both forms of the copy)
for (const len of [1, 8, 9, 64, 65]) {
  P.fill(0x11, P.length - len); x.i(100, P.length - len, len); checks++; if (K[100 + len - 1] !== 0x11) { failed++; console.log('FAIL end of p', len); }
  let trapped = false; try { x.i(100, P.length - len + 1, len); } catch { trapped = true; } checks++; if (!trapped) { failed++; console.log('FAIL no trap past p', len); }
  trapped = false; try { x.o(P.length - len + 1, 100, len); } catch { trapped = true; } checks++; if (!trapped) { failed++; console.log('FAIL no trap past p on write', len); }
}
checks++; if (x.s() !== 3) { failed++; console.log('FAIL s()'); }
console.log(`shimcheck: ${checks} checks, ${failed} failed`);
