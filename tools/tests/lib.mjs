// SPDX-License-Identifier: GPL-2.0-or-later
// Helpers for desktop scripts run by tools/shot.mjs: checks, the focused terminal's text, pixels.
//   import { check, summary, screen, waitScreen, same, hex, DECK, BRAND } from '../../tools/tests/lib.mjs';
let pass = 0, fail = 0;
export function check(name, cond, detail = '') {
  if (cond) pass++; else fail++;
  console.error(`[test] ${cond ? 'ok  ' : 'FAIL'} ${name}${!cond && detail ? '  (' + detail + ')' : ''}`);
  return !!cond;
}
// Print the count line and make tools/shot.mjs exit with status 1 if a check failed.
export function summary(name) {
  console.error(`[test] ${name}: ${pass + fail} checks, ${pass} passed, ${fail} failed`);
  process.exitCode = fail || !pass ? 1 : 0;
  return fail;
}

// The focused terminal's visible text: term prints it to the console on Ctrl+Alt+Shift+F12.
// Returns { lines, cols, rows, text, last } (lines without trailing blanks; last = last non-empty
// line), or cols 0 when no terminal answered within about two seconds.
export async function screen(t) {
  const start = t.log.length;
  await t.tap('F12', { ctrl: true, alt: true, shift: true });
  for (let i = 0; i < 100 && !t.log.slice(start).includes('[screen-end]'); i++) await t.sleep(20);
  const s = t.log.slice(start);
  const a = s.lastIndexOf('[screen-begin]'), b = s.lastIndexOf('[screen-end]');
  if (a < 0 || b < a) return { lines: [], cols: 0, rows: 0, text: '', last: '' };
  const m = s.slice(a, s.indexOf('\n', a)).match(/(\d+)x(\d+)/);
  const lines = s.slice(a, b).split('\n').slice(1).filter((l) => l.startsWith('[screen]'))
    .map((l) => l.slice(9).replace(/\s+$/, ''));
  const filled = lines.filter((l) => l.length);
  return { lines, cols: m ? +m[1] : 0, rows: m ? +m[2] : 0, text: lines.join('\n'), last: filled.length ? filled[filled.length - 1] : '' };
}

// Ask for the focused terminal's text until pred(screen) is true or ms pass. Returns the last screen.
export async function waitScreen(t, pred, ms = 15000) {
  const end = Date.now() + ms;
  for (;;) {
    const s = await screen(t);
    if (pred(s) || Date.now() >= end) return s;
    await t.sleep(150);
  }
}

export const PROMPT = 'user@42lisboa:';
export const atPrompt = (s) => s.last.startsWith(PROMPT) && s.last.endsWith('$');
export const same = (p, c, tol = 2) => c.every((v, i) => Math.abs(p[i] - v) <= tol);
export const hex = (p) => p.slice(0, 3).map((v) => v.toString(16).padStart(2, '0')).join('');
// Theme colours, from rootfs/usr/share/themes/*.theme
export const DECK = { desktop: [0x1d, 0x20, 0x21], bar: [0x3c, 0x38, 0x36], bg: [0x28, 0x28, 0x28] };
export const BRAND = { desktop: [0x0a, 0x2a, 0x23], bar: [0x17, 0x4a, 0x3e], bg: [0x0e, 0x36, 0x2e] };
