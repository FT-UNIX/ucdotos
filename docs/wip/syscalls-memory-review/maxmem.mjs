// RLIMIT_AS facts: who can cap a wasm memory.
// A: (module (import "p" "mem" (memory 1)) (func (export "g") (param i32) (result i32) local.get 0 memory.grow))
const A = new Uint8Array([0,97,115,109,1,0,0,0, 1,6,1,96,1,127,1,127, 2,10,1,1,112,3,109,101,109,2,0,1, 3,2,1,0, 7,5,1,1,103,0,0, 10,8,1,6,0,32,0,64,0,11]);
// B: (module (memory (export "memory") 1) (func (export "g") ...)): memory defined by the module, no maximum
const B = new Uint8Array([0,97,115,109,1,0,0,0, 1,6,1,96,1,127,1,127, 3,2,1,0, 5,3,1,0,1, 7,14,2,6,109,101,109,111,114,121,2,0,1,103,0,0, 10,8,1,6,0,32,0,64,0,11]);
const mem = new WebAssembly.Memory({ initial: 1, maximum: 16 });
const a = new WebAssembly.Instance(new WebAssembly.Module(A), { p: { mem } }).exports;
console.log('imported memory, host maximum 16 pages: grow 15 ->', a.g(15), ', grow 1 more ->', a.g(1), ', size', mem.buffer.byteLength / 65536);
const b = new WebAssembly.Instance(new WebAssembly.Module(B)).exports;
console.log('module-defined memory (no maximum): grow 1000 ->', b.g(1000), '; host can only read b.memory, it has no way to set a maximum:', typeof b.memory.maximum);
try { new WebAssembly.Instance(new WebAssembly.Module(A), { p: { mem: new WebAssembly.Memory({ initial: 0, maximum: 4 }) } }); console.log('initial below import minimum: accepted'); }
catch (e) { console.log('a host memory below the module\'s declared minimum is refused at instantiation:', e.constructor.name); }
