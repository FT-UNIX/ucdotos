// SPDX-License-Identifier: GPL-2.0-or-later
// Dump the V8 flags of two engines and print the ones whose value differs.
// V8 prints every flag with its current value when given --help. Node takes --v8-options;
// Chromium takes --js-flags=--help and prints once per process that starts V8.
//
//   TMPDIR=$PWD/build-tmp node tools/bench/engines/flags.mjs [--out=build-tmp] [--match=REGEX] [--all]
//                         [--a='node'] [--b='chromium']
//
// --a and --b name the two sides: "node", "chromium", or the path of an Electron binary
// (run with ELECTRON_RUN_AS_NODE=1). Without --all only flags matching --match are shown
// (default: the ones that can touch WebAssembly speed).
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawnSync } from 'node:child_process';

const args = process.argv.slice(2);
const opt = (n, d) => { const a = args.find((x) => x.startsWith(`--${n}=`)); return a ? a.slice(n.length + 3) : d; };
const out = path.resolve(opt('out', os.tmpdir()));
const match = new RegExp(opt('match', 'wasm|liftoff|tier|turbo|sandbox|trap|stack|inlin|jspi|protect|pku|spectre|mitigat|lazy|sparkplug|maglev|budget|osr|deopt|bounds|shadow|cet|code-pointer|short-builtin|pointer|cage'), 'i');

function dump(side) {
  let text;
  if (side === 'node') text = spawnSync('node', ['--v8-options'], { encoding: 'utf8', maxBuffer: 1 << 26 }).stdout;
  else if (side === 'chromium') {
    const profile = fs.mkdtempSync(path.join(out, 'flags-profile-'));
    const r = spawnSync(process.env.CHROMIUM || 'chromium', ['--headless=new', `--user-data-dir=${profile}`, '--no-first-run', '--disable-gpu', '--js-flags=--help', '--dump-dom', 'about:blank'],
      { encoding: 'utf8', maxBuffer: 1 << 26, timeout: 20000 });
    text = r.stdout || '';
    const first = text.indexOf('Options:'), second = text.indexOf('Options:', first + 8);
    text = text.slice(first, second < 0 ? undefined : second);   // one copy
  } else text = spawnSync(side, ['--v8-options'], { encoding: 'utf8', maxBuffer: 1 << 26, env: { ...process.env, ELECTRON_RUN_AS_NODE: '1' } }).stdout;
  fs.writeFileSync(path.join(out, `v8-options-${path.basename(side)}.txt`), text);
  const flags = new Map();
  const lines = text.split('\n');
  for (let i = 0; i < lines.length - 1; i++) {
    const m = lines[i].match(/^ {2}--([a-z0-9-]+) \((.*)\)?$/), d = lines[i + 1].match(/^\s+type: (\S+)\s+default: (.*)$/);
    if (m && d) flags.set(m[1], { type: d[1], value: d[2].trim(), help: m[2] });
  }
  return flags;
}

const an = opt('a', 'node'), bn = opt('b', 'chromium');
const A = dump(an), B = dump(bn);
console.log(`${an}: ${A.size} flags; ${bn}: ${B.size} flags`);
const show = (n) => args.includes('--all') || match.test(n);
console.log(`\nSame flag, different value (${an} | ${bn}):`);
for (const [n, a] of A) { const b = B.get(n); if (b && b.value !== a.value && show(n)) console.log(`  --${n}: ${a.value} | ${b.value}`); }
console.log(`\nOnly in ${an}:`);
for (const [n, a] of A) if (!B.has(n) && show(n)) console.log(`  --${n}: ${a.value}`);
console.log(`\nOnly in ${bn}:`);
for (const [n, b] of B) if (!A.has(n) && show(n)) console.log(`  --${n}: ${b.value}`);
process.exit(0);
