// SPDX-License-Identifier: GPL-2.0-or-later
// A minimal headless Chromium driver over the DevTools protocol, for the network study
// (docs/NETWORK-ACCESS.md). Same approach as tools/browser.mjs, without the build and
// the keyboard: open one page, evaluate JavaScript in it, collect console and network
// log lines (the browser explains CORS and mixed-content refusals only there).
//
//   const b = await openBrowser();  await b.go(url);  await b.eval('1+1');  b.log;  await b.close();
import fs from 'node:fs';
import path from 'node:path';
import { spawn } from 'node:child_process';

export async function openBrowser({ chromium = process.env.CHROMIUM || 'chromium', extraArgs = [] } = {}) {
  // One reused profile outside /tmp (the shared tmpfs fills up), with the disk cache off.
  const profile = process.env.NET_PROTO_PROFILE || new URL('../../build-net/chromium-profile', import.meta.url).pathname;
  fs.mkdirSync(profile, { recursive: true });
  const tmp = path.join(path.dirname(profile), 'tmp');
  fs.mkdirSync(tmp, { recursive: true });
  const chrome = spawn(chromium, ['--headless=new', '--remote-debugging-port=0', `--user-data-dir=${profile}`,
    '--no-first-run', '--disable-gpu', '--disable-extensions', '--disk-cache-size=1', '--media-cache-size=1', ...extraArgs, 'about:blank'], { stdio: ['ignore', 'ignore', 'pipe'], env: { ...process.env, TMPDIR: tmp } });
  const wsUrl = await new Promise((resolve, reject) => {
    let err = '';
    chrome.stderr.on('data', (d) => { err += d; const m = err.match(/DevTools listening on (ws:\/\/\S+)/); if (m) resolve(m[1]); });
    chrome.on('exit', (c) => reject(new Error('chromium exited early (' + c + ')\n' + err)));
    setTimeout(() => reject(new Error('chromium did not start\n' + err)), 20000);
  });
  const ws = new WebSocket(wsUrl);
  await new Promise((r, j) => { ws.onopen = r; ws.onerror = j; });
  let nextId = 1, sessionId = null, log = [];
  const pending = new Map(), waiters = [];
  ws.onmessage = (m) => {
    const msg = JSON.parse(m.data);
    if (msg.id && pending.has(msg.id)) {
      const { resolve, reject } = pending.get(msg.id);
      pending.delete(msg.id);
      msg.error ? reject(new Error(msg.error.message)) : resolve(msg.result);
      return;
    }
    if (msg.method === 'Runtime.consoleAPICalled') log.push('[console] ' + msg.params.args.map((a) => a.value ?? a.description ?? '').join(' '));
    else if (msg.method === 'Runtime.exceptionThrown') log.push('[exception] ' + (msg.params.exceptionDetails.exception?.description || msg.params.exceptionDetails.text));
    else if (msg.method === 'Log.entryAdded') log.push(`[${msg.params.entry.source}] ${msg.params.entry.text}`);
    for (const w of waiters.splice(0)) w(msg);
  };
  const send = (method, params = {}) => new Promise((resolve, reject) => {
    const id = nextId++;
    pending.set(id, { resolve, reject });
    ws.send(JSON.stringify({ id, method, params, ...(sessionId ? { sessionId } : {}) }));
  });
  const { targetId } = await send('Target.createTarget', { url: 'about:blank' });
  sessionId = (await send('Target.attachToTarget', { targetId, flatten: true })).sessionId;
  await send('Page.enable');
  await send('Runtime.enable');
  await send('Log.enable');
  const b = {
    send,
    get log() { return log; },
    clearLog() { const l = log; log = []; return l; },
    async go(url, settleMs = 300) {
      const loaded = new Promise((r) => { const f = (msg) => { if (msg.method === 'Page.loadEventFired') r(); else waiters.push(f); }; waiters.push(f); });
      await send('Page.navigate', { url });
      await Promise.race([loaded, new Promise((r) => setTimeout(r, 15000))]);
      await new Promise((r) => setTimeout(r, settleMs));
    },
    async eval(expression, timeoutMs = 60000) {
      const r = await Promise.race([send('Runtime.evaluate', { expression, returnByValue: true, awaitPromise: true }),
        new Promise((_, j) => setTimeout(() => j(new Error('eval timeout')), timeoutMs))]);
      if (r.exceptionDetails) throw new Error(r.exceptionDetails.exception?.description || r.exceptionDetails.text);
      return r.result.value;
    },
    async version() { return (await send('Browser.getVersion').catch(() => null)) || null; },
    async close() { try { ws.close(); } catch {} chrome.kill(); await new Promise((r) => setTimeout(r, 200)); },
  };
  return b;
}
