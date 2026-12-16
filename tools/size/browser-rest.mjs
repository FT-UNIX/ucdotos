// SPDX-License-Identifier: GPL-2.0-or-later
// tools/browser.mjs script: what the tab costs at rest in real Chromium. Waits for the
// desktop, then prints the proportional set size (PSS, from /proc/PID/smaps_rollup) summed
// over every process of this Chromium, and the kernel's memory size as the page sees it.
//   node tools/browser.mjs --build=build-NAME --query=scale=1 --script=tools/size/browser-rest.mjs
// Run it on build-blank (an empty page) for the baseline of Chromium itself.
import fs from 'node:fs';
function descendants(root) {
  const kids = new Map();
  for (const d of fs.readdirSync('/proc')) {
    if (!/^\d+$/.test(d)) continue;
    try { const s = fs.readFileSync(`/proc/${d}/stat`, 'utf8'); const pp = +s.slice(s.lastIndexOf(')') + 2).split(' ')[1]; (kids.get(pp) || kids.set(pp, []).get(pp)).push(+d); } catch {}
  }
  const out = [], walk = (p) => { for (const k of kids.get(p) || []) { out.push(k); walk(k); } };
  walk(root);
  return out;
}
function pss() {
  let total = 0, n = 0;
  for (const p of descendants(process.pid)) {
    try { const m = fs.readFileSync(`/proc/${p}/smaps_rollup`, 'utf8').match(/^Pss:\s+(\d+) kB/m); if (m) { total += +m[1] * 1024; n++; } } catch {}
  }
  return { total, n };
}
export default async (t) => {
  const blank = !(await t.eval('!!document.getElementById("screen")'));
  if (!blank) {
    const t0 = Date.now();
    while (!(await t.eval('!!(window.ucosBoot && window.ucosBoot.firstFrame)'))) { if (Date.now() - t0 > 30000) throw new Error('no first frame'); await t.sleep(100); }
  }
  await t.sleep(6000);
  const a = pss();
  const k = blank ? 0 : await t.eval('window.ucos.memory.buffer.byteLength');
  const np = blank ? 0 : await t.eval('window.ucos.procs.size');
  process.stdout.write('RESULT ' + JSON.stringify({ blank, pss: a.total, chromiumProcesses: a.n, kernelMemory: k, ucosProcesses: np }) + '\n');
};
