// SPDX-License-Identifier: GPL-2.0-or-later
// tools/run.mjs with the translator extension (boot/jit-proto/ext.mjs) switched on, and the
// image built by tools/jit/jit.mk (the normal image plus /usr/share/jit test programs).
//   node tools/jit/ucos-run.mjs --build=build-NAME --init=/bin/rvjit --args='... /usr/share/jit/fib.elf'
import fs from 'node:fs';
import { boot, checkSupport } from '../../boot/host.mjs';
import { jitExtension } from '../../boot/jit-proto/ext.mjs';
const root = new URL('../..', import.meta.url).pathname;
const args = process.argv.slice(2);
const opt = (n, d) => { const a = args.find((x) => x.startsWith(`--${n}=`)); return a ? a.slice(n.length + 3) : d; };
const missing = checkSupport();
if (missing.length) { console.error('missing: ' + missing.join(', ')); process.exit(2); }
const B = root + opt('build', 'build');
const ext = jitExtension();
const t0 = performance.now();
const sys = await boot({
  kernel: fs.readFileSync(B + '/kernel.wasm'),
  initrd: fs.readFileSync(fs.existsSync(B + '/jit/initrd.tar') ? B + '/jit/initrd.tar' : B + '/initrd.tar'),
  cmdline: 'init=' + opt('init', '/bin/init') + (opt('args', '') ? ' -- ' + opt('args', '') : ''),
  screen: { width: 640, height: 400 },
  log: (s) => process.stdout.write(s),
  debug: args.includes('--debug'),
  extend: ext.extend,
  onIdle: () => {
    if (args.includes('--stats')) console.log(`@@HOST jit loads=${ext.stats.loads} bytes=${ext.stats.bytes} ms=${ext.stats.ms.toFixed(2)} failed=${ext.stats.failed} wall=${(performance.now() - t0).toFixed(1)}`);
    process.exit(0);
  },
});
if (sys.rc) process.exit(1);
const input = opt('input', null);
if (input !== null) { sys.consoleInput(input.replace(/\\n/g, '\n')); sys.consoleEOF(); }
