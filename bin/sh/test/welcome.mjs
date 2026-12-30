// Ctrl-C in the first terminal, where sh is started by "sh /etc/welcome"
// (so the interactive sh is not the terminal's first process). Run:
//   node tools/shot.mjs --build=build-sh2 --quiet --script=bin/sh/test/welcome.mjs
// Exits 1 if a check fails. Waits poll the screen up to a deadline instead of sleeping.
let pass = 0, fail = 0;
function check(name, cond, detail = '') {
  if (cond) pass++; else fail++;
  console.error(`[test] ${cond ? 'ok  ' : 'FAIL'} ${name}${!cond && detail ? '  (' + detail + ')' : ''}`);
}
async function screen(t) {
  const start = t.log.length;
  await t.tap('F12', { ctrl: true, alt: true, shift: true });
  for (let i = 0; i < 100 && !t.log.slice(start).includes('[screen-end]'); i++) await t.sleep(20);
  const s = t.log.slice(start);
  return s.slice(s.lastIndexOf('[screen-begin]'), s.lastIndexOf('[screen-end]')).split('\n')
    .filter((l) => l.startsWith('[screen] ')).map((l) => l.slice(9).replace(/\s+$/, ''));
}
const last = (l) => { const n = l.filter((x) => x.length); return n.length ? n[n.length - 1] : ''; };
const atPrompt = (l) => last(l).startsWith('user@42lisboa:') && last(l).endsWith('$');
async function until(t, pred, ms = 15000) {
  const end = Date.now() + ms;
  for (;;) {
    const l = await screen(t);
    if (pred(l) || Date.now() >= end) return l;
    await t.sleep(100);
  }
}
// type a command and wait until its line is on screen with no prompt after it, then settle
// (not for a busy loop: while a process spins, a screen dump takes seconds under Node, because
// the runner's timers are starved, so there only the fixed wait is used)
async function started(t, cmd, settle, spins = false) {
  await t.type(cmd + '\n');
  if (!spins) await until(t, (l) => last(l).endsWith(cmd), 5000);
  await t.sleep(settle);
}
export default async (t) => {
  await until(t, (l) => atPrompt(l) && l.some((x) => x.includes('UC.OS')), 30000); // fetch, then the shell
  await t.type('clear\n');
  await until(t, (l) => atPrompt(l) && l.filter((x) => x.length).length === 1, 5000);
  await started(t, 'sleep 100', 800);
  await t.tap('KeyC', { ctrl: true });
  await until(t, atPrompt, 10000);
  await t.type('echo s=$?\n');
  await until(t, (l) => l.includes('s=130') && atPrompt(l), 10000);
  await started(t, 'while true; do :; done', 1200, true);
  await t.tap('KeyC', { ctrl: true });
  await until(t, atPrompt, 10000);
  await t.type('echo w=$?\n');
  const l = await until(t, (l) => l.includes('w=130') && atPrompt(l), 10000);
  check('first terminal: Ctrl-C kills sleep 100', l.includes('s=130'), l.join('|').slice(-300));
  check('first terminal: Ctrl-C stops a busy loop', l.includes('w=130'), l.join('|').slice(-300));
  t.shot('w01-first-terminal-ctrl-c');
  console.error(`[test] welcome: ${pass + fail} checks, ${pass} passed, ${fail} failed`);
  process.exitCode = fail || !pass ? 1 : 0; // tools/shot.mjs exits with this status
};
