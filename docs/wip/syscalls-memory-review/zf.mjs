import fs from 'node:fs';
const rss = () => +/VmRSS:\s+(\d+)/.exec(fs.readFileSync('/proc/self/status', 'utf8'))[1] / 1024;
const MiB = 1 << 20, PAGE = 65536;
const host = fs.readFileSync(process.argv[2], 'utf8');
const ZB = eval(/const ZCOPY_BODY = (\[[\s\S]*?\]);/.exec(host)[1]);
const ZCOPY = new Uint8Array([0,0x61,0x73,0x6d,1,0,0,0, 1,5,1,0x60,1,0x7f,0, 2,0x13,2,1,0x73,3,0x6d,0x65,0x6d,2,0,0, 1,0x64,3,0x6d,0x65,0x6d,2,0,0,
  3,2,1,0,7,5,1,1,0x63,0,0, 0x0a, ZB.length+2, 1, ZB.length, ...ZB]);
const zmod = new WebAssembly.Module(ZCOPY);
const touch = (u8, from, to) => { for (let i = from; i < to; i += 4096) u8[i] = 1; };
console.log('A. fork copy as host.clone does it (ZCOPY), 256 MiB memory with 8 MiB touched');
for (let r = 0; r < 3; r++) {
  const src = new WebAssembly.Memory({ initial: 4096, maximum: 65536 }); touch(new Uint8Array(src.buffer), 0, 8 * MiB);
  const dst = new WebAssembly.Memory({ initial: 4096, maximum: 65536 });
  const b = rss(), t = performance.now();
  new WebAssembly.Instance(zmod, { s: { mem: src }, d: { mem: dst } }).exports.c(256 * MiB);
  console.log(`   ${(performance.now() - t).toFixed(1)} ms, +${(rss() - b).toFixed(1)} MiB`);
}
console.log('B. DONTNEED as scan-then-zero (per 4 KiB) vs plain fill');
const { zf, fill, memory } = new WebAssembly.Instance(new WebAssembly.Module(fs.readFileSync(process.argv[3]))).exports;
memory.grow(1100 * MiB / PAGE);
const u = () => new Uint8Array(memory.buffer);
let b = rss(), t = performance.now(); zf(64 * MiB, 256 * MiB);
console.log(`   scan-zero 256 MiB never touched: ${(performance.now() - t).toFixed(1)} ms, +${(rss() - b).toFixed(1)} MiB`);
b = rss(); t = performance.now(); fill(400 * MiB, 256 * MiB);
console.log(`   plain fill 256 MiB never touched: ${(performance.now() - t).toFixed(1)} ms, +${(rss() - b).toFixed(1)} MiB`);
for (const size of [64 << 10, MiB, 16 * MiB]) {
  let bz = 1e9, bnz = 1e9, bf = 1e9;
  for (let r = 0; r < 7; r++) {
    t = performance.now(); zf(400 * MiB, size); bz = Math.min(bz, performance.now() - t);           // already zero, touched
    u().fill(7, 400 * MiB, 400 * MiB + size); t = performance.now(); zf(400 * MiB, size); bnz = Math.min(bnz, performance.now() - t);
    u().fill(7, 400 * MiB, 400 * MiB + size); t = performance.now(); fill(400 * MiB, size); bf = Math.min(bf, performance.now() - t);
  }
  console.log(`   ${String(size >> 10).padStart(6)} KiB: scan-zero on zeros ${(bz*1e3).toFixed(1)} us, scan-zero on data ${(bnz*1e3).toFixed(1)} us, fill ${(bf*1e3).toFixed(1)} us`);
}
