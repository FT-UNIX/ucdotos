// SPDX-License-Identifier: GPL-2.0-or-later
// Count the system calls every process makes, by number, without changing the system: loaded
// with `node --import`, it wraps the kernel entry that each per-process trampoline imports
// (k.sys) in a counting function. One record per process lifetime (a pid is reused).
//   node --import ./syscount.mjs TREE/tools/run.mjs --build=B --init=/bin/init --args="..."
// Prints, at exit, how many lifetimes there were and the call histogram of the commonest
// kinds of lifetime (same calls, same counts), most frequent first. Measuring only: the
// wrapper makes every call slower, so nothing here is a timing.
const lives = [];
const wrap = (imports) => {
  if (!imports || !imports.k || typeof imports.k.sys !== 'function' || !imports.p || imports.p.pid === undefined) return imports;
  const pid = imports.p.pid, orig = imports.k.sys, rec = { pid, n: {} };
  lives.push(rec);
  return { ...imports, k: { ...imports.k, sys: (p, nr, a, b, c, d, e, f) => { rec.n[nr] = (rec.n[nr] || 0) + 1; return orig(p, nr, a, b, c, d, e, f); } } };
};
const oi = WebAssembly.instantiate, OI = WebAssembly.Instance;
WebAssembly.instantiate = function (m, imports) { return oi.call(WebAssembly, m, wrap(imports)); };
WebAssembly.Instance = new Proxy(OI, { construct(t, [m, imports]) { return new t(m, wrap(imports)); } });
process.on('exit', () => {
  const kinds = new Map();
  for (const r of lives) {
    const key = Object.keys(r.n).map(Number).sort((x, y) => x - y).map((k) => `${k}x${r.n[k]}`).join(' ');
    const e = kinds.get(key) || { count: 0, pids: new Set() };
    e.count++; e.pids.add(r.pid); kinds.set(key, e);
  }
  const out = [...kinds.entries()].sort((a, b) => b[1].count - a[1].count).slice(0, 4);
  process.stderr.write(`\n[syscount] ${lives.length} process lifetimes\n`);
  for (const [key, e] of out) {
    const total = key.split(' ').filter(Boolean).reduce((s, x) => s + Number(x.split('x')[1]), 0);
    process.stderr.write(`[syscount] ${e.count} lifetimes, ${total} calls each (nr x count): ${key || '(none)'}\n`);
  }
});
