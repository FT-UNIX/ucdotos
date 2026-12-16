// SPDX-License-Identifier: GPL-2.0-or-later
// Record a boot profile (prototype, measurements only): boot once in ranged mode with every
// request for image bytes logged (ucos.imagelog=1, boot/host.mjs), and write what the boot
// needed up to its boot point as BUILD/initrd.tar.prof.NAME (format: boot/image.mjs).
//   node tools/mkprofile.mjs --build=build-NAME --kind=shell|term|desktop --name=NAME
//        [--extra='ucos.first=4 ucos.block=16384'] [--then='text typed after the boot point'] [--log=FILE]
// Boot point: shell: the shell on the console ran its first command; term (the terminal as
// pid 1) and desktop: no frame for 400 ms (the first idle). Programs first started after it,
// while --then runs, become the profile's "later" list (compiled in idle time with ucos.idle=MS).
import fs from 'node:fs';
import { boot } from '../boot/host.mjs';
import { fileImage, makeProfile } from '../boot/image.mjs';
import { nodeRemote } from './remote-node.mjs';
import * as K from '../boot/keys.mjs';
const root = new URL('..', import.meta.url).pathname;
const args = process.argv.slice(2);
const opt = (n, d) => { const a = args.find((x) => x.startsWith(`--${n}=`)); return a ? a.slice(n.length + 3) : d; };
const B = root + opt('build', 'build'), kind = opt('kind', 'shell'), name = opt('name', kind);
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
let log = '', lastFrame = 0;
const waitFor = async (text, ms = 20000) => { const t0 = Date.now(); while (!log.includes(text)) { if (Date.now() - t0 > ms) throw new Error('timeout waiting for ' + text + '\n' + log.slice(-400)); await sleep(5); } };
const init = { shell: '/bin/sh', term: '/bin/term', desktop: '/bin/init' }[kind];
const sys = await boot({
  kernel: fs.readFileSync(B + '/kernel.wasm'), image: await fileImage(fs, B + '/initrd.tar'),
  cmdline: `ucos.image=ranged ucos.imagelog=1 ${opt('extra', '')} init=${init}`.replace(/\s+/g, ' '),
  screen: kind === 'shell' ? { width: 640, height: 400 } : { width: 1280, height: 720 },
  log: (s) => { log += s; }, onFrame: () => { lastFrame = performance.now(); setImmediate(() => sys.damage()); },
  remote: nodeRemote(B, () => {}), onIdle: () => {},
});
const syn = () => sys.input(K.EV_SYN, 0, 0);
const type = async (text) => {
  for (const ch of text) {
    const k = K.keyForChar(ch);
    if (k.shift) { sys.input(K.EV_KEY, K.KEY.ShiftLeft, 1); syn(); }
    sys.input(K.EV_KEY, K.KEY[k.code], 1); if (k.text) sys.input(K.EV_MSC, K.MSC_UNICODE, k.text); syn();
    await sleep(4);
    sys.input(K.EV_KEY, K.KEY[k.code], 0); syn();
    if (k.shift) { sys.input(K.EV_KEY, K.KEY.ShiftLeft, 0); syn(); }
    await sleep(4);
  }
};
const then = opt('then', '').replace(/\\n/g, '\n');
let mark;
if (kind === 'shell') {
  sys.consoleInput('echo UP_$((1+1))\n');
  await waitFor('UP_2');
  mark = performance.now();
  if (then) { sys.consoleInput(then + '\necho DONE_$((2+2))\n'); await waitFor('DONE_4'); }
} else {
  if (kind === 'term') await waitFor('[term-first]');
  for (;;) { await sleep(50); if (lastFrame && performance.now() - lastFrame > 400) break; }
  mark = performance.now();
  if (then) { await type(then); await sleep(2500); }
}
const entries = sys.imageLog();
const st = sys.imageStats();
const text = makeProfile(name, st.block, entries, mark);
fs.writeFileSync(`${B}/initrd.tar.prof.${name}`, text);
if (fs.existsSync(B + '/dist')) fs.writeFileSync(`${B}/dist/initrd.tar.prof.${name}`, text);
if (opt('log', null)) fs.writeFileSync(opt('log'), JSON.stringify({ kind, name, mark, entries }) + '\n');
const boot_ = entries.filter((e) => e.at <= mark);
const lines = text.split('\n');
console.log(`${B}/initrd.tar.prof.${name}: ${text.length} bytes; before the boot point ${boot_.filter((e) => e.who === 'k').length} fetches into the kernel (${boot_.filter((e) => e.who === 'k').reduce((a, e) => a + e.len, 0)} bytes) and ${boot_.filter((e) => e.who === 'p').length} programs (${boot_.filter((e) => e.who === 'p').reduce((a, e) => a + e.len, 0)} bytes); ${lines.filter((l) => l.startsWith('b ')).length} block runs, ${lines.filter((l) => l.startsWith('i ')).length} later programs`);
process.exit(0);
