// SPDX-License-Identifier: GPL-2.0-or-later
// Preload for the Node runners (node --import ./tools/size/memhook.mjs tools/shot.mjs ...).
// It wraps WebAssembly.compile and WebAssembly.instantiate so that a measuring script can
// find every process's memory without any change to boot/host.mjs:
//   globalThis.ucosMem.procs   Map(pid -> { pid, bytes (the program file), memory, born })
//   globalThis.ucosMem.kernel  the kernel instance
// The host instantiates, per process, a trampoline (imports p.pid) and then the program,
// whose host.syscall import is that trampoline's export: that ties a memory to its pid.
const compile = WebAssembly.compile.bind(WebAssembly);
const instantiate = WebAssembly.instantiate.bind(WebAssembly);
const bytesOf = new WeakMap();
const M = globalThis.ucosMem = { procs: new Map(), kernel: null, started: 0 };
const pidOf = new WeakMap(); // a trampoline's exported function -> the pid it carries

WebAssembly.compile = async (bytes) => {
  const mod = await compile(bytes);
  bytesOf.set(mod, bytes.slice ? bytes.slice() : bytes);
  return mod;
};
WebAssembly.instantiate = async (mod, imports) => {
  const r = await instantiate(mod, imports);
  if (mod instanceof WebAssembly.Module) {
    if (imports && imports.p && typeof imports.p.pid === 'number' && r.exports.c) pidOf.set(r.exports.c, imports.p.pid);
    if (imports && imports.host && imports.host.syscall && r.exports.memory && r.exports._start) {
      const pid = pidOf.get(imports.host.syscall);
      M.procs.set(pid, { pid, bytes: bytesOf.get(mod), memory: r.exports.memory, born: performance.now() });
      M.started++;
    }
  } else if (r.instance && r.instance.exports.kmain) M.kernel = r.instance;
  return r;
};

// UCOS_STACKS=build-NAME: when the runner exits, print the deepest stack every program
// reached (the lowest 4 KiB page below the stack top that holds data), over every process
// that ran. Memories are kept until then, so their contents are those at exit.
if (process.env.UCOS_STACKS) {
  const { parse } = await import('./wasm.mjs');
  const { sha } = await import('./kmem.mjs');
  const fs = await import('node:fs');
  const all = [], deepest = new Map();
  const scan = (e) => {
    const top = parse(e.bytes).globals[0].value;
    const w = new Uint32Array(e.memory.buffer, 0, top >> 2);
    let low = top;
    for (let p = 0; p < top; p += 4096) { let hit = false; for (let i = p >> 2; i < (p + 4096) >> 2; i++) if (w[i]) { hit = true; break; } if (hit) { low = p; break; } }
    const k = sha(e.bytes), d = deepest.get(k) || { depth: 0, runs: 0, top };
    d.runs++; if (top - low > d.depth) d.depth = top - low;
    deepest.set(k, d);
  };
  const inst = WebAssembly.instantiate;
  WebAssembly.instantiate = async (mod, imports) => {
    const r = await inst(mod, imports);
    if (mod instanceof WebAssembly.Module && imports && imports.host && imports.host.syscall && r.exports.memory) {
      all.push({ bytes: bytesOf.get(mod), memory: r.exports.memory });
      if (all.length > 12000) for (const e of all.splice(0, 6000)) scan(e); // far below Node's limit of about 16,000 live memories; the oldest have exited long ago
    }
    return r;
  };
  process.on('exit', () => {
    for (const e of all) scan(e);
    const names = new Map();
    const dir = process.env.UCOS_STACKS + '/root/bin';
    for (const f of fs.readdirSync(dir)) names.set(sha(fs.readFileSync(`${dir}/${f}`)), f);
    console.log('\n| Program | Processes | Stack reserved | Deepest stack seen (4 KiB steps) |\n|---|---|---|---|');
    for (const [k, d] of [...deepest].sort((a, b) => b[1].depth - a[1].depth)) console.log(`| ${names.get(k) || '?'} | ${d.runs} | ${d.top.toLocaleString('en-US')} | ${d.depth.toLocaleString('en-US')} |`);
  });
}
