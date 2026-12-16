// SPDX-License-Identifier: GPL-2.0-or-later
// Shared by the tools in this directory: how an engine is named on the command line,
// the machine's quiet lock (.track/MACHINE.md), and small statistics.
//
// An engine is BASE[+MODIFIER...]:
//   node                    this Node
//   /path/to/electron       an Electron binary started with ELECTRON_RUN_AS_NODE=1
//   chromium                a headless Chromium page (CHROMIUM names the binary)
//   +ib          node, electron: started through build-engines/specwrap ib, which disables
//                indirect branch speculation for the process, as Chromium does for renderers
//   +nosandbox   chromium: started with --no-sandbox (renderers then keep the default
//                speculation setting; nothing else about the engine changes)
//   +v8=FLAGS    V8 flags, space separated inside one argument (node: command line;
//                chromium: --js-flags)
//   +cr=SWITCHES extra Chromium switches, space separated
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawnSync } from 'node:child_process';

export const here = path.dirname(new URL(import.meta.url).pathname);
export const root = path.resolve(here, '../../..');

export function parseEngine(spec) {
  const [base, ...mods] = spec.split('+');
  const e = { spec, kind: base === 'chromium' ? 'chromium' : 'node', bin: base === 'node' ? process.execPath : base, wrap: [], v8: [], chromiumFlags: [], env: {} };
  if (e.kind === 'node' && base !== 'node') e.env.ELECTRON_RUN_AS_NODE = '1';
  for (const m of mods) {
    if (m === 'ib') e.wrap = [path.join(root, 'build-engines/specwrap'), 'ib'];
    else if (m === 'nosandbox') e.chromiumFlags.push('--no-sandbox');
    else if (m.startsWith('v8=')) e.v8.push(...m.slice(3).split(' ').filter(Boolean));
    else if (m.startsWith('cr=')) e.chromiumFlags.push(...m.slice(3).split(' ').filter(Boolean));
    else throw new Error(`unknown engine modifier +${m}`);
  }
  if (e.kind === 'chromium' && e.v8.length) e.chromiumFlags.push(`--js-flags=${e.v8.join(' ')}`);
  return e;
}
// command line for a node-like engine running script with args
export function nodeCommand(e, script, args) {
  const cmd = [...e.wrap, e.bin, ...e.v8, script, ...args];
  return { file: cmd[0], args: cmd.slice(1), env: { ...process.env, ...e.env } };
}

export const load = () => Number(fs.readFileSync('/proc/loadavg', 'utf8').split(' ')[0]);
// best, lower quartile, median and worst of a list of numbers
export const stat = (v) => {
  const s = [...v].sort((a, b) => a - b);
  const at = (q) => { const i = (s.length - 1) * q, lo = Math.floor(i); return s[lo] + (s[Math.min(lo + 1, s.length - 1)] - s[lo]) * (i - lo); };
  return { best: s[0], q1: at(0.25), median: at(0.5), worst: s[s.length - 1], n: s.length };
};
export const fmt = (x) => (x == null || Number.isNaN(x) ? '' : x >= 100 ? x.toFixed(0) : x >= 10 ? x.toFixed(1) : x.toFixed(2));
// the order of the sides in round k: forward in even rounds, backward in odd ones, so no
// side is always the one that runs first
export const roundOrder = (n, k) => { const o = [...Array(n).keys()]; return k % 2 ? o.reverse() : o; };

// Processes using more than 20% of a core that are not this process, from the second
// frame of `top -b -n 2` (the first frame is an average since boot). One line of text.
export function others() {
  const out = spawnSync('top', ['-b', '-n', '2', '-d', '1', '-w', '200'], { encoding: 'utf8' }).stdout || '';
  const frame = out.split(/\n(?=top - )/).pop();
  const lines = frame.split('\n');
  const head = lines.findIndex((l) => /^\s*PID\s+USER/.test(l));
  const found = [];
  for (const l of lines.slice(head + 1)) {
    const f = l.trim().split(/\s+/);
    if (f.length < 12) continue;
    const pid = Number(f[0]), cpu = Number(f[8].replace(',', '.')), cmd = f.slice(11).join(' ');
    if (cpu >= 20 && pid !== process.pid && cmd !== 'top') found.push(`${cmd} (pid ${pid}, nice ${f[3]}) ${cpu.toFixed(0)}%`);
  }
  return found.length ? found.join('; ') : 'none';
}

// The quiet lock: a directory that says "someone is timing, start nothing heavy"
// (.track/MACHINE.md, and the rules of 2026-11-26 14:10).
// quiet({ who, maxLoad, waitMinutes }, fn): takes the lock FIRST (mkdir, then the owner file
// in the next call), waiting its turn while another holder has it; then waits under the
// lock for the load to fall below maxLoad (other sessions stand still while the lock
// exists, so the load drains only once it is held); then runs fn(env) and releases at once.
// env.tick() rewrites the owner file when it is more than 3 minutes old: call it between
// runs. env.before and, after fn, env.after hold the load and the other busy processes.
// With maxLoad = Infinity (runs that are not timings) the lock is not taken, but nothing
// starts while the load is 5 or more or while someone else holds the lock.
// Throws if the lock or a quiet machine does not come within waitMinutes, so a timing is
// never taken silently on a loaded machine. A lock directory this process did not make is
// never touched, whatever its age.
const LOCK = (process.env.UC_ROOT || process.env.HOME + '/uc-os') + '/.track/bench.lock';
export async function quiet({ who = 'opt-engines agent', maxLoad = 3, waitMinutes = 40 }, fn) {
  const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
  const deadline = Date.now() + waitMinutes * 60000;
  const hhmm = (ms) => new Date(ms).toTimeString().slice(0, 5);
  const env = { tick() {}, before: null, after: null };
  const snapshot = () => ({ load: load(), others: others(), at: hhmm(Date.now()) });
  if (maxLoad === Infinity) {
    while (load() >= 5 || fs.existsSync(LOCK)) {
      if (Date.now() > deadline) throw new Error(`load ${load()}, lock ${fs.existsSync(LOCK) ? 'held' : 'free'} after ${waitMinutes} minutes: not started`);
      process.stderr.write(`waiting: load ${load()}${fs.existsSync(LOCK) ? ', lock held' : ''} (nothing starts at load 5 or more, or under someone's lock)\n`);
      await sleep(15000);
    }
    env.before = snapshot();
    try { return await fn(env); } finally { env.after = snapshot(); }
  }
  let written = 0;
  const owner = () => {
    written = Date.now();
    fs.writeFileSync(path.join(LOCK, 'owner'), `${who}, pid ${process.pid}, written ${hhmm(written)}, until ${hhmm(written + 10 * 60000)} at the latest (rewritten every 3 minutes while held)\n`);
  };
  for (;;) {
    let mine = false;
    try { fs.mkdirSync(LOCK); mine = true; } catch { /* held by someone: wait our turn */ }
    if (mine) { owner(); break; }
    if (Date.now() > deadline) throw new Error(`lock still held after ${waitMinutes} minutes: timing left pending`);
    process.stderr.write(`waiting for the lock, load ${load()}\n`);
    await sleep(15000);
  }
  // Release: move the directory to a private name first (one atomic step), then empty and
  // remove it, so bench.lock never exists without its owner file.
  let released = false;
  const release = () => {
    if (released) return;
    released = true;
    const gone = `${LOCK}.released-${process.pid}`;
    try { fs.renameSync(LOCK, gone); fs.unlinkSync(path.join(gone, 'owner')); fs.rmdirSync(gone); } catch { /* already gone */ }
  };
  process.on('SIGINT', () => { release(); process.exit(130); });
  process.on('SIGTERM', () => { release(); process.exit(143); });
  env.tick = () => { if (Date.now() - written > 3 * 60000) owner(); };
  try {
    while (load() >= maxLoad) {
      if (Date.now() > deadline) throw new Error(`load still ${load()} under the lock after ${waitMinutes} minutes: timing left pending`);
      process.stderr.write(`holding the lock, waiting for load below ${maxLoad}: ${load()}\n`);
      env.tick();
      await sleep(10000);
    }
    env.before = snapshot();
    const r = await fn(env);
    env.after = snapshot();
    return r;
  } finally { release(); }
}
// the two lines every result file starts with
export const conditions = (env) => [
  `start ${env.before.at}: load ${env.before.load}; other processes above 20% of a core: ${env.before.others}`,
  `end   ${env.after.at}: load ${env.after.load}; other processes above 20% of a core: ${env.after.others}`,
];
export const tmpInBuild = () => {
  if (!os.tmpdir().includes('/build')) process.stderr.write(`note: TMPDIR is ${os.tmpdir()}; set it to a build* directory (browser profiles go there)\n`);
};
