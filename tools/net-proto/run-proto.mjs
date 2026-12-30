// SPDX-License-Identifier: GPL-2.0-or-later
// Network study prototype runner (docs/NETWORK-ACCESS.md). One command starts everything on
// 127.0.0.1, runs UC.OS in headless Chromium with the network extension, types the given
// commands into its shell, prints what the OS printed, and stops everything again.
//
//   make B=build-NAME PROGS="sh echo cat ls" dist && make -f tools/net-proto/proto.mk B=build-NAME
//   node tools/net-proto/run-proto.mjs --build=build-NAME --cmd='netproto fetch http://127.0.0.1:{WEB}/blob/1024' [--cmd=...]
//        [--no-relay] [--relay-private] [--timeout=55000]
//
// What it starts:
//   WEB    a static server for <build>/net/dist and /blob/N (N deterministic bytes, with CORS *)
//   PLAIN  a plain HTTP/1.1 server with the same /blob/N, for raw TCP through the relay
//   RELAY  tools/net-proto/relay.mjs (private destinations refused unless --relay-private)
//   PROXY  tools/net-proto/mirror-proxy.mjs (allow-listed, read-only, adds CORS)
// {WEB}, {PLAIN}, {RELAY} and {PROXY} in a command are replaced by the port numbers.
// The expected hash of /blob/N is printed so the OS's result can be checked.
import fs from 'node:fs';
import path from 'node:path';
import http from 'node:http';
import { openBrowser } from './cdp.mjs';
import { startRelay } from './relay.mjs';
import { startMirrorProxy } from './mirror-proxy.mjs';

const root = new URL('../..', import.meta.url).pathname;
const args = process.argv.slice(2);
const opt = (n, d) => { const a = args.find((x) => x.startsWith(`--${n}=`)); return a ? a.slice(n.length + 3) : d; };
const cmds = args.filter((x) => x.startsWith('--cmd=')).map((x) => x.slice(6));
const dist = path.join(root, opt('build', 'build'), 'net', 'dist');
if (!fs.existsSync(path.join(dist, 'net-proto', 'test.html'))) { console.error(`no ${dist}: run the two make commands in this file's header`); process.exit(2); }

const blobs = new Map();
const blob = (n) => { if (!blobs.has(n)) { const b = Buffer.alloc(n); for (let i = 0; i < n; i++) b[i] = (i * 7 + (i >> 9)) & 255; blobs.set(n, b); } return blobs.get(n); };
const hash = (b) => { let s = 0; for (const x of b) s = (Math.imul(s, 31) + x) >>> 0; return s.toString(16).padStart(8, '0'); };
const types = { '.html': 'text/html', '.mjs': 'text/javascript', '.wasm': 'application/wasm', '.tar': 'application/x-tar' };
const serveBlob = (q, s, extra) => {
  const n = Math.min(Number(q.url.slice(6)) || 0, 64 << 20);
  s.writeHead(200, { 'content-type': 'application/octet-stream', 'content-length': n, 'cache-control': 'no-store', ...extra });
  s.end(blob(n));
};
const web = http.createServer((q, s) => {
  if (q.url.startsWith('/blob/')) return serveBlob(q, s, { 'access-control-allow-origin': '*' });
  const name = decodeURIComponent(new URL(q.url, 'http://x').pathname);
  const file = path.join(dist, name);
  if (!file.startsWith(dist) || !fs.existsSync(file) || fs.statSync(file).isDirectory()) { s.writeHead(404); s.end(); return; }
  s.writeHead(200, { 'content-type': types[path.extname(file)] || 'application/octet-stream', 'cache-control': 'no-store' });
  fs.createReadStream(file).pipe(s);
});
const plain = http.createServer((q, s) => q.url.startsWith('/blob/') ? serveBlob(q, s, {}) : (s.writeHead(404), s.end()));
await new Promise((r) => web.listen(0, '127.0.0.1', r));
await new Promise((r) => plain.listen(0, '127.0.0.1', r));
const relay = args.includes('--no-relay') ? null : await startRelay({ port: 0, allowPrivate: args.includes('--relay-private'), quiet: true });
const mirror = await startMirrorProxy({ port: 0, quiet: true });
const ports = { WEB: web.address().port, PLAIN: plain.address().port, RELAY: relay ? relay.port : 0, PROXY: mirror.port };
const sub = (s) => s.replace(/\{(WEB|PLAIN|RELAY|PROXY)\}/g, (_, k) => ports[k]);
for (const c of cmds) { const m = c.match(/\/blob\/(\d+)/); if (m) console.log(`[run] expected hash of /blob/${m[1]}: ${hash(blob(Number(m[1])))}`); }

const q = new URLSearchParams({ cmds: cmds.map(sub).join('\n') });
if (relay) q.set('relay', `ws://127.0.0.1:${relay.port}/`);
const b = await openBrowser();
const t0 = Date.now(), limit = Number(opt('timeout', 55000));
await b.go(`http://127.0.0.1:${ports.WEB}/net-proto/test.html?${q}`, 0);
let printed = 0, done = false;
while (!done && Date.now() - t0 < limit) {
  await new Promise((r) => setTimeout(r, 200));
  const log = b.log;
  for (; printed < log.length; printed++) {
    const l = log[printed].replace(/^\[console\] /, '');
    if (l.startsWith('[network] Failed to load resource')) continue;
    console.log(l);
    if (l.startsWith('[done]')) done = true;
  }
}
if (!done) console.log(`[run] timeout after ${limit} ms`);
if (relay) console.log(`[run] relay stats ${JSON.stringify(relay.stats)}`);
await b.close();
if (relay) await relay.close();
console.log(`[run] mirror-proxy stats ${JSON.stringify(mirror.stats)}`);
await mirror.close();
web.close(); plain.close(); web.closeAllConnections?.(); plain.closeAllConnections?.();
process.exit(done ? 0 : 1);
