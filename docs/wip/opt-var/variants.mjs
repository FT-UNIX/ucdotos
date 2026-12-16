// Light copies of the tree for timing copy-shim variants: boot/, tools/ and a build
// directory with kernel.wasm, initrd.tar and dist. Only boot/host.mjs (and, for the "c"
// variants, the kernel) differ. The shim bytes come from the engines agent's generator.
//   node build-log/variants.mjs      (run from .worktrees/opt-var)
import fs from 'node:fs';
import path from 'node:path';
import { buildShim } from '../../opt-engines/tools/bench/engines/shims.mjs';
const W = (process.env.UC_ROOT || process.env.HOME + '/uc-os') + '/.worktrees';
const variants = {
  l16: { base: 'opt-var', loop: true, limit: 16 }, l32: { base: 'opt-var', loop: true, limit: 32 }, l64: { base: 'opt-var', loop: true, limit: 64 },
  c: { base: 'opt-varchk', check: true }, c32: { base: 'opt-varchk', check: true, loop: true, limit: 32 }, c64: { base: 'opt-varchk', check: true, loop: true, limit: 64 },
};
for (const [name, v] of Object.entries(variants)) {
  const src = path.join(W, v.base), dst = path.join(W, 'opt-var/build-v', name);
  fs.mkdirSync(path.join(dst, 'build-b'), { recursive: true });
  fs.cpSync(path.join(src, 'boot'), path.join(dst, 'boot'), { recursive: true });
  fs.cpSync(path.join(src, 'tools'), path.join(dst, 'tools'), { recursive: true });
  let host = fs.readFileSync(path.join(src, 'boot/host.mjs'), 'utf8');
  const a = host.indexOf('const SHIM = new Uint8Array(['), b = host.indexOf(']);', a) + 3;
  const bytes = buildShim({ check: !!v.check, loop: !!v.loop, limit: v.limit || 64 });
  if (!WebAssembly.validate(bytes)) throw new Error(name + ': shim does not validate');
  host = host.slice(0, a) + `const SHIM = new Uint8Array([${[...bytes].join(', ')}]); // variant ${name}: ${JSON.stringify(v)}` + host.slice(b);
  fs.writeFileSync(path.join(dst, 'boot/host.mjs'), host);
  for (const f of ['kernel.wasm', 'initrd.tar']) fs.copyFileSync(path.join(src, 'build-b', f), path.join(dst, 'build-b', f));
  fs.cpSync(path.join(src, 'build-b/dist'), path.join(dst, 'build-b/dist'), { recursive: true });
  fs.cpSync(path.join(src, 'build-b/files'), path.join(dst, 'build-b/files'), { recursive: true }); // what the remote file tests fetch
  fs.writeFileSync(path.join(dst, 'build-b/dist/host.mjs'), host);
  console.log(name, 'shim bytes', bytes.length, 'kernel', fs.statSync(path.join(dst, 'build-b/kernel.wasm')).size);
}
