// SPDX-License-Identifier: GPL-2.0-or-later
// Network study prototype (docs/NETWORK-ACCESS.md): host-side network calls for programs
// in UC.OS, added through the `extend` option of boot() in boot/host.mjs. Neither host.mjs
// nor the kernel changes. Research code, off by default.
//
//   import { netExtension } from './net-proto/net-ext.mjs';
//   const net = netExtension({ relay: 'wss://relay.example/' });   // relay is optional
//   await boot({ ..., extend: net.extend });
//
// A module that exports `ucos_net` is started by this file instead of by host.mjs (same
// steps: trampoline-free syscall import, copy shim, JSPI block). Its system calls go to
// the kernel as usual, except the private numbers below, which this file answers:
//   600 fetch(req, len) -> h      601 status(h, buf, cap) -> HTTP status
//   602 read(h, buf, len) -> n    603 close(h)
//   610 tcp_connect(host, len, port) -> h    611 tcp_wait(h) -> 0 | -errno
//   612 tcp_send(h, buf, len) -> n           613 tcp_recv(h, buf, len) -> n    614 tcp_close(h)
// A call that must wait returns -ERESTARTSYS (-512). The libc wrapper then calls block(),
// which this file implements as host.mjs does, except that a network event also resumes
// the stack. The call is then made again from the start (the kernel's own rule).
// Every other process is untouched and still started by host.mjs.
import { shimBytes } from '../worker-proto/wasm.mjs';
import { WispClient } from './wisp.mjs';

const P_RUN = 1, ERESTARTSYS = -512;
const EBADF = 9, EIO = 5, ECONNREFUSED = 111, ENOMEM = 12, EINVAL = 22, EPIPE = 32, ECONNRESET = 104, EHOSTUNREACH = 113, ETIMEDOUT = 110, EACCES = 13;
const EXIT = Symbol('exit');
const HIGH_WATER = 8 << 20;   // stop reading a fetch body when this much is waiting for the program

// Does this wasm module export `name`? (walks the export section, no compile needed)
function exportsName(bytes, name) {
  let i = 8;
  const leb = () => { let r = 0, s = 0, b; do { b = bytes[i++]; r |= (b & 0x7f) << s; s += 7; } while (b & 0x80); return r >>> 0; };
  const want = new TextEncoder().encode(name);
  while (i < bytes.length) {
    const id = bytes[i++], size = leb(), end = i + size;
    if (id === 7) {
      for (let n = leb(); n > 0; n--) {
        const len = leb();
        if (len === want.length && want.every((c, k) => bytes[i + k] === c)) return true;
        i += len; i++; leb();
      }
      return false;
    }
    i = end;
  }
  return false;
}

export function netExtension({ relay = null, onEvent = () => {} } = {}) {
  let host, ctx, wisp = null;
  const shimModule = new WebAssembly.Module(shimBytes());
  const stats = { fetches: 0, tcp: 0, parks: 0 };
  const yq = [], ych = new MessageChannel();
  ych.port1.onmessage = () => { const f = yq.shift(); if (f) f(); if (!yq.length && ych.port1.unref) ych.port1.unref(); };
  if (ych.port1.unref) ych.port1.unref();
  const yieldTask = (f) => { if (ych.port1.ref) ych.port1.ref(); yq.push(f); ych.port2.postMessage(0); };

  function extend(h, c) {
    host = h; ctx = c;
    return { ...h, spawn, reap };
  }
  function reap(pid) {
    const P = ctx.procs.get(pid);
    if (P && P.net) for (const op of P.net.values()) op.abort();
    host.reap(pid);
  }
  function spawn(pid, ptr, len, cacheable) {
    const bytes = new Uint8Array(ctx.k.memory.buffer, ptr, len);
    if (!exportsName(bytes, 'ucos_net')) return host.spawn(pid, ptr, len, cacheable);
    const P = { pid, dead: false, wake: null, timer: 0, slot: undefined, net: new Map(), nextH: 1, ready: false };
    ctx.procs.set(pid, P);       // host.wake and host.reap find it there
    WebAssembly.compile(bytes.slice()).then((mod) => start(P, mod), () => { if (!P.dead) ctx.k.proc_crashed(pid, 4); });
  }

  // a network event for process P: resume it if it is parked, or let its next block() return at once
  function notify(P) {
    P.ready = true;
    if (P.wake) { const w = P.wake; P.wake = null; w(); }
  }

  async function start(P, mod) {
    if (P.dead) return;
    const k = ctx.k, pid = P.pid;
    const alive = () => !P.dead && k.proc_state(pid) === P_RUN;
    let inst;
    const mem = () => new Uint8Array(inst.exports.memory.buffer);
    const block = new WebAssembly.Suspending(async () => {
      if (!alive()) throw EXIT;
      k.proc_account(pid, performance.now() - P.t0);
      const ms = k.block_timeout(pid);
      if (!P.ready) {
        stats.parks++;
        await new Promise((resolve) => {
          P.wake = resolve;
          const fire = () => { if (P.wake === resolve) { P.wake = null; resolve(); } };
          if (ms === 0) yieldTask(fire);
          else if (ms > 0) P.timer = setTimeout(fire, ms);
        });
        clearTimeout(P.timer);
      }
      P.ready = false;
      if (!alive()) throw EXIT;
      P.t0 = performance.now();
      k.proc_resumed(pid, P.t0);
    });
    const syscall = (nr, a, b, c, d, e, f) => (nr >= 600 && nr < 620) ? netCall(P, mem, nr, a, b, c) : k.syscall_pid(pid, nr, a, b, c, d, e, f);
    try {
      inst = await WebAssembly.instantiate(mod, { host: { syscall, block } });
      if (P.dead) return;
      const shim = await WebAssembly.instantiate(shimModule, { k: { mem: k.memory }, p: { mem: inst.exports.memory } });
      if (P.dead) return;
      const table = k.__indirect_function_table;
      const slot = table.grow(3);
      P.slot = slot;
      table.set(slot, shim.exports.i); table.set(slot + 1, shim.exports.o); table.set(slot + 2, shim.exports.s);
      k.proc_attach(pid, slot, slot + 1, slot + 2);
    } catch (e) {
      if (!P.dead) k.proc_crashed(pid, 4);
      return;
    }
    P.t0 = performance.now();
    k.proc_resumed(pid, P.t0);
    try {
      await WebAssembly.promising(inst.exports._start)();
    } catch (e) {
      if (e !== EXIT && !P.dead) { onEvent('trap', pid, e && e.message); k.proc_crashed(pid, 11); }
    }
  }

  // ---- the private calls ----
  function netCall(P, mem, nr, a, b, c) {
    const dec = new TextDecoder();
    if (nr === 600 || nr === 610) {
      if (P.net.size >= 32) return -ENOMEM;
      const h = P.nextH++;
      if (nr === 600) {
        stats.fetches++;
        P.net.set(h, fetchOp(P, dec.decode(mem().slice(a, a + b))));
      } else {
        if (!relay) return -EHOSTUNREACH;
        if (!wisp) wisp = new WispClient(relay);
        stats.tcp++;
        const s = wisp.open(dec.decode(mem().slice(a, a + b)), c, () => notify(P));
        P.net.set(h, { kind: 'tcp', s, abort: () => s.close() });
      }
      return h;
    }
    const op = P.net.get(a);
    if (!op) return -EBADF;
    switch (nr) {
      case 601:
        if (op.kind !== 'fetch') return -EINVAL;
        if (op.error) return -op.error;
        if (op.status === null) return ERESTARTSYS;
        { const info = new TextEncoder().encode(op.info).subarray(0, c); mem().set(info, b); }
        return op.status;
      case 602: {
        if (op.kind !== 'fetch') return -EINVAL;
        if (op.buffered === 0) {
          if (op.error) return -op.error;
          if (op.done) return 0;
          op.pump();
          return ERESTARTSYS;
        }
        const out = op.take(c);
        mem().set(out, b);
        op.pump();
        return out.length;
      }
      case 603: case 614:
        op.abort(); P.net.delete(a); return 0;
      case 611: {
        if (op.kind !== 'tcp') return -EINVAL;
        if (op.s.open) return 0;
        if (op.s.closed) return -closeErrno(op.s.reason);
        return ERESTARTSYS;
      }
      case 612: {
        if (op.kind !== 'tcp') return -EINVAL;
        if (op.s.closed) return -EPIPE;
        if (!op.s.open || op.s.credit === 0) return ERESTARTSYS;
        return op.s.send(mem().slice(b, b + c));
      }
      case 613: {
        if (op.kind !== 'tcp') return -EINVAL;
        if (op.s.buffered === 0) return op.s.closed ? (op.s.reason === 2 || op.s.reason === 1 ? 0 : -closeErrno(op.s.reason)) : ERESTARTSYS;
        const out = op.s.take(c);
        mem().set(out, b);
        return out.length;
      }
    }
    return -EINVAL;
  }
  const closeErrno = (r) => ({ 0x42: EHOSTUNREACH, 0x43: ETIMEDOUT, 0x44: ECONNREFUSED, 0x47: ETIMEDOUT, 0x48: EACCES, 0x49: EACCES, 0x41: EINVAL, 0x03: ECONNRESET }[r] || EIO);

  // "METHOD URL\nName: value\n..." -> one fetch whose body is read on demand with backpressure
  function fetchOp(P, req) {
    const lines = req.split('\n');
    const [method, url] = lines[0].split(' ');
    const headers = {};
    for (const l of lines.slice(1)) { const i = l.indexOf(':'); if (i > 0) headers[l.slice(0, i).trim()] = l.slice(i + 1).trim(); }
    const ac = new AbortController();
    const op = {
      kind: 'fetch', status: null, info: '', error: 0, done: false, reader: null, reading: false,
      chunks: [], off: 0, buffered: 0,
      abort() { ac.abort(); },
      take(max) {
        const out = new Uint8Array(Math.min(max, op.buffered));
        let n = 0;
        while (n < out.length) {
          const ch = op.chunks[0], k = Math.min(ch.length - op.off, out.length - n);
          out.set(ch.subarray(op.off, op.off + k), n);
          n += k; op.off += k;
          if (op.off === ch.length) { op.chunks.shift(); op.off = 0; }
        }
        op.buffered -= n;
        return out;
      },
      pump() {
        if (op.reading || op.done || op.error || !op.reader || op.buffered >= HIGH_WATER) return;
        op.reading = true;
        op.reader.read().then(({ done, value }) => {
          op.reading = false;
          if (done) op.done = true;
          else { op.chunks.push(value); op.buffered += value.length; op.pump(); }
          notify(P);
        }, () => { op.reading = false; op.error = EIO; notify(P); });
      },
    };
    fetch(url, { method: method || 'GET', headers, mode: 'cors', credentials: 'omit', cache: 'no-store', redirect: 'follow', signal: ac.signal })
      .then((r) => {
        op.status = r.status;
        op.info = r.url + '\n' + [...r.headers].map(([n, v]) => `${n}: ${v}\n`).join('');
        if (r.body) { op.reader = r.body.getReader(); op.pump(); } else op.done = true;
        notify(P);
      }, () => { op.error = ECONNREFUSED; notify(P); });
    return op;
  }

  return { extend, stats };
}
