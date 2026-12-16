// Runs tools/run.mjs from TREE with BUILD and ARGS, and prints the resident memory of that Node
// process (VmRSS) at every "MARK name" line the program prints (the program pauses there).
//   node rssmark.mjs TREE BUILD PROG ARGS
import { spawn } from 'node:child_process';
import fs from 'node:fs';
import path from 'node:path';
const [tree, build, prog, args] = process.argv.slice(2);
const c = spawn('node', [path.join(tree, 'tools/run.mjs'), `--build=${build}`, `--init=${prog}`, `--args=${args}`], { cwd: tree });
const rss = () => { try { return +/VmRSS:\s+(\d+)/.exec(fs.readFileSync(`/proc/${c.pid}/status`, 'utf8'))[1] / 1024; } catch { return NaN; } };
let peak = 0; const iv = setInterval(() => { peak = Math.max(peak, rss() || 0); }, 5);
let buf = '';
c.stdout.on('data', (d) => {
  buf += d;
  let i;
  while ((i = buf.indexOf('\n')) >= 0) {
    const line = buf.slice(0, i); buf = buf.slice(i + 1);
    const m = /MARK (\S+)/.exec(line);
    if (m) setTimeout(() => console.log(`RSS ${m[1]}: ${rss().toFixed(1)} MiB (peak so far ${peak.toFixed(1)})`), 150);
    else if (line.trim()) console.log(line);
  }
});
c.stderr.on('data', (d) => process.stderr.write(d));
c.on('exit', (code) => { clearInterval(iv); console.log(`exit ${code}, peak ${peak.toFixed(1)} MiB`); });
