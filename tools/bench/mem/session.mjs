// SPDX-License-Identifier: GPL-2.0-or-later
// How much memory a session holds, and how much comes back when the work is over.
//   node tools/browser.mjs --build=B --script=tools/bench/mem/session.mjs   (OUT=file.json to keep the rows)
// At each stage, after 3 s idle: Chromium's proportional set size summed over its processes
// (KiB, /proc/PID/smaps_rollup), the size of every live process's wasm memory and of the
// kernel's; then a forced collection (DevTools HeapProfiler.collectGarbage) and the set size
// again. What the collection frees is memory of exited processes (and other garbage) that
// nothing had collected yet. STAGES=a,b,... runs a subset; NOGC=1 skips the forced collections
// (then only the last stage collects).
import fs from 'node:fs';

function tree() { // our Chromium and all its descendants
  const kids = new Map();
  for (const d of fs.readdirSync('/proc')) {
    if (!/^\d+$/.test(d)) continue;
    try {
      const pp = Number(fs.readFileSync(`/proc/${d}/stat`, 'utf8').replace(/^.*\) /, '').split(' ')[1]);
      if (!kids.has(pp)) kids.set(pp, []);
      kids.get(pp).push(Number(d));
    } catch { /* gone */ }
  }
  const out = [], todo = [...(kids.get(process.pid) || [])];
  while (todo.length) { const p = todo.pop(); out.push(p); todo.push(...(kids.get(p) || [])); }
  return out;
}
function pss() {
  let sum = 0;
  for (const p of tree()) {
    try { const m = fs.readFileSync(`/proc/${p}/smaps_rollup`, 'utf8').match(/^Pss:\s+(\d+)/m); if (m) sum += Number(m[1]); } catch { /* gone */ }
  }
  return sum;
}
const MiB = (k) => (k / 1024).toFixed(1);

export default async (t) => {
  const rows = [];
  const inPage = () => t.eval(`(() => { const s = window.ucos; const o = { kernel: s.k.memory.buffer.byteLength, procs: [] };
    for (const [pid, P] of s.procs) if (P.inst) o.procs.push([pid, (P.mem || P.inst.exports.memory).buffer.byteLength]);
    return o; })()`);
  const gc = async () => { const a = performance.now(); await t.send('HeapProfiler.collectGarbage', {}); return performance.now() - a; };
  async function stage(name, collect = !process.env.NOGC) {
    await t.sleep(3000);
    const before = pss(), m = await inPage();
    let after = null, ms = null;
    if (collect) { ms = await gc(); await t.sleep(1500); after = pss(); }
    const live = m.procs.reduce((s, [, b]) => s + b, 0);
    rows.push({ name, pss: before, pssAfterGc: after, gcMs: ms, kernel: m.kernel, procs: m.procs, live });
    console.error(`[mem] ${name.padEnd(28)} PSS ${MiB(before).padStart(7)} MiB${after !== null ? `, after a collection ${MiB(after).padStart(7)} (freed ${MiB(before - after)}, ${ms.toFixed(0)} ms)` : ''}; kernel ${MiB(m.kernel / 1024)} MiB; ${m.procs.length} processes ${MiB(live / 1024)} MiB`);
    console.error(`[mem]   ${m.procs.map(([p, b]) => `${p}:${(b / 65536)}`).join(' ')}`);
  }
  const want = (s) => !process.env.STAGES || process.env.STAGES.split(',').includes(s);

  await t.sleep(4000);
  await stage('booted');
  if (want('windows')) {
    for (let i = 0; i < 5; i++) { await t.tap('Enter', { alt: true }); await t.sleep(900); }
    await t.type('ls -l /bin | sort | head -3\n'); await t.sleep(500);
    await stage('6 terminals');
    for (let i = 0; i < 5; i++) { await t.tap('KeyQ', { alt: true, shift: true }); await t.sleep(600); }
    await stage('back to 1 terminal');
  }
  if (want('starts')) {
    await t.type('i=0; while [ $i -lt 300 ]; do /bin/true; i=$((i+1)); done; echo done\n'); await t.sleep(6000);
    await stage('after 300 starts');
  }
  if (want('file')) {
    await t.type('seq 1 3000000 > /tmp/big; wc -c /tmp/big\n'); await t.sleep(15000);
    await stage('20 MB file written');
    await t.type('rm /tmp/big\n'); await t.sleep(500);
    await stage('file removed');
  }
  if (want('two')) { // two files growing in turn: a block that cannot grow where it is
    await t.type('i=0; while [ $i -lt 40 ]; do seq 1 20000 >> /tmp/a; seq 1 20000 >> /tmp/b; i=$((i+1)); done; wc -c /tmp/a /tmp/b\n'); await t.sleep(20000);
    await stage('two 4.4 MB files in turn');
    await t.type('rm /tmp/a /tmp/b\n'); await t.sleep(500);
    await stage('both removed');
  }
  if (want('scroll')) {
    await t.type('seq 1 30000\n'); await t.sleep(8000);
    await stage('scrollback full');
    await t.type('clear\n'); await t.sleep(800);
    await stage('scrollback cleared');
  }
  if (want('vi')) {
    await t.type('seq 1 400000 > /tmp/v; vi /tmp/v\n'); await t.sleep(9000);
    await stage('vi holding 2.6 MB');
    await t.type(':q!\n'); await t.sleep(800); await t.type('rm /tmp/v\n'); await t.sleep(500);
    await stage('vi closed, file removed');
  }
  if (want('viwait')) { // vi exits; then nothing forces a collection: how long until its memory goes?
    await t.type('seq 1 400000 > /tmp/v; vi /tmp/v\n'); await t.sleep(9000);
    const m0 = await inPage(); const p0 = pss();
    await t.type(':q!\n'); const t0 = Date.now();
    const seen = [];
    while (Date.now() - t0 < Number(process.env.WAIT || 90000)) { await t.sleep(5000); seen.push(`${((Date.now() - t0) / 1000).toFixed(0)}s:${MiB(pss())}`); }
    console.error(`[mem] viwait: PSS with vi ${MiB(p0)} MiB (${m0.procs.length} processes); after :q! ${seen.join(' ')}`);
  }
  await stage('end', true);
  await t.shot('mem-end');
  if (process.env.OUT) fs.writeFileSync(process.env.OUT, JSON.stringify(rows, null, 1));
};
