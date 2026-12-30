// SPDX-License-Identifier: GPL-2.0-or-later
// PR #74 (web browser, libweb and libjs) in Chromium, merge e27aed1 only. Default desktop; commands
// are typed into the first terminal and their output goes to /dev/console. Prints
// {"results":[...]} for ab3's browser mode (--prog= empty). Rows:
//   B_P_total, B_P_parse, B_P_cascade, B_P_layout, B_P_paint   web --bench, best of 7 (ms)
//   B_P_first                                                   the same, first (cold) run total
//     for P = start, demo, script and generated pages d1k, d10k, d50k (N divs; 3 runs)
//   N_P                                                         nodes in that page
//   J_name                                                      js-bench, best of 5 (ms)
//   G_P_paint     ms from Enter on `web FILE &` until the screen is 90% of the way to its final change
//   G_P_area      the share of sampled screen pixels that changed in the end
//   G_P_settle    ms until the screen stops changing (last change before 4 s of nothing new)
//   G_P_kb        the web process's memory (ps, KiB) 3 s after the start
//   G_P_pss       Pss of the page's renderer (MB), after 3 collections, web still open
//   G_P_scroll    main-thread ms per PageDown, 20 presses 150 ms apart, idle taken off
//     for P = demo and d10k; G_none_pss is the same Pss before any web window
import fs from 'node:fs';
function pagePss() {
  const kids = new Map();
  for (const d of fs.readdirSync('/proc')) {
    if (!/^\d+$/.test(d)) continue;
    try { const pp = Number(fs.readFileSync(`/proc/${d}/stat`, 'utf8').replace(/^.*\) /, '').split(' ')[1]); if (!kids.has(pp)) kids.set(pp, []); kids.get(pp).push(Number(d)); } catch { /* gone */ }
  }
  let page = 0;
  const todo = [...(kids.get(process.pid) || [])];
  while (todo.length) {
    const p = todo.pop(); todo.push(...(kids.get(p) || []));
    try {
      if (!fs.readFileSync(`/proc/${p}/cmdline`, 'utf8').includes('--type=renderer')) continue;
      page = Math.max(page, Number(/^Pss:\s+(\d+)/m.exec(fs.readFileSync(`/proc/${p}/smaps_rollup`, 'utf8'))[1]) / 1024);
    } catch { /* gone */ }
  }
  return page;
}
const metric = async (t) => (await t.send('Performance.getMetrics', {})).metrics.find((m) => m.name === 'TaskDuration').value * 1000;
export default async (t) => {
  const out = [];
  const r = (name, unit, value) => out.push({ name, unit, value: +(+value).toFixed(3) });
  const log = () => t.log.map ? t.log.map((x) => x.text || x).join('\n') : String(t.log);
  const waitFor = async (pred, ms) => { const t0 = Date.now(); while (Date.now() - t0 < ms) { if (pred()) return true; await t.sleep(20); } return false; };
  const has = (mark) => new RegExp('^' + mark + '$', 'm').test(log());
  const gc = async () => { for (let i = 0; i < 3; i++) { await t.send('HeapProfiler.collectGarbage', {}); await t.sleep(500); } await t.sleep(1000); };
  let marks = 0;
  // runs a command in the first terminal with its output on the console; returns that output
  const run = async (cmd, ms = 120000, own = false) => {
    const mark = 'E-M' + (++marks), start = log().length;
    await t.type(`${cmd}${own ? '' : ' > /dev/console 2>&1'}; echo ${mark} > /dev/console\n`);
    if (!await waitFor(() => has(mark), ms)) throw new Error('no end of: ' + cmd);
    const text = log();
    return text.slice(start, text.lastIndexOf('\n' + mark));
  };
  const webPids = async () => [...(await run('ps')).matchAll(/^\s*(\d+)\s+\d+\s+\S+\s+(\d+)K\s+\d+\s+\S+\s+web$/gm)].map((m) => [Number(m[1]), Number(m[2])]);
  await t.send('Performance.enable', {});
  await t.sleep(5000);
  // the first-boot key help covers the right half of the screen: Alt+/ closes it
  await t.tap('Slash', { alt: true }); await t.sleep(800);
  if (process.env.SHOT74) await t.shot('web74-start');
  // generated pages
  const sizes = [['d1k', 1000], ['d10k', 10000], ['d50k', 50000]];
  for (const [p, n] of sizes) await run(`seq 1 ${n} | awk '{print "<div class=i>item " $1 " <b>x</b> <a href=#" $1 ">link</a></div>"}' > /tmp/${p}.html`, 120000, true);
  // web --bench
  const bench = async (p, file, runs) => {
    const o = await run(`web --bench ${file} 1024x768 ${runs}`);
    const st = (name) => { const m = new RegExp('^' + name.replace(/[()]/g, '\\$&') + '\\s+([\\d.]+)\\s+([\\d.]+)', 'm').exec(o); if (!m) throw new Error(`no ${name} for ${p}: ${o.slice(-300)}`); return [Number(m[1]), Number(m[2])]; };
    const tot = st('total');
    r(`B_${p}_total`, 'ms', tot[1]); r(`B_${p}_first`, 'ms', tot[0]);
    r(`B_${p}_parse`, 'ms', st('parse HTML')[1]); r(`B_${p}_cascade`, 'ms', st('cascade')[1]); r(`B_${p}_layout`, 'ms', st('layout')[1]); r(`B_${p}_paint`, 'ms', st('paint (one screen)')[1]);
    const nodes = Number(/(\d+) nodes/.exec(o)[1]);
    if (nodes < 16000) r(`N_${p}`, 'n', nodes); // web --bench counts with a 4,096-deep stack: past that it stops counting
  };
  for (const p of ['start', 'demo', 'script']) await bench(p, `/usr/share/web/${p}.html`, 7);
  for (const [p] of sizes) await bench(p, `/tmp/${p}.html`, 3);
  // js-bench
  const jo = await run('js /usr/share/tests/js-bench/bench.js 5', 300000);
  for (const m of jo.matchAll(/^(.+): best ([\d.]+) ms, first/gm)) r('J_' + m[1].replace(/[^A-Za-z0-9]+/g, '_').replace(/_$/, ''), 'ms', m[2]);
  // the window: first paint, settle, memory, scroll
  await t.eval(`window.__fbs = () => { const f = ucos.frame(), u = new Uint32Array(ucos.k.memory.buffer, f.addr, f.width * f.height), s = []; for (let i = 0; i < u.length; i += 61) s.push(u[i]); return s; }`);
  if ((await webPids()).length) throw new Error('web already running');
  await gc(); r('G_none_pss', 'MB', pagePss());
  let m0 = await metric(t), w0 = Date.now();
  await t.sleep(3000);
  const idleMain = (await metric(t) - m0) / ((Date.now() - w0) / 1000);
  for (const [p, file] of [['demo', '/usr/share/web/demo.html'], ['d10k', '/tmp/d10k.html']]) {
    await t.type(`clear; web ${file} &`); await t.sleep(500);
    await t.eval(`(() => { const base = __fbs(); window.__ch = []; let last = -1; window.__t0 = performance.now(); const f = () => { const s = __fbs(); let d = 0; for (let i = 0; i < s.length; i++) if (s[i] !== base[i]) d++; if (d !== last) { __ch.push([performance.now() - __t0, d / s.length]); last = d; } if (performance.now() - __t0 < 30000) requestAnimationFrame(f); }; requestAnimationFrame(f); })()`);
    await t.tap('Enter', {}, '\r');
    // settled: nothing new for 4 s (or 30 s in all)
    await waitFor(() => false, 1000);
    for (let i = 0; i < 60; i++) { const ch = JSON.parse(await t.eval('JSON.stringify(__ch)')); const now = await t.eval('performance.now() - __t0'); if (ch.length && now - ch[ch.length - 1][0] > 4000) break; await t.sleep(500); }
    const ch = JSON.parse(await t.eval('JSON.stringify(__ch)'));
    const fin = ch[ch.length - 1][1], first = ch.find((c) => c[1] >= 0.9 * fin);
    if (fin < 0.03) throw new Error(`no window for ${p}: ${JSON.stringify(ch).slice(0, 300)}`);
    if (!first) throw new Error(`no paint for ${p}: ${JSON.stringify(ch).slice(0, 300)}`);
    r(`G_${p}_paint`, 'ms', first[0]); r(`G_${p}_area`, 'share', fin); r(`G_${p}_settle`, 'ms', ch[ch.length - 1][0]);
    if (process.env.SHOT74) await t.shot('web74-' + p);
    await t.sleep(1000);
    // the web window has the focus: PageDown goes to it
    m0 = await metric(t); w0 = Date.now();
    for (let i = 0; i < 20; i++) { await t.tap('PageDown'); await t.sleep(150); }
    await t.sleep(500);
    r(`G_${p}_scroll`, 'ms', (await metric(t) - m0 - idleMain * (Date.now() - w0) / 1000) / 20);
    await t.tap('KeyK', { alt: true }); await t.sleep(500); // back to the terminal
    const w = await webPids();
    if (w.length !== 1) throw new Error(`expected 1 web, ps shows ${w.length}`);
    r(`G_${p}_kb`, 'KiB', w[0][1]);
    await gc(); r(`G_${p}_pss`, 'MB', pagePss());
    await run(`kill ${w[0][0]}`); await t.sleep(1500);
    if ((await webPids()).length) throw new Error('web did not end');
  }
  if (/panic|trap|killed by|bad PRESENT|bad message/i.test(log())) throw new Error('trouble in the log');
  console.log(JSON.stringify({ results: out }));
};
