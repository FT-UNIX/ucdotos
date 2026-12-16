// SPDX-License-Identifier: GPL-2.0-or-later
// A small driver for one headless Chromium, for the engine comparison in this directory.
// tools/browser.mjs boots the whole system and takes no browser flags; this one serves a
// directory of benchmark files and lets the caller pass Chromium and V8 flags.
//
//   import { withChromium } from './chrome.mjs';
//   await withChromium({ dirs: [dir, ...], flags: ['--js-flags=--no-liftoff'] }, async (page) => {
//     const v = await page.eval('1 + 1');     // evaluated in the page, promises awaited
//   });
//
// The files of the directories in dirs are served at http://127.0.0.1:PORT/ (the first
// directory that has the name wins); the page opened is an empty document. One Chromium
// per call, killed when the callback returns.
// The profile goes under TMPDIR (set it to a build* directory: /tmp is a RAM disk here).
// Chromium also leaves small org.chromium.* directories in TMPDIR on every start.
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import http from 'node:http';
import { spawn } from 'node:child_process';

const types = { '.html': 'text/html', '.mjs': 'text/javascript', '.js': 'text/javascript', '.wasm': 'application/wasm', '.json': 'application/json' };

export async function withChromium({ dirs = [], flags = [], headers = {}, chromium = process.env.CHROMIUM || 'chromium', page = '/' }, fn) {
  const roots = dirs.map((d) => path.resolve(d));
  const server = http.createServer((req, res) => {
    const name = decodeURIComponent(new URL(req.url, 'http://x').pathname);
    const file = roots.map((r) => path.join(r, name)).find((f, i) => f.startsWith(roots[i] + path.sep) && fs.existsSync(f) && !fs.statSync(f).isDirectory());
    const h = { 'cache-control': 'no-store', ...headers };
    if (name === '/' || !file) {
      res.writeHead(name === '/' ? 200 : 404, { 'content-type': 'text/html', ...h });
      res.end('<!doctype html><title>bench</title>');
      return;
    }
    res.writeHead(200, { 'content-type': types[path.extname(file)] || 'application/octet-stream', ...h });
    fs.createReadStream(file).pipe(res);
  });
  await new Promise((r) => server.listen(0, '127.0.0.1', r));
  const url = `http://127.0.0.1:${server.address().port}${page}`;
  // One profile directory per driver process, reused, with its files removed before every
  // start (directories are kept: this project never deletes directories). A fresh
  // directory per start filled the disk: about 3 MB each.
  const profile = path.join(os.tmpdir(), `eng-chromium-${process.pid}`);
  fs.mkdirSync(profile, { recursive: true });
  const emptyFiles = (d) => { for (const e of fs.readdirSync(d, { withFileTypes: true })) { const f = path.join(d, e.name); if (e.isDirectory()) emptyFiles(f); else fs.unlinkSync(f); } };
  emptyFiles(profile);
  const chrome = spawn(chromium, [
    '--headless=new', '--remote-debugging-port=0', `--user-data-dir=${profile}`, '--no-first-run', '--disable-gpu',
    '--hide-scrollbars', '--window-size=800,600', ...flags, 'about:blank',
  ], { stdio: ['ignore', 'pipe', 'pipe'] });
  let stdout = '', stderr = '';
  chrome.stdout.on('data', (d) => { stdout += d; });
  let ws;
  try {
    const wsUrl = await new Promise((resolve, reject) => {
      chrome.stderr.on('data', (d) => { stderr += d; const m = stderr.match(/DevTools listening on (ws:\/\/\S+)/); if (m) resolve(m[1]); });
      chrome.on('exit', (c) => reject(new Error('chromium exited early (' + c + ')\n' + stderr)));
      setTimeout(() => reject(new Error('chromium did not start\n' + stderr)), 30000);
    });
    ws = new WebSocket(wsUrl);
    await new Promise((r, j) => { ws.onopen = r; ws.onerror = j; });
    let nextId = 1, sessionId, logText = '';
    const pending = new Map();
    ws.onmessage = (m) => {
      const msg = JSON.parse(m.data);
      if (msg.id && pending.has(msg.id)) {
        const { resolve, reject } = pending.get(msg.id);
        pending.delete(msg.id);
        msg.error ? reject(new Error(msg.error.message)) : resolve(msg.result);
      } else if (msg.method === 'Runtime.consoleAPICalled') {
        logText += msg.params.args.map((a) => a.value ?? a.description ?? '').join(' ') + '\n';
      } else if (msg.method === 'Runtime.exceptionThrown') {
        logText += '[page exception] ' + (msg.params.exceptionDetails.exception?.description || msg.params.exceptionDetails.text) + '\n';
      }
    };
    const send = (method, params = {}, top = false) => new Promise((resolve, reject) => {
      const id = nextId++;
      pending.set(id, { resolve, reject });
      ws.send(JSON.stringify({ id, method, params, ...(sessionId && !top ? { sessionId } : {}) }));
    });
    const version = await send('Browser.getVersion', {}, true);
    const { targetId } = await send('Target.createTarget', { url: 'about:blank' });
    sessionId = (await send('Target.attachToTarget', { targetId, flatten: true })).sessionId;
    await send('Page.enable');
    await send('Runtime.enable');
    const loaded = new Promise((r) => { const old = ws.onmessage; ws.onmessage = (m) => { old(m); if (JSON.parse(m.data).method === 'Page.loadEventFired') r(); }; });
    await send('Page.navigate', { url });
    await Promise.race([loaded, new Promise((r) => setTimeout(r, 5000))]);
    const api = {
      url, version, send,
      get log() { return logText; },
      get stdout() { return stdout; },
      get stderr() { return stderr; },
      async eval(expression, timeoutMs = 120000) {
        const r = await Promise.race([
          send('Runtime.evaluate', { expression, returnByValue: true, awaitPromise: true }),
          new Promise((_, j) => setTimeout(() => j(new Error('page evaluation timed out')), timeoutMs)),
        ]);
        if (r.exceptionDetails) throw new Error(r.exceptionDetails.exception?.description || r.exceptionDetails.text);
        return r.result.value;
      },
    };
    return await fn(api);
  } finally {
    try { if (ws) ws.close(); } catch { /* already closed */ }
    chrome.kill();
    await new Promise((r) => { if (chrome.exitCode !== null) r(); else { chrome.on('exit', r); setTimeout(r, 3000); } });
    server.close();
    try { emptyFiles(profile); } catch { /* the browser may still be writing; the next start empties it */ }
  }
}
