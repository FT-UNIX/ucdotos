// SPDX-License-Identifier: GPL-2.0-or-later
// Network study prototype (docs/NETWORK-ACCESS.md): a TCP relay that a browser page reaches
// with a WebSocket. Multiplexed: many TCP streams over one WebSocket, framed as in the
// published Wisp protocol version 1 (see boot/net-proto/wisp.mjs for the layout), written
// here from the specification. The WebSocket server (RFC 6455) is written here too: no
// third-party code. It relays bytes only; it never sees inside TLS.
//
//   node tools/net-proto/relay.mjs [--port=41080] [--allow-private] [--origins=http://127.0.0.1:8000,...]
//                                  [--ports=80,443,9418] [--quiet]
// Listens on 127.0.0.1 only. Controls a public relay would need, in prototype form:
//   --origins        refuse WebSocket upgrades whose Origin header is not listed
//   --ports          refuse CONNECT to other destination ports (default: any port except 25)
//   private ranges   refused (loopback, RFC 1918, link-local, CGNAT, ULA) unless --allow-private
// It can also be imported: startRelay(options) -> { port, close(), stats }.
import http from 'node:http';
import net from 'node:net';
import dns from 'node:dns/promises';
import crypto from 'node:crypto';

const CONNECT = 1, DATA = 2, CONTINUE = 3, CLOSE = 4;
const BUFFER = 128;  // DATA packets a client may send per stream before it waits for a CONTINUE

function isPrivate(ip) {
  if (net.isIPv4(ip)) {
    const [a, b] = ip.split('.').map(Number);
    return a === 0 || a === 10 || a === 127 || (a === 169 && b === 254) || (a === 172 && b >= 16 && b < 32) ||
      (a === 192 && b === 168) || (a === 100 && b >= 64 && b < 128) || a >= 224;
  }
  const s = ip.toLowerCase();
  if (s.startsWith('::ffff:')) return isPrivate(s.slice(7));
  return s === '::1' || s === '::' || s.startsWith('fc') || s.startsWith('fd') || s.startsWith('fe80');
}

export function startRelay({ port = 41080, allowPrivate = false, origins = null, ports = null, quiet = false } = {}) {
  const stats = { sessions: 0, streams: 0, refused: 0, bytesUp: 0, bytesDown: 0 };
  const log = (s) => { if (!quiet) process.stderr.write(`[relay] ${s}\n`); };
  const server = http.createServer((q, s) => { s.writeHead(426, { 'content-type': 'text/plain' }); s.end('WebSocket only\n'); });
  server.on('upgrade', (req, sock) => {
    const key = req.headers['sec-websocket-key'];
    if (!key || req.headers.upgrade?.toLowerCase() !== 'websocket') { sock.end('HTTP/1.1 400 Bad Request\r\n\r\n'); return; }
    if (origins && !origins.includes(req.headers.origin)) { stats.refused++; log(`refused origin ${req.headers.origin}`); sock.end('HTTP/1.1 403 Forbidden\r\n\r\n'); return; }
    const accept = crypto.createHash('sha1').update(key + '258EAFA5-E914-47DA-95CA-C5AB0DC85B11').digest('base64');
    sock.write(`HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: ${accept}\r\n\r\n`);
    sock.setNoDelay(true);
    session(sock);
  });

  function session(ws) {
    stats.sessions++;
    const streams = new Map();
    let buf = Buffer.alloc(0), frag = [], closed = false;
    // ---- WebSocket framing (server side: unmasked out, masked in) ----
    const sendFrame = (opcode, payload) => {
      if (closed) return;
      const n = payload.length;
      const head = n < 126 ? Buffer.from([0x80 | opcode, n]) : n < 65536 ? Buffer.from([0x80 | opcode, 126, n >> 8, n & 255])
        : Buffer.concat([Buffer.from([0x80 | opcode, 127, 0, 0, 0, 0]), Buffer.from([n >>> 24, (n >> 16) & 255, (n >> 8) & 255, n & 255])]);
      ws.write(head); ws.write(payload);
    };
    const packet = (type, id, payload) => {
      const p = Buffer.alloc(5 + payload.length);
      p[0] = type; p.writeUInt32LE(id, 1); payload.copy ? payload.copy(p, 5) : p.set(payload, 5);
      sendFrame(2, p);
    };
    const u32 = (n) => { const b = Buffer.alloc(4); b.writeUInt32LE(n); return b; };
    ws.on('data', (d) => {
      buf = buf.length ? Buffer.concat([buf, d]) : d;
      for (;;) {
        if (buf.length < 2) return;
        const fin = buf[0] & 0x80, op = buf[0] & 15, masked = buf[1] & 0x80;
        let len = buf[1] & 127, off = 2;
        if (len === 126) { if (buf.length < 4) return; len = buf.readUInt16BE(2); off = 4; }
        else if (len === 127) { if (buf.length < 10) return; len = Number(buf.readBigUInt64BE(2)); off = 10; }
        if (!masked) { ws.destroy(); return; }             // RFC 6455: clients must mask
        if (buf.length < off + 4 + len) return;
        const mask = buf.subarray(off, off + 4);
        const payload = Buffer.from(buf.subarray(off + 4, off + 4 + len));
        for (let i = 0; i < len; i++) payload[i] ^= mask[i & 3];
        buf = buf.subarray(off + 4 + len);
        if (op === 8) { sendFrame(8, Buffer.alloc(0)); ws.end(); return; }
        if (op === 9) { sendFrame(10, payload); continue; }
        if (op === 10) continue;
        frag.push(payload);
        if (fin) { const m = frag.length === 1 ? frag[0] : Buffer.concat(frag); frag = []; onPacket(m); }
      }
    });
    const end = () => { if (closed) return; closed = true; for (const s of streams.values()) s.sock.destroy(); streams.clear(); };
    ws.on('close', end); ws.on('error', end);
    packet(CONTINUE, 0, u32(BUFFER));   // the initial buffer size for every stream

    async function onPacket(p) {
      if (p.length < 5) return;
      const type = p[0], id = p.readUInt32LE(1), body = p.subarray(5);
      if (type === CONNECT) {
        if (body[0] !== 1) { packet(CLOSE, id, Buffer.from([0x41])); return; }   // TCP only
        const dport = body.readUInt16LE(1), hostname = body.subarray(3).toString('utf8');
        if (dport === 25 || (ports && !ports.includes(dport))) { stats.refused++; packet(CLOSE, id, Buffer.from([0x48])); return; }
        let addr;
        try { addr = net.isIP(hostname) ? hostname : (await dns.lookup(hostname)).address; }
        catch { packet(CLOSE, id, Buffer.from([0x42])); return; }
        if (!allowPrivate && isPrivate(addr)) { stats.refused++; log(`refused private ${hostname} (${addr})`); packet(CLOSE, id, Buffer.from([0x48])); return; }
        const sock = net.connect({ host: addr, port: dport });
        const st = { sock, received: 0 };
        streams.set(id, st);
        stats.streams++;
        sock.setNoDelay(true);
        sock.setTimeout(30000, () => sock.destroy(new Error('connect timeout')));
        sock.on('connect', () => { sock.setTimeout(0); packet(CONTINUE, id, u32(BUFFER)); });
        sock.on('data', (d) => {
          stats.bytesDown += d.length;
          for (let i = 0; i < d.length; i += 65536) packet(DATA, id, d.subarray(i, i + 65536));
          if (ws.writableLength > (4 << 20)) { sock.pause(); ws.once('drain', () => sock.resume()); }   // backpressure toward the far end
        });
        sock.on('end', () => { if (streams.delete(id)) packet(CLOSE, id, Buffer.from([0x02])); });
        sock.on('error', (e) => {
          if (!streams.delete(id)) return;
          packet(CLOSE, id, Buffer.from([e.code === 'ECONNREFUSED' ? 0x44 : e.message === 'connect timeout' ? 0x43 : 0x03]));
        });
      } else if (type === DATA) {
        const st = streams.get(id);
        if (!st) return;
        stats.bytesUp += body.length;
        const ok = st.sock.write(body);
        if (++st.received >= BUFFER / 2) {         // hand out credit again once the far end keeps up
          st.received = 0;
          if (ok) packet(CONTINUE, id, u32(BUFFER)); else st.sock.once('drain', () => packet(CONTINUE, id, u32(BUFFER)));
        }
      } else if (type === CLOSE) {
        const st = streams.get(id);
        if (st) { streams.delete(id); st.sock.destroy(); }
      }
    }
  }

  return new Promise((resolve) => server.listen(port, '127.0.0.1', () => {
    log(`listening on ws://127.0.0.1:${server.address().port}/`);
    resolve({ port: server.address().port, stats, close: () => new Promise((r) => { server.close(r); server.closeAllConnections?.(); }), server });
  }));
}

if (import.meta.url === `file://${process.argv[1]}`) {
  const args = process.argv.slice(2);
  const opt = (n, d) => { const a = args.find((x) => x.startsWith(`--${n}=`)); return a ? a.slice(n.length + 3) : d; };
  await startRelay({
    port: Number(opt('port', 41080)), allowPrivate: args.includes('--allow-private'), quiet: args.includes('--quiet'),
    origins: opt('origins', null)?.split(','), ports: opt('ports', null)?.split(',').map(Number),
  });
}
