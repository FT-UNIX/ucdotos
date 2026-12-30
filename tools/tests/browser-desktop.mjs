// SPDX-License-Identifier: GPL-2.0-or-later
// The desktop in a real browser: boot, type, keep the system responsive under a
// process that never blocks, Ctrl-C, mouse focus.
//   make B=build-all dist && node tools/browser.mjs --build=build-all --script=tools/tests/browser-desktop.mjs
// The page keeps F12 for the browser, so the terminal's text dump (Ctrl+Alt+Shift+F12) cannot be
// used here. The checks read pixels of the page and the console log instead. Exits 1 if a check
// fails. Four screenshots (b01 ... b04) are written for a human to look at.
import { check, summary, same, hex, DECK } from './lib.mjs';

const GAP = [5, 400];       // the gap at the left screen edge: the desktop colour
const MIDDLE = [702, 380];  // between master and stack: inside the only window, a gap once tiled
const BAR = [400, 14];

export default async (t) => {
  const booted = await t.until(async () => same(await t.pixel(...GAP), DECK.desktop) && same(await t.pixel(...BAR), DECK.bar), 30000, 250);
  check('boot: the desktop and the bar are drawn in the deck theme', booted, `${hex(await t.pixel(...GAP))} ${hex(await t.pixel(...BAR))}`);
  const welcome = await t.until(async () => same(await t.pixel(...MIDDLE), DECK.bg), 30000, 250);
  check('boot: the welcome terminal fills the screen', welcome, hex(await t.pixel(...MIDDLE)));
  await t.sleep(1000); // fetch and the prompt draw in the welcome terminal: let the picture show them
  await t.shot('b01-boot');
  const res = await t.eval(`(() => { let min = 1e9, last = performance.now(); const end = last + 30;
    for (;;) { const n = performance.now(); if (n > last) { min = Math.min(min, n - last); last = n; } if (n > end) break; } return min; })()`);
  console.error(`[test] performance.now() resolution in this browser: ${(res * 1000).toFixed(1)} us`);
  check('performance.now() ticks at least every 1 ms', res > 0 && res <= 1, `${res} ms`);
  await t.type('echo hello from chromium\n');
  await t.sleep(500);
  await t.type('yes > /dev/null\n'); // never blocks: only time slicing keeps the system alive
  await t.sleep(1500);
  await t.tap('Enter', { alt: true }); // a second terminal must still open and work
  const t0 = Date.now();
  const tiled = await t.until(async () => same(await t.pixel(...MIDDLE), DECK.desktop), 30000, 250);
  console.error(`[test] the second window appeared ${Date.now() - t0} ms after Alt+Enter, with yes running`);
  check('a second terminal opens while yes runs (the screen tiles)', tiled, hex(await t.pixel(...MIDDLE)));
  await t.sleep(1000);
  await t.type('ps\n');
  await t.sleep(800);
  await t.shot('b02-responsive-under-load');
  await t.tap('KeyK', { alt: true }); // back to the first terminal
  await t.sleep(300);
  await t.tap('KeyC', { ctrl: true }); // Ctrl-C kills yes
  await t.sleep(600);
  await t.type('echo back at the prompt\n');
  await t.sleep(600);
  await t.shot('b03-after-ctrl-c');
  await t.click(960, 400); // focus the right-hand window with the mouse
  await t.sleep(300);
  await t.type('sysbench\n');
  await t.sleep(9000);
  await t.shot('b04-sysbench-in-browser');
  const bad = t.log.match(/.*(\[page exception\]|killed by signal|Boot failed|System halted).*/g);
  check('no page exception, trap or halt in the console log', !bad, bad ? bad.slice(0, 3).join(' | ') : '');
  summary('browser-desktop');
};
