// SPDX-License-Identifier: GPL-2.0-or-later
// Whole-system smoke test: boot through init to the desktop, use it, check what the terminals
// show (through the terminal's Ctrl+Alt+Shift+F12 text dump) and a few pixels, take screenshots.
//   node tools/shot.mjs --build=build-all --quiet --script=tools/tests/desktop.mjs
// Prints "[test] ok NAME" or "[test] FAIL NAME" per check and a count; exits 1 if a check fails.
// Every wait polls for the expected state up to a generous deadline, so a busy machine is slower,
// not a failure. The six screenshots (01-boot ... 06-brand-theme) are still written for a human.
import { check, summary, screen, waitScreen, atPrompt, same, hex, DECK, BRAND } from './lib.mjs';

const GAP = [5, 400];      // the gap at the left screen edge: the desktop colour
const BAR = [400, 14];     // inside the bar
const TERM = [660, 420];   // an empty cell of the first terminal, right of the welcome text
const LAUNCHER = [[400, 250], [500, 350], [600, 440]]; // under the launcher box, over static text

async function run(t, cmd, pred, ms = 15000) {
  await t.type(cmd + '\n');
  return waitScreen(t, (s) => pred(s) && atPrompt(s), ms);
}

export default async (t) => {
  let s = await waitScreen(t, (s) => atPrompt(s) && s.text.includes('UC.OS'), 30000);
  t.shot('01-boot');
  check('boot: the welcome terminal shows fetch and a prompt', atPrompt(s) && s.text.includes('UC.OS'), s.last);
  check('boot: deck desktop colour', same(t.pixel(...GAP), DECK.desktop), hex(t.pixel(...GAP)));
  check('boot: deck bar colour', same(t.pixel(...BAR), DECK.bar), hex(t.pixel(...BAR)));
  check('boot: deck terminal background', same(t.pixel(...TERM), DECK.bg), hex(t.pixel(...TERM)));
  const firstCols = s.cols;

  s = await run(t, 'ls ~/unix_club', (s) => s.lines.some((l) => l.includes('07_join_us') && l.includes('README.md')));
  check('shell: ls ~/unix_club lists the intro', s.lines.some((l) => l.includes('01_what_is_unix') && l.includes('README.md')), s.text.slice(-300));
  s = await run(t, 'echo 2^100 | bc', (s) => s.lines.includes('1267650600228229401496703205376'));
  check('shell: echo 2^100 | bc', s.lines.includes('1267650600228229401496703205376'), s.text.slice(-200));
  s = await run(t, 'seq 1 2000 | sort -rn | head -3', (s) => s.text.includes('2000\n1999\n1998\n'));
  check('shell: seq 1 2000 | sort -rn | head -3', s.text.includes('2000\n1999\n1998\n'), s.text.slice(-200));
  t.shot('02-shell');

  await t.tap('Enter', { alt: true }); // second terminal
  // focused and new: a prompt, narrower than the welcome terminal was, and no fetch output in it
  s = await waitScreen(t, (s) => atPrompt(s) && s.cols < firstCols && !s.text.includes('Syscall'), 20000);
  check('second terminal opens, narrower than the first', atPrompt(s) && s.cols < firstCols && !s.text.includes('Syscall'), `${s.cols} vs ${firstCols} cols`);
  s = await run(t, 'sysbench', (s) => s.text.includes('spawn + wait'), 90000);
  check('sysbench prints its table and returns to the prompt', s.text.includes('getppid') && s.text.includes('spawn + wait') && atPrompt(s), s.text.slice(-300));
  t.shot('03-two-terminals');

  await t.tap('Enter', { alt: true }); // third terminal
  s = await waitScreen(t, atPrompt, 20000);
  check('third terminal opens', atPrompt(s), s.last);
  await t.type('htop\n');
  s = await waitScreen(t, (s) => ['Tasks', 'PID', 'Command', 'F10Quit'].every((w) => s.text.includes(w)) && s.text.includes('htop'), 20000);
  check('htop shows its meters and process table', ['Tasks', 'PID', 'Command', 'F10Quit'].every((w) => s.text.includes(w)), s.text.slice(0, 300));
  check('htop lists itself, the window manager and the terminals', ['htop', 'wm', 'term', 'bar'].every((w) => s.text.includes(w)), s.text.slice(-400));
  t.shot('04-htop');

  const under = LAUNCHER.map((p) => hex(t.pixel(...p))).join(' ');
  await t.tap('KeyD', { alt: true }); // launcher
  const opened = await t.until(() => LAUNCHER.map((p) => hex(t.pixel(...p))).join(' ') !== under, 10000);
  check('launcher opens over the windows', opened, under);
  await t.type('do');
  await t.sleep(400); // the launcher has no text dump: give it time to draw the filtered list for the picture
  t.shot('05-launcher');
  await t.tap('Escape');
  const closed = await t.until(() => LAUNCHER.map((p) => hex(t.pixel(...p))).join(' ') === under, 10000);
  check('Escape closes the launcher', closed, LAUNCHER.map((p) => hex(t.pixel(...p))).join(' ') + ' vs ' + under);

  await t.tap('KeyT', { alt: true }); // theme switch
  const switched = await t.until(() => same(t.pixel(...GAP), BRAND.desktop) && same(t.pixel(...BAR), BRAND.bar) && same(t.pixel(...TERM), BRAND.bg), 15000);
  check('Alt+t: desktop, bar and terminal switch to the brand theme', switched, `desktop ${hex(t.pixel(...GAP))} bar ${hex(t.pixel(...BAR))} term ${hex(t.pixel(...TERM))}`);
  s = await screen(t);
  check('htop still runs after the theme switch', s.text.includes('Command'), s.text.slice(0, 200));
  await t.sleep(500); // htop follows the theme on its next refresh: let the picture show it
  t.shot('06-brand-theme');
  summary('desktop');
};
