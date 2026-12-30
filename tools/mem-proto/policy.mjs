// SPDX-License-Identifier: GPL-2.0-or-later
// Reclaim policy simulator (docs/MEMORY.md, section E). Replays memory traces of processes and
// asks each policy, every 100 ms, whether to move ("migrate") a process into a fresh memory.
//
//   node tools/mem-proto/policy.mjs [--traces=DIR] [--pause=cold|warm] [--json]
//
// Two numbers per process at every step (they are different things):
//   size  the bytes of its wasm memory. Only ever grows (memory.grow); free() does not shrink it.
//   live  size minus the bytes in free malloc blocks: what the program is really using now.
// What the browser keeps resident is neither exactly: it is every page the process has ever
// written since it started or since its last move. The model here: resident = the highest
// `live` seen since the last move (the allocator reuses free blocks first, so pages freed and
// used again are the same pages; pages never written cost nothing). A move makes resident = live.
// What a move returns = resident before it minus live at that moment. That gap, nothing else.
//
// Traces: recorded ones (tools/mem-proto/trace.mjs, JSON) from --traces, plus synthetic ones
// built below from the shapes of programs that are not in this tree (package manager, compiler).
import fs from 'node:fs';
import path from 'node:path';

const args = process.argv.slice(2);
const opt = (n, d) => { const a = args.find((x) => x.startsWith(`--${n}=`)); return a ? a.slice(n.length + 3) : d; };
const MiB = 1 << 20, STEP = 100;

// ---- pause model (ms) from live MiB, by linear interpolation between measured points ----
// cold: today's SYS_pmigrate into a fresh memory (fork engineer, loaded machine, plus this stream's runs)
// warm: pre-copy done in slices beforehand, final pass = one memory.copy into warm memory
//       (tools/mem-proto/exp.mjs precopy, Node) plus about 0.1 ms to make the instance (fork.md)
const PAUSE = {
  // in-OS SYS_pmigrate (clonetest migrate, Node, load 3.2, this stream): 16 MiB 10.1 ms, 64 MiB 36.2, 128 MiB 81.0;
  // 96 KiB 2.0 ms (fork stream); 512 MiB extrapolated from the isolated cold copy (416 ms) plus the same overhead
  cold: [[0, 1.2], [0.1, 2.0], [16, 10.1], [64, 36.2], [128, 81.0], [512, 420]],
  // isolated warm copy (exp.mjs precopy, Node, load 3): 16 MiB 1.3 ms, 64 MiB 5.0, 128 MiB 12.8 (median), 512 MiB 54.7,
  // plus about 0.2 ms to make the instance and shim (fork stream: 13 + 37 + 18 us, rounded up)
  warm: [[0, 0.2], [16, 1.5], [64, 5.2], [128, 13.0], [512, 55]],
};
let pauseTable = PAUSE[opt('pause', 'cold')];
const pauseMs = (liveMiB) => {
  const p = pauseTable;
  for (let i = 1; i < p.length; i++) if (liveMiB <= p[i][0]) { const [x0, y0] = p[i - 1], [x1, y1] = p[i]; return y0 + (y1 - y0) * (liveMiB - x0) / (x1 - x0); }
  const [x0, y0] = p[p.length - 2], [x1, y1] = p[p.length - 1];
  return y1 + (y1 - y0) * (liveMiB - x1) / (x1 - x0);
};

// ---- traces: { name, procs: [{ name, start, series: [[ms, size, live], ...], exits }] } ----
function loadRecorded(file) {
  const t = JSON.parse(fs.readFileSync(file, 'utf8'));
  const by = new Map();
  for (const [ms, pid, name, mem, , free, , top] of t.samples) {
    const k = pid + ':' + name;
    // first sample: the process ran before the trace started; assume every page below the top
    // free block was written (the top block is the unwritten rest of the last memory.grow)
    if (!by.has(k)) by.set(k, { name: k, series: [], res0: mem - top });
    by.get(k).series.push([ms, mem, mem - free]);
  }
  const end = Math.max(...t.samples.map((s) => s[0]));
  const procs = [...by.values()].map((p) => ({ ...p, start: p.series[0][0], exits: p.series[p.series.length - 1][0] < end - 200 }));
  return { name: path.basename(file, '.json'), procs };
}
function synth(name, durS, f, exitAtS = null) {
  const series = [];
  let size = 0;
  const last = exitAtS ?? durS;
  for (let ms = 0; ms <= last * 1000; ms += STEP) {
    const live = f(ms / 1000) * MiB;
    while (size < live) size += 4 * 65536; // malloc grows in 4-page steps
    series.push([ms, size, Math.round(live)]);
  }
  return { name, procs: [{ name, start: 0, series, exits: exitAtS !== null }] };
}
const sawtooth = (t, period) => (t % period) / period;
const SYNTH = [
  // package manager: loads the Debian index (35 MiB peak), installs, exits after 25 s
  synth('pkg-install', 60, (t) => t < 4 ? 1 + 34 * t / 4 : t < 6 ? 35 : 6 + 2 * Math.sin(t), 25),
  // the same, but an interactive session that stays open afterwards (60 s idle at 6 MiB)
  synth('pkg-session', 90, (t) => t < 4 ? 1 + 34 * t / 4 : t < 6 ? 35 : 6),
  // compiler run: grows to 60 MiB in 8 s with frees along the way, exits at 9 s
  synth('compiler', 20, (t) => 2 + 58 * Math.min(1, t / 8) * (0.8 + 0.2 * sawtooth(t, 0.7)), 9),
  // a program that breathes: 10 MiB at rest, 40 MiB for 5 s of every 20 s (an image viewer, a build of a big page)
  synth('breather', 120, (t) => (t % 20) < 5 ? 40 : 10),
  // steady growth (a leak, or a cache that never shrinks): +1 MiB every 5 s
  synth('leak', 120, (t) => 4 + t / 5),
  // editor on a large file: opens 30 MiB, closes it after 20 s, stays open for 60 s more
  synth('editor', 90, (t) => t < 2 ? 1 + 14 * t : t < 20 ? 30 : 1.5),
];

// ---- policies ----
// Each gets the process state s and returns true to move it now. State kept per process:
// s.t (ms since start), s.size, s.live, s.res (resident), s.peakLive (since last move),
// s.lastGrowMs (last time live went up by 1 MiB or more over 1 s), s.lastMoveMs, s.idleMs (time
// since live last changed by more than 64 KiB), s.age (ms since process start).
const P = {};
const minGain = 4 * MiB;
P.none = () => false;
// fixed thresholds: gain >= X and >= Y% of resident, quiet for 1 s, at most once per T
P.fixed = (s, o = { X: 8 * MiB, Y: 0.25, quietMs: 1000, T: 10000 }) =>
  s.res - s.live >= o.X && (s.res - s.live) >= o.Y * s.res && s.idleMs >= o.quietMs && s.t - s.lastMoveMs >= o.T;
// growth-aware with hysteresis: live has stayed below (1 - h) of its peak for W ms
P.hysteresis = (s) =>
  s.res - s.live >= minGain && s.belowSinceMs !== null && s.t - s.belowSinceMs >= s.W;
// cost-benefit: MiB returned per ms of pause >= R
P.costbenefit = (s, o = { R: 0.5 }) => {
  const gain = (s.res - s.live) / MiB;
  return gain >= minGain / MiB && gain / pauseMs(s.live / MiB) >= o.R && s.idleMs >= 1000;
};
// lifetime rule alone (used inside the combination): old enough and not growing recently
const mature = (s, o) => s.age >= o.minAge && s.t - s.lastGrowMs >= o.quietGrow;
// global pressure: when the sum of resident memory is over the budget, the process with the
// best ratio (MiB per ms) is moved. Decided by the system across all processes (see run()).
P.global = 'global';
// combined: global budget (or per-process soft high mark) says WHEN; cost-benefit says WHICH;
// hysteresis and the lifetime rule say WHO MAY NOT (young, still growing, recently moved).
P.combined = 'combined';
const COMBINED = { budgetMiB: 96, highFrac: 0.5, minAge: 15000, quietGrow: 10000, h: 0.4, W: 5000, R: 0.2, T: 30000 };

function run(trace, policy, opts = {}) {
  const budget = (opts.budgetMiB ?? COMBINED.budgetMiB) * MiB;
  const st = trace.procs.map((p) => ({ p, i: 0, res: p.res0 || 0, resNone: p.res0 || 0, live: 0, size: 0, peakLive: 0, lastGrowMs: -1e9, lastMoveMs: -1e9, idleMs: 0,
    belowSinceMs: null, hist: [], moves: [], win: [], W: null, lowStart: null }));
  const end = Math.max(...trace.procs.map((p) => p.series[p.series.length - 1][0]));
  let resInt = 0, resIntNone = 0, peakTotal = 0;
  for (let ms = 0; ms <= end; ms += STEP) {
    const active = [];
    for (const s of st) {
      const ser = s.p.series;
      if (ms < ser[0][0] || ms > ser[ser.length - 1][0]) continue;
      while (s.i + 1 < ser.length && ser[s.i + 1][0] <= ms) s.i++;
      const [, size, live] = ser[s.i];
      s.t = ms; s.age = ms - s.p.start; s.size = size;
      if (Math.abs(live - s.live) > 65536) s.idleMs = 0; else s.idleMs += STEP;
      s.live = live;
      s.hist.push(live); if (s.hist.length > 10) s.hist.shift();
      if (s.hist.length === 10 && live - s.hist[0] >= MiB) s.lastGrowMs = ms;
      s.res = Math.max(s.res, live);
      s.resNone = Math.max(s.resNone, live);
      // hysteresis state: the peak of live over the last 120 s (not reset by a move), how long
      // live has been "low" (below (1 - h) of that peak), and a learned wait W: when a process
      // comes back up after a low phase, W becomes twice that low phase, so a program that
      // breathes in and out is left alone once it has done it once.
      s.win.push(live); if (s.win.length > 1200) s.win.shift();
      if (ms % 1000 === 0 || s.peakLive < live) s.peakLive = Math.max(...s.win);
      const h = policy === 'combined' ? COMBINED.h : 0.4, W0 = policy === 'combined' ? COMBINED.W : 10000;
      if (s.W === null) s.W = W0;
      if (live < (1 - h) * s.peakLive) { if (s.belowSinceMs === null) s.belowSinceMs = ms; }
      else {
        if (s.belowSinceMs !== null && live >= 0.9 * s.peakLive) s.W = Math.max(s.W, 2 * (ms - s.belowSinceMs));
        if (live >= (1 - h) * s.peakLive) s.belowSinceMs = null;
      }
      active.push(s);
    }
    const move = (s) => {
      const gain = s.res - s.live;
      s.moves.push({ ms, gainMiB: gain / MiB, pauseMs: pauseMs(s.live / MiB), liveMiB: s.live / MiB, resBefore: s.res });
      s.res = s.live; s.lastMoveMs = ms;
    };
    if (typeof policy === 'function') { for (const s of active) if (policy(s)) move(s); }
    else {
      const total = active.reduce((a, s) => a + s.res, 0);
      const ratio = (s) => ((s.res - s.live) / MiB) / pauseMs(s.live / MiB);
      if (policy === 'global') {
        if (total > budget) {
          const c = active.filter((s) => s.res - s.live >= minGain && ms - s.lastMoveMs >= 10000).sort((a, b) => ratio(b) - ratio(a))[0];
          if (c) move(c);
        }
      } else if (policy === 'combined') {
        const o = COMBINED;
        const eligible = (s) => s.res - s.live >= minGain && mature(s, o) && ms - s.lastMoveMs >= o.T
          && s.belowSinceMs !== null && ms - s.belowSinceMs >= s.W && ratio(s) >= o.R;
        // over the system budget: best ratio first; under it: only processes whose gap is over highFrac of resident
        const c = active.filter(eligible).filter((s) => total > budget || (s.res - s.live) >= o.highFrac * s.res).sort((a, b) => ratio(b) - ratio(a))[0];
        if (c) move(c);
      }
    }
    const tot = active.reduce((a, s) => a + s.res, 0);
    peakTotal = Math.max(peakTotal, tot);
    resInt += tot * STEP / 1000;
    resIntNone += active.reduce((a, s) => a + s.resNone, 0) * STEP / 1000;
  }
  // wasted: the process exited within 10 s of the move, or its resident memory came back to 90% of
  // what it was before the move within 30 s (it was breathing, the move bought little)
  let moves = 0, pause = 0, maxPause = 0, wasted = 0, returned = 0;
  for (const s of st) {
    const ser = s.p.series, exitMs = s.p.exits ? ser[ser.length - 1][0] : Infinity;
    for (const m of s.moves) {
      moves++; pause += m.pauseMs; maxPause = Math.max(maxPause, m.pauseMs); returned += m.gainMiB;
      const back = ser.some(([t, , live]) => t > m.ms && t <= m.ms + 30000 && live >= 0.9 * m.resBefore);
      if (exitMs - m.ms <= 10000 || back) wasted++;
    }
  }
  return { moves, wasted, returnedMiB: +returned.toFixed(1), totalPauseMs: +pause.toFixed(1), maxPauseMs: +maxPause.toFixed(1),
    savedMiBs: +((resIntNone - resInt) / MiB).toFixed(0), peakTotalMiB: +(peakTotal / MiB).toFixed(1) };
}

const traces = [];
const dir = opt('traces', null);
if (dir) for (const f of fs.readdirSync(dir).filter((f) => f.endsWith('.json')).sort()) traces.push(loadRecorded(path.join(dir, f)));
traces.push(...SYNTH);
// a mixed session: everything above at once, which is what the global budget is for
traces.push({ name: 'mixed (all at once)', procs: traces.flatMap((t) => t.procs.map((p) => ({ ...p, name: t.name + '/' + p.name }))) });

const policies = ['none', 'fixed', 'hysteresis', 'costbenefit', 'global', 'combined'];
const out = {};
for (const t of traces) {
  out[t.name] = {};
  for (const name of policies) out[t.name][name] = run(t, P[name]);
}
// the lifetime rule on its own: the combined policy with and without it
for (const t of traces) {
  const keep = { ...COMBINED };
  COMBINED.minAge = 0; COMBINED.quietGrow = 0;
  out[t.name]['combined-no-lifetime'] = run(t, P.combined);
  Object.assign(COMBINED, keep);
}
if (args.includes('--json')) console.log(JSON.stringify({ pause: opt('pause', 'cold'), combined: COMBINED, out }, null, 1));
else {
  console.log(`pause model: ${opt('pause', 'cold')}; combined: ${JSON.stringify(COMBINED)}`);
  console.log('trace / policy'.padEnd(44) + 'moves wasted returned(MiB) pause total/max(ms) saved(MiB*s) peak(MiB)');
  for (const [tn, r] of Object.entries(out)) {
    for (const [pn, v] of Object.entries(r)) console.log(`${(tn + ' / ' + pn).padEnd(44)}${String(v.moves).padStart(5)}${String(v.wasted).padStart(7)}${String(v.returnedMiB).padStart(14)}${(v.totalPauseMs + '/' + v.maxPauseMs).padStart(20)}${String(v.savedMiBs).padStart(13)}${String(v.peakTotalMiB).padStart(10)}`);
  }
}
