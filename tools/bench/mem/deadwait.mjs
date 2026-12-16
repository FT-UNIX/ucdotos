// SPDX-License-Identifier: GPL-2.0-or-later
// How long the memory of an exited process stays alive before the engine collects it.
//   node tools/browser.mjs --build=B --script=tools/bench/mem/deadwait.mjs   (IDLE=ms after the work)
// A probe in the page wraps the host's process table: when a process leaves it (exit) or is
// replaced (exec, migrate), its memory is registered with a FinalizationRegistry, and the time
// the engine reports it collected is noted. No forced collection.
export default async (t) => {
  await t.sleep(4000);
  await t.eval(`(() => { const F = window.__fr = { live: new Map(), drop: [], done: new Map() };
    const reg = new FinalizationRegistry((id) => F.done.set(id, performance.now()));
    let n = 0; const procs = window.ucos.procs, set = procs.set.bind(procs), del = procs.delete.bind(procs);
    const dropped = (P) => { const m = P && (P.mem || (P.inst && P.inst.exports.memory)); if (!m || m.__fid) return;
      m.__fid = ++n; F.drop.push({ id: n, pid: P.pid, bytes: m.buffer.byteLength, at: performance.now() }); reg.register(m, n); };
    procs.delete = (pid) => { dropped(procs.get(pid)); return del(pid); };
    procs.set = (pid, P) => { const o = procs.get(pid); if (o && o !== P) dropped(o); return set(pid, P); };
    F.gap = { max: 0, over50: 0, last: performance.now() };
    setInterval(() => { const n = performance.now(), g = n - F.gap.last; F.gap.last = n; if (g > F.gap.max) F.gap.max = g; if (g > 50) F.gap.over50++; }, 10);
    return 1; })()`);
  const t0 = Date.now();
  for (let i = 0; i < 5; i++) { await t.tap('Enter', { alt: true }); await t.sleep(900); }
  for (let i = 0; i < 5; i++) { await t.tap('KeyQ', { alt: true, shift: true }); await t.sleep(600); }
  await t.type('i=0; while [ $i -lt 200 ]; do /bin/true; i=$((i+1)); done\n'); await t.sleep(4000);
  await t.type('seq 1 400000 > /tmp/v; vi /tmp/v\n'); await t.sleep(9000);
  await t.type(':q!\n'); await t.sleep(500); await t.type('rm /tmp/v; ls -l /bin | wc -l\n');
  await t.sleep(Number(process.env.IDLE || 60000));
  const r = JSON.parse(await t.eval(`JSON.stringify({ now: performance.now(), drop: __fr.drop, done: [...__fr.done], gap: __fr.gap })`));
  const done = new Map(r.done);
  let held = 0, never = 0, neverBytes = 0, big = [];
  for (const d of r.drop) {
    const c = done.get(d.id), end = c ?? r.now;
    held += (end - d.at) / 1000 * d.bytes / 1048576;
    if (c === undefined) { never++; neverBytes += d.bytes; }
    if (d.bytes >= 4 << 20) big.push(`pid ${d.pid} ${(d.bytes / 1048576).toFixed(1)} MiB ${c === undefined ? 'not collected' : `after ${((c - d.at) / 1000).toFixed(1)} s`}`);
  }
  const waits = r.drop.filter((d) => done.has(d.id)).map((d) => (done.get(d.id) - d.at) / 1000).sort((a, b) => a - b);
  const q = (p) => waits.length ? waits[Math.floor((waits.length - 1) * p)].toFixed(1) : '-';
  console.error(`[dead] ${r.drop.length} memories dropped in ${((Date.now() - t0) / 1000).toFixed(0)} s, ${waits.length} collected (wait s: median ${q(0.5)}, 90% ${q(0.9)}, longest ${q(1)}); ${never} not collected at the end (${(neverBytes / 1048576).toFixed(1)} MiB); dead memory held: ${held.toFixed(0)} MiB-seconds`);
  console.error(`[dead] event loop: longest gap ${r.gap.max.toFixed(0)} ms, gaps over 50 ms: ${r.gap.over50}`);
  console.error(`[dead] memories of 4 MiB or more: ${big.join('; ') || 'none'}`);
};
