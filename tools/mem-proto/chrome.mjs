// SPDX-License-Identifier: GPL-2.0-or-later
// Memory research harness: run one experiment from tools/mem-proto/exp.mjs inside headless
// Chromium and print its JSON result. The same experiments run under Node with node.mjs.
//
//   node tools/mem-proto/chrome.mjs EXPERIMENT [ARGS-JSON] [--js-flags='...'] [--chrome-flags='--a --b'] [--chromium=chromium]
//
// The page can call `await gc()` (a forced collection through the DevTools protocol,
// HeapProfiler.collectGarbage) and `await pss()` (Chromium's proportional set size in KiB,
// summed over every process of this Chromium: browser, renderer, GPU, utility; read from
// /proc/PID/smaps_rollup). Both are bridged with Runtime.addBinding. Nothing else is exposed.
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import http from 'node:http';
import { spawn } from 'node:child_process';

const dir = path.dirname(new URL(import.meta.url).pathname);
const args = process.argv.slice(2);
const opt = (n, d) => { const a = args.find((x) => x.startsWith(`--${n}=`)); return a ? a.slice(n.length + 3) : d; };
const pos = args.filter((a) => !a.startsWith('--'));
const exp = pos[0];
const expArgs = pos[1] || '{}';

const types = { '.html': 'text/html', '.mjs': 'text/javascript', '.wasm': 'application/wasm' };
const server = http.createServer((req, res) => {
  const name = decodeURIComponent(new URL(req.url, 'http://x').pathname);
  if (name === '/') { res.writeHead(200, { 'content-type': 'text/html' }); res.end('<!doctype html><title>mem</title>'); return; }
  const file = path.join(dir, name);
  if (!file.startsWith(dir) || !fs.existsSync(file)) { res.writeHead(404); res.end(); return; }
  res.writeHead(200, { 'content-type': types[path.extname(file)] || 'application/octet-stream', 'cache-control': 'no-store' });
  fs.createReadStream(file).pipe(res);
});
await new Promise((r) => server.listen(0, '127.0.0.1', r));
const url = `http://127.0.0.1:${server.address().port}/`;

// One reused profile on the real disk (/tmp is a RAM disk on the development laptop).
const profile = path.join(dir, '../../build-scratch/chrome-profile');
fs.mkdirSync(profile, { recursive: true });
const flags = ['--headless=new', '--remote-debugging-port=0', `--user-data-dir=${profile}`, '--no-first-run', '--disable-gpu', 'about:blank'];
if (opt('js-flags', '')) flags.unshift(`--js-flags=${opt('js-flags', '')}`);
for (const f of opt('chrome-flags', '').split(' ').filter(Boolean)) flags.unshift(f);
const chrome = spawn(opt('chromium', process.env.CHROMIUM || 'chromium'), flags, { stdio: ['ignore', 'ignore', 'pipe'] });
const kill = () => { try { chrome.kill('SIGKILL'); } catch { /* gone */ } };
setTimeout(() => { console.error('[chrome.mjs] 60 s limit reached'); kill(); process.exit(3); }, 60000).unref();
const wsUrl = await new Promise((resolve, reject) => {
  let err = '';
  chrome.stderr.on('data', (d) => { err += d; const m = err.match(/DevTools listening on (ws:\/\/\S+)/); if (m) resolve(m[1]); });
  chrome.on('exit', (c) => reject(new Error('chromium exited (' + c + ')\n' + err)));
});

// Every process in this Chromium's tree (by walking /proc parent links).
function tree(root) {
  const kids = new Map();
  for (const p of fs.readdirSync('/proc')) {
    if (!/^\d+$/.test(p)) continue;
    try {
      const st = fs.readFileSync(`/proc/${p}/stat`, 'utf8');
      const ppid = Number(st.slice(st.lastIndexOf(')') + 2).split(' ')[1]);
      if (!kids.has(ppid)) kids.set(ppid, []);
      kids.get(ppid).push(Number(p));
    } catch { /* exited */ }
  }
  const out = [root];
  for (let i = 0; i < out.length; i++) for (const c of kids.get(out[i]) || []) out.push(c);
  return out;
}
function pssKiB() {
  let sum = 0;
  for (const p of tree(chrome.pid)) {
    try { const m = fs.readFileSync(`/proc/${p}/smaps_rollup`, 'utf8').match(/^Pss:\s+(\d+)/m); if (m) sum += Number(m[1]); } catch { /* exited */ }
  }
  return sum;
}

const ws = new WebSocket(wsUrl);
await new Promise((r, j) => { ws.onopen = r; ws.onerror = j; });
let nextId = 1, sessionId;
const pending = new Map();
const send = (method, params = {}) => new Promise((resolve, reject) => {
  const id = nextId++;
  pending.set(id, { resolve, reject });
  ws.send(JSON.stringify({ id, method, params, ...(sessionId ? { sessionId } : {}) }));
});
ws.onmessage = async (m) => {
  const msg = JSON.parse(m.data);
  if (msg.id && pending.has(msg.id)) {
    const { resolve, reject } = pending.get(msg.id);
    pending.delete(msg.id);
    msg.error ? reject(new Error(msg.error.message)) : resolve(msg.result);
  } else if (msg.method === 'Runtime.consoleAPICalled') {
    console.error('[page] ' + msg.params.args.map((a) => a.value ?? a.description ?? '').join(' '));
  } else if (msg.method === 'Runtime.bindingCalled') {
    const { name, payload } = msg.params;
    let value = null;
    if (name === '__gc') { const t = performance.now(); await send('HeapProfiler.collectGarbage'); value = performance.now() - t; }
    if (name === '__pss') value = pssKiB();
    send('Runtime.evaluate', { expression: `__reply(${JSON.stringify(payload)}, ${JSON.stringify(value)})` });
  }
};
const { targetId } = await send('Target.createTarget', { url: 'about:blank' });
sessionId = (await send('Target.attachToTarget', { targetId, flatten: true })).sessionId;
await send('Runtime.enable');
await send('HeapProfiler.enable');
await send('Runtime.addBinding', { name: '__gc' });
await send('Runtime.addBinding', { name: '__pss' });
await send('Page.enable');
await send('Page.navigate', { url });
await new Promise((r) => setTimeout(r, 500));
const setup = `
  window.__waits = new Map(); let __n = 0;
  window.__reply = (id, v) => { const f = __waits.get(id); __waits.delete(id); f(v); };
  const call = (b) => new Promise((r) => { const id = String(++__n); __waits.set(id, r); b(id); });
  window.gc = () => call(__gc); window.pss = () => call(__pss);
  0`;
await send('Runtime.evaluate', { expression: setup });
const expression = `import('${url}exp.mjs').then((m) => m.run(${JSON.stringify(exp)}, ${expArgs}, { gc, pss, env: 'chromium' })).then((r) => JSON.stringify(r))`;
let code = 0;
try {
  const r = await send('Runtime.evaluate', { expression, awaitPromise: true, returnByValue: true });
  if (r.exceptionDetails) throw new Error(r.exceptionDetails.exception?.description || r.exceptionDetails.text);
  console.log(r.result.value);
} catch (e) { console.error('[chrome.mjs] ' + (e.stack || e)); code = 1; }
kill();
server.close();
process.exit(code);
