// SPDX-License-Identifier: GPL-2.0-or-later
// The "machine" the kernel runs on. This file, the page, boot/audio.mjs (where sound
// samples leave) and boot/hostnet.mjs (the router's way out) are the only JavaScript in
// the system. This file does what firmware and a CPU would do: load the kernel, start
// programs (a program is its own WebAssembly instance with its own memory), and
// suspend/resume their stacks. It is never on the path of a system call: programs call
// the kernel's wasm export directly.
import { audio } from './audio.mjs';
import { hostnet } from './hostnet.mjs';

const EXIT = Symbol('exit');
const P_RUN = 1;

// Per-process copy shim, hand-assembled. It imports two memories (kernel "k",
// process "p") and exports:  i(kdst, usrc, len)  copy process -> kernel
//                            o(udst, ksrc, len)  copy kernel -> process
//                            s() -> pages        size of the process memory
// This is what lets the kernel reach a program's buffers without JavaScript.
// i and o check the process-side range themselves (address not 0, address + len within the
// process memory) and return 0, or -14 (-EFAULT) without copying. So a copy costs the
// kernel one call into the shim, not two (size, then copy).
const SHIM = new Uint8Array([
  0x00, 0x61, 0x73, 0x6d, 0x01, 0x00, 0x00, 0x00,
  0x01, 0x0c, 0x02, 0x60, 0x03, 0x7f, 0x7f, 0x7f, 0x01, 0x7f, 0x60, 0x00, 0x01, 0x7f, // types
  0x02, 0x13, 0x02, 0x01, 0x6b, 0x03, 0x6d, 0x65, 0x6d, 0x02, 0x00, 0x00,             // import k.mem
  0x01, 0x70, 0x03, 0x6d, 0x65, 0x6d, 0x02, 0x00, 0x00,                               // import p.mem
  0x03, 0x04, 0x03, 0x00, 0x00, 0x01,                                                 // functions
  0x07, 0x0d, 0x03, 0x01, 0x69, 0x00, 0x00, 0x01, 0x6f, 0x00, 0x01, 0x01, 0x73, 0x00, 0x02, // exports
  0x0a, 0x5e, 0x03,
  0x2b, 0x00,                                                                         // i(kdst, usrc, len):
  0x20, 0x01, 0x45, 0x04, 0x40, 0x41, 0x72, 0x0f, 0x0b,                               //   if (usrc == 0) return -14
  0x20, 0x01, 0xad, 0x20, 0x02, 0xad, 0x7c,                                           //   (i64)usrc + (i64)len
  0x3f, 0x01, 0xad, 0x42, 0x10, 0x86,                                                 //   (i64)memory.size(p) << 16
  0x56, 0x04, 0x40, 0x41, 0x72, 0x0f, 0x0b,                                           //   if (end > size) return -14
  0x20, 0x00, 0x20, 0x01, 0x20, 0x02, 0xfc, 0x0a, 0x00, 0x01,                         //   memory.copy k <- p
  0x41, 0x00, 0x0b,                                                                   //   return 0
  0x2b, 0x00,                                                                         // o(udst, ksrc, len):
  0x20, 0x00, 0x45, 0x04, 0x40, 0x41, 0x72, 0x0f, 0x0b,                               //   if (udst == 0) return -14
  0x20, 0x00, 0xad, 0x20, 0x02, 0xad, 0x7c,                                           //   (i64)udst + (i64)len
  0x3f, 0x01, 0xad, 0x42, 0x10, 0x86,                                                 //   (i64)memory.size(p) << 16
  0x56, 0x04, 0x40, 0x41, 0x72, 0x0f, 0x0b,                                           //   if (end > size) return -14
  0x20, 0x00, 0x20, 0x01, 0x20, 0x02, 0xfc, 0x0a, 0x01, 0x00,                         //   memory.copy p <- k
  0x41, 0x00, 0x0b,                                                                   //   return 0
  0x04, 0x00, 0x3f, 0x01, 0x0b,                                                       // s: memory.size p
]);

// Per-process syscall trampoline, hand-assembled. It imports the kernel's entry
// point k.sys(pid, nr, a..f) and a constant global p.pid, and exports
//   c(nr, a, b, c, d, e, f) = k.sys(pid, nr, a, b, c, d, e, f)
// A program's system call is: program -> trampoline -> kernel, all WebAssembly.
// The pid is fixed by the host when the process is created, so a program cannot
// pretend to be another process, and the kernel always knows who is calling.
const TRAMPOLINE = new Uint8Array([
  0x00, 0x61, 0x73, 0x6d, 0x01, 0x00, 0x00, 0x00,
  0x01, 0x18, 0x02,
  0x60, 0x07, 0x7f, 0x7f, 0x7f, 0x7f, 0x7f, 0x7f, 0x7f, 0x01, 0x7f,                   // type 0: 7 x i32 -> i32
  0x60, 0x08, 0x7f, 0x7f, 0x7f, 0x7f, 0x7f, 0x7f, 0x7f, 0x7f, 0x01, 0x7f,             // type 1: 8 x i32 -> i32
  0x02, 0x12, 0x02,
  0x01, 0x6b, 0x03, 0x73, 0x79, 0x73, 0x00, 0x01,                                     // import k.sys: func type 1
  0x01, 0x70, 0x03, 0x70, 0x69, 0x64, 0x03, 0x7f, 0x00,                               // import p.pid: const i32 global
  0x03, 0x02, 0x01, 0x00,                                                             // one function, type 0
  0x07, 0x05, 0x01, 0x01, 0x63, 0x00, 0x01,                                           // export "c" = function 1
  0x0a, 0x16, 0x01, 0x14, 0x00,
  0x23, 0x00, 0x20, 0x00, 0x20, 0x01, 0x20, 0x02, 0x20, 0x03, 0x20, 0x04, 0x20, 0x05, 0x20, 0x06, // global.get pid; local.get 0..6
  0x10, 0x00, 0x0b,                                                                   // call k.sys; end
]);

// Memory copier for fork's clone, hand-assembled. It imports the parent's memory "s" (0) and
// the child's "d" (1) and exports c(bytes): for each 4 KiB page, if the parent's page holds a
// non-zero byte, memory.copy it. The child's fresh memory is already zero, and a page that is
// never written is never faulted in by the OS: on a small program (whose 1 MiB stack region is
// mostly zero) this makes the copy about three times cheaper; on a full memory it costs the same
// as a plain copy (PERFORMANCE.md section 12).
const ZCOPY_BODY = [
  0x02, 0x02, 0x7f, 0x01, 0x7e,                                     // locals p, q: i32; (unused) i64
  0x03, 0x40,                                                       // loop pages
  0x02, 0x40,                                                       //  block skip
  0x02, 0x40,                                                       //   block nonzero
  0x20, 0x01, 0x21, 0x02,                                           //    q = p
  0x03, 0x40,                                                       //    loop words
  0x20, 0x02, 0x29, 0x03, 0x00, 0x20, 0x02, 0x29, 0x03, 0x08, 0x84, //     i64 at q | q+8
  0x20, 0x02, 0x29, 0x03, 0x10, 0x84, 0x20, 0x02, 0x29, 0x03, 0x18, 0x84, // | q+16 | q+24
  0x50, 0x45, 0x0d, 0x01,                                           //     non-zero: br nonzero
  0x20, 0x02, 0x41, 0x20, 0x6a, 0x22, 0x02,                         //     q += 32
  0x20, 0x01, 0x41, 0x80, 0x20, 0x6a, 0x49, 0x0d, 0x00,             //     q < p + 4096: again
  0x0b, 0x0c, 0x01,                                                 //    all zero: br skip
  0x0b,
  0x20, 0x01, 0x20, 0x01, 0x41, 0x80, 0x20, 0xfc, 0x0a, 0x01, 0x00, //   memory.copy d[p] <- s[p], 4096
  0x0b,
  0x20, 0x01, 0x41, 0x80, 0x20, 0x6a, 0x22, 0x01,                   //  p += 4096
  0x20, 0x00, 0x49, 0x0d, 0x00,                                     //  p < bytes: again
  0x0b, 0x0b,
];
const ZCOPY = new Uint8Array([
  0x00, 0x61, 0x73, 0x6d, 0x01, 0x00, 0x00, 0x00,
  0x01, 0x05, 0x01, 0x60, 0x01, 0x7f, 0x00,                                           // type (i32) -> ()
  0x02, 0x13, 0x02, 0x01, 0x73, 0x03, 0x6d, 0x65, 0x6d, 0x02, 0x00, 0x00,             // import s.mem
  0x01, 0x64, 0x03, 0x6d, 0x65, 0x6d, 0x02, 0x00, 0x00,                               // import d.mem
  0x03, 0x02, 0x01, 0x00, 0x07, 0x05, 0x01, 0x01, 0x63, 0x00, 0x00,                   // func c, exported
  0x0a, ZCOPY_BODY.length + 2, 0x01, ZCOPY_BODY.length, ...ZCOPY_BODY,
]);

// PROTOTYPE (recycled process memories, measurement only). Zero-filler for a recycled memory,
// made from the clone copier: c(bytes) looks at each 4 KiB page of the one imported memory and
// fills it with zeros only if it holds a non-zero byte, so clean pages are read, not written.
const ZCLEAR_BODY = [...ZCOPY_BODY];
{
  const at = ZCLEAR_BODY.findIndex((b, i, a) => b === 0xfc && a[i + 1] === 0x0a) - 7;
  ZCLEAR_BODY.splice(at, 11, 0x20, 0x01, 0x41, 0x00, 0x41, 0x80, 0x20, 0xfc, 0x0b, 0x00); // memory.fill(p, 0, 4096)
}
const ZCLEAR = new Uint8Array([
  0x00, 0x61, 0x73, 0x6d, 0x01, 0x00, 0x00, 0x00,
  0x01, 0x05, 0x01, 0x60, 0x01, 0x7f, 0x00,                                           // type (i32) -> ()
  0x02, 0x0a, 0x01, 0x01, 0x73, 0x03, 0x6d, 0x65, 0x6d, 0x02, 0x00, 0x00,             // import s.mem
  0x03, 0x02, 0x01, 0x00, 0x07, 0x05, 0x01, 0x01, 0x63, 0x00, 0x00,                   // func c, exported
  0x0a, ZCLEAR_BODY.length + 2, 0x01, ZCLEAR_BODY.length, ...ZCLEAR_BODY,
]);
// PROTOTYPE. Does this program import its memory (wasm-ld --import-memory)? Returns
// { module, name, min, max } read from the import section, or null (it defines its own).
function memImport(b) {
  let p = 8;
  const leb = () => { let r = 0, s = 0, c; do { c = b[p++]; r |= (c & 0x7f) << s; s += 7; } while (c & 0x80); return r >>> 0; };
  const str = () => { const n = leb(); const t = new TextDecoder().decode(b.subarray(p, p + n)); p += n; return t; };
  const limits = () => { const f = leb(), min = leb(); return { min, max: f & 1 ? leb() : undefined, flags: f }; };
  while (p < b.length) {
    const id = b[p++], size = leb(), end = p + size;
    if (id === 2) {
      for (let n = leb(); n > 0 && p < end; n--) {
        const module = str(), name = str(), kind = b[p++];
        if (kind === 0) leb();
        else if (kind === 1) { p++; limits(); }
        else if (kind === 2) { const l = limits(); return l.flags & ~1 ? undefined : { module, name, min: l.min, max: l.max }; }
        else if (kind === 3) p += 2;
        else if (kind === 4) { p++; leb(); }
        else return undefined;
      }
      return null;
    }
    if (id > 2) return null;
    p = end;
  }
  return null;
}

export function checkSupport() {
  const missing = [];
  if (typeof WebAssembly !== 'object') missing.push('WebAssembly');
  else {
    if (typeof WebAssembly.Suspending !== 'function') missing.push('WebAssembly JSPI (Chrome 137+, Firefox 153+, Safari 27+)');
    if (!WebAssembly.validate(SHIM)) missing.push('WebAssembly multi-memory');
  }
  return missing;
}

// extend: research hook, off by default. extend(hostImports, ctx) returns the imports the
// kernel gets instead (boot/worker-proto/ext.mjs uses it to run some processes in Workers).
// remote(url): how remote files are fetched (kernel/remote.c); a Promise of a fetch Response.
// The page passes fetch relative to its own folder; the Node tools read the build directory.
// onClipboard(text): the clipboard (clipd) has text for the computer's clipboard.
export async function boot({ kernel, initrd, cmdline = '', screen = null, log = () => {}, onIdle = () => {}, onFrame = () => {}, onPointerLock = () => {}, onClipboard = () => {}, debug = false, extend = null, store = null, storeFlags = 0, sound = {}, net = {}, remote = (url) => fetch(url) }) {
  const dec = new TextDecoder();
  let clipParts = null, clipLast = null; // pieces of the text on its way out, and the last whole one
  // What the device reports, for sysinfo. Browsers that do not say get a 4 GiB default.
  const deviceMemory = ((globalThis.navigator && globalThis.navigator.deviceMemory) || 4) * 2 ** 30;
  // yieldTask(f): run f after one turn of the event loop, without the 4 ms clamp that
  // browsers put on repeated setTimeout(0). Used when the kernel preempts a process.
  const yieldQueue = [];
  const yieldChannel = new MessageChannel();
  // A process that keeps yielding must not starve sleeping ones: some event loops serve a
  // steady stream of messages ahead of timers. So every yield first wakes sleepers that are due.
  const sleepers = new Set();
  // turnAt: when the event loop last had a turn that we know of. Two programs that only wake
  // each other (a writer filling a terminal and the terminal emptying it) resume through
  // promises alone, and no single run is long enough for the kernel's time slice: without a
  // forced turn the page would never draw, read a key or fire a timer again. So a program
  // that resumes more than TURN_MS after the last turn waits for one first (makeBlock).
  const TURN_MS = 8;
  let turnAt = performance.now();
  const turn = () => { turnAt = performance.now(); }; // called where a new turn begins: a timer, input, a yield
  yieldChannel.port1.onmessage = () => {
    turn();
    if (sleepers.size) { const now = performance.now(); for (const S of sleepers) if (S.deadline <= now) S.fire(); }
    const f = yieldQueue.shift();
    if (f) f();
    if (!yieldQueue.length && port.unref) port.unref(); // Node: do not keep the process alive when idle
  };
  const port = yieldChannel.port1;
  if (port.unref) port.unref();
  const yieldTask = (f) => { if (port.ref) port.ref(); yieldQueue.push(f); yieldChannel.port2.postMessage(0); };
  // The forced turn must be a whole one. Node serves up to a thousand messages in a row
  // before it looks at its timers again, so there it takes setImmediate (the test tools wait on timers).
  const fullTurn = typeof setImmediate === 'function' ? (f) => setImmediate(() => { turn(); f(); }) : yieldTask;
  const shimModule = await WebAssembly.compile(SHIM);
  const trampModule = await WebAssembly.compile(TRAMPOLINE);
  const zcopyModule = await WebAssembly.compile(ZCOPY);
  // ---- PROTOTYPE: recycled process memories (measurement only, not for main) ----
  // A program linked with --import-memory gets its memory from the host. With pooling on, the
  // memory of a process that ended goes to a small pool and the next process takes it, zeroed.
  // UCOS_POOL (Node) or ?pool= (page): 0 = a new memory per process, 1 = pool, zero with
  // Uint8Array.fill, 2 = pool, zero only the 4 KiB pages that hold something (wasm).
  // UCOS_POOL_NOZERO=1 skips the zeroing (to show what a process would then see).
  // UCOS_POOL_DETACH=1 clears a dead process's table slots even with the pool off.
  // UCOS_POOL_STATS=1 prints the counters when the machine goes idle.
  const penv = (n, d) => {
    const e = globalThis.process && globalThis.process.env && globalThis.process.env['UCOS_' + n.toUpperCase()];
    if (e !== undefined) return e;
    try { const q = new URLSearchParams(globalThis.location.search).get(n.toLowerCase().replace('_', '')); if (q !== null) return q; } catch { /* no page */ }
    return d;
  };
  const POOL = Number(penv('pool', '1')), POOL_MAX = Number(penv('pool_max', '32')), POOL_PAGES = Number(penv('pool_pages', '64'));
  const POOL_NOZERO = penv('pool_nozero', '0') === '1', POOL_DETACH = POOL > 0 || penv('pool_detach', '0') === '1';
  const pool = [];                // memories of ended processes, ready for the next one
  const pstat = { made: 0, reused: 0, pooled: 0, dropped: 0, zeroedPages: 0, defined: 0, cleared: 0 };
  const zclearModule = await WebAssembly.compile(ZCLEAR);
  const memInfo = new WeakMap();  // compiled module -> its memory import (memImport)
  const slotOwner = new Map();    // table slot -> the process record whose shim is in it
  // A memory of at least min pages and, when it comes from the pool, at most most pages
  // before growing (clone and migrate want exactly the size of the memory they copy).
  function takeMemory(info, most = Infinity) {
    if (POOL > 0 && info.max === undefined) {
      for (let i = pool.length - 1; i >= 0; i--) {
        const m = pool[i], pages = m.buffer.byteLength / 65536;
        if (pages > most) continue;
        pool.splice(i, 1);
        if (!POOL_NOZERO) {
          if (POOL === 2) new WebAssembly.Instance(zclearModule, { s: { mem: m } }).exports.c(pages * 65536);
          else new Uint8Array(m.buffer).fill(0);
          pstat.zeroedPages += pages;
        }
        if (pages < info.min) m.grow(info.min - pages);
        pstat.reused++;
        return m;
      }
    }
    pstat.made++;
    return new WebAssembly.Memory(info.max === undefined ? { initial: info.min } : { initial: info.min, maximum: info.max });
  }
  // The process record P is finished with its memory once its stack has ended (P.ended) and
  // its copy shim is out of the kernel's table (P.detached): only then may another process get it.
  function release(P) {
    if (P.ended && !P.detached && P.reaped && slotOwner.get(P.shimSlot) === P && POOL_DETACH) {
      // reaped and unwound: the kernel no longer calls this shim. Empty its three slots.
      for (let i = 0; i < 3; i++) table.set(P.shimSlot + i, null);
      slotOwner.delete(P.shimSlot);
      P.detached = true;
      pstat.cleared++;
    }
    if (!P.ended || !P.detached || !P.mem) return;
    const m = P.mem;
    P.mem = null;
    if (!P.poolable) return;
    if (POOL > 0 && pool.length < POOL_MAX && m.buffer.byteLength / 65536 <= POOL_PAGES) { pool.push(m); pstat.pooled++; }
    else pstat.dropped++;
  }
  const pstats = () => { if (penv('pool_stats', '0') === '1') (globalThis.process ? (s) => process.stderr.write(s) : log)(`[pool] mode ${POOL} ${JSON.stringify(pstat)} in pool ${pool.length}\n`); };
  // ---- end of the prototype's state ----
  const procs = new Map();        // pid -> { pid, dead, wake, timer, slot }
  const modules = new Map();      // cache of compiled programs
  const freeSlots = [];
  let k, table;
  const mem = () => new Uint8Array(k.memory.buffer);
  const rnd = new Uint32Array(1);
  let ktimer = 0, kgen = 0;

  function stop(P) {              // let a parked stack unwind
    P.dead = true;
    if (P.wake) { const w = P.wake; P.wake = null; w(); }
  }
  const host = {
    log(p, n) { log(dec.decode(mem().slice(p, p + n), { stream: true })); },
    // Passed bound, not wrapped in an arrow function: Chromium then calls it from wasm about
    // 2.5 times faster (120 ns instead of 330 ns), which is most of the cost of clock_gettime.
    now: performance.now.bind(performance),
    epoch: () => Date.now(),
    random() { crypto.getRandomValues(rnd); return rnd[0]; },
    memory: () => deviceMemory,
    fb_dirty() { onFrame(); },
    // /dev/dsp: samples go to the browser's audio thread, or a stand-in (boot/audio.mjs)
    ...audio(() => k, { log, ...sound }),
    // persistence (boot/store.mjs); without a store the kernel never calls these
    ...(store ? store.imports : { store_kick() {}, store_fetch() {}, store_wipe() {} }),
    // Remote files: the kernel asks once per file, on its first open (see the block below).
    fetch(id, p, n, dst, size, gz) {
      const url = new TextDecoder().decode(mem().slice(p, p + n));
      queueMicrotask(() => fetchRemote(id, url, dst, size, gz)); // never call back into the kernel from inside an import
    },
    // The window manager captured (1) or released (0) the mouse for a fullscreen game: the
    // page locks or unlocks the browser's pointer (boot/page.mjs).
    pointer_lock(on) { onPointerLock(!!on); },
    // /dev/hostnet: what the page can do on the router's behalf (boot/hostnet.mjs)
    ...hostnet(() => k, net),
    // The kernel's timers (TCP retransmission, loopback delivery): call timer_fire in ms
    // milliseconds, 0 = on the next turn of the event loop, <0 = cancel. One at a time.
    timer(ms) {
      clearTimeout(ktimer);
      const g = ++kgen;
      if (ms < 0) return;
      const fire = () => { if (g === kgen) k.timer_fire(); };
      if (ms === 0) yieldTask(fire); else ktimer = setTimeout(() => { turn(); fire(); }, ms);
    },
    clip_out(p, n, flags) {
      if (flags & 1) clipParts = [];
      if (!clipParts) return;
      if (flags & 4) { clipParts = null; return; }
      if (n) clipParts.push(mem().slice(p, p + n));
      if (!(flags & 2)) return;
      const all = new Uint8Array(clipParts.reduce((s, a) => s + a.length, 0));
      let o = 0;
      for (const a of clipParts) { all.set(a, o); o += a.length; }
      clipParts = null;
      clipLast = new TextDecoder().decode(all);
      onClipboard(clipLast);
    },
    wake(pid) {
      const P = procs.get(pid);
      if (P && P.wake) { const w = P.wake; P.wake = null; w(); }
    },
    reap(pid) {
      const P = procs.get(pid);
      if (!P) return;
      procs.delete(pid);
      stop(P);
      if (P.slot !== undefined) freeSlots.push(P.slot);
      P.reaped = true;
      if (P.detached === undefined) P.detached = true; // never attached: nothing of it is in the table
      release(P);
      if (procs.size === 0) queueMicrotask(() => { if (procs.size === 0) { pstats(); onIdle(); } });
    },
    spawn(pid, ptr, len, cacheable) {
      const P = { pid, dead: false, wake: null, timer: 0, slot: undefined };
      procs.set(pid, P);
      load(P, ptr, len, cacheable);
    },
    // execve: the same pid gets a new program. The old instance is inside this very system
    // call; the kernel returns -ERESTARTSYS to it, and its block() finds it dead and throws
    // EXIT, which ends its stack without running any more of its code. Its memory goes with it.
    exec(pid, ptr, len, cacheable) {
      const old = procs.get(pid);
      const P = { pid, dead: false, wake: null, timer: 0, slot: undefined };
      if (old) { P.slot = old.slot; old.slot = undefined; stop(old); }
      procs.set(pid, P);
      load(P, ptr, len, cacheable);
    },
    // fork's primitive: a new instance of the parent's module, with a copy of its memory and
    // of its exported mutable globals, made right now (the parent is inside this call, so its
    // memory does not change). The child then starts at its export __fork_child.
    // Returns 0, or -errno: -ENOEXEC if the program has no __fork_child, -ENOMEM if it failed.
    clone(ppid, cpid) {
      const PP = procs.get(ppid);
      if (!PP || !PP.inst || typeof PP.inst.exports.__fork_child !== 'function') return -8;
      const P = { pid: cpid, dead: false, wake: null, timer: 0, slot: undefined };
      try {
        const src = PP.mem;
        instantiate(P, PP.mod, new WebAssembly.Instance(trampModule, { k: { sys: k.syscall_pid }, p: { pid: cpid } }), src.buffer.byteLength / 65536);
        const dst = P.mem;
        const grow = (src.buffer.byteLength - dst.buffer.byteLength) / 65536;
        if (grow > 0) dst.grow(grow);
        const bytes = src.buffer.byteLength;
        if (bytes <= 0xfffff000) new WebAssembly.Instance(zcopyModule, { s: { mem: src }, d: { mem: dst } }).exports.c(bytes);
        else new Uint8Array(dst.buffer).set(new Uint8Array(src.buffer)); // a full 4 GiB memory: c() takes a 32-bit size
        for (const name of mutableGlobals(PP)) P.inst.exports[name].value = PP.inst.exports[name].value;
        attach(P);
      } catch (e) {
        if (debug) log(`[host] clone of pid ${ppid} failed: ${e && e.message}\n`);
        if (P.slot !== undefined) freeSlots.push(P.slot);
        P.ended = P.reaped = true; // it never ran
        if (P.detached === undefined) P.detached = true;
        release(P);
        return -12;
      }
      procs.set(cpid, P);
      queueMicrotask(() => run(P, '__fork_child'));
      return 0;
    },
  };
  // migrate: the same pid continues in a new instance with a fresh memory of the same size,
  // holding only the ranges the process listed (u32 start, length pairs at ptr in its memory).
  // Outside them it holds what a new instance holds: the module's data segments, else zero.
  // The old instance is inside this call; like exec, it is thrown away when it asks to wait.
  // Returns 0, or -errno and nothing changed: -ENOEXEC without __migrate_resume, -EFAULT for a
  // range outside memory, -ENOMEM if the new instance cannot be made.
  host.migrate = (pid, ptr, n) => {
    const PP = procs.get(pid);
    if (!PP || !PP.inst || typeof PP.inst.exports.__migrate_resume !== 'function') return -8;
    const src = PP.mem, bytes = src.buffer.byteLength;
    const r = new Uint32Array(src.buffer, ptr, n * 2).slice();
    for (let i = 0; i < n; i++) if (r[2 * i] + r[2 * i + 1] > bytes) return -14;
    const P = { pid, dead: false, wake: null, timer: 0, slot: undefined };
    try {
      instantiate(P, PP.mod, new WebAssembly.Instance(trampModule, { k: { sys: k.syscall_pid }, p: { pid } }), bytes / 65536);
      const dst = P.mem;
      const grow = (bytes - dst.buffer.byteLength) / 65536;
      if (grow > 0) dst.grow(grow);
      const s8 = new Uint8Array(src.buffer), d8 = new Uint8Array(dst.buffer);
      for (let i = 0; i < n; i++) if (r[2 * i + 1]) d8.set(s8.subarray(r[2 * i], r[2 * i] + r[2 * i + 1]), r[2 * i]);
      for (const name of mutableGlobals(PP)) P.inst.exports[name].value = PP.inst.exports[name].value;
      P.slot = PP.slot;
      attach(P);
    } catch (e) {
      if (debug) log(`[host] migrate of pid ${pid} failed: ${e && e.message}\n`);
      P.ended = true; // it never ran; if its shim reached the table, the old one is gone: not handled here
      if (P.detached === undefined) P.detached = true;
      release(P);
      return -12;
    }
    PP.slot = undefined;
    stop(PP);
    procs.set(pid, P);
    queueMicrotask(() => run(P, '__migrate_resume'));
    return 0;
  };
  function load(P, ptr, len, cacheable) {
    const key = ptr + ':' + len;
    let compiled = cacheable ? modules.get(key) : undefined;
    if (!compiled) {
      const bytes = mem().slice(ptr, ptr + len);
      compiled = WebAssembly.compile(bytes).then((mod) => { memInfo.set(mod, memImport(bytes)); return mod; });
      if (cacheable) modules.set(key, compiled);
    }
    compiled.then((mod) => start(P, mod), (e) => { if (debug) log(`[host] pid ${P.pid}: ${e.message}\n`); if (!P.dead) k.proc_crashed(P.pid, 4); });
  }
  // The names of the exported globals that can be written (the stack pointer, at least, when
  // the program is linked with --export=__stack_pointer), found once per module.
  const globalNames = new WeakMap();
  function mutableGlobals(P) {
    let names = globalNames.get(P.mod);
    if (!names) {
      names = [];
      for (const [name, v] of Object.entries(P.inst.exports)) {
        if (!(v instanceof WebAssembly.Global)) continue;
        try { v.value = v.value; names.push(name); } catch { /* immutable */ }
      }
      globalNames.set(P.mod, names);
    }
    return names;
  }

  function makeBlock(P) {
    const pid = P.pid;
    const alive = () => !P.dead && k.proc_state(pid) === P_RUN;
    // block(): park this program's stack until the kernel wakes it or a timeout passes.
    return new WebAssembly.Suspending(async () => {
      if (!alive()) throw EXIT;
      k.proc_account(pid, performance.now() - P.t0);
      const ms = k.block_timeout(pid);
      if (ms !== -2) await new Promise((resolve) => { // -2: do not wait (a signal handler is to run)
        P.wake = resolve;
        const fire = () => { if (P.wake === resolve) { P.wake = null; resolve(); } };
        if (ms === 0) yieldTask(fire);
        else if (ms > 0) { P.deadline = performance.now() + ms; P.fire = fire; sleepers.add(P); P.timer = setTimeout(() => { turn(); fire(); }, ms); }
      });
      sleepers.delete(P);
      clearTimeout(P.timer);
      let now = performance.now();
      if (now - turnAt > TURN_MS) { await new Promise(fullTurn); now = performance.now(); } // see turnAt
      if (!alive()) throw EXIT;
      k.set_current(pid);
      P.t0 = now;
      k.proc_resumed(pid, P.t0);
    });
  }
  // The program instance (synchronous: clone needs it within the parent's system call).
  // PROTOTYPE: a program that imports its memory gets one from takeMemory (most: see there).
  function instantiate(P, mod, tramp, most) {
    P.mod = mod;
    const imports = { host: { syscall: tramp.exports.c, block: makeBlock(P) } };
    const info = memInfo.get(mod);
    if (info) {
      P.mem = takeMemory(info, most);
      P.poolable = info.max === undefined;
      (imports[info.module] ||= {})[info.name] = P.mem;
    }
    P.inst = new WebAssembly.Instance(mod, imports);
    if (!info) { P.mem = P.inst.exports.memory; P.poolable = false; pstat.defined++; }
  }
  // The copy shim, in the kernel's table (an exec reuses the slots of the program it replaces).
  function attach(P) {
    const shim = new WebAssembly.Instance(shimModule, { k: { mem: k.memory }, p: { mem: P.mem } });
    const slot = P.slot !== undefined ? P.slot : freeSlots.length ? freeSlots.pop() : table.grow(3);
    P.slot = slot;
    // PROTOTYPE: whoever had its shim in these slots (an exec or migrate's old instance, or a
    // dead process whose slots were handed on) is out of the table from here.
    const prev = slotOwner.get(slot);
    slotOwner.set(slot, P);
    P.shimSlot = slot;
    P.detached = false;
    table.set(slot, shim.exports.i);
    table.set(slot + 1, shim.exports.o);
    table.set(slot + 2, shim.exports.s);
    k.proc_attach(P.pid, slot, slot + 1, slot + 2);
    if (prev && prev !== P) { prev.detached = true; release(prev); }
  }
  async function start(P, mod) {
    if (P.dead) return;
    const pid = P.pid;
    try {
      const tramp = await WebAssembly.instantiate(trampModule, { k: { sys: k.syscall_pid }, p: { pid } });
      if (P.dead) return;
      instantiate(P, mod, tramp);
      attach(P);
    } catch (e) {
      if (debug) log(`[host] pid ${pid} failed to load: ${e.message}\n`);
      P.ended = true;
      if (P.detached === undefined) P.detached = true;
      release(P);
      if (!P.dead) k.proc_crashed(pid, 4);
      return;
    }
    await run(P, '_start');
  }
  // Run the program from an entry point (_start, or __fork_child in a cloned process).
  async function run(P, entry) {
    if (P.dead) { P.ended = true; release(P); return; }
    const pid = P.pid;
    k.set_current(pid);
    P.t0 = performance.now();
    k.proc_resumed(pid, P.t0);
    try {
      await WebAssembly.promising(P.inst.exports[entry])();
      // An entry point must not return; one that does has nowhere to go.
      if (!P.dead && k.proc_state(pid) === P_RUN) k.proc_crashed(pid, 11);
    } catch (e) {
      if (e !== EXIT) {           // a wasm trap: bad memory access, unreachable, stack overflow
        if (debug) log(`[host] pid ${pid} trapped: ${e && e.message}\n`);
        if (!P.dead) k.proc_crashed(pid, 11);
      }
    }
    P.ended = true; // PROTOTYPE: its stack is gone, nothing of this instance runs again
    release(P);
  }

  // ---- remote files and imports (kernel/remote.c) ----
  // Bytes go straight from the response (or the dropped file) into a kernel buffer, one chunk
  // at a time; the kernel hashes them as they arrive. No copy of the whole file is kept here.
  // pump() resolves 1 when the stream ended, 0 when it failed, -1 when the kernel refused the
  // bytes (it has then ended the transfer itself: do not call remote_end, the id may be reused).
  async function pump(id, stream, dst, size) {
    const reader = stream.getReader();
    let got = 0;
    try {
      for (;;) {
        const { done, value } = await reader.read();
        if (done) return 1;
        if (got + value.length > size) { reader.cancel().catch(() => {}); return 0; }
        mem().set(value, dst + got); // a fresh view each time: kernel memory may have grown meanwhile
        if (k.remote_data(id, value.length) < 0) { reader.cancel().catch(() => {}); return -1; }
        got += value.length;
      }
    } catch { return 0; }
  }
  // A .gz copy unpacked with the browser's own decoder. A server that already sent it with
  // Content-Encoding: gzip hands over the plain bytes, so look at the first two bytes.
  async function gunzip(body) {
    const reader = body.getReader();
    let first = await reader.read(); // before the stream exists: it starts pulling at once
    const plain = new ReadableStream({
      async pull(c) { const r = first || await reader.read(); first = null; if (r.done) c.close(); else c.enqueue(r.value); },
      cancel(why) { return reader.cancel(why); },
    });
    return !first.done && first.value[0] === 0x1f && first.value[1] === 0x8b ? plain.pipeThrough(new DecompressionStream('gzip')) : plain;
  }
  async function fetchRemote(id, url, dst, size, gz) {
    let ok = 0;
    try {
      let r = gz ? await remote(url + '.gz').catch(() => null) : null;
      let body;
      if (r && r.ok) body = await gunzip(r.body);
      else {
        r = await remote(url);
        if (!r.ok) throw new Error(`HTTP ${r.status}`);
        body = r.body;
      }
      ok = await pump(id, body, dst, size);
    } catch (e) { log(`[host] ${url}: ${e && e.message || e}\n`); }
    if (ok >= 0) k.remote_end(id, ok);
  }
  // A file from outside (dropped onto the page): becomes the regular file at path.
  // Resolves 0, or a negative errno (-5 EIO if the bytes did not arrive or the name is taken).
  async function importFile(path, blob) {
    const name = new TextEncoder().encode(path);
    if (name.length >= 256) return -36;
    mem().set(name, k.remote_scratch());
    const id = k.import_begin(name.length, blob.size);
    if (id < 0) return id;
    const ok = await pump(id, blob.stream(), k.remote_buf(id), blob.size);
    return ok < 0 || k.remote_end(id, ok) < 0 ? -5 : 0;
  }
  // ---- end of remote files ----

  const imports = extend ? extend(host, { get k() { return k; }, procs, log, debug }) : host;
  const { instance } = await WebAssembly.instantiate(kernel, { host: imports });
  k = instance.exports;
  table = k.__indirect_function_table;
  const put = (bytes) => { const p = k.boot_alloc(bytes.length); mem().set(bytes, p); return p; };
  const initrdPtr = put(initrd);
  const cmdPtr = put(new TextEncoder().encode(cmdline + '\0'));
  if (screen) k.fb_resize(screen.width, screen.height);
  if (store) store.preboot(k, put, storeFlags); // the stored layer goes over the image inside kmain, before init starts
  const rc = k.kmain(initrdPtr, initrd.length, cmdPtr);
  if (store) store.started();
  return {
    k, rc, procs, pool, pstat,
    memory: k.memory,
    // Screen: the kernel owns the pixels; the host only shows them.
    frame() { return { addr: k.fb_addr(), width: k.fb_width(), height: k.fb_height() }; },
    // The rectangle written since the last call, { x, y, w, h } (w = 0: nothing), and a new one starts.
    damage() {
      const d = new Uint32Array(k.memory.buffer, k.fb_damage(), 4);
      return d[0] > d[2] ? { x: 0, y: 0, w: 0, h: 0 } : { x: d[0], y: d[1], w: d[2] - d[0] + 1, h: d[3] - d[1] + 1 };
    },
    resize(width, height) { k.fb_resize(width, height); },
    // Input: Linux evdev triples (type, code, value); a batch ends with (0, 0, 0).
    input(type, code, value) { turn(); k.input_event(type, code, value); },
    consoleInput(str) { turn(); for (const b of new TextEncoder().encode(str)) k.console_input(b); },
    consoleEOF() { k.console_input(-1); },
    importFile,
    // The last text the clipboard sent out for the computer's clipboard (tests read it).
    get clipboardOut() { return clipLast; },
    // Text pasted into the page: becomes /dev/hostclip's next record (clipd adds it to the
    // clipboard). At most 1 MiB of UTF-8. Returns false if it was not taken.
    hostPaste(str) {
      const bytes = new TextEncoder().encode(str);
      const p = k.hostclip_buf(bytes.length);
      if (!p) return false;
      mem().set(bytes, p);
      k.hostclip_ready(bytes.length);
      return true;
    },
  };
}
