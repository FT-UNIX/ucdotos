// checks the SHIM's z() export: validity, results, and that it zeroes exactly the non-zero pages
import { SHIM } from '../../boot/host.mjs';
const mod = new WebAssembly.Module(SHIM);
const k = new WebAssembly.Memory({ initial: 1 }), p = new WebAssembly.Memory({ initial: 4, maximum: 65536 });
const { z, i, o, s } = new WebAssembly.Instance(mod, { k: { mem: k }, p: { mem: p } }).exports;
const u = new Uint8Array(p.buffer);
let bad = 0; const ok = (n, c) => { if (!c) bad++; console.log(`${c ? 'ok  ' : 'FAIL'} ${n}`); };
u.fill(7); 
ok('z(0, 4096) is -14', z(0, 4096) === -14);
ok('z unaligned is -22', z(4096, 100) === -22 && z(100, 4096) === -22);
ok('z past the end is -14', z(4096, 4 * 65536) === -14 && u[4096] === 7);
ok('z(4096, 8192) is 0', z(4096, 8192) === 0);
ok('zeroed exactly [4096, 12288)', u[4095] === 7 && u[4096] === 0 && u[12287] === 0 && u[12288] === 7);
u[20000] = 0; u.fill(0, 16384, 20480); u[20479] = 9;
ok('a page with one non-zero byte at its end is zeroed', z(16384, 4096) === 0 && u[20479] === 0);
ok('len 0 is 0', z(8192, 0) === 0);
ok('up to the end of memory', z(4 * 65536 - 4096, 4096) === 0 && u[4 * 65536 - 1] === 0 && u[4 * 65536 - 4097] === 7);
ok('s() still 4', s() === 4);
console.log(bad ? 'FAILED' : 'all passed');
