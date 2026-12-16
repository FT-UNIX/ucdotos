// node realjump.mjs SRCROOT BUILD JUMP_AT_MS JUMP_MS INIT: Date.now jumps after JUMP_AT_MS
const [root, build, at, by, init, pargs] = process.argv.slice(2);
const real = Date.now; let off = 0; Date.now = () => real() + off;
let phase = 0; // jump once at, and again at 6 s + at (for the timer part)
setTimeout(() => { off += Number(by); }, Number(at)).unref();
process.chdir(root);
process.argv = [process.argv[0], root + '/tools/run.mjs', '--build=' + build, '--init=' + init, ...(pargs ? ['--args=' + pargs] : [])];
await import(root + '/tools/run.mjs');
