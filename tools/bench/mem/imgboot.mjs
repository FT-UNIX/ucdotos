// SPDX-License-Identifier: GPL-2.0-or-later
// Lazy image prototype in Chromium (mem-image): the page's boot marks (ms since navigation) and,
// 5 s after boot and a forced collection, Pss of the renderers and of all of this Chromium's
// processes (MB). Prints {"results":[...]} for ab3's browser mode (--script, --prog= empty).
import fs from 'node:fs';
function tree() {
  const kids = new Map();
  for (const d of fs.readdirSync('/proc')) {
    if (!/^\d+$/.test(d)) continue;
    try { const pp = Number(fs.readFileSync(`/proc/${d}/stat`, 'utf8').replace(/^.*\) /, '').split(' ')[1]); if (!kids.has(pp)) kids.set(pp, []); kids.get(pp).push(Number(d)); } catch { /* gone */ }
  }
  const out = [], todo = [...(kids.get(process.pid) || [])];
  while (todo.length) { const p = todo.pop(); out.push(p); todo.push(...(kids.get(p) || [])); }
  return out;
}
export default async (t) => {
  await t.sleep(5000);
  await t.send('HeapProfiler.collectGarbage', {});
  await t.sleep(1500);
  const m = JSON.parse(await t.eval('JSON.stringify(window.ucosBoot)'));
  let all = 0, rend = 0;
  for (const p of tree()) {
    try {
      const pss = Number(/^Pss:\s+(\d+)/m.exec(fs.readFileSync(`/proc/${p}/smaps_rollup`, 'utf8'))[1]) / 1024;
      all += pss;
      if (fs.readFileSync(`/proc/${p}/cmdline`, 'utf8').includes('--type=renderer')) rend += pss;
    } catch { /* gone */ }
  }
  const r = (name, unit, value) => ({ name, unit, value });
  console.log(JSON.stringify({ results: [r('fetched', 'ms', m.fetched), r('kernel_up', 'ms', m.kernelUp), r('first_frame', 'ms', m.firstFrame), r('pss_renderer', 'MB', rend), r('pss_all', 'MB', all)] }));
};
