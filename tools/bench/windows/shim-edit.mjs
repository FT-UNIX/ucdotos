import fs from 'node:fs';
const f = process.argv[2];
let s = fs.readFileSync(f, 'utf8');
const a = s.indexOf('// Per-process copy shim, hand-assembled.');
const b = s.indexOf(']);', a) + 4;
const copy = (name, ld, st, ldb, stb, mc, what) => `  0x72, 0x00,                                                                         // ${name}: ${what}
  0x20, 0x02, 0x41, 0xc0, 0x00, 0x4d, 0x04, 0x40,                                     //   if (len <= 64) {
  0x02, 0x40, 0x03, 0x40,                                                             //     for (;;) {
  0x20, 0x02, 0x41, 0x08, 0x49, 0x0d, 0x01,                                           //       if (len < 8) break;
  0x20, 0x00, 0x20, 0x01, ${ld}, ${st},                 //       8 bytes: i64.load, i64.store
  0x20, 0x00, 0x41, 0x08, 0x6a, 0x21, 0x00,                                           //       dst += 8;
  0x20, 0x01, 0x41, 0x08, 0x6a, 0x21, 0x01,                                           //       src += 8;
  0x20, 0x02, 0x41, 0x08, 0x6b, 0x21, 0x02,                                           //       len -= 8;
  0x0c, 0x00, 0x0b, 0x0b,                                                             //     }
  0x02, 0x40, 0x03, 0x40,                                                             //     for (;;) {
  0x20, 0x02, 0x45, 0x0d, 0x01,                                                       //       if (len == 0) break;
  0x20, 0x00, 0x20, 0x01, ${ldb}, ${stb},                 //       1 byte: i32.load8_u, i32.store8
  0x20, 0x00, 0x41, 0x01, 0x6a, 0x21, 0x00,                                           //       dst += 1;
  0x20, 0x01, 0x41, 0x01, 0x6a, 0x21, 0x01,                                           //       src += 1;
  0x20, 0x02, 0x41, 0x01, 0x6b, 0x21, 0x02,                                           //       len -= 1;
  0x0c, 0x00, 0x0b, 0x0b,                                                             //     }
  0x0f, 0x0b,                                                                         //     return; }
  0x20, 0x00, 0x20, 0x01, 0x20, 0x02, 0xfc, 0x0a, ${mc}, 0x0b,                     //   memory.copy
`;
const k = '0x00, 0x00', p = '0x40, 0x01, 0x00'; // memarg: align 0, offset 0; the second form names memory 1
const neu = `// Per-process copy shim, hand-assembled. It imports two memories (kernel "k",
// process "p") and exports:  i(kdst, usrc, len)  copy process -> kernel
//                            o(udst, ksrc, len)  copy kernel -> process
//                            s() -> pages        size of the process memory
// This is what lets the kernel reach a program's buffers without JavaScript.
// Copies of up to 64 bytes are done with loads and stores, 8 bytes then 1 byte at a time.
// Longer ones use memory.copy, which V8's optimising compiler turns into a call out of the
// generated code: in a Chromium renderer on Linux that call costs about 12 ns more than
// under Node (docs/PERFORMANCE.md), more than the whole of a short copy.
// The kernel checks the process-side range before every call (user_ok in kernel/proc.c),
// so the loop never stops half way through a copy that memory.copy would have refused.
const SHIM = new Uint8Array([
  0x00, 0x61, 0x73, 0x6d, 0x01, 0x00, 0x00, 0x00,
  0x01, 0x0b, 0x02, 0x60, 0x03, 0x7f, 0x7f, 0x7f, 0x00, 0x60, 0x00, 0x01, 0x7f,       // types
  0x02, 0x13, 0x02, 0x01, 0x6b, 0x03, 0x6d, 0x65, 0x6d, 0x02, 0x00, 0x00,             // import k.mem (memory 0)
  0x01, 0x70, 0x03, 0x6d, 0x65, 0x6d, 0x02, 0x00, 0x00,                               // import p.mem (memory 1)
  0x03, 0x04, 0x03, 0x00, 0x00, 0x01,                                                 // functions
  0x07, 0x0d, 0x03, 0x01, 0x69, 0x00, 0x00, 0x01, 0x6f, 0x00, 0x01, 0x01, 0x73, 0x00, 0x02, // exports
  0x0a, 0xec, 0x01, 0x03,
${copy('i(dst, src, len)', '0x29, ' + p, '0x37, ' + k, '0x2d, ' + p, '0x3a, ' + k, '0x00, 0x01', 'k <- p')}${copy('o(dst, src, len)', '0x29, ' + k, '0x37, ' + p, '0x2d, ' + k, '0x3a, ' + p, '0x01, 0x00', 'p <- k')}  0x04, 0x00, 0x3f, 0x01, 0x0b,                                                       // s: memory.size p
]);
`;
fs.writeFileSync(f, s.slice(0, a) + neu + s.slice(b));
