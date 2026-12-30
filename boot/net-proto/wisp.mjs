// SPDX-License-Identifier: GPL-2.0-or-later
// Network study prototype (docs/NETWORK-ACCESS.md): a client for a multiplexed TCP relay
// over one WebSocket. The framing follows the published Wisp protocol, version 1
// (https://github.com/MercuryWorkshop/wisp-protocol, protocol.md), written here from the
// specification: every message is one binary WebSocket message,
//   type u8 | stream id u32 LE | payload
//   1 CONNECT  payload: stream type u8 (1 = TCP) | port u16 LE | host name (UTF-8)
//   2 DATA     payload: bytes
//   3 CONTINUE payload: buffer remaining u32 LE (how many DATA packets the client may send)
//   4 CLOSE    payload: reason u8
// Stream 0 carries the server's first CONTINUE (the initial buffer size for every stream).
// Like the protocol's "stream open confirmation" extension, our relay (tools/net-proto/relay.mjs)
// sends a CONTINUE on a stream once its TCP connection is open, so a client can wait for it.
// Works in a browser and in Node (both have a WebSocket global).

const CONNECT = 1, DATA = 2, CONTINUE = 3, CLOSE = 4;

export class WispClient {
  constructor(url) {
    this.url = url;
    this.streams = new Map();
    this.nextId = 1;
    this.initialBuffer = 0;
    this.ready = new Promise((resolve, reject) => {
      const ws = new WebSocket(url);
      ws.binaryType = 'arraybuffer';
      this.ws = ws;
      ws.onmessage = (e) => this.onMessage(new Uint8Array(e.data), resolve);
      ws.onerror = () => reject(new Error('relay: cannot open ' + url));
      ws.onclose = () => { for (const s of this.streams.values()) s.end(3); this.streams.clear(); reject(new Error('relay closed')); };
    });
    this.ready.catch(() => {});
  }
  packet(type, id, payload) {
    const p = new Uint8Array(5 + payload.length);
    p[0] = type;
    new DataView(p.buffer).setUint32(1, id, true);
    p.set(payload, 5);
    this.ws.send(p);
  }
  onMessage(p, resolveReady) {
    if (p.length < 5) return;
    const dv = new DataView(p.buffer, p.byteOffset, p.byteLength);
    const type = p[0], id = dv.getUint32(1, true);
    if (id === 0) {
      if (type === CONTINUE) { this.initialBuffer = dv.getUint32(5, true); resolveReady(); }
      return;
    }
    const s = this.streams.get(id);
    if (!s) return;
    if (type === DATA) s.onData(p.subarray(5));
    else if (type === CONTINUE) { s.credit = dv.getUint32(5, true); if (!s.open) { s.open = true; } s.notify(); }
    else if (type === CLOSE) { this.streams.delete(id); s.end(p[5]); }
  }
  // open(host, port, notify): returns a stream; notify() is called on every change
  open(host, port, notify) {
    const id = this.nextId++;
    const s = new WispStream(this, id, notify);
    this.streams.set(id, s);
    this.ready.then(() => {
      s.credit = this.initialBuffer;
      const name = new TextEncoder().encode(host);
      const payload = new Uint8Array(3 + name.length);
      payload[0] = 1;
      payload[1] = port & 255; payload[2] = port >> 8;
      payload.set(name, 3);
      this.packet(CONNECT, id, payload);
    }, () => s.end(0x42));
    return s;
  }
}

class WispStream {
  constructor(client, id, notify) {
    this.client = client; this.id = id; this.notify = notify;
    this.open = false; this.closed = false; this.reason = 0; this.credit = 0;
    this.chunks = []; this.off = 0; this.buffered = 0;
  }
  onData(bytes) { this.chunks.push(bytes.slice()); this.buffered += bytes.length; this.notify(); }
  end(reason) { if (this.closed) return; this.closed = true; this.reason = reason; this.notify(); }
  // send up to n bytes as DATA packets while credit lasts; returns bytes sent
  send(bytes) {
    let sent = 0;
    while (sent < bytes.length && this.credit > 0) {
      const part = bytes.subarray(sent, sent + 65536);
      this.client.packet(DATA, this.id, part);
      this.credit--; sent += part.length;
    }
    return sent;
  }
  // copy up to `max` received bytes out; returns a Uint8Array (possibly empty)
  take(max) {
    const out = new Uint8Array(Math.min(max, this.buffered));
    let n = 0;
    while (n < out.length) {
      const c = this.chunks[0], k = Math.min(c.length - this.off, out.length - n);
      out.set(c.subarray(this.off, this.off + k), n);
      n += k; this.off += k;
      if (this.off === c.length) { this.chunks.shift(); this.off = 0; }
    }
    this.buffered -= n;
    return out;
  }
  close() { if (!this.closed) { this.closed = true; this.client.streams.delete(this.id); try { this.client.packet(CLOSE, this.id, Uint8Array.of(2)); } catch {} } }
}
