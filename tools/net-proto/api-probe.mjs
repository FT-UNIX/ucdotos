// SPDX-License-Identifier: GPL-2.0-or-later
// Which browser APIs can carry data out of a page, and where each one stops.
// Runs a set of small tests in headless Chromium, from a page on a real https origin
// (https://example.com, nothing loaded from it but its own page) and from a local page.
// Local helpers on 127.0.0.1: a plain HTTP server and a raw TCP server that only echoes.
//
//   node tools/net-proto/api-probe.mjs
import http from 'node:http';
import net from 'node:net';
import { openBrowser } from './cdp.mjs';

const raw = net.createServer((s) => { s.on('data', (d) => s.write(d)); s.on('error', () => {}); });
await new Promise((r) => raw.listen(0, '127.0.0.1', r));
const RAW = raw.address().port;
const web = http.createServer((q, s) => {
  if (q.url === '/blank') { s.writeHead(200, { 'content-type': 'text/html' }); s.end('<!doctype html><title>blank</title>'); return; }
  let n = 0; q.on('data', (d) => n += d.length);
  q.on('end', () => { s.writeHead(200, { 'access-control-allow-origin': '*', 'content-type': 'text/plain' }); s.end(`got ${n} bytes over HTTP/${q.httpVersion}`); });
});
await new Promise((r) => web.listen(0, '127.0.0.1', r));
const WEB = web.address().port;

const tests = `(async () => {
  const R = {};
  const run = async (name, f) => { try { R[name] = await f(); } catch (e) { R[name] = 'threw: ' + (e && (e.name + ': ' + e.message)); } };
  const timeout = (p, ms, v = 'timeout') => Promise.race([p, new Promise((r) => setTimeout(() => r(v), ms))]);
  const wsTry = (url) => timeout(new Promise((res) => { let ws; try { ws = new WebSocket(url); } catch (e) { res('threw: ' + e.name + ': ' + e.message); return; }
    ws.onopen = () => { res('open'); ws.close(); }; ws.onerror = () => res('error event'); ws.onclose = (e) => res('closed code ' + e.code); }), 5000);
  R.origin = location.origin; R.secure = isSecureContext;
  R.apis = { WebSocket: typeof WebSocket, WebSocketStream: typeof WebSocketStream, WebTransport: typeof WebTransport,
    RTCPeerConnection: typeof RTCPeerConnection, EventSource: typeof EventSource, sendBeacon: typeof navigator.sendBeacon,
    TCPSocket: typeof TCPSocket, UDPSocket: typeof UDPSocket, serviceWorker: typeof navigator.serviceWorker,
    usb: typeof navigator.usb, serial: typeof navigator.serial, bluetooth: typeof navigator.bluetooth };
  // WebSocket needs a server that speaks the WebSocket handshake: a raw TCP service cannot answer it.
  await run('ws_to_raw_tcp_echo', () => wsTry('ws://127.0.0.1:${RAW}/'));
  await run('ws_to_https_server_443', () => wsTry('wss://deb.debian.org/'));
  await run('ws_to_port_25', () => wsTry('ws://127.0.0.1:25/'));
  await run('fetch_to_port_25', () => fetch('http://127.0.0.1:25/').then((r) => 'status ' + r.status, (e) => 'rejected: ' + e.message));
  // Local helper reachable from this page?
  await run('fetch_localhost_helper', () => timeout(fetch('http://localhost:${WEB}/x').then((r) => r.text(), (e) => 'rejected: ' + e.message), 8000));
  await run('fetch_127_helper', () => timeout(fetch('http://127.0.0.1:${WEB}/x').then((r) => r.text(), (e) => 'rejected: ' + e.message), 8000));
  // Request body streaming: half duplex only, and only over HTTP/2 or HTTP/3.
  await run('upload_stream_full_duplex', () => fetch('http://localhost:${WEB}/up', { method: 'POST', body: new ReadableStream({ start(c) { c.enqueue(new Uint8Array(10)); c.close(); } }), duplex: 'full' }).then((r) => r.text(), (e) => 'rejected: ' + e.message));
  await run('upload_stream_half_http1', () => timeout(fetch('http://localhost:${WEB}/up', { method: 'POST', body: new ReadableStream({ start(c) { c.enqueue(new Uint8Array(10)); c.close(); } }), duplex: 'half' }).then((r) => r.text(), (e) => 'rejected: ' + e.message), 8000));
  // WebTransport needs an HTTP/3 server that accepts WebTransport sessions.
  await run('webtransport_to_https_site', async () => { const wt = new WebTransport('https://deb.debian.org:443/'); return await timeout(wt.ready.then(() => 'ready', (e) => 'rejected: ' + e.message), 8000); });
  // WebRTC: the only UDP a page can cause is ICE (STUN/TURN) and DTLS/SCTP to a WebRTC peer.
  await run('webrtc_stun_gather', async () => {
    const pc = new RTCPeerConnection({ iceServers: [{ urls: 'stun:stun.l.google.com:19302' }] });
    pc.createDataChannel('x'); const types = new Set();
    pc.onicecandidate = (e) => { if (e.candidate) types.add(e.candidate.type); };
    await pc.setLocalDescription(await pc.createOffer());
    await timeout(new Promise((r) => { pc.onicegatheringstatechange = () => { if (pc.iceGatheringState === 'complete') r(); }; }), 6000);
    pc.close(); return 'candidate types: ' + [...types].join(',');
  });
  // DNS over HTTPS from a page.
  const q = Uint8Array.from(atob('AAABAAABAAAAAAAAA2RlYgZkZWJpYW4Db3JnAAABAAE'), (c) => c.charCodeAt(0));
  const answers = (b) => { const a = new Uint8Array(b); return 'rcode ' + (a[3] & 15) + ', answers ' + ((a[6] << 8) | a[7]) + ', ' + a.length + ' bytes'; };
  await run('doh_cloudflare_json_accept', () => fetch('https://cloudflare-dns.com/dns-query?name=deb.debian.org&type=A', { headers: { accept: 'application/dns-json' } }).then((r) => r.json()).then((j) => 'Status ' + j.Status + ', ' + (j.Answer || []).map((a) => a.data).join(' ')));
  await run('doh_google_json', () => fetch('https://dns.google/resolve?name=deb.debian.org&type=A').then((r) => r.json()).then((j) => 'Status ' + j.Status + ', ' + (j.Answer || []).map((a) => a.data).join(' ')));
  await run('doh_cloudflare_wire_post', () => fetch('https://cloudflare-dns.com/dns-query', { method: 'POST', headers: { 'content-type': 'application/dns-message', accept: 'application/dns-message' }, body: q }).then((r) => r.arrayBuffer()).then(answers, (e) => 'rejected: ' + e.message));
  await run('doh_google_wire_post', () => fetch('https://dns.google/dns-query', { method: 'POST', headers: { 'content-type': 'application/dns-message', accept: 'application/dns-message' }, body: q }).then((r) => r.arrayBuffer()).then(answers, (e) => 'rejected: ' + e.message));
  await run('doh_quad9_wire_get', () => fetch('https://dns.quad9.net/dns-query?dns=AAABAAABAAAAAAAAA2RlYgZkZWJpYW4Db3JnAAABAAE', { headers: { accept: 'application/dns-message' } }).then((r) => r.arrayBuffer()).then(answers, (e) => 'rejected: ' + e.message));
  // git smart HTTP needs a POST with a non-safelisted content type, so a preflight first.
  await run('git_upload_pack_post_github', () => fetch('https://github.com/octocat/Hello-World.git/git-upload-pack', { method: 'POST', headers: { 'content-type': 'application/x-git-upload-pack-request' }, body: '0000' }).then((r) => 'status ' + r.status, (e) => 'rejected: ' + e.message));
  // A no-cors response: what can be learned.
  await run('nocors_opaque', async () => { const r = await fetch('https://deb.debian.org/debian/dists/bookworm/Release', { mode: 'no-cors' });
    let body; try { body = (await r.arrayBuffer()).byteLength; } catch (e) { body = 'err'; }
    const t = performance.getEntriesByName('https://deb.debian.org/debian/dists/bookworm/Release').pop();
    return 'type ' + r.type + ', status ' + r.status + ', headers ' + [...r.headers].length + ', body bytes ' + body + ', timing transferSize ' + (t && t.transferSize) + ', duration ' + (t && Math.round(t.duration)) + ' ms'; });
  // A cross-origin response can be put in the Cache API while opaque, but not read.
  return R;
})()`;

const b = await openBrowser();
const out = {};
for (const origin of ['https://example.com/', `http://127.0.0.1:${WEB}/blank`]) {
  await b.go(origin);
  out[origin] = await b.eval(tests, 58000).catch((e) => 'eval failed: ' + e.message);
  out[origin + ' log'] = [...new Set(b.clearLog().map((l) => l.slice(0, 300)))];
}
out.ua = await b.eval('navigator.userAgent');
await b.close();
raw.close(); web.close();
console.log(JSON.stringify(out, null, 1));
