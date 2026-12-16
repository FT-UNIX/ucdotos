// SPDX-License-Identifier: GPL-2.0-or-later
// The held boot image fix (img-hold, the development stream) in Chromium. Prints {"results":[...]} for ab3's
// browser mode (--prog= empty): first frame from the page script and from kernel up
// (window.ucosBoot marks), the worst frame gap between the first frame + 0.5 s and 5 s, and
// after three forced collections: the V8 heap's backing stores (Runtime.getHeapUsage), Pss of the
// page's renderer (the largest renderer), of all renderers, and of all of this Chromium's processes.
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
  await t.eval('(() => { window.__g = []; let p = performance.now(); const f = () => { const n = performance.now(); window.__g.push([p, n - p]); p = n; requestAnimationFrame(f); }; requestAnimationFrame(f); })()');
  await t.sleep(5000);
  const m = JSON.parse(await t.eval('JSON.stringify({ ...window.ucosBoot, gap: Math.max(...window.__g.filter((g) => g[0] > window.ucosBoot.firstFrame + 500).map((g) => g[1])) })'));
  for (let i = 0; i < 3; i++) { await t.send('HeapProfiler.collectGarbage', {}); await t.sleep(500); }
  await t.sleep(1000);
  const h = await t.send('Runtime.getHeapUsage', {});
  let all = 0, rend = 0, page = 0;
  for (const p of tree()) {
    try {
      const pss = Number(/^Pss:\s+(\d+)/m.exec(fs.readFileSync(`/proc/${p}/smaps_rollup`, 'utf8'))[1]) / 1024;
      all += pss;
      if (fs.readFileSync(`/proc/${p}/cmdline`, 'utf8').includes('--type=renderer')) { rend += pss; if (pss > page) page = pss; }
    } catch { /* gone */ }
  }
  const r = (name, unit, value) => ({ name, unit, value: +value.toFixed(3) });
  console.log(JSON.stringify({ results: [r('ff_script', 'ms', m.firstFrame - m.script), r('ff_kernel', 'ms', m.firstFrame - m.kernelUp), r('gap_max', 'ms', m.gap),
    r('backing', 'MB', (h.backingStorageSize || 0) / 1048576), r('heap_used', 'MB', h.usedSize / 1048576), r('pss_page', 'MB', page), r('pss_renderers', 'MB', rend), r('pss_all', 'MB', all)] }));
};
