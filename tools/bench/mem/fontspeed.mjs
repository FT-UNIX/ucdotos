// SPDX-License-Identifier: GPL-2.0-or-later
// The font prototype's speed scenes in Chromium (port of the memory research stream's fonts_speed.mjs):
// the terminal as pid 1 (cmdline init=/bin/term), pages of ASCII, 240 and 3,300 fallback symbols,
// each repainted 9 times cold and 9 warm by the terminal's own Ctrl+Alt+Shift+F11 bench.
// Prints {"results":[...]} (best cold and warm ms per scene, first frame) for ab3's browser mode.
import fs from 'node:fs';
const dir = process.env.FONT_PAGES;
export default async (t) => {
  const waitFor = async (pred, ms = 30000) => { const t0 = Date.now(); while (Date.now() - t0 < ms) { if (pred()) return true; await t.sleep(20); } return false; };
  const log = () => t.log.map ? t.log.map((x) => x.text || x).join('\n') : String(t.log);
  const count = (s) => log().split(s).length - 1;
  if (!await waitFor(() => log().includes('[term-first]'))) throw new Error('no [term-first]');
  await t.sleep(1200);
  for (const f of ['ascii.txt', 'sym240.txt', 'sym3000.txt']) {
    const b64 = fs.readFileSync(dir + '/' + f).toString('base64');
    const r = await t.eval(`(async () => { const b = Uint8Array.from(atob('${b64}'), (c) => c.charCodeAt(0)); return await window.ucos.importFile('/tmp/${f}', new Blob([b])); })()`);
    if (r !== 0) throw new Error('import ' + f + ': ' + r);
  }
  const res = [];
  const m = log().match(/\[term-first\] pid \d+ first frame at ([\d.]+) ms after main/);
  res.push({ name: 'first_frame', unit: 'ms', value: +m[1] });
  for (const [name, file] of [['ascii', 'ascii.txt'], ['sym240', 'sym240.txt'], ['sym3300', 'sym3000.txt']]) {
    await t.type(`clear; cat /tmp/${file}\n`);
    await t.sleep(900);
    const n = count('[term-bench]');
    await t.tap('F11', { ctrl: true, alt: true, shift: true });
    if (!await waitFor(() => count('[term-bench]') > n, 15000)) { console.error(log().slice(-1500)); throw new Error('no bench line for ' + name); }
    await t.sleep(200);
    await t.sleep(300);
    const L = log(); const i0 = L.lastIndexOf('[term-bench]'); const i1 = L.indexOf('[term-heap]', i0);
    const line = L.slice(i0, i1 > 0 ? i1 : undefined).replace(/\s+/g, ' '); // the page prints each write on a line of its own
    const b = line.match(/cold (.*) warm (.*)$/);
    const nums = (s) => s.trim().split(/\s+/).map(Number);
    res.push({ name: name + '_cold', unit: 'ms', value: Math.min(...nums(b[1])) });
    res.push({ name: name + '_warm', unit: 'ms', value: Math.min(...nums(b[2])) });
  }
  console.log(JSON.stringify({ results: res }));
};
