// SPDX-License-Identifier: GPL-2.0-or-later
// The "machine" the kernel runs on. This file, the page, boot/audio.mjs (where sound
// samples leave) and boot/hostnet.mjs (the router's way out) are the only JavaScript in
// the system. This file does what firmware and a CPU would do: load the kernel, start
// programs (a program is its own WebAssembly instance with its own memory), and
// suspend/resume their stacks. It is never on the path of a system call: programs call
// the kernel's wasm export directly.
import { audio } from './audio.mjs';
import { hostnet } from './hostnet.mjs';
import { rewrite, regionShim, maskFor, growThunk, zeroScan, zeroSkipCopy } from './sfi.mjs';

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
export async function boot({ kernel, initrd, cmdline = '', screen = null, log = () => {}, onIdle = () => {}, onFrame = () => {}, onPointerLock = () => {}, onClipboard = () => {}, debug = false, extend = null, store = null, storeFlags = 0, sound = {}, net = {}, remote = (url) => fetch(url), sfi = undefined }) {
  // PROTOTYPE (boot/sfi.mjs): programs rewritten at load to live in regions of one shared memory.
  // sfi: 'mask', 'trap', 'wmask' or 'add', with '+dyn' and '+sp' added; unset = a memory per process.
  // Under Node the switches come from the environment when the caller gives none.
  const env = (globalThis.process && globalThis.process.env) || {};
  // PROTOTYPE (hybrid), more switches. Node: UCOS_SFI_NAME; page: ?sfi_name=
  //   GROW=1      regions come in size classes (powers of two from MINCLASS, default 1 MiB) and a
  //               region that memory.grow outgrows is made larger, in place or by moving it. Needs +dyn.
  //   POOL=bytes  several shared memories of about this size instead of one; an empty one is dropped
  //               (SPARE, default 1, empty ones are kept). INPLACE=0: never grow in place, always move.
  //   POLICY=ownfirst K=n   a memory of its own while fewer than n are alive, regions beyond
  //   POLICY=regions        regions, except: OWN=name,name (programs that get a memory of their own)
  //                         and PROMOTE=bytes (a program whose last run reached this size starts in
  //                         its own memory; pmigrate of a process of this size moves it to its own)
  //   ZERO=reach|full|scan|stack|pages|none   how a freed region is zeroed (see zeroRegion)
  //   COMPACT=1   after each release, move regions down inside their pool; in a +dual mode also
  //               move the processes of other pools into the first pool ("home") when it has
  //               room, so that the other pools empty and are dropped
  //   mode +dual  every program imports two memories, its pool and the home pool, and each
  //               access is written for both; a running process can then be moved to the home pool
  //   mode +opt   trap modes: leave out checks the rewriter can show to be covered (boot/sfi.mjs)
  //   SAMPLE=ms,file   Node only: append Pss and counters to file every ms
  const sfiArg = sfi === undefined ? Object.fromEntries(Object.entries(env).filter(([k]) => k.startsWith('UCOS_SFI')).map(([k, v]) => [k === 'UCOS_SFI' ? 'mode' : k.slice(9).toLowerCase(), v])) : (typeof sfi === 'string' ? { mode: sfi } : (sfi || {}));
  let SFI = null;
  const MiB = 2 ** 20;
  if (sfiArg.mode) {
    const parts = String(sfiArg.mode).split('+');
    SFI = { mode: parts[0], dyn: parts.includes('dyn'), sp: parts.includes('sp'), opt: parts.includes('opt'), dual: parts.includes('dual'), size: Number(sfiArg.region || 16 * MiB), guard: 65536,
            zero: sfiArg.zero || 'reach', max: Number(sfiArg.max || 2 ** 31),
            grow: !!Number(sfiArg.grow || 0), minClass: Number(sfiArg.minclass || MiB), pool: Number(sfiArg.pool || 0), spare: Number(sfiArg.spare === undefined ? 1 : sfiArg.spare),
            inplace: sfiArg.inplace !== '0', policy: sfiArg.policy || 'regions', K: Number(sfiArg.k || 0),
            ownNames: new Set(String(sfiArg.own || '').split(',').filter(Boolean)), promote: Number(sfiArg.promote || 0), compact: !!Number(sfiArg.compact || 0) };
    if (SFI.zero === 'used') SFI.zero = 'pages';   // the earlier prototype's name
    if (SFI.grow && !SFI.dyn) throw new Error('sfi: GROW needs a +dyn mode (a constant mode has the region size in its code)');
    SFI.host = SFI.grow;
  }
  const sfiStats = { mode: sfiArg.mode || 'own', memories: 0, memoryBytes: 0, regions: 0, released: 0, live: 0, liveMax: 0, sharedBytes: 0, fallback: 0, fallbackWhy: [],
                     rewriteMs: 0, rewritten: 0, bytesIn: 0, bytesOut: 0, zeroMs: 0, zeroBytes: 0, zeroFilled: 0,
                     pools: 0, poolsDropped: 0, poolsMax: 0, grows: 0, growInPlace: 0, moves: 0, moveMs: 0, moveBytes: 0, moveMaxMs: 0, growFail: 0, compactMoves: 0,
                     ownStarts: 0, regionStarts: 0, liveOwnMax: 0, promoted: 0, evacuated: 0, evacBytes: 0, evacMs: 0 };
  const sfiInfo = new WeakMap();   // rewritten module -> what rewrite() returned
  const pools = [];                // the shared memories: { id, mem, free: [{ b, n }] by address, top, live }
  const lastPeak = new Map();      // program (ptr:len) -> pages its last run reached
  const byId = new Map();          // __sfi_id -> the process, for the grow call
  let home = null;                 // +dual: the pool every program imports as its second memory
  let skipCopyModule = null;
  let regionShimModule = null, thunkModule = null, scanModule = null, poolSeq = 0, idSeq = 0, liveOwn = 0, compactQueued = false;
  const view = (p) => (p.u8 !== undefined && p.u8.buffer === p.mem.buffer ? p.u8 : (p.u8 = new Uint8Array(p.mem.buffer)));
  function poolNew() {
    const p = { id: poolSeq++, mem: new WebAssembly.Memory({ initial: 1, maximum: SFI.max / 65536 }), free: [], top: 65536, live: 0, u8: undefined, scan: null };
    pools.push(p); sfiStats.memories++; sfiStats.pools++;
    if (pools.length > sfiStats.poolsMax) sfiStats.poolsMax = pools.length;
    return p;
  }
  // n bytes of pool p: the first free extent that holds them (lowest address), else at the top
  // if that stays at or below cap. -1: no room. Free bytes are always zero.
  function take(p, n, cap) {
    for (let i = 0; i < p.free.length; i++) {
      const f = p.free[i];
      if (f.n >= n) { const b = f.b; if (f.n === n) p.free.splice(i, 1); else { f.b += n; f.n -= n; } return b; }
    }
    if (p.top + n > cap) return -1;
    const have = p.mem.buffer.byteLength;
    try { if (p.top + n > have) p.mem.grow((p.top + n - have) / 65536); } catch { return -1; }
    const b = p.top; p.top += n;
    return b;
  }
  function give(p, b, n) {
    let i = 0;
    while (i < p.free.length && p.free[i].b < b) i++;
    p.free.splice(i, 0, { b, n });
    if (i + 1 < p.free.length && b + n === p.free[i + 1].b) { p.free[i].n += p.free[i + 1].n; p.free.splice(i + 1, 1); }
    if (i > 0 && p.free[i - 1].b + p.free[i - 1].n === b) { p.free[i - 1].n += p.free[i].n; p.free.splice(i, 1); i--; }
    if (p.free[i].b + p.free[i].n === p.top) { p.top = p.free[i].b; p.free.splice(i, 1); }
  }
  // The size of the region for a program of so many pages: one size for all, or a class.
  const sizeFor = (pages) => (!SFI.grow ? SFI.size : Math.max(SFI.minClass, pages <= 1 ? 65536 : (1 << (32 - Math.clz32(pages * 65536 - 1))) >>> 0));
  // A region is size + guard bytes. Pools are tried in the order they were made, so the later
  // ones empty first. A pool takes new regions up to its soft size (POOL); an empty pool takes
  // one region of any size.
  function regionAlloc(size) {
    const n = size + SFI.guard, soft = SFI.pool || SFI.max;
    let p, b = -1;
    for (p of pools) {
      b = take(p, n, Math.min(SFI.max, Math.max(soft, p.mem.buffer.byteLength, p.live === 0 ? p.top + n : 0)));
      if (b >= 0) break;
    }
    if (b < 0) {
      p = poolNew();
      b = take(p, n, Math.min(SFI.max, Math.max(soft, p.top + n)));
      if (b < 0) { pools.pop(); sfiStats.poolsDropped++; throw new Error('no room left in the shared memory'); }
    }
    p.live++;
    sfiStats.regions++; sfiStats.live++;
    if (sfiStats.live > sfiStats.liveMax) sfiStats.liveMax = sfiStats.live;
    if (p.top > sfiStats.sharedBytes) sfiStats.sharedBytes = p.top;
    return { p, b };
  }
  // How far from its base a program could have written: what must be zero before the next tenant.
  function reach(P) {
    const e = P.inst.exports;
    if (SFI.mode === 'add' || (SFI.dyn && SFI.mode === 'trap')) return e.__sfi_pages.value * 65536;
    if (SFI.dyn && SFI.mode === 'mask') return Math.min((e.__sfi_lim.value >>> 0) + 1, P.rsize) + SFI.guard;
    return P.rsize + SFI.guard;
  }
  // Zero what a tenant leaves. reach: one fill up to reach(P). full: one fill of the whole
  // region and guard. scan: look at each 4 KiB page up to reach(P), fill the ones that are not
  // zero. stack: scan the stack (below the first stack pointer), fill the rest up to reach(P).
  // pages: fill the program's pages only (not safe in a constant mode). none: nothing (not safe).
  function zeroRegion(P) {
    const p = P.pool, b = P.region, t = performance.now();
    let n = SFI.zero === 'none' ? 0 : SFI.zero === 'full' ? P.rsize + SFI.guard : SFI.zero === 'pages' ? P.inst.exports.__sfi_pages.value * 65536 : reach(P), filled = n;
    if (n && (SFI.zero === 'scan' || SFI.zero === 'stack')) {
      if (!scanModule) scanModule = new WebAssembly.Module(zeroScan());
      if (!p.scan) p.scan = new WebAssembly.Instance(scanModule, { m: { mem: p.mem } }).exports.z;
      const sp = SFI.zero === 'scan' ? n : Math.min(n, ((sfiInfo.get(P.mod).spTop || 0) + 4095) & ~4095);
      filled = p.scan(b, b + sp) * 4096 + (n - sp);
      if (n > sp) view(p).fill(0, b + sp, b + n);
    } else if (n) view(p).fill(0, b, b + n);
    sfiStats.zeroMs += performance.now() - t; sfiStats.zeroBytes += n; sfiStats.zeroFilled += filled;
  }
  // Give a region back, zeroed: when its process is gone (reaped, or replaced by exec or
  // migrate) AND its stack has ended. Until then the old instance may still run a few
  // instructions on its way out. The last region of a pool: the pool is dropped instead (no
  // zeroing), unless it is to be kept as a spare.
  function release(P) {
    if (P.gone || P.running || !P.dead) return;
    P.gone = true;
    if (P.region === undefined) {
      if (P.own) { liveOwn--; if (P.key && P.inst && P.inst.exports.memory) lastPeak.set(P.key, P.inst.exports.memory.buffer.byteLength / 65536); }
      return;
    }
    const p = P.pool;
    if (P.key && P.inst.exports.__sfi_pages.value) lastPeak.set(P.key, P.inst.exports.__sfi_pages.value);
    if (P.sid !== undefined) byId.delete(P.sid);
    freeRegion(P);
    P.region = undefined;
    sfiStats.released++; sfiStats.live--;
    if (SFI.compact && !compactQueued) { compactQueued = true; queueMicrotask(compact); }
  }
  // The place of P's region goes back to its pool, zeroed; or the whole pool is dropped.
  function freeRegion(P) {
    const p = P.pool;
    if (p !== home && p.live === 1 && pools.filter((q) => q.live === 0).length >= SFI.spare) {
      pools.splice(pools.indexOf(p), 1); sfiStats.poolsDropped++;
    } else { zeroRegion(P); give(p, P.region, P.rsize + SFI.guard); }
    p.live--;
  }
  // +dual: move a process from its pool to the home pool, which it imported as its second
  // memory when it was made. Copy, set the base, flip __sfi_sel, give the kernel a shim on the
  // home pool. As for a move inside a pool, no address of the old place is held anywhere.
  function evacuate(P) {
    const e = P.inst.exports;
    if (!home || P.pool === home || e.__sfi_sel.value) return false;
    const n = P.rsize + SFI.guard, nb = take(home, n, Math.max(SFI.pool || SFI.max, home.mem.buffer.byteLength));
    if (nb < 0) return false;
    const bytes = e.__sfi_pages.value * 65536, t = performance.now();
    skipCopy(P.pool, home)(P.region, nb, bytes);
    e.__sfi_base.value = nb; e.__sfi_sel.value = 1;
    freeRegion(P);
    home.live++;
    P.pool = home; P.region = nb;
    attach(P);
    sfiStats.evacuated++; sfiStats.evacBytes += bytes; sfiStats.evacMs += performance.now() - t;
    return true;
  }
  // c(src, dst, bytes) from pool a to pool b that skips pages of zeros (boot/sfi.mjs).
  function skipCopy(a, b) {
    if (!skipCopyModule) skipCopyModule = new WebAssembly.Module(zeroSkipCopy());
    if (a === b) return a.copy || (a.copy = new WebAssembly.Instance(skipCopyModule, { s: { mem: a.mem }, d: { mem: a.mem } }).exports.c);
    return new WebAssembly.Instance(skipCopyModule, { s: { mem: a.mem }, d: { mem: b.mem } }).exports.c;
  }
  // Move a region inside its pool: copy the program's pages, point its base at the copy, zero
  // and free the old place. The program's code holds no address of the shared memory (it adds
  // __sfi_base just before each access), the kernel reaches it only through the shim, which
  // reads the same global, and the host's own uses read P.region.
  function moveTo(P, nb, size) {
    const p = P.pool, e = P.inst.exports, bytes = e.__sfi_pages.value * 65536, t = performance.now();
    skipCopy(p, p)(P.region, nb, bytes);   // the new place is zero: only pages that hold something are written
    e.__sfi_base.value = nb;
    zeroRegion(P);
    give(p, P.region, P.rsize + SFI.guard);
    P.region = nb; P.rsize = size;
    e.__sfi_max.value = size / 65536;
    const ms = performance.now() - t;
    sfiStats.moves++; sfiStats.moveBytes += bytes; sfiStats.moveMs += ms;
    if (ms > sfiStats.moveMaxMs) sfiStats.moveMaxMs = ms;
    if (sfiArg.movelog) sfiStats.moveLog = (sfiStats.moveLog || []).concat([[bytes, size, +ms.toFixed(3)]]);
  }
  // memory.grow went past the region (called from the program, through its __sfi_tab).
  // 1: the region now holds `pages` pages. 0: it cannot.
  function growRegion(id, pages) {
    const P = byId.get(id);
    pages >>>= 0;
    if (!P || P.region === undefined || pages * 65536 + SFI.guard + 65536 > SFI.max) { sfiStats.growFail++; return 0; }
    const p = P.pool, size = sizeFor(pages), extra = size - P.rsize, end = P.region + P.rsize + SFI.guard;
    sfiStats.grows++;
    if (SFI.inplace) {            // room right after the region: the top of the pool, or a free extent
      if (end === p.top) {
        const have = p.mem.buffer.byteLength;
        if (p.top + extra <= SFI.max) {
          try { if (p.top + extra > have) p.mem.grow((p.top + extra - have) / 65536); p.top += extra; P.rsize = size; P.inst.exports.__sfi_max.value = size / 65536; sfiStats.growInPlace++; return 1; } catch { /* try a move */ }
        }
      } else {
        const f = p.free.find((x) => x.b === end);
        if (f && f.n >= extra) {
          if (f.n === extra) p.free.splice(p.free.indexOf(f), 1); else { f.b += extra; f.n -= extra; }
          P.rsize = size; P.inst.exports.__sfi_max.value = size / 65536; sfiStats.growInPlace++;
          return 1;
        }
      }
    }
    const nb = take(p, size + SFI.guard, SFI.max);
    if (nb < 0) { sfiStats.growFail++; return 0; }
    moveTo(P, nb, size);
    if (p.top > sfiStats.sharedBytes) sfiStats.sharedBytes = p.top;
    return 1;
  }
  // Move regions down inside their pool, highest first, while a lower free extent holds them.
  function compact() {
    compactQueued = false;
    const list = [...procs.values()].filter((P) => P.region !== undefined && !P.dead && P.inst).sort((a, b) => b.region - a.region);
    for (const P of list) {
      const n = P.rsize + SFI.guard, f = P.pool.free.find((x) => x.n >= n);
      if (!f || f.b > P.region) continue;
      const nb = take(P.pool, n, 0);
      moveTo(P, nb, P.rsize); sfiStats.compactMoves++;
    }
    if (!home) return;
    // +dual: empty the other pools into the home pool, the one with the fewest processes first
    for (const p of pools.filter((q) => q !== home && q.live > 0).sort((a, b) => a.live - b.live))
      for (const P of list) if (P.pool === p && P.region !== undefined) evacuate(P);
  }
  // Where a new program goes: 'own' (a memory of its own, unchanged code) or 'region'.
  function place(key, name) {
    if (!SFI) return 'own';
    if (SFI.policy === 'ownfirst') return liveOwn < SFI.K ? 'own' : 'region';
    if (SFI.ownNames.has(name)) return 'own';
    if (SFI.promote && (lastPeak.get(key) || 0) * 65536 >= SFI.promote) return 'own';
    return 'region';
  }
  // The names of the programs of the image, by where their bytes are in it (the kernel runs
  // them in place, so spawn's pointer says which file it is).
  let tarNames = null, initrdAt = 0;
  function nameAt(ptr) {
    if (!tarNames) {
      tarNames = new Map();
      const td = new TextDecoder();
      for (let o = 0; o + 512 <= initrd.length;) {
        const str = (a, n) => { let e = a; while (e < a + n && initrd[e]) e++; return td.decode(initrd.subarray(a, e)); };
        const nm = str(o, 100);
        if (!nm) break;
        const size = parseInt(str(o + 124, 12).trim() || '0', 8);
        tarNames.set(o + 512, nm.split('/').pop());
        o += 512 + Math.ceil(size / 512) * 512;
      }
    }
    return tarNames.get(ptr - initrdAt) || '';
  }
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
  const procs = new Map();        // pid -> { pid, dead, wake, timer, slot }
  const modules = new Map();      // cache of compiled programs
  const freeSlots = [];
  // A slot given back is emptied first: a shim left in the table keeps the dead process's
  // memory reachable, and the engine cannot collect it until another process takes the slot.
  function freeSlot(P) {
    if (P.slot === undefined) return;
    table.set(P.slot, null); table.set(P.slot + 1, null); table.set(P.slot + 2, null);
    freeSlots.push(P.slot);
    P.slot = undefined;
  }
  let k, table;
  const mem = () => new Uint8Array(k.memory.buffer);
  const rnd = new Uint32Array(1);
  let ktimer = 0, kgen = 0;

  function stop(P) {              // let a parked stack unwind
    P.dead = true;
    if (P.wake) { const w = P.wake; P.wake = null; w(); }
    release(P);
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
      freeSlot(P);
      if (procs.size === 0) queueMicrotask(() => { if (procs.size === 0) onIdle(); });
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
        P.key = PP.key; P.name = PP.name;
        if (PP.own) { P.own = true; liveOwn++; }
        instantiate(P, PP.mod, new WebAssembly.Instance(trampModule, { k: { sys: k.syscall_pid }, p: { pid: cpid } }), PP.region !== undefined ? PP.inst.exports.__sfi_pages.value : 0);
        if (P.region !== undefined) {
          // Addresses are relative to the region, so the child's copy may sit anywhere, in any pool.
          const bytes = PP.inst.exports.__sfi_pages.value * 65536;
          // Only pages that hold something are copied (the child's region is zero already).
          skipCopy(PP.pool, P.pool)(PP.region, P.region, bytes);
          P.inst.exports.__sfi_lim.value = PP.inst.exports.__sfi_lim.value;
        } else {
        const src = PP.inst.exports.memory, dst = P.inst.exports.memory;
        const grow = (src.buffer.byteLength - dst.buffer.byteLength) / 65536;
        if (grow > 0) dst.grow(grow);
        const bytes = src.buffer.byteLength;
        if (bytes <= 0xfffff000) new WebAssembly.Instance(zcopyModule, { s: { mem: src }, d: { mem: dst } }).exports.c(bytes);
        else new Uint8Array(dst.buffer).set(new Uint8Array(src.buffer)); // a full 4 GiB memory: c() takes a 32-bit size
        }
        for (const name of mutableGlobals(PP)) P.inst.exports[name].value = PP.inst.exports[name].value;
        attach(P);
      } catch (e) {
        if (debug) log(`[host] clone of pid ${ppid} failed: ${e && e.message}\n`);
        freeSlot(P);
        P.dead = true; release(P);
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
    const inRegion = PP.region !== undefined;
    const src = PP.inst.exports.memory, bytes = inRegion ? PP.inst.exports.__sfi_pages.value * 65536 : src.buffer.byteLength;
    if (inRegion && (ptr + n * 8 > bytes || (ptr & 3))) return -14;
    const r = new Uint32Array(inRegion ? PP.pool.mem.buffer : src.buffer, (inRegion ? PP.region : 0) + ptr, n * 2).slice();
    for (let i = 0; i < n; i++) if (r[2 * i] + r[2 * i + 1] > bytes) return -14;
    const P = { pid, dead: false, wake: null, timer: 0, slot: undefined, key: PP.key, name: PP.name };
    // Promotion: a process in a region that asks to migrate and has reached PROMOTE bytes goes
    // on in a memory of its own, in the program's unchanged code (same function indices, same
    // globals, same addresses: only the instance is new, as for any migrate).
    const promote = inRegion && SFI.promote && bytes >= SFI.promote && sfiInfo.get(PP.mod).orig;
    try {
      let mod = PP.mod;
      if (promote) { const info = sfiInfo.get(PP.mod); mod = info.ownMod || (info.ownMod = new WebAssembly.Module(info.orig)); P.own = true; liveOwn++; }
      else if (PP.own) { P.own = true; liveOwn++; }
      instantiate(P, mod, new WebAssembly.Instance(trampModule, { k: { sys: k.syscall_pid }, p: { pid } }), inRegion ? bytes / 65536 : 0);
      if (inRegion && !promote) {
        const u8 = view(P.pool), s8 = view(PP.pool);
        for (let i = 0; i < n; i++) if (r[2 * i + 1]) {
          if (P.pool === PP.pool) u8.copyWithin(P.region + r[2 * i], PP.region + r[2 * i], PP.region + r[2 * i] + r[2 * i + 1]);
          else u8.set(s8.subarray(PP.region + r[2 * i], PP.region + r[2 * i] + r[2 * i + 1]), P.region + r[2 * i]);
        }
        P.inst.exports.__sfi_pages.value = bytes / 65536;
        P.inst.exports.__sfi_lim.value = PP.inst.exports.__sfi_lim.value;
      } else {
      const dst = P.inst.exports.memory;
      const grow = (bytes - dst.buffer.byteLength) / 65536;
      if (grow > 0) dst.grow(grow);
      const s8 = inRegion ? view(PP.pool).subarray(PP.region, PP.region + bytes) : new Uint8Array(src.buffer), d8 = new Uint8Array(dst.buffer);
      for (let i = 0; i < n; i++) if (r[2 * i + 1]) d8.set(s8.subarray(r[2 * i], r[2 * i] + r[2 * i + 1]), r[2 * i]);
      if (promote) sfiStats.promoted++;
      }
      for (const name of mutableGlobals(PP)) P.inst.exports[name].value = PP.inst.exports[name].value;
      P.slot = PP.slot;
      attach(P);
    } catch (e) {
      if (debug) log(`[host] migrate of pid ${pid} failed: ${e && e.message}\n`);
      P.dead = true; release(P);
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
    P.name = nameAt(ptr);
    if (cacheable) P.key = key;
    const want = place(key, P.name);
    if (want === 'own') { P.own = true; liveOwn++; sfiStats.ownStarts++; if (liveOwn > sfiStats.liveOwnMax) sfiStats.liveOwnMax = liveOwn; } else sfiStats.regionStarts++;
    let ent = cacheable ? modules.get(key) : undefined;
    if (!ent) { ent = {}; if (cacheable) modules.set(key, ent); }
    if (!ent[want]) {
      const bytes = mem().slice(ptr, ptr + len);
      ent[want] = want === 'own' ? WebAssembly.compile(bytes) : (async () => {
        try {
          const t = performance.now();
          const r = rewrite(bytes, SFI);
          sfiStats.rewriteMs += performance.now() - t; sfiStats.rewritten++; sfiStats.bytesIn += bytes.length; sfiStats.bytesOut += r.bytes.length;
          if (!SFI.grow && r.pages * 65536 > SFI.size) throw new Error(`the program starts with ${r.pages} pages, more than a region`);
          const mod = await WebAssembly.compile(r.bytes);
          if (SFI.promote) r.orig = bytes;   // kept for a later promotion
          sfiInfo.set(mod, r);
          return mod;
        } catch (e) {            // not rewritten: it runs in a memory of its own, as before
          sfiStats.fallback++;
          if (sfiStats.fallbackWhy.length < 20) sfiStats.fallbackWhy.push(e.message);
          if (debug) log(`[host] pid ${P.pid}: own memory: ${e.message}\n`);
          return WebAssembly.compile(bytes);
        }
      })();
    }
    ent[want].then((mod) => start(P, mod), (e) => { if (debug) log(`[host] pid ${P.pid}: ${e.message}\n`); if (!P.dead) k.proc_crashed(P.pid, 4); });
  }
  // The names of the exported globals that can be written (the stack pointer, at least, when
  // the program is linked with --export=__stack_pointer), found once per module.
  const globalNames = new WeakMap();
  function mutableGlobals(P) {
    let names = globalNames.get(P.mod);
    if (!names) {
      names = [];
      for (const [name, v] of Object.entries(P.inst.exports)) {
        if (!(v instanceof WebAssembly.Global) || name.startsWith('__sfi_')) continue;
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
  // pages: for a copy of a running process (clone, migrate), how many pages it has now.
  function instantiate(P, mod, tramp, pages = 0) {
    P.mod = mod;
    const info = sfiInfo.get(mod);
    if (!info) {
      if (!P.own) { P.own = true; liveOwn++; }   // the rewriter refused it
      P.inst = new WebAssembly.Instance(mod, { host: { syscall: tramp.exports.c, block: makeBlock(P) } });
      sfiStats.memories++; sfiStats.memoryBytes += P.inst.exports.memory.buffer.byteLength;
      return;
    }
    if (P.own) { P.own = false; liveOwn--; }
    const size = sizeFor(Math.max(pages, info.pages));
    if (Math.max(pages, info.pages) * 65536 > size) throw new Error('the process does not fit a region');
    const { p, b } = regionAlloc(size);
    P.region = b; P.pool = p; P.rsize = size;
    if (SFI.dual && !home) home = p;
    try {
      P.inst = new WebAssembly.Instance(mod, { host: { syscall: tramp.exports.c, block: makeBlock(P) }, sfi: { mem: p.mem, mem2: (home || p).mem } });
    } catch (e) { P.inst = { exports: { __sfi_pages: { value: 0 }, __sfi_lim: { value: 0 } } }; P.dead = true; release(P); throw e; }
    const e = P.inst.exports, u8 = view(p);
    e.__sfi_base.value = b;
    e.__sfi_pages.value = Math.max(pages, info.pages);
    e.__sfi_max.value = size / 65536;
    e.__sfi_lim.value = !SFI.dyn ? 0 : SFI.mode === 'trap' ? e.__sfi_pages.value * 65536 : maskFor(e.__sfi_pages.value) | 0;
    if (SFI.host) {
      P.sid = ++idSeq; byId.set(P.sid, P);
      e.__sfi_id.value = P.sid;
      if (!thunkModule) { thunkModule = new WebAssembly.Module(growThunk()); thunkModule.g = new WebAssembly.Instance(thunkModule, { h: { g: growRegion } }).exports.g; }
      e.__sfi_tab.set(0, thunkModule.g);
    }
    for (const d of info.data) u8.set(d.bytes, b + d.off);
  }
  // The copy shim, in the kernel's table (an exec reuses the slots of the program it replaces).
  function attach(P) {
    let shim;
    if (P.region !== undefined) {
      if (!regionShimModule) regionShimModule = new WebAssembly.Module(regionShim());
      shim = new WebAssembly.Instance(regionShimModule, { k: { mem: k.memory }, p: { mem: P.pool.mem, base: P.inst.exports.__sfi_base, pages: P.inst.exports.__sfi_pages } });
    } else shim = new WebAssembly.Instance(shimModule, { k: { mem: k.memory }, p: { mem: P.inst.exports.memory } });
    const slot = P.slot !== undefined ? P.slot : freeSlots.length ? freeSlots.pop() : table.grow(3);
    P.slot = slot;
    table.set(slot, shim.exports.i);
    table.set(slot + 1, shim.exports.o);
    table.set(slot + 2, shim.exports.s);
    k.proc_attach(P.pid, slot, slot + 1, slot + 2);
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
      if (!P.dead) k.proc_crashed(pid, 4);
      return;
    }
    await run(P, '_start');
  }
  // Run the program from an entry point (_start, or __fork_child in a cloned process).
  async function run(P, entry) {
    if (P.dead) { release(P); return; }
    const pid = P.pid;
    P.running = true;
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
    P.running = false;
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
  initrdAt = initrdPtr;
  const cmdPtr = put(new TextEncoder().encode(cmdline + '\0'));
  if (screen) k.fb_resize(screen.width, screen.height);
  if (store) store.preboot(k, put, storeFlags); // the stored layer goes over the image inside kmain, before init starts
  const rc = k.kmain(initrdPtr, initrd.length, cmdPtr);
  if (store) store.started();
  // What is alive right now: processes, their own memories and bytes, regions and the bytes their programs see.
  function liveStats() {
    let own = 0, ownBytes = 0, reg = 0, regBytes = 0, regSizes = 0;
    for (const P of procs.values()) {
      if (!P.inst) continue;
      if (P.region !== undefined) { reg++; regBytes += P.inst.exports.__sfi_pages.value * 65536; regSizes += P.rsize; }
      else { own++; ownBytes += P.inst.exports.memory.buffer.byteLength; }
    }
    let poolBytes = 0, poolTop = 0, freeBytes = 0;
    for (const p of pools) { poolBytes += p.mem.buffer.byteLength; poolTop += p.top; for (const f of p.free) freeBytes += f.n; }
    sfiStats.now = { procs: procs.size, ownMemories: own, ownBytes, regions: reg, regionBytes: regBytes, regionSizes: regSizes, sharedBytes: poolBytes,
                     pools: pools.length, poolsEmpty: pools.filter((p) => p.live === 0).length, poolTop, freeInside: freeBytes, perPool: pools.map((p) => [p.id, p.live, p.mem.buffer.byteLength, p.top]),
                     alive: procs.size <= 16 ? [...procs.values()].map((P) => [P.pid, P.name, P.dead ? 'dead' : '', P.running ? 'running' : '', P.inst ? 'inst' : 'noinst', P.wake ? 'parked' : '']) : procs.size };
    return sfiStats;
  }
  const pmod = globalThis.process;
  if (sfiArg.sample && pmod && pmod.getBuiltinModule) {   // Node: Pss of this process and the counters, every so often
    const [ms, file] = String(sfiArg.sample).split(','), nfs = pmod.getBuiltinModule('node:fs');
    const sample = (tag) => {
      const roll = nfs.readFileSync('/proc/self/smaps_rollup', 'utf8'), g = (n) => Number((roll.match(new RegExp('^' + n + ':\\s+(\\d+)', 'm')) || [0, 0])[1]);
      const n = liveStats().now;
      nfs.appendFileSync(file, JSON.stringify({ t: Math.round(performance.now()), tag, pssKiB: g('Pss'), rssKiB: g('Rss'), procs: n.procs, own: n.ownMemories, regions: n.regions, pools: n.pools, poolsEmpty: n.poolsEmpty, sharedBytes: n.sharedBytes, poolTop: n.poolTop, regionBytes: n.regionBytes, ownBytes: n.ownBytes, memories: sfiStats.memories, dropped: sfiStats.poolsDropped, starts: sfiStats.ownStarts + sfiStats.regionStarts, poolsMade: sfiStats.pools, moves: sfiStats.moves, evacuated: sfiStats.evacuated, zeroMs: Math.round(sfiStats.zeroMs) }) + '\n');
    };
    const iv = setInterval(() => sample(''), Number(ms)); if (iv.unref) iv.unref();
    sfiStats.sample = sample;
  }
  if (sfiArg.stats && globalThis.process) globalThis.process.on('SIGTERM', () => globalThis.process.exit(0));   // a run ended by its driver still prints its counters
  // Node only, any UCOS_SFI* switch set: Node sometimes never finishes exiting after process.exit
  // (main thread in a futex wait, one V8 worker left, no CPU; seen in 2 to 4 runs of 12 of
  // libctest in region modes, 0 of 12 in the unchanged path). Everything is printed by then. A
  // detached shell kills the process 5 s after the exit handlers ran, so a test run ends.
  if (Object.keys(sfiArg).length && pmod && pmod.getBuiltinModule) pmod.on('exit', () => {
    // Only the same process: its start time (field 22 of /proc/PID/stat) must still match.
    try {
      const st = (f) => f.slice(f.lastIndexOf(')') + 2).split(' ')[19];
      const t0 = st(pmod.getBuiltinModule('node:fs').readFileSync('/proc/self/stat', 'utf8')), pid = pmod.pid;
      pmod.getBuiltinModule('node:child_process').spawn('sh', ['-c', `sleep 5; f=$(cat /proc/${pid}/stat 2>/dev/null) || exit 0; set -- \${f##*) }; [ "\${20}" = "${t0}" ] && kill -9 ${pid} 2>/dev/null`], { detached: true, stdio: 'ignore' }).unref();
    } catch { /* nothing to do */ }
  });
  if (sfiArg.stats && globalThis.process) globalThis.process.on('exit', () => { liveStats(); sfiStats.wallMs = Math.round(performance.now() * 10) / 10; sfiStats.maxRssKiB = globalThis.process.resourceUsage().maxRSS; globalThis.process.stderr.write('SFISTATS ' + JSON.stringify(sfiStats) + '\n'); });
  return {
    k, rc, procs, sfiStats, liveStats, compact, pools, evacuate,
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
