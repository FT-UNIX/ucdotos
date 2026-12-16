// SPDX-License-Identifier: GPL-2.0-or-later
// Heap snapshot of the page after boot: every native backing store of 1 MiB or more, with the
// names on its first retaining path. node tools/browser.mjs --build=B --script=tools/bench/mem/snapbufs.mjs
export default async (t) => {
  await t.sleep(Number(process.env.WAIT || 8000));
  let chunks = [];
  t.on('HeapProfiler.addHeapSnapshotChunk', (p) => chunks.push(p.chunk));
  await t.send('HeapProfiler.collectGarbage', {});
  await t.send('HeapProfiler.takeHeapSnapshot', { reportProgress: false });
  const s = JSON.parse(chunks.join('')); chunks = null;
  const m = s.snapshot.meta, NF = m.node_fields.length, EF = m.edge_fields.length;
  const types = m.node_types[0], etypes = m.edge_types[0];
  const nT = m.node_fields.indexOf('type'), nN = m.node_fields.indexOf('name'), nS = m.node_fields.indexOf('self_size'), nE = m.node_fields.indexOf('edge_count');
  const eT = m.edge_fields.indexOf('type'), eN = m.edge_fields.indexOf('name_or_index'), eTo = m.edge_fields.indexOf('to_node');
  const N = s.nodes, E = s.edges, str = s.strings, count = N.length / NF;
  const firstEdge = new Uint32Array(count + 1);
  for (let i = 0, e = 0; i < count; i++) { firstEdge[i] = e; e += N[i * NF + nE] * EF; }
  firstEdge[count] = E.length;
  const parent = new Int32Array(count).fill(-1), pedge = new Int32Array(count).fill(-1);
  for (let i = 0; i < count; i++) for (let e = firstEdge[i]; e < firstEdge[i + 1]; e += EF) {
    const to = E[e + eTo] / NF; if (etypes[E[e + eT]] === 'weak') continue;
    if (parent[to] < 0) { parent[to] = i; pedge[to] = e; }
  }
  const name = (i) => `${types[N[i * NF + nT]]}:${str[N[i * NF + nN]]}`.slice(0, 50);
  const big = [];
  for (let i = 0; i < count; i++) if (N[i * NF + nS] >= 1 << 20) big.push(i);
  big.sort((a, b) => N[b * NF + nS] - N[a * NF + nS]);
  let total = 0;
  for (const i of big) {
    total += N[i * NF + nS];
    const path = []; let j = i;
    for (let k = 0; k < 8 && parent[j] >= 0; k++) { const e = pedge[j]; const en = etypes[E[e + eT]] === 'element' || etypes[E[e + eT]] === 'hidden' ? E[e + eN] : str[E[e + eN]]; path.push(`${en}<-${name(parent[j])}`); j = parent[j]; }
    console.error(`[snap] ${(N[i * NF + nS] / 1048576).toFixed(2)} MiB ${name(i)} ${path.join(' ')}`.slice(0, 600));
  }
  console.error(`[snap] ${big.length} objects of 1 MiB or more, ${(total / 1048576).toFixed(1)} MiB`);
};
