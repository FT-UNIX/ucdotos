// SPDX-License-Identifier: GPL-2.0-or-later
// Binary translator prototype, host side. It adds one import to programs that ask for it:
//
//   jit.load(ptr, len) -> 0 | -1 (bad module) | -2 (too large)
//     compile the `len` bytes at `ptr` in the CALLING program's own memory and instantiate
//     them with exactly one import namespace, "e", which is that same program's own exports
//     (its memory, its function table, its helper functions). The new code goes into the
//     program's table through the module's own element segments. Nothing else is reachable:
//     not the kernel, not another process. See docs/BINARY-TRANSLATION.md section 6.
//
// Research code, off by default, plugged in through the `extend` option of boot() so that
// boot/host.mjs does not change. Because host.mjs has no hook for extra program imports,
// a program that imports "jit" is started here, by a copy of host.mjs's start() (the
// permanent version would be a few lines inside host.mjs instead).
//
//   import { jitExtension } from './jit-proto/ext.mjs';
//   await boot({ ..., extend: jitExtension().extend });
import { shimBytes } from '../worker-proto/wasm.mjs';

const EXIT = Symbol('exit');
const P_RUN = 1;
const MAX_MODULE = 4 << 20;   // Chromium refuses synchronous compiles above 8 MB on the main thread

// The per-process system call trampoline, same bytes as TRAMPOLINE in boot/host.mjs.
const TRAMPOLINE = new Uint8Array([
  0x00, 0x61, 0x73, 0x6d, 0x01, 0x00, 0x00, 0x00, 0x01, 0x18, 0x02,
  0x60, 0x07, 0x7f, 0x7f, 0x7f, 0x7f, 0x7f, 0x7f, 0x7f, 0x01, 0x7f,
  0x60, 0x08, 0x7f, 0x7f, 0x7f, 0x7f, 0x7f, 0x7f, 0x7f, 0x7f, 0x01, 0x7f,
  0x02, 0x12, 0x02, 0x01, 0x6b, 0x03, 0x73, 0x79, 0x73, 0x00, 0x01, 0x01, 0x70, 0x03, 0x70, 0x69, 0x64, 0x03, 0x7f, 0x00,
  0x03, 0x02, 0x01, 0x00, 0x07, 0x05, 0x01, 0x01, 0x63, 0x00, 0x01,
  0x0a, 0x16, 0x01, 0x14, 0x00,
  0x23, 0x00, 0x20, 0x00, 0x20, 0x01, 0x20, 0x02, 0x20, 0x03, 0x20, 0x04, 0x20, 0x05, 0x20, 0x06, 0x10, 0x00, 0x0b,
]);

// Does this module import anything from module "jit"? A walk over the import section only.
export function wantsJit(bytes) {
  let p = 8;
  const u = () => { let r = 0, s = 0, b; do { b = bytes[p++]; r |= (b & 0x7f) << s; s += 7; } while (b & 0x80); return r >>> 0; };
  while (p < bytes.length) {
    const id = bytes[p++], size = u(), end = p + size;
    if (id === 2) {
      for (let n = u(); n > 0; n--) {
        const ml = u(); const mod = String.fromCharCode(...bytes.subarray(p, p + ml)); p += ml;
        const nl = u(); p += nl;
        if (mod === 'jit') return true;
        const kind = bytes[p++];
        if (kind === 0) u();
        else if (kind === 1) { p++; const f = bytes[p++]; u(); if (f & 1) u(); }
        else if (kind === 2) { const f = bytes[p++]; u(); if (f & 1) u(); }
        else if (kind === 3) p += 2;
      }
      return false;
    }
    if (id > 2 && id !== 0) return false;
    p = end;
  }
  return false;
}

export function jitExtension({ onEvent = () => {} } = {}) {
  const stats = { loads: 0, bytes: 0, ms: 0, failed: 0 };
  let ctx, orig, shimModule, trampModule;
  const modules = new Map();
  const yq = [], ych = new MessageChannel();
  ych.port1.onmessage = () => { const f = yq.shift(); if (f) f(); if (!yq.length && ych.port1.unref) ych.port1.unref(); };
  if (ych.port1.unref) ych.port1.unref();
  const yieldTask = (f) => { if (ych.port1.ref) ych.port1.ref(); yq.push(f); ych.port2.postMessage(0); };

  function extend(host, c) {
    orig = { ...host };
    ctx = c;
    shimModule = new WebAssembly.Module(shimBytes());
    trampModule = new WebAssembly.Module(TRAMPOLINE);
    return { ...host, spawn };
  }

  function spawn(pid, ptr, len, cacheable) {
    const k = ctx.k;
    const bytes = new Uint8Array(k.memory.buffer, ptr, len);
    let entry = cacheable ? modules.get(ptr + ':' + len) : undefined;
    if (!entry) {
      const jit = wantsJit(bytes);
      entry = { jit, mod: jit ? WebAssembly.compile(bytes.slice()) : null };
      if (cacheable) modules.set(ptr + ':' + len, entry);
    }
    if (!entry.jit) return orig.spawn(pid, ptr, len, cacheable);
    const P = { pid, dead: false, wake: null, timer: 0, slot: undefined };
    ctx.procs.set(pid, P);
    entry.mod.then((mod) => start(P, mod), (e) => { if (ctx.debug) ctx.log(`[jit] pid ${pid}: ${e.message}\n`); if (!P.dead) k.proc_crashed(pid, 4); });
  }

  // A copy of start() in boot/host.mjs, plus the "jit" import.
  async function start(P, mod) {
    const k = ctx.k, pid = P.pid;
    const alive = () => !P.dead && k.proc_state(pid) === P_RUN;
    const block = new WebAssembly.Suspending(async () => {
      if (!alive()) throw EXIT;
      k.proc_account(pid, performance.now() - P.t0);
      const ms = k.block_timeout(pid);
      await new Promise((resolve) => {
        P.wake = resolve;
        const fire = () => { if (P.wake === resolve) { P.wake = null; resolve(); } };
        if (ms === 0) yieldTask(fire);
        else if (ms > 0) P.timer = setTimeout(fire, ms);
      });
      clearTimeout(P.timer);
      if (!alive()) throw EXIT;
      P.t0 = performance.now();
      k.proc_resumed(pid, P.t0);
    });
    let inst;
    const jit = {
      load(p, n) {
        if (n > MAX_MODULE) return -2;
        const t0 = performance.now();
        try {
          const m = new WebAssembly.Module(new Uint8Array(inst.exports.memory.buffer, p, n));
          new WebAssembly.Instance(m, { e: inst.exports });
          stats.loads++; stats.bytes += n; stats.ms += performance.now() - t0;
          return 0;
        } catch (e) {
          stats.failed++;
          if (ctx.debug) ctx.log(`[jit] pid ${pid}: ${e.message}\n`);
          return -1;
        }
      },
    };
    try {
      const tramp = await WebAssembly.instantiate(trampModule, { k: { sys: k.syscall_pid }, p: { pid } });
      inst = await WebAssembly.instantiate(mod, { host: { syscall: tramp.exports.c, block }, jit });
      if (P.dead) return;
      const shim = await WebAssembly.instantiate(shimModule, { k: { mem: k.memory }, p: { mem: inst.exports.memory } });
      if (P.dead) return;
      const table = k.__indirect_function_table;
      const slot = table.grow(3);
      P.slot = slot;
      table.set(slot, shim.exports.i); table.set(slot + 1, shim.exports.o); table.set(slot + 2, shim.exports.s);
      k.proc_attach(pid, slot, slot + 1, slot + 2);
    } catch (e) {
      if (ctx.debug) ctx.log(`[jit] pid ${pid} failed to load: ${e.message}\n`);
      if (!P.dead) k.proc_crashed(pid, 4);
      return;
    }
    P.t0 = performance.now();
    k.proc_resumed(pid, P.t0);
    onEvent('start', pid);
    try {
      await WebAssembly.promising(inst.exports._start)();
    } catch (e) {
      if (e !== EXIT) {
        if (ctx.debug) ctx.log(`[jit] pid ${pid} trapped: ${e && e.message}\n`);
        if (!P.dead) k.proc_crashed(pid, 11);
      }
    }
  }
  return { extend, stats };
}
