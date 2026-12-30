// Interactive shell test on the real desktop: types into terminals, reads the
// terminal's text through its test hook (Ctrl+Alt+Shift+F12) and saves
// screenshots. Run:
//   make B=build-sh2 && node tools/shot.mjs --build=build-sh2 --quiet --script=bin/sh/test/interactive.mjs
// Prints "[test] ok NAME" or "[test] FAIL NAME" per check and a final count; exits 1 if one failed.
// After each action the test polls the screen for the expected state, up to a deadline, instead
// of sleeping a fixed time: a loaded machine makes it slower, not wrong. The few fixed waits left
// are where the check is that something has NOT happened (yet), or where a key must reach a
// program that has started.
let pass = 0, fail = 0;
const results = [];
function check(name, cond, detail = '') {
  if (cond) pass++; else fail++;
  const line = `[test] ${cond ? 'ok  ' : 'FAIL'} ${name}${!cond && detail ? '  (' + detail + ')' : ''}`;
  results.push(line);
  console.error(line);
}

// the focused terminal's visible text, as an array of lines (trailing blanks cut)
async function screen(t) {
  const start = t.log.length;
  await t.tap('F12', { ctrl: true, alt: true, shift: true });
  for (let i = 0; i < 100 && !t.log.slice(start).includes('[screen-end]'); i++) await t.sleep(20);
  const s = t.log.slice(start);
  const a = s.lastIndexOf('[screen-begin]'), b = s.lastIndexOf('[screen-end]');
  if (a < 0 || b < 0) return { lines: [], cols: 0, rows: 0 };
  const head = s.slice(a, s.indexOf('\n', a));
  const m = head.match(/(\d+)x(\d+)/);
  const lines = s.slice(a, b).split('\n').slice(1).filter((l) => l.startsWith('[screen] ')).map((l) => l.slice(9).replace(/\s+$/, ''));
  return { lines, cols: m ? +m[1] : 0, rows: m ? +m[2] : 0 };
}
const text = (sc) => sc.lines.join('\n');
const nonEmpty = (sc) => sc.lines.filter((l) => l.length);
const lastLine = (sc) => { const n = nonEmpty(sc); return n.length ? n[n.length - 1] : ''; };
const PROMPT = 'user@42lisboa:';
const atPrompt = (sc) => lastLine(sc).startsWith(PROMPT) && lastLine(sc).endsWith('$');
// ask for the screen until pred(screen) holds or ms pass; returns the last screen
async function until(t, pred, ms = 15000) {
  const end = Date.now() + ms;
  for (;;) {
    const sc = await screen(t);
    if (pred(sc) || Date.now() >= end) return sc;
    await t.sleep(100);
  }
}
// type a command line and wait until its result is on screen and the prompt is back
async function run(t, cmd, pred = () => true, ms = 15000) { await t.type(cmd + '\n'); return until(t, (sc) => pred(sc) && atPrompt(sc), ms); }
async function keys(t, list) { for (const k of list) { if (typeof k === 'string') await t.tap(k); else await t.tap(k[0], k[1]); await t.sleep(30); } }
const cleared = (sc) => nonEmpty(sc).length === 1 && atPrompt(sc);

export default async (t) => {
  await until(t, atPrompt, 30000); // the welcome terminal is up: the desktop has booted
  // ---- a fresh terminal running sh directly ----
  await t.tap('Enter', { alt: true });
  // the new terminal has focus when the dump has a prompt but not fetch's output (the welcome terminal has it)
  let sc = await until(t, (sc) => atPrompt(sc) && !text(sc).includes('Syscall'), 20000);
  check('prompt is drawn', lastLine(sc).startsWith(PROMPT + '~$'), lastLine(sc));
  t.shot('i01-prompt');

  await run(t, 'clear', cleared);
  await t.type('echo wrld');
  await keys(t, ['ArrowLeft', 'ArrowLeft', 'ArrowLeft']);
  await t.type('o\n');
  sc = await until(t, (sc) => sc.lines.includes('world') && atPrompt(sc));
  check('Left arrow and insert', sc.lines.includes('world'), text(sc).slice(-200));

  await t.type('xyz echo abc');
  await keys(t, ['Home', 'Delete', 'Delete', 'Delete', 'Delete', 'End']);
  await t.type('d\n');
  sc = await until(t, (sc) => sc.lines.includes('abcd') && atPrompt(sc));
  check('Home, Delete, End', sc.lines.includes('abcd'));

  await t.type('echo abx');
  await keys(t, ['Backspace']);
  await t.type('c\n');
  sc = await until(t, (sc) => sc.lines.includes('abc') && atPrompt(sc));
  check('Backspace', sc.lines.includes('abc'));

  await t.type('echo foo bar');
  await keys(t, [['KeyW', { ctrl: true }]]);
  await t.type('baz\n');
  sc = await until(t, (sc) => sc.lines.includes('foo baz') && atPrompt(sc));
  check('Ctrl-W kills a word', sc.lines.includes('foo baz'));

  await t.type('garbage here');
  await keys(t, [['KeyU', { ctrl: true }]]);
  await t.type('echo cleared\n');
  sc = await until(t, (sc) => sc.lines.includes('cleared') && atPrompt(sc));
  check('Ctrl-U kills the line', sc.lines.includes('cleared') && !text(sc).includes('garbage hereecho'));

  await t.type('echo kept tail');
  await keys(t, [['KeyA', { ctrl: true }]]);
  for (let i = 0; i < 9; i++) await keys(t, ['ArrowRight']);
  await keys(t, [['KeyK', { ctrl: true }], ['KeyE', { ctrl: true }]]);
  await t.type('!\n');
  sc = await until(t, (sc) => sc.lines.includes('kept!') && atPrompt(sc));
  check('Ctrl-A, Ctrl-K, Ctrl-E', sc.lines.includes('kept!'), text(sc).slice(-200));
  t.shot('i02-editing');

  await run(t, 'clear', cleared);
  await run(t, 'echo first-cmd', (sc) => sc.lines.includes('first-cmd'));
  await run(t, 'echo second-cmd', (sc) => sc.lines.includes('second-cmd'));
  await keys(t, ['ArrowUp', 'ArrowUp']);
  sc = await until(t, (sc) => lastLine(sc).endsWith('$ echo first-cmd'), 5000);
  check('Up twice recalls an older command', lastLine(sc).endsWith('$ echo first-cmd'), lastLine(sc));
  await keys(t, ['ArrowDown']);
  sc = await until(t, (sc) => lastLine(sc).endsWith('$ echo second-cmd'), 5000);
  check('Down goes forward again', lastLine(sc).endsWith('$ echo second-cmd'), lastLine(sc));
  await t.type('\n');
  sc = await until(t, (sc) => sc.lines.filter((l) => l === 'second-cmd').length === 2 && atPrompt(sc));
  check('recalled command runs', sc.lines.filter((l) => l === 'second-cmd').length === 2);

  await t.type('unam');
  await keys(t, ['Tab']);
  sc = await until(t, (sc) => lastLine(sc).endsWith('$ uname'), 5000);
  check('Tab completes a command', lastLine(sc).endsWith('$ uname'), lastLine(sc));
  await t.type('-s\n');
  sc = await until(t, (sc) => sc.lines.includes('UC.OS') && atPrompt(sc));
  check('completed command runs', sc.lines.includes('UC.OS'));
  await t.type('cat ~/unix_club/07_join_us/TO');
  await keys(t, ['Tab']);
  sc = await until(t, (sc) => lastLine(sc).endsWith('07_join_us/TODO.md'), 5000);
  check('Tab completes a file name', lastLine(sc).endsWith('07_join_us/TODO.md'), lastLine(sc));
  await t.type('\n');
  sc = await until(t, (sc) => text(sc).includes('# TODO.md') && atPrompt(sc));
  check('completed file name works', text(sc).includes('# TODO.md'));
  await t.type('ls ~/unix_club/0');
  await keys(t, ['Tab']);
  sc = await until(t, (sc) => text(sc).includes('01_what_is_unix/') && text(sc).includes('07_join_us/'), 5000);
  check('Tab lists ambiguous names', text(sc).includes('01_what_is_unix/') && text(sc).includes('07_join_us/'));
  t.shot('i03-completion');
  await keys(t, [['KeyU', { ctrl: true }]]);

  await keys(t, [['KeyL', { ctrl: true }]]);
  sc = await until(t, (sc) => sc.lines.length > 0 && sc.lines[0].startsWith(PROMPT) && nonEmpty(sc).length === 1, 5000);
  check('Ctrl-L clears the screen', sc.lines.length > 0 && sc.lines[0].startsWith(PROMPT) && nonEmpty(sc).length === 1, sc.lines[0]);
  t.shot('i04-ctrl-l');

  await t.type('echo nope');
  await keys(t, [['KeyC', { ctrl: true }]]);
  await until(t, (sc) => text(sc).includes('echo nope^C') && atPrompt(sc), 5000);
  sc = await run(t, 'echo yes', (sc) => sc.lines.includes('yes'));
  check('Ctrl-C at the prompt drops the line', sc.lines.includes('yes') && !sc.lines.includes('nope') && text(sc).includes('echo nope^C'));

  // For the Ctrl-C checks the program must be running when the key arrives: wait until the
  // command line is on screen with no new prompt after it, then a little more. While a shell
  // loop spins, the screen dump is slow (see below), so for those only the fixed wait is used.
  // Measured 2026-11-26 under Node: while a process spins, one screen dump takes about 16 s,
  // because the runner's timers (setTimeout) are starved; the original fixed sleeps are kept there.
  const started = async (cmd, settle, spins = false) => {
    await t.type(cmd + '\n');
    if (!spins) await until(t, (sc) => lastLine(sc).endsWith(cmd), 5000);
    await t.sleep(settle);
  };
  await run(t, 'clear', cleared);
  await started('sleep 100', 800);
  await keys(t, [['KeyC', { ctrl: true }]]);
  await until(t, atPrompt, 10000);
  sc = await run(t, 'echo status=$?', (sc) => sc.lines.includes('status=130'));
  check('Ctrl-C kills sleep 100', sc.lines.includes('status=130'), text(sc).slice(-200));

  await started('while true; do :; done', 1500, true);
  sc = await screen(t);
  check('busy loop runs (no new prompt yet)', lastLine(sc).endsWith('do :; done'), lastLine(sc));
  await keys(t, [['KeyC', { ctrl: true }]]);
  await until(t, atPrompt, 10000);
  sc = await run(t, 'echo loop=$?', (sc) => sc.lines.includes('loop=130'));
  check('Ctrl-C stops while true; do :; done', sc.lines.includes('loop=130'), text(sc).slice(-300));
  await started('for i in 1 2 3; do sleep 10; echo never$i; done', 800);
  await keys(t, [['KeyC', { ctrl: true }]]);
  await until(t, atPrompt, 10000);
  sc = await run(t, 'echo for=$?', (sc) => sc.lines.includes('for=130'));
  check('Ctrl-C on sleep inside a loop ends the loop', sc.lines.includes('for=130') && !sc.lines.some((l) => l.startsWith('never')), text(sc).slice(-300));
  await started('f() { while :; do :; done; }; f; echo not-reached', 1200, true);
  await keys(t, [['KeyC', { ctrl: true }]]);
  await until(t, atPrompt, 10000);
  sc = await run(t, 'echo func=$?', (sc) => sc.lines.includes('func=130'));
  check('Ctrl-C stops a looping function and the rest of the line', sc.lines.includes('func=130') && !sc.lines.includes('not-reached'));
  t.shot('i05-ctrl-c');

  await run(t, 'clear', cleared);
  sc = await run(t, 'seq 1 50000 | grep 7 | wc -l', (sc) => sc.lines.includes('17195'), 60000);
  check('seq 1 50000 | grep 7 | wc -l', sc.lines.includes('17195'), text(sc).slice(-200));

  const lsDone = (sc) => text(sc).includes('wc') && text(sc).includes('yes');
  sc = await run(t, 'clear; ls /bin', lsDone);
  const lsLines = sc.lines.filter((l) => l.length && !l.startsWith(PROMPT));
  check('ls /bin uses several columns', lsLines.length > 0 && lsLines.length < 20 && lsLines[0].split(/\s+/).length > 3, `${lsLines.length} lines`);
  check('ls /bin fits the width', lsLines.every((l) => l.length <= sc.cols), `cols ${sc.cols}`);
  t.shot('i06-ls-wide');
  sc = await run(t, 'clear; ls -la ~', (sc) => text(sc).includes('.shrc'));
  check('ls -la shows dotfiles', text(sc).includes('.shrc') && /^d.* \.$/m.test(text(sc)), text(sc).slice(0, 300));
  t.shot('i07-ls-la');

  sc = await run(t, 'clear; cat /usr/share/man/man1/sh.1', (sc) => text(sc).includes('UC.OS                          November 2026'));
  check('cat of a long file scrolls to its end', text(sc).includes('UC.OS                          November 2026') && lastLine(sc).startsWith(PROMPT));
  t.shot('i08-cat-long');

  await t.type('man unix-club\n');
  sc = await until(t, (sc) => text(sc).includes('UNIX-CLUB(7)') && text(sc).includes('unix-club(7) line '));
  check('man shows the first page and a pager prompt', text(sc).includes('UNIX-CLUB(7)') && text(sc).includes('unix-club(7) line '));
  t.shot('i09-man-page1');
  await t.type(' ');
  sc = await until(t, (sc) => text(sc).includes('PILLARS') && !text(sc).includes('SYNOPSIS'));
  check('space shows the next page', text(sc).includes('PILLARS') && !text(sc).includes('SYNOPSIS'));
  t.shot('i10-man-page2');
  await t.type('q');
  await until(t, atPrompt, 10000);
  sc = await run(t, 'echo after-man', (sc) => sc.lines.includes('after-man'));
  check('q leaves man, prompt works', sc.lines.includes('after-man'));

  // ---- three terminals tile; then a narrow screen ----
  // (the welcome terminal is the master; each new terminal splits the stack column)
  const rows0 = sc.rows;
  await t.tap('Enter', { alt: true });
  sc = await until(t, (sc) => atPrompt(sc) && sc.rows > 0 && sc.rows < rows0, 20000);
  const rows1 = sc.rows;
  await t.tap('Enter', { alt: true });
  sc = await until(t, (sc) => atPrompt(sc) && sc.rows > 0 && sc.rows < rows1, 20000);
  t.shot('i11-three-terminals');
  const before = sc.cols;
  t.resize(900, 720);
  await until(t, (sc) => sc.cols > 0 && sc.cols < before, 10000);
  sc = await run(t, 'clear; ls /bin', lsDone);
  const narrow = sc.lines.filter((l) => l.length && !l.startsWith(PROMPT));
  check('narrow window: ls fits', sc.cols > 0 && narrow.every((l) => l.length <= sc.cols), `cols ${sc.cols}`);
  check('narrow window: fewer columns, more rows', narrow.length > lsLines.length, `${narrow.length} vs ${lsLines.length} lines, cols ${sc.cols}`);
  t.shot('i12-ls-narrow');

  // ---- Ctrl-D closes the window ----
  const count = (sc) => { const n = nonEmpty(sc).filter((l) => /^\d+$/.test(l)); return n.length ? +n[n.length - 1] : NaN; };
  sc = await run(t, 'clear; ps | grep -c " term$"', (sc) => !isNaN(count(sc)));
  const terms = count(sc);
  await keys(t, [['KeyD', { ctrl: true }]]);
  // the focus moves to another terminal; ask it until it reports one terminal fewer
  let after = NaN;
  for (const end = Date.now() + 20000; Date.now() < end;) {
    sc = await run(t, 'clear; ps | grep -c " term$"', (sc) => !isNaN(count(sc)), 5000);
    after = count(sc);
    if (terms - after === 1) break;
  }
  check('Ctrl-D on an empty line closes the terminal', terms - after === 1, `${terms} -> ${after}`);
  t.shot('i13-after-ctrl-d');

  console.error(results.join('\n'));
  console.error(`[test] interactive: ${pass + fail} checks, ${pass} passed, ${fail} failed`);
  process.exitCode = fail || !pass ? 1 : 0; // tools/shot.mjs exits with this status
};
