// SPDX-License-Identifier: GPL-2.0-or-later
// Count code patterns in WebAssembly object files, from `llvm-objdump -d -r`.
// Written to say how often the shapes our cc emits occur in real programs, and what
// each costs in bytes. It reads any wasm object, so clang's output can be counted too.
//
//   node tools/bench/cc/patterns.mjs [--per-file] FILE.o ...
//
// What is counted (per file and in total):
//   funcs, instrs, bytes        functions, instructions, bytes of instructions
//   frame funcs                 functions that start by reading __stack_pointer
//   typed if                    `if` with a result: cc emits one for every && || ?:
//     bool                      ... whose else arm is one `i32.const 0|1` (&& and ||)
//     bool then tested          ... followed at once by if, br_if or i32.eqz
//     bool, pure rhs            ... whose other arm has no call, store, load, set, divide
//     bool, rhs pure but loads  ... the same, loads allowed
//     cond (?:)                 the rest
//     cond, both arms pure      ... no call, store, load, set, divide in either arm, each <= ARM instrs
//     cond, pure but loads      ... the same, loads allowed
//   select                      select instructions
//   loads, redundant            loads; and those of an address (`local.get N` or a constant,
//                               plus the same offset) already loaded on every path here with
//                               no store, call or write to N in between (any store kills all)
//   set+get                     `local.set N` directly followed by `local.get N` (a tee saves 2 bytes)
//   const+index address         `i32.const SYMBOL` used as a base and then added: clang puts the
//                               symbol in the load or store offset instead
//   frame load/store            loads and stores straight off the frame pointer local
//   small fill/copy             memory.fill or memory.copy with a constant size <= 32
//   div/rem by const            integer divide or remainder by a constant
//   calls, to small static      direct calls; and those to a function of the same file whose
//                               body is <= SMALL bytes (what an inliner would look at first)
import { spawnSync } from 'node:child_process';

const args = process.argv.slice(2);
const perFile = args.includes('--per-file');
const files = args.filter((a) => !a.startsWith('--'));
const ARM = 6, SMALL = 40;
if (!files.length) { console.error('usage: patterns.mjs [--per-file] FILE.o ...'); process.exit(2); }

function parse(file) {
  const r = spawnSync('llvm-objdump', ['-d', '-r', file], { encoding: 'utf8', maxBuffer: 1 << 28 });
  if (r.status !== 0) throw new Error(r.stderr);
  const funcs = [];
  let cur = null;
  for (const line of r.stdout.split('\n')) {
    let m;
    if ((m = line.match(/^[0-9a-f]+ <(.+)>:$/))) { cur = { name: m[1], ins: [] }; if (m[1] !== 'CODE') funcs.push(cur); continue; }
    if (!cur) continue;
    if ((m = line.match(/^\s+[0-9a-f]+:\s+(R_WASM_\w+)\s+(\S+)/))) { const p = cur.ins[cur.ins.length - 1]; if (p) { p.rtype = m[1]; p.rsym = m[2]; } continue; }
    if ((m = line.match(/^\s+[0-9a-f]+:((?: [0-9a-f]{2})+)\s*\t([\w.]+)\s*(?:\t\s*([^#]*?))?\s*(?:#.*)?$/))) {
      cur.ins.push({ op: m[2], arg: (m[3] || '').trim(), n: m[1].trim().split(' ').length });
    }
  }
  return funcs;
}

const isLoad = (op) => /\.load/.test(op);
const isStore = (op) => /\.store/.test(op);
const isDiv = (op) => /^i(32|64)\.(div|rem)_[su]$/.test(op);
const impure = (i, loadsOk) => i.op === 'call' || i.op === 'call_indirect' || isStore(i.op) || (!loadsOk && isLoad(i.op)) || i.op === 'local.set' ||
  i.op === 'local.tee' || i.op === 'global.set' || isDiv(i.op) || /^memory\./.test(i.op) || i.op === 'unreachable' || i.op === 'return' || i.op === 'br' ||
  i.op === 'br_if' || i.op === 'br_table' || i.op === 'if' || i.op === 'block' || i.op === 'loop';

function count(funcs) {
  const c = { funcs: funcs.length, instrs: 0, bytes: 0, frame: 0, tif: 0, bool: 0, boolTested: 0, boolPure: 0, boolPureLoads: 0, cond: 0, condPure: 0, condPureLoads: 0,
    select: 0, loads: 0, redundant: 0, setget: 0, constIndex: 0, frameLS: 0, loadsStores: 0, smallFill: 0, divConst: 0, calls: 0, callsSmall: 0, smallFuncs: 0 };
  const size = new Map();
  for (const f of funcs) size.set(f.name, f.ins.reduce((s, i) => s + i.n, 0));
  for (const [, s] of size) if (s <= SMALL) c.smallFuncs++;
  for (const f of funcs) {
    const I = f.ins;
    c.instrs += I.length;
    c.bytes += size.get(f.name);
    let fp = -1;
    if (I[0]?.op === 'global.get') {
      c.frame++;
      for (let k = 1; k < 5 && k < I.length; k++) if (I[k].op === 'local.tee' || I[k].op === 'local.set') { fp = I[k].arg; break; }
    }
    // structured walk: typed ifs and their arms
    const stack = [];
    // load availability: array of scopes, each a Set of keys; a kill removes from every scope
    let scopes = [new Set()];
    const killAll = () => { for (const s of scopes) s.clear(); };
    const killBase = (b) => { for (const s of scopes) for (const k of [...s]) if (k.startsWith(b + '|')) s.delete(k); };
    const avail = (k) => scopes.some((s) => s.has(k));
    for (let k = 0; k < I.length; k++) {
      const i = I[k], p = I[k - 1], n = I[k + 1];
      if (i.op === 'select' || i.op.endsWith('.select')) c.select++;
      if (i.op === 'call') { c.calls++; if (i.rsym && size.has(i.rsym.replace(/\+0$/, '')) && size.get(i.rsym.replace(/\+0$/, '')) <= SMALL) c.callsSmall++; }
      if (isDiv(i.op) && p && /^i(32|64)\.const$/.test(p.op)) c.divConst++;
      if ((i.op === 'memory.fill' || i.op === 'memory.copy') && p?.op === 'i32.const' && Number(p.arg) <= 32) c.smallFill++;
      if (i.op === 'local.set' && n?.op === 'local.get' && n.arg === i.arg) c.setget++;
      if (i.op === 'i32.add' && k >= 2) {
        // i32.const SYM ; <index> ; i32.add   (index: local.get, or local.get const shl/mul)
        for (const back of [2, 4]) { const b = I[k - back]; if (b?.op === 'i32.const' && b.rtype?.includes('MEMORY_ADDR') && (back === 2 || /shl|mul/.test(I[k - 1].op))) { c.constIndex++; break; } }
      }
      if (isLoad(i.op) || isStore(i.op)) {
        c.loadsStores++;
        const base = isLoad(i.op) ? p : null;
        if (fp >= 0 && ((isLoad(i.op) && p?.op === 'local.get' && p.arg === fp))) c.frameLS++;
      }
      if (isLoad(i.op)) {
        c.loads++;
        let key = null;
        if (p?.op === 'local.get') key = `L${p.arg}|${i.op}|${i.arg}`;
        else if (p?.op === 'i32.const') key = `C${p.rsym || p.arg}|${i.op}|${i.arg}`;
        if (key) { if (avail(key)) c.redundant++; else scopes[scopes.length - 1].add(key); }
      } else if (isStore(i.op) || i.op === 'call' || i.op === 'call_indirect' || /^memory\./.test(i.op)) killAll();
      else if (i.op === 'local.set' || i.op === 'local.tee') killBase('L' + i.arg);
      if (i.op === 'block' || i.op === 'loop' || i.op === 'if') {
        const typed = i.op === 'if' && /^(i32|i64|f32|f64)$/.test(i.arg);
        stack.push({ op: i.op, typed, start: k, els: -1 });
        if (i.op === 'loop') { killAll(); scopes.push(new Set()); } else scopes.push(new Set());
      } else if (i.op === 'else') {
        const t = stack[stack.length - 1];
        if (t) t.els = k;
        scopes.pop(); scopes.push(new Set());
      } else if (i.op === 'end' && stack.length) {
        const t = stack.pop();
        scopes.pop();
        if (t.typed) {
          c.tif++;
          const thenArm = I.slice(t.start + 1, t.els), elseArm = I.slice(t.els + 1, k);
          const isBool = elseArm.length === 1 && elseArm[0].op === 'i32.const' && (elseArm[0].arg === '0' || elseArm[0].arg === '1');
          if (isBool) {
            c.bool++;
            if (n && (n.op === 'if' || n.op === 'br_if' || n.op === 'i32.eqz')) c.boolTested++;
            if (thenArm.length <= 2 * ARM && !thenArm.some((x) => impure(x, false))) c.boolPure++;
            else if (thenArm.length <= 2 * ARM && !thenArm.some((x) => impure(x, true))) c.boolPureLoads++;
          } else {
            c.cond++;
            const ok = (lo) => thenArm.length <= ARM && elseArm.length <= ARM && !thenArm.some((x) => impure(x, lo)) && !elseArm.some((x) => impure(x, lo));
            if (ok(false)) c.condPure++;
            else if (ok(true)) c.condPureLoads++;
          }
        }
      }
    }
  }
  return c;
}

const rows = [
  ['funcs', 'functions'], ['instrs', 'instructions'], ['bytes', 'bytes of instructions'], ['frame', 'functions with a frame'],
  ['tif', 'typed if (&& || ?: as values)'], ['bool', '  && or ||'], ['boolTested', '    tested at once (if, br_if, eqz)'], ['boolPure', '    rhs pure, no loads'],
  ['boolPureLoads', '    rhs pure but for loads'], ['cond', '  ?:'], ['condPure', '    both arms pure, no loads'], ['condPureLoads', '    pure but for loads'],
  ['select', 'select'], ['loads', 'loads'], ['redundant', '  redundant (same address, no store between)'], ['setget', 'local.set N; local.get N'],
  ['constIndex', 'const symbol + index, then add'], ['loadsStores', 'loads and stores'], ['frameLS', '  loads straight off the frame pointer'],
  ['smallFill', 'memory.fill/copy, constant size <= 32'], ['divConst', 'divide or remainder by a constant'], ['calls', 'direct calls'],
  ['callsSmall', `  to a function of the file <= ${SMALL} bytes`], ['smallFuncs', `functions <= ${SMALL} bytes`],
];
const total = {};
const per = [];
for (const f of files) {
  const c = count(parse(f));
  per.push([f, c]);
  for (const k in c) total[k] = (total[k] || 0) + c[k];
}
const show = (name, c) => {
  console.log(`== ${name}`);
  for (const [k, label] of rows) console.log(`${label.padEnd(46)} ${String(c[k]).padStart(8)}  ${(1000 * c[k] / c.instrs).toFixed(1).padStart(6)} per 1000 instrs`);
};
if (perFile) for (const [f, c] of per) show(f, c);
show(`total of ${files.length} file(s)`, total);
