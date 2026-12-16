// SPDX-License-Identifier: GPL-2.0-or-later
// The band terminal (term-band, the development stream) against main in Chromium, default desktop, typing into
// the first terminal. Prints {"results":[...]} for ab3's browser mode (--prog= empty). Main-thread
// figures are DevTools TaskDuration deltas with the idle rate taken off. There is no CPU row: main
// has no proc_cpu_ms export, and every UC.OS process runs on the page's main thread, so its time
// is inside the main-thread figures. Rows:
//   idle_main   main-thread ms per second of the idle desktop
//   char_main   main-thread ms per typed character, 100 characters 30 ms apart
//   scr_wall    ms per screenful: 100 x (clear; seq 1 60), page clock between console marks
//   scr_main    main-thread ms per screenful, same run
//   flood_wall  ms for seq 1 20000 to the terminal, page clock between console marks
//   flood_main  main-thread ms for the same
//   term_kb     the first terminal's memory (ps, KiB)
//   pss_page1   Pss of the page's renderer (largest renderer), one terminal, after 3 collections
//   term4_kb    the sum of the terminals' memory with 4 terminals open
//   pss_page4   Pss of the page's renderer with 4 terminals, after 3 collections
import fs from 'node:fs';
function pagePss() {
  const kids = new Map();
  for (const d of fs.readdirSync('/proc')) {
    if (!/^\d+$/.test(d)) continue;
    try { const pp = Number(fs.readFileSync(`/proc/${d}/stat`, 'utf8').replace(/^.*\) /, '').split(' ')[1]); if (!kids.has(pp)) kids.set(pp, []); kids.get(pp).push(Number(d)); } catch { /* gone */ }
  }
  let page = 0;
  const todo = [...(kids.get(process.pid) || [])];
  while (todo.length) {
    const p = todo.pop(); todo.push(...(kids.get(p) || []));
    try {
      if (!fs.readFileSync(`/proc/${p}/cmdline`, 'utf8').includes('--type=renderer')) continue;
      page = Math.max(page, Number(/^Pss:\s+(\d+)/m.exec(fs.readFileSync(`/proc/${p}/smaps_rollup`, 'utf8'))[1]) / 1024);
    } catch { /* gone */ }
  }
  return page;
}
const metric = async (t) => (await t.send('Performance.getMetrics', {})).metrics.find((m) => m.name === 'TaskDuration').value * 1000;
export default async (t) => {
  const log = () => t.log.map ? t.log.map((x) => x.text || x).join('\n') : String(t.log);
  const waitFor = async (pred, ms) => { const t0 = Date.now(); while (Date.now() - t0 < ms) { if (pred()) return true; await t.sleep(10); } return false; };
  const has = (mark) => new RegExp('^' + mark + '$', 'm').test(log());
  const gc = async () => { for (let i = 0; i < 3; i++) { await t.send('HeapProfiler.collectGarbage', {}); await t.sleep(500); } await t.sleep(1000); };
  const ps = async (mark) => {
    await t.type(`ps > /dev/console; echo ${mark} > /dev/console\n`);
    if (!await waitFor(() => has(mark), 10000)) throw new Error('no ' + mark);
    const text = log(), at = text.lastIndexOf('\n' + mark), from = text.lastIndexOf('PPID', at);
    return [...text.slice(from, at).matchAll(/^\s*\d+\s+\d+\s+\S+\s+(\d+)K\s+\d+\s+\S+\s+term$/gm)].map((m) => Number(m[1]));
  };
  await t.send('Performance.enable', {});
  await t.sleep(5000);
  let m0 = await metric(t), w0 = Date.now();
  await t.sleep(3000);
  const idleMain = (await metric(t) - m0) / ((Date.now() - w0) / 1000);
  const off = async (m0, w0) => await metric(t) - m0 - idleMain * (Date.now() - w0) / 1000;
  // typed characters, then the line is thrown away with Ctrl+U
  m0 = await metric(t); w0 = Date.now();
  for (let i = 0; i < 100; i++) { await t.tap('KeyA'); await t.sleep(30); }
  await t.sleep(300);
  const charMain = await off(m0, w0) / 100;
  await t.tap('KeyU', { ctrl: true }); await t.sleep(300);
  // a timed command: typed in full, then Enter starts the clock; the end mark stops it
  const timed = async (cmd, mark) => {
    await t.type(`${cmd}; echo ${mark} > /dev/console`); await t.sleep(300);
    m0 = await metric(t); w0 = Date.now();
    await t.tap('Enter', {}, '\r');
    if (!await waitFor(() => has(mark), 60000)) throw new Error('no ' + mark);
    const wall = Date.now() - w0, main = await off(m0, w0);
    await t.sleep(500);
    return [wall, main];
  };
  const [scrWall, scrMain] = await timed('i=0; while [ $i -lt 100 ]; do clear; seq 1 60; i=$((i+1)); done', 'E-SCR');
  const [floodWall, floodMain] = await timed('seq 1 20000', 'E-FLOOD');
  await t.type('clear\n'); await t.sleep(500);
  const one = await ps('E-PS1');
  if (one.length !== 1) throw new Error('expected 1 terminal, ps shows ' + one.length);
  await gc();
  const pss1 = pagePss();
  for (let i = 0; i < 3; i++) { await t.tap('Enter', { alt: true }); await t.sleep(1500); }
  await t.sleep(2000);
  const four = await ps('E-PS4');
  if (four.length !== 4) throw new Error('expected 4 terminals, ps shows ' + four.length);
  await gc();
  const pss4 = pagePss();
  if (/panic|trap|killed|bad PRESENT|bad message/i.test(log())) throw new Error('trouble in the log');
  const r = (name, unit, value) => ({ name, unit, value: +value.toFixed(4) });
  console.log(JSON.stringify({ results: [r('idle_main', 'ms/s', idleMain), r('char_main', 'ms', charMain),
    r('scr_wall', 'ms', scrWall / 100), r('scr_main', 'ms', scrMain / 100), r('flood_wall', 'ms', floodWall), r('flood_main', 'ms', floodMain),
    r('term_kb', 'KiB', one[0]), r('pss_page1', 'MB', pss1), r('term4_kb', 'KiB', four.reduce((a, b) => a + b, 0)), r('pss_page4', 'MB', pss4)] }));
};
