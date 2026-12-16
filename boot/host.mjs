// SPDX-License-Identifier: GPL-2.0-or-later
// The "machine" the kernel runs on. This file, the page, boot/audio.mjs (where sound
// samples leave) and boot/hostnet.mjs (the router's way out) are the only JavaScript in
// the system. This file does what firmware and a CPU would do: load the kernel, start
// programs (a program is its own WebAssembly instance with its own memory), and
// suspend/resume their stacks. It is never on the path of a system call: programs call
// the kernel's wasm export directly.
import { audio } from './audio.mjs';
import { hostnet } from './hostnet.mjs';
import { memImage, indexFiles, parseProfile } from './image.mjs';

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
// image: a source of the boot image (boot/image.mjs) instead of initrd, the archive's bytes.
// How the image is used is a boot parameter, ucos.image=whole (the archive is copied into
// kernel memory, as always) or ucos.image=lazy (kernel/image.c); under Node the environment
// variable UCOS_IMAGE says the same. Prototype, for measurements.
export async function boot({ kernel, initrd = null, image = null, cmdline = '', screen = null, log = () => {}, onIdle = () => {}, onFrame = () => {}, onPointerLock = () => {}, onClipboard = () => {}, debug = false, extend = null, store = null, storeFlags = 0, sound = {}, net = {}, remote = (url) => fetch(url) }) {
  const dec = new TextDecoder();
  const env = (globalThis.process && globalThis.process.env) || {};
  const bootParam = (name, envName) => { const m = new RegExp('(?:^|\\s)ucos\\.' + name + '=(\\S+)').exec(cmdline.split(' -- ')[0]); return m ? m[1] : env[envName] || ''; };
  // lazy: whole files on first use. ranged: only the blocks a read touches (ucos.block=BYTES).
  // direct: a read copies from the source into the program's memory, the kernel keeps nothing.
  const imageMode = bootParam('image', 'UCOS_IMAGE');
  const lazy = imageMode === 'lazy' || imageMode === 'ranged' || imageMode === 'direct';
  const imageSync = lazy && env.UCOS_IMAGE_SYNC === '1'; // Node only: fill a file inside the kernel's request, no parking
  if (lazy) {
    if (!image) image = await memImage(initrd);
    const extra = ['image=' + imageMode, bootParam('block', 'UCOS_BLOCK') && 'block=' + bootParam('block', 'UCOS_BLOCK'), bootParam('progs', 'UCOS_PROGS') && 'progs=' + bootParam('progs', 'UCOS_PROGS'), bootParam('evict', 'UCOS_EVICT') && 'evict=' + bootParam('evict', 'UCOS_EVICT')]
      .filter((w) => w && !new RegExp('(?:^|\\s)ucos\\.' + w.split('=')[0] + '=').test(cmdline.split(' -- ')[0]));
    if (extra.length) cmdline = extra.map((w) => 'ucos.' + w).join(' ') + (cmdline ? ' ' + cmdline : '');
  } else if (!initrd) initrd = await image.read(0, image.size);
  // What the kernel and the host took from the image, for measurements: bytes by kind.
  const imageUse = { kernel: { programs: 0, fonts: 0, rest: 0 }, host: { programs: 0, fonts: 0, rest: 0 }, user: { programs: 0, fonts: 0, rest: 0 }, fetches: 0, userReads: 0, compiles: 0, fetchMs: 0, files: new Map() };
  const imageFiles = lazy ? indexFiles(image.index).sort((a, b) => a.off - b.off) : null;
  const fileAt = (off) => { // the file whose data holds this archive offset
    let lo = 0, hi = imageFiles.length - 1;
    while (lo < hi) { const m = (lo + hi + 1) >> 1; if (imageFiles[m].off <= off) lo = m; else hi = m - 1; }
    const f = imageFiles[lo];
    return f && off >= f.off && off < f.off + Math.max(f.size, 1) ? f : { name: '?', kind: 'rest', size: 0 };
  };
  const noteUse = (who, off, len) => {
    const f = fileAt(off);
    imageUse[who][f.kind] += len;
    const u = imageUse.files.get(f.name) || { kind: f.kind, size: f.size, kernel: 0, host: 0, user: 0, bytes: 0 };
    u[who]++; u.bytes += len;
    imageUse.files.set(f.name, u);
  };
  // ---- third prototype: fewer round trips to the image's source (measurements only) ----
  // ucos.imagelog=1    every request for image bytes is recorded (sys.imageLog()), to make a boot profile from
  // ucos.profile=NAME  the boot profile FILE.prof.NAME (boot/image.mjs): its ranges are read in one request
  //                    before the kernel starts, and its programs are compiled, before anybody asks
  // ucos.prefetch=0    ...but not that part: the profile is only read for its list of later programs
  // ucos.idle=MS       MS after boot the profile's later programs are read in one request and compiled, one per idle period
  // ucos.coalesce=1|2  requests made before the next microtask (1) or the next task (2) go to the source as one
  // ucos.profkeep=MS   bytes of the profile nobody took are dropped MS after boot (default 3000)
  // (ucos.first=N, the first fetch of a file brings N blocks, is the kernel's: kernel/image.c)
  const imgLog = lazy && bootParam('imagelog', 'UCOS_IMAGELOG') ? [] : null;
  const coalesce = lazy ? Number(bootParam('coalesce', 'UCOS_COALESCE')) || 0 : 0;
  const profName = lazy ? bootParam('profile', 'UCOS_PROFILE') : '';
  const prefetch = bootParam('prefetch', 'UCOS_PREFETCH') !== '0';
  const idleMs = lazy ? Number(bootParam('idle', 'UCOS_IDLE')) || 0 : 0;
  const keepMs = Number(bootParam('profkeep', 'UCOS_PROFKEEP')) || 3000;
  // requests: reads of the source (round trips); bytes: what they brought. pre*: the profile's part of it.
  const req = { requests: 0, bytes: 0, merged: 0, profile: '', profMs: 0, profTextMs: 0, profMissing: 0, preRanges: 0, preBytes: 0, preHits: 0, preHitBytes: 0, preDropped: -1,
    preProgs: 0, preProgBytes: 0, preProgsUsed: 0, idleProgs: 0, idleBytes: 0, idleUsed: 0 };
  let pre = [];                 // bytes of the profile not yet taken: { off, len, bytes, taken }
  const preKeys = new Map();    // programs compiled ahead and not yet started: cache key -> 'boot' | 'idle'
  let idleList = [];
  const preTake = (off, len) => {
    for (let i = 0; i < pre.length; i++) {
      const e = pre[i];
      if (off < e.off || off + len > e.off + e.len) continue;
      e.taken += len;
      if (e.taken >= e.len) pre.splice(i, 1); // every block of a file is asked for once: this range is used up
      req.preHits++; req.preHitBytes += len;
      return e.bytes.subarray(off - e.off, off - e.off + len);
    }
    return null;
  };
  let waiting = null;           // coalescing: the requests of this turn
  const flushSource = () => {
    const list = waiting;
    waiting = null;
    req.requests++; req.bytes += list.reduce((a, q) => a + q.len, 0);
    if (list.length === 1) image.read(list[0].off, list[0].len).then(list[0].ok, list[0].no);
    else { req.merged += list.length - 1; image.readMany(list).then((parts) => list.forEach((q, i) => q.ok(parts[i])), (e) => list.forEach((q) => q.no(e))); }
  };
  // The next task: under Node setImmediate (the first message of a MessageChannel took about 80 ms there), in a page yieldTask.
  const nextTask = (f) => typeof setImmediate === 'function' ? setImmediate(f) : yieldTask(f);
  // len bytes at off of the archive, from the source
  const source = (off, len) => {
    if (!coalesce || !image.readMany) { req.requests++; req.bytes += len; return image.read(off, len); }
    return new Promise((ok, no) => {
      if (!waiting) { waiting = []; if (coalesce === 2) nextTask(flushSource); else queueMicrotask(flushSource); }
      waiting.push({ off, len, ok, no });
    });
  };
  const logReq = (who, off, len) => {
    if (!imgLog) return null;
    const f = fileAt(off);
    const e = { who, name: f.name, rel: f.off === undefined ? 0 : off - f.off, len, at: performance.now(), ms: -1, pre: false };
    imgLog.push(e);
    return e;
  };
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
      if (procs.size === 0) queueMicrotask(() => { if (procs.size === 0) onIdle(); });
    },
    spawn(pid, ptr, len, cacheable) {
      const P = { pid, dead: false, wake: null, timer: 0, slot: undefined };
      procs.set(pid, P);
      load(P, ptr, len, cacheable);
    },
    // Lazy image (kernel/image.c). image_fetch: read len bytes at off of the archive into
    // kernel memory at dst, then image_filled(id, ok). Returns 1 if the bytes are there already.
    image_fetch(id, off, len, dst) {
      noteUse('kernel', off, len);
      imageUse.fetches++;
      const L = logReq('k', off, len);
      const hit = preTake(off, len); // the boot profile brought it already: nobody parks
      if (hit) { mem().set(hit, dst); if (L) { L.ms = 0; L.pre = true; } return 1; }
      if (imageSync && image.readSync) { image.readSync(mem(), dst, off, len); return 1; }
      const t0 = performance.now();
      source(off, len).then((b) => { mem().set(b, dst); const d = performance.now() - t0; imageUse.fetchMs += d; if (L) L.ms = d; k.image_filled(id, 1); },
        (e) => { log(`[host] image: ${e && e.message || e}\n`); k.image_filled(id, 0); });
      return 0;
    },
    // Direct mode: len bytes at off of the archive go into the memory of process pid at
    // ubuf, and nothing into the kernel. image_user_done(pid, seq, ok) says whether that
    // process still waits for this very read; only then are the bytes copied. It wakes the
    // process, which runs after this turn, so the copy is in place before it looks.
    image_user(pid, seq, off, len, ubuf) {
      noteUse('user', off, len);
      imageUse.userReads++;
      const P = procs.get(pid);
      if (!P || !P.inst) return -1;
      if (imageSync && image.readSync) { image.readSync(new Uint8Array(P.inst.exports.memory.buffer), ubuf, off, len); return 1; }
      const t0 = performance.now();
      source(off, len).then((b) => {
        imageUse.fetchMs += performance.now() - t0;
        if (procs.get(pid) === P && !P.dead && k.image_user_done(pid, seq, 1)) new Uint8Array(P.inst.exports.memory.buffer).set(b, ubuf);
      }, (e) => { log(`[host] image: ${e && e.message || e}\n`); if (procs.get(pid) === P && !P.dead) k.image_user_done(pid, seq, 0); });
      return 0;
    },
    // spawn or execve of an unchanged image file. ptr 0: the bytes are not in kernel memory,
    // the host reads them from its source. Either way the compiled program is cached by the
    // file's offset in the archive (an address in kernel memory would not do: the data moves).
    spawn_img(pid, ptr, off, len, exec) {
      const old = exec ? procs.get(pid) : null;
      const P = { pid, dead: false, wake: null, timer: 0, slot: undefined };
      if (old) { P.slot = old.slot; old.slot = undefined; stop(old); }
      procs.set(pid, P);
      const key = 'i' + off;
      let compiled = modules.get(key);
      if (compiled && preKeys.has(key)) { req[preKeys.get(key) === 'idle' ? 'idleUsed' : 'preProgsUsed']++; preKeys.delete(key); }
      if (!compiled) {
        imageUse.compiles++;
        if (ptr) compiled = WebAssembly.compile(mem().slice(ptr, ptr + len));
        else {
          noteUse('host', off, len);
          const L = logReq('p', off, len), t0 = performance.now(), hit = preTake(off, len);
          compiled = (hit ? Promise.resolve(hit) : source(off, len)).then((b) => { if (L) { L.ms = performance.now() - t0; L.pre = !!hit; } return WebAssembly.compile(b); });
        }
        modules.set(key, compiled);
        compiled.catch(() => modules.delete(key)); // a failed fetch must not stay cached
      }
      compiled.then((mod) => start(P, mod), (e) => { log(`[host] pid ${P.pid}: ${e && e.message || e}\n`); if (!P.dead) k.proc_crashed(P.pid, 4); });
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
        instantiate(P, PP.mod, new WebAssembly.Instance(trampModule, { k: { sys: k.syscall_pid }, p: { pid: cpid } }));
        const src = PP.inst.exports.memory, dst = P.inst.exports.memory;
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
    const src = PP.inst.exports.memory, bytes = src.buffer.byteLength;
    const r = new Uint32Array(src.buffer, ptr, n * 2).slice();
    for (let i = 0; i < n; i++) if (r[2 * i] + r[2 * i + 1] > bytes) return -14;
    const P = { pid, dead: false, wake: null, timer: 0, slot: undefined };
    try {
      instantiate(P, PP.mod, new WebAssembly.Instance(trampModule, { k: { sys: k.syscall_pid }, p: { pid } }));
      const dst = P.inst.exports.memory;
      const grow = (bytes - dst.buffer.byteLength) / 65536;
      if (grow > 0) dst.grow(grow);
      const s8 = new Uint8Array(src.buffer), d8 = new Uint8Array(dst.buffer);
      for (let i = 0; i < n; i++) if (r[2 * i + 1]) d8.set(s8.subarray(r[2 * i], r[2 * i] + r[2 * i + 1]), r[2 * i]);
      for (const name of mutableGlobals(PP)) P.inst.exports[name].value = PP.inst.exports[name].value;
      P.slot = PP.slot;
      attach(P);
    } catch (e) {
      if (debug) log(`[host] migrate of pid ${pid} failed: ${e && e.message}\n`);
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
      compiled = WebAssembly.compile(mem().slice(ptr, ptr + len));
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
  function instantiate(P, mod, tramp) {
    P.mod = mod;
    P.inst = new WebAssembly.Instance(mod, { host: { syscall: tramp.exports.c, block: makeBlock(P) } });
  }
  // The copy shim, in the kernel's table (an exec reuses the slots of the program it replaces).
  function attach(P) {
    const shim = new WebAssembly.Instance(shimModule, { k: { mem: k.memory }, p: { mem: P.inst.exports.memory } });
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
    if (P.dead) return;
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

  // The boot profile: one request for everything it lists, while the kernel is being instantiated.
  const ahead = (key, bytes, why) => { const c = WebAssembly.compile(bytes); modules.set(key, c); c.catch(() => modules.delete(key)); preKeys.set(key, why); return c; };
  const preload = (async () => {
    if (!profName || !image.profile) return;
    const t0 = performance.now();
    const text = await image.profile(profName);
    req.profTextMs = performance.now() - t0;
    const prof = text && parseProfile(text, imageFiles);
    if (!prof) { log(`[host] image: no boot profile ${profName}\n`); return; }
    req.profile = prof.name; req.profMissing = prof.missing;
    idleList = prof.idle;
    const all = prefetch && image.readMany ? [...prof.ranges, ...prof.programs] : [];
    if (all.length) {
      const parts = await image.readMany(all);
      req.requests++; req.bytes += all.reduce((a, r) => a + r.len, 0);
      prof.ranges.forEach((r, i) => { pre.push({ off: r.off, len: r.len, bytes: parts[i], taken: 0 }); req.preRanges++; req.preBytes += r.len; });
      prof.programs.forEach((p, i) => { if (!modules.has('i' + p.off)) { ahead('i' + p.off, parts[prof.ranges.length + i], 'boot'); req.preProgs++; req.preProgBytes += p.len; } });
    }
    req.profMs = performance.now() - t0;
  })().catch((e) => log(`[host] image: boot profile ${profName}: ${e && e.message || e}\n`));
  const imports = extend ? extend(host, { get k() { return k; }, procs, log, debug }) : host;
  const { instance } = await WebAssembly.instantiate(kernel, { host: imports });
  k = instance.exports;
  table = k.__indirect_function_table;
  const put = (bytes) => { const p = k.boot_alloc(bytes.length); mem().set(bytes, p); return p; };
  // Prototype (reference case): initrd = { size, stream } instead of bytes. The archive goes from
  // the stream straight into kernel memory, one chunk at a time, and is hashed there before the
  // kernel starts (hash: true), so the page never holds it as an array.
  let streamed = null;
  if (!lazy && initrd && initrd.stream) {
    const p = k.boot_alloc(initrd.size), reader = initrd.stream.getReader();
    let got = 0;
    for (;;) {
      const { done, value } = await reader.read();
      if (done) break;
      if (got + value.length > initrd.size) throw new Error('the image is longer than announced');
      mem().set(value, p + got); got += value.length;
    }
    if (got !== initrd.size) throw new Error(`the image is ${got} bytes, ${initrd.size} were announced`);
    streamed = { ptr: p, length: got, sha256: null, hashMs: 0 };
    if (initrd.hash) { const t0 = performance.now(); streamed.sha256 = new Uint8Array(await crypto.subtle.digest('SHA-256', new Uint8Array(k.memory.buffer, p, got))); streamed.hashMs = performance.now() - t0; }
  }
  const bootImage = lazy ? image.index : streamed || initrd; // lazy: the kernel gets the index, and frees it after reading it
  const initrdPtr = streamed ? streamed.ptr : put(bootImage);
  const cmdPtr = put(new TextEncoder().encode(cmdline + '\0'));
  if (screen) k.fb_resize(screen.width, screen.height);
  if (store) store.preboot(k, put, storeFlags); // the stored layer goes over the image inside kmain, before init starts
  await preload;
  const rc = k.kmain(initrdPtr, bootImage.length, cmdPtr);
  if (profName) { // what nobody took goes after a while: a profile of another boot must not hold memory for good
    const tm = setTimeout(() => { req.preDropped = pre.reduce((a, e) => a + e.len - e.taken, 0); pre = []; }, keepMs);
    if (tm.unref) tm.unref();
  }
  if (idleMs && profName) { // programs likely to be started later: read together, compiled one per idle period
    const tm = setTimeout(async () => {
      const list = idleList.filter((p) => !modules.has('i' + p.off));
      if (!list.length) return;
      const idle = globalThis.requestIdleCallback ? (f) => globalThis.requestIdleCallback(f, { timeout: 1000 }) : (f) => setTimeout(f, 1);
      try {
        const parts = list.length > 1 && image.readMany ? await image.readMany(list) : [await image.read(list[0].off, list[0].len)];
        req.requests++; req.bytes += list.reduce((a, r) => a + r.len, 0);
        for (let i = 0; i < list.length; i++) {
          await new Promise(idle);
          if (modules.has('i' + list[i].off)) continue;
          req.idleProgs++; req.idleBytes += list[i].len;
          await ahead('i' + list[i].off, parts[i], 'idle').catch(() => {});
        }
      } catch (e) { log(`[host] image: idle compile: ${e && e.message || e}\n`); }
    }, idleMs);
    if (tm.unref) tm.unref();
  }
  if (store) store.started();
  const IMAGE_STATS = ['lazy', 'files', 'bytes', 'loaded', 'fetches', 'fetchBytes', 'refetches', 'refetchBytes', 'evictions', 'evictBytes', 'kused', 'kpages', 'failed', 'inlineBytes', 'hostSpawns', 'indexBytes', 'mode', 'block', 'blkHeld', 'blkFetches', 'blkFetchBytes', 'blkTables', 'directReads', 'directBytes'];
  return {
    k, rc, procs,
    // Lazy image, for measurements: the kernel's counters and what was taken from the source.
    imageStats() {
      const v = new Uint32Array(k.memory.buffer, k.image_stats(), IMAGE_STATS.length);
      return { ...Object.fromEntries(IMAGE_STATS.map((n, i) => [n, v[i]])), memory: k.memory.buffer.byteLength, use: imageUse, modules: modules.size,
        req: { ...req, coalesce, idleMs, preLeft: pre.reduce((a, e) => a + e.len - e.taken, 0), aheadUnused: preKeys.size } };
    },
    imageLog() { return imgLog; }, // ucos.imagelog=1: every request so far
    streamed, // the reference case above: where the archive is in kernel memory, its SHA-256 and what the hash cost
    imageEvict() { return k.image_evict(); },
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
