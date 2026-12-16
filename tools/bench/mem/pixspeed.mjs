// SPDX-License-Identifier: GPL-2.0-or-later
// Pixel prototype (mem-pix, the memory research stream) in Chromium: the cost of a full repaint and of a
// typed character, with the page's own drawing included. Prints {"results":[...]} for ab3's
// browser mode (--prog= empty, switches in ?cmdline=). Rows:
//   full_wm     wm's "xbench 20" (Ctrl+Alt+Shift+F11): ms per full repaint until every window
//               answered; best of 3 batches
//   full_main   renderer main-thread time (DevTools TaskDuration) per full repaint over the same
//               batch, idle rate taken off; best of 3
//   char_main   main-thread time per typed character, 100 characters 30 ms apart, idle taken off
//   char_cpu    CPU of all UC.OS processes per character (kernel proc_cpu_ms), idle taken off
//   idle_main   main-thread ms per second of the idle desktop
const metric = async (t) => (await t.send('Performance.getMetrics', {})).metrics.find((m) => m.name === 'TaskDuration').value * 1000;
export default async (t) => {
  const log = () => t.log.map ? t.log.map((x) => x.text || x).join('\n') : String(t.log);
  const waitFor = async (pred, ms) => { const t0 = Date.now(); while (Date.now() - t0 < ms) { if (pred()) return true; await t.sleep(20); } return false; };
  const cpu = () => t.eval('(() => { let s = 0; for (let p = 1; p < 64; p++) s += window.ucos.k.proc_cpu_ms(p); return s; })()');
  await t.send('Performance.enable', {});
  await t.sleep(5000);
  // idle rate over 3 s
  let m0 = await metric(t), c0 = await cpu(), w0 = Date.now();
  await t.sleep(3000);
  const idleMain = (await metric(t) - m0) / ((Date.now() - w0) / 1000), idleCpu = (await cpu() - c0) / ((Date.now() - w0) / 1000);
  // full repaints
  const xb = () => [...log().matchAll(/wm: xbench \d+ full repaints, ([\d.]+) ms each/g)].map((m) => Number(m[1]));
  let fullWm = 1e9, fullMain = 1e9;
  for (let b = 0; b < 3; b++) {
    const n = xb().length;
    m0 = await metric(t); w0 = Date.now();
    await t.tap('F11', { ctrl: true, alt: true, shift: true });
    if (!await waitFor(() => xb().length > n, 20000)) throw new Error('no xbench line');
    await t.sleep(300); // the last frames reach the canvas
    const main = await metric(t) - m0 - idleMain * (Date.now() - w0) / 1000;
    fullWm = Math.min(fullWm, xb()[n]); fullMain = Math.min(fullMain, main / 20);
    await t.sleep(300);
  }
  // typed characters
  await t.sleep(500);
  m0 = await metric(t); c0 = await cpu(); w0 = Date.now();
  for (let i = 0; i < 100; i++) { await t.tap('KeyA'); await t.sleep(30); }
  await t.sleep(300);
  const secs = (Date.now() - w0) / 1000;
  const charMain = (await metric(t) - m0 - idleMain * secs) / 100, charCpu = (await cpu() - c0 - idleCpu * secs) / 100;
  if (/panic|trap|killed|bad PRESENT|bad message/i.test(log())) throw new Error('trouble in the log');
  const r = (name, unit, value) => ({ name, unit, value: +value.toFixed(4) });
  console.log(JSON.stringify({ results: [r('full_wm', 'ms', fullWm), r('full_main', 'ms', fullMain), r('char_main', 'ms', charMain), r('char_cpu', 'ms', charCpu), r('idle_main', 'ms/s', idleMain)] }));
};
