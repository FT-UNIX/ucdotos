// SPDX-License-Identifier: GPL-2.0-or-later
// Run one experiment from tools/mem-proto/exp.mjs under Node and print its JSON result.
//   node --expose-gc tools/mem-proto/node.mjs EXPERIMENT [ARGS-JSON]
// gc() is Node's forced full collection; pss() is this process's RSS in KiB (Node has one process).
import { run } from './exp.mjs';
import fs from 'node:fs';
const [exp, a = '{}'] = process.argv.slice(2);
const rss = () => Number(fs.readFileSync('/proc/self/status', 'utf8').match(/^VmRSS:\s+(\d+)/m)[1]);
const gc = async () => { const t = performance.now(); if (globalThis.gc) globalThis.gc(); return performance.now() - t; };
setTimeout(() => { console.error('60 s limit'); process.exit(3); }, 60000).unref();
console.log(JSON.stringify(await run(exp, JSON.parse(a), { gc, pss: async () => rss(), env: 'node' })));
