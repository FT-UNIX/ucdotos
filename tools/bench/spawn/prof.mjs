// SPDX-License-Identifier: GPL-2.0-or-later
// Sum a V8 .cpuprofile by function (self time), in microseconds per spawn.
//   node prof.mjs FILE.cpuprofile SPAWNS [TOP]
import fs from 'node:fs';
const p = JSON.parse(fs.readFileSync(process.argv[2], 'utf8')), spawns = Number(process.argv[3]), top = Number(process.argv[4] || 40);
const byId = new Map(p.nodes.map((n) => [n.id, n]));
const self = new Map();
let total = 0;
for (let i = 0; i < p.samples.length; i++) {
  const n = byId.get(p.samples[i]), dt = p.timeDeltas[i];
  const f = n.callFrame, name = `${f.functionName || '(anonymous)'}${f.url.includes('wasm') ? ' [wasm]' : f.url ? ' [' + f.url.split('/').pop() + ':' + f.lineNumber + ']' : ''}`;
  self.set(name, (self.get(name) || 0) + dt); total += dt;
}
console.log(`total ${(total / spawns).toFixed(1)} us per spawn over ${spawns} spawns (${(total / 1e6).toFixed(2)} s sampled)`);
for (const [name, t] of [...self.entries()].sort((a, b) => b[1] - a[1]).slice(0, top)) console.log(`${(t / spawns).toFixed(2).padStart(8)}  ${name}`);
