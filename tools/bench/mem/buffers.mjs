// SPDX-License-Identifier: GPL-2.0-or-later
// Every ArrayBuffer alive in the page after boot (after a forced collection), largest first.
// wasm memories show up as their buffers. node tools/browser.mjs --build=B --script=tools/bench/mem/buffers.mjs
export default async (t) => {
  await t.sleep(Number(process.env.WAIT || 8000));
  await t.send('HeapProfiler.collectGarbage', {});
  const list = async (name, f) => {
    const proto = await t.send('Runtime.evaluate', { expression: `${name}.prototype` });
    const all = await t.send('Runtime.queryObjects', { prototypeObjectId: proto.result.objectId });
    const r = await t.send('Runtime.callFunctionOn', { objectId: all.objects.objectId, returnByValue: true, functionDeclaration: `function () { return this.map(${f}).sort((a, b) => b - a); }` });
    if (process.env.DEBUG) console.error(JSON.stringify([proto, all, r]).slice(0, 600));
    return r.result.value || [];
  };
  const v = await list('ArrayBuffer', '(b) => b.byteLength'), sum = v.reduce((a, b) => a + b, 0);
  const u = await list('Uint8Array', '(b) => b.byteLength');
  console.error(`[buf] Uint8Array views: ${u.length}, largest ${u.slice(0, 8).map((b) => (b / 1048576).toFixed(2)).join(' ')} MiB`);
  const procs = await t.eval('(() => { let n = 0, s = 0; for (const [, P] of window.ucos.procs) if (P.inst) { n++; s += P.inst.exports.memory.buffer.byteLength; } return [n, s, window.ucos.k.memory.buffer.byteLength]; })()');
  console.error(`[buf] ${v.length} ArrayBuffers, ${(sum / 1048576).toFixed(1)} MiB in all; live processes ${procs[0]} with ${(procs[1] / 1048576).toFixed(1)} MiB, kernel ${(procs[2] / 1048576).toFixed(1)} MiB`);
  console.error(`[buf] largest: ${v.slice(0, 16).map((b) => (b / 1048576).toFixed(2)).join(' ')} MiB`);
};
