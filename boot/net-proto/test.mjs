// SPDX-License-Identifier: GPL-2.0-or-later
// Network study prototype: the browser test page. Boots the prototype image with the
// network extension, types the commands from ?cmds= (one per line) into a shell on the
// console, and prints everything to the page and to the console. "[done]" marks the end.
//   test.html?relay=ws://127.0.0.1:PORT/&cmds=netproto%20fetch%20https://...
import { boot, checkSupport } from '../host.mjs';
import { netExtension } from './net-ext.mjs';

const params = new URLSearchParams(location.search);
const logEl = document.getElementById('log');
let line = '';
const out = (s) => {
  logEl.textContent += s;
  line += s;
  const parts = line.split('\n');
  line = parts.pop();
  for (const p of parts) console.log(p);
};
const missing = checkSupport();
if (missing.length) out('[test] missing: ' + missing.join(', ') + '\n');
const get = async (u) => new Uint8Array(await (await fetch(u)).arrayBuffer());
const [kernel, initrd] = await Promise.all([get('../kernel.wasm'), get('../initrd.tar')]);
const net = netExtension({ relay: params.get('relay') });
const t0 = performance.now();
const sys = await boot({
  kernel, initrd, cmdline: 'init=/bin/sh', screen: { width: 320, height: 200 },
  log: out,
  onIdle: () => { out(`\n[done] ${(performance.now() - t0).toFixed(0)} ms, stats ${JSON.stringify(net.stats)}\n`); },
  extend: net.extend,
});
sys.consoleInput((params.get('cmds') || '') + '\nexit\n');
