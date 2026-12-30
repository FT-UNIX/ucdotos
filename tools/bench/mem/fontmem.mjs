// SPDX-License-Identifier: GPL-2.0-or-later
// Three terminals in Chromium, one showing 240 fallback symbols: every process's wasm memory.
//   node tools/browser.mjs --build=B [--query='scale=1&cmdline=ucos.font%3Dwhole'] --script=THIS
// SYMS=file with the symbols (default build-font/sym240.txt next to the build). Prints [fontmem].
import fs from 'node:fs';
export default async (t) => {
  await t.sleep(5000);
  for (let i = 0; i < 2; i++) { await t.tap('Enter', { alt: true }); await t.sleep(1800); }
  const b64 = fs.readFileSync(process.env.SYMS).toString('base64');
  const r = await t.eval(`(async () => { const b = Uint8Array.from(atob('${b64}'), (c) => c.charCodeAt(0)); return await window.ucos.importFile('/tmp/sym.txt', new Blob([b])); })()`);
  if (r !== 0) throw new Error('import: ' + r);
  await t.type('cat /tmp/sym.txt\n'); await t.sleep(2500);
  const m = await t.eval(`(() => { const o = []; for (const [pid, P] of window.ucos.procs) if (P.inst) o.push([pid, (P.mem || P.inst.exports.memory).buffer.byteLength]); return o; })()`);
  const sum = m.reduce((s, [, b]) => s + b, 0);
  console.error(`[fontmem] ${m.length} processes ${sum} bytes; largest ${m.map(([, b]) => b).sort((a, b) => b - a).slice(0, 5).join(' ')}`);
  await t.shot('fontmem');
};
