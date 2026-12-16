// SPDX-License-Identifier: GPL-2.0-or-later
// Runs /bin/sockfail (bin/sockfail.c) against a kernel that has the test hook `kfail`
// (tools/size/patches/test-kmalloc-fail-hook.diff): when the program prints "KFAIL on" the
// kernel is told to refuse every allocation of 8 KiB or more, and "KFAIL off" ends that.
//   node tools/size/sockfail.mjs --build=build-NAME [--init=/bin/sockflags]
// (--init: another test program that prints the same two marks, such as tools/size/sysp/sockflags.c)
import fs from 'node:fs';
import { boot } from '../../boot/host.mjs';
const arg = (k, d) => { const a = process.argv.find((x) => x.startsWith('--' + k + '=')); return a ? a.slice(k.length + 3) : d; };
const build = arg('build', 'build');
let sys, text = '';
await new Promise((done) => {
  boot({ kernel: fs.readFileSync(`${build}/kernel.wasm`), initrd: fs.readFileSync(`${build}/initrd.tar`), cmdline: 'init=' + arg('init', '/bin/sockfail'), screen: null,
    log: (s) => {
      text += s; process.stdout.write(s);
      if (/KFAIL (on|off)/.test(s)) { if (!sys.k.kfail) { console.log('this kernel has no kfail hook'); process.exit(2); } sys.k.kfail(/KFAIL on/.test(s) ? 1 : 0); }
    }, onIdle: done }).then((s) => { sys = s; });
});
process.exit(/ 0 failed/.test(text) ? 0 : 1);
