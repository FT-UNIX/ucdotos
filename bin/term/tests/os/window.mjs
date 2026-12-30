// SPDX-License-Identifier: GPL-2.0-or-later
// term in a window: boot the window manager, open terminals with Alt+Return, type,
// tile a second one (resize), switch the theme (Alt+t: a UI_EV_RESIZE with the same size).
//   node tools/shot.mjs --build=build-term --init=/bin/wm --size=1280x720 --script=bin/term/tests/os/window.mjs
// The default config opens a welcome terminal at boot; it is closed first, so the test starts
// from an empty desktop. Every wait polls for the expected state up to a deadline.
import { check, summary, screen, waitFor } from './lib.mjs';
async function waitScreen(t, pred, ms = 15000) {
  const t0 = Date.now();
  let s = await screen(t);
  while (!pred(s) && Date.now() - t0 < ms) { await t.sleep(150); s = await screen(t); }
  return s;
}
export default async (t) => {
  await waitFor(t, () => /wm: \d+x\d+/.test(t.log), 15000);
  // the welcome terminal: wait for it, then close it (Alt+Shift+q) and wait until no terminal answers
  const welcome = await waitScreen(t, (s) => s.cols > 0, 15000);
  if (welcome.cols > 0) {
    await t.tap('KeyQ', { alt: true, shift: true });
    await waitScreen(t, (s) => s.cols === 0, 10000);
  }
  t.shot('window_desktop');
  await t.tap('Enter', { alt: true });
  let s = await waitScreen(t, (s) => /\$\s*$/.test(s.rows.filter((r) => r.trim()).pop() || ''), 20000);
  t.shot('window_term_open');
  await t.type('echo hello from a window\n');
  s = await waitScreen(t, (s) => s.rows.includes('hello from a window'));
  check('term window runs a shell', s.rows.includes('hello from a window'), s.text.slice(0, 300));
  const first = { cols: s.cols, rows: s.nrows };
  console.log(`INFO first window: ${s.cols}x${s.nrows}`);
  await t.type('fetch\n');
  await waitScreen(t, (s) => s.text.includes('Syscall') && /\$\s*$/.test(s.rows.filter((r) => r.trim()).pop() || ''), 20000);
  t.shot('window_fetch');
  await t.tap('Enter', { alt: true });
  await waitScreen(t, (s) => s.cols > 0 && s.cols < first.cols && /\$\s*$/.test(s.rows.filter((r) => r.trim()).pop() || ''), 20000);
  await t.type('term --demo size\n');
  s = await waitScreen(t, (s) => s.text.includes('rows,'));
  console.log(`INFO second window: ${s.cols}x${s.nrows}`);
  check('second window is tiled narrower', s.cols < first.cols, `${s.cols} vs ${first.cols}`);
  check('pty size matches the grid', s.text.includes(`${s.nrows} rows, ${s.cols} cols`), s.text.slice(0, 300));
  t.shot('window_two');
  await t.tap('KeyT', { alt: true });
  await waitFor(t, () => { const p = t.pixel(5, 400); return p[0] === 0x0a && p[1] === 0x2a && p[2] === 0x23; }, 10000); // brand desktop
  t.shot('window_theme_next');
  s = await waitScreen(t, (s) => s.text.includes('rows,'));
  check('text survives a theme switch', s.text.includes('rows,'), s.text.slice(0, 200));
  process.exitCode = summary('window') ? 1 : 0;
};
