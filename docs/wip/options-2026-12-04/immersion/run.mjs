// Headless Chromium probe: mouse back/forward buttons and Keyboard Lock.
import http from 'node:http'; import fs from 'node:fs'; import path from 'node:path'; import { spawn } from 'node:child_process';
const dir = path.dirname(new URL(import.meta.url).pathname);
const srv = http.createServer((q, s) => { const f = path.join(dir, new URL(q.url, 'http://x').pathname); if (!fs.existsSync(f)) { s.writeHead(404); return s.end(); } s.writeHead(200, { 'content-type': 'text/html' }); fs.createReadStream(f).pipe(s); });
await new Promise((r) => srv.listen(0, '127.0.0.1', r));
const base = `http://127.0.0.1:${srv.address().port}`;
const prof = path.join(dir, 'profile-' + process.pid); fs.mkdirSync(prof, { recursive: true });
const ch = spawn('chromium', ['--headless=new', '--remote-debugging-port=0', `--user-data-dir=${prof}`, '--no-first-run', '--disable-gpu', '--window-size=800,600', 'about:blank'], { stdio: ['ignore', 'ignore', 'pipe'] });
const wsUrl = await new Promise((res) => { let e = ''; ch.stderr.on('data', (d) => { e += d; const m = e.match(/DevTools listening on (ws:\/\/\S+)/); if (m) res(m[1]); }); });
const ws = new WebSocket(wsUrl); await new Promise((r) => ws.onopen = r);
let id = 1; const pend = new Map(); let sid;
ws.onmessage = (m) => { const x = JSON.parse(m.data); if (x.id && pend.has(x.id)) { const p = pend.get(x.id); pend.delete(x.id); x.error ? p.j(new Error(x.error.message)) : p.r(x.result); } };
const send = (method, params = {}, s = sid) => new Promise((r, j) => { const i = id++; pend.set(i, { r, j }); ws.send(JSON.stringify({ id: i, method, params, sessionId: s })); });
const { targetId } = await send('Target.createTarget', { url: 'about:blank' }, undefined);
({ sessionId: sid } = await send('Target.attachToTarget', { targetId, flatten: true }, undefined));
await send('Page.enable'); await send('Runtime.enable');
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const ev = async (e) => (await send('Runtime.evaluate', { expression: e, awaitPromise: true, returnByValue: true })).result.value;
const nav = async (u) => { await send('Page.navigate', { url: u }); await sleep(600); };
const mouse = async (button, buttons) => {
  await send('Input.dispatchMouseEvent', { type: 'mouseMoved', x: 200, y: 200 });
  await send('Input.dispatchMouseEvent', { type: 'mousePressed', x: 200, y: 200, button, buttons, clickCount: 1 });
  await send('Input.dispatchMouseEvent', { type: 'mouseReleased', x: 200, y: 200, button, buttons: 0, clickCount: 1 });
  await sleep(700);
};
const out = {};
for (const [btn, bits] of [['back', 8], ['forward', 16]]) {
  for (const q of ['', '?prevent&on=all', '?prevent&on=mouseup', '?prevent&on=pointerup', '?prevent&on=mousedown', '?prevent&on=auxclick']) {
    if (btn === 'back') { await nav(base + '/a.html'); await nav(base + '/b.html' + q); }
    else { await nav(base + '/b.html' + q); await nav(base + '/a.html'); await ev('history.back()'); await sleep(800); }
    // for 'forward' we are now on b with a forward entry? simpler: report what happens
    const before = await ev('location.pathname + location.search');
    const pre = await ev('JSON.stringify(window.log||null)');
    await mouse(btn, bits);
    const after = await ev('location.pathname + location.search');
    const log = await ev('JSON.stringify(window.log||null)');
    out[`${btn} ${q || '(no preventDefault)'}`] = { before, after, log: before.startsWith('/b') ? log : pre };
  }
}
// Keyboard Lock and Fullscreen, from a real (protocol) key press as the user gesture
await nav(base + '/b.html');
out.lockNoGesture = await ev(`(async()=>{try{await navigator.keyboard.lock();return 'resolved'}catch(e){return 'rejected: '+e.name+' '+e.message}})()`);
await send('Input.dispatchKeyEvent', { type: 'keyDown', code: 'KeyF', key: 'f', windowsVirtualKeyCode: 70 });
await send('Input.dispatchKeyEvent', { type: 'keyUp', code: 'KeyF', key: 'f', windowsVirtualKeyCode: 70 });
await sleep(1500);
out.fsAfterKey = await ev('JSON.stringify(window.fsResult||null)');
// Ctrl+W through the protocol after lock: does the page see it? (the protocol bypasses browser shortcuts either way)
await send('Input.dispatchKeyEvent', { type: 'keyDown', code: 'KeyW', key: 'w', modifiers: 2, windowsVirtualKeyCode: 87 });
await send('Input.dispatchKeyEvent', { type: 'keyUp', code: 'KeyW', key: 'w', modifiers: 2, windowsVirtualKeyCode: 87 });
await sleep(300);
out.ctrlW = await ev('JSON.stringify(window.log.filter(x=>x.startsWith("keydown")))');
out.ua = await ev('navigator.userAgent');
console.log(JSON.stringify(out, null, 1));
ch.kill(); srv.close(); process.exit(0);
