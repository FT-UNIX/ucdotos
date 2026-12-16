// Copied from the development stream scratch (2026-12-03) for the R-067 rows; only the source path changed (env HOSTILE_SRC).
// PR 74: the hostile pages inside UC.OS (web --dump-layout FILE), with the longest stall of the host's event loop.
// node tools/shot.mjs --build=B --init=/bin/term --script=hostile.mjs   (env ONLY=3,4 to pick cases; env WIN=1: windowed on the desktop, init=/bin/init)
import fs from 'node:fs';
export default async (t) => {
  const src = fs.readFileSync(process.env.HOSTILE_SRC || (process.env.UC_ROOT || process.env.HOME + '/uc-os') + '/.worktrees/opt-fx74/tools/tests/web/hostile.c', 'utf8');
  const cases = [];
  for (const m of src.matchAll(/^  \{ ("(?:[^"\\]|\\.)*"), (NULL|"(?:[^"\\]|\\.)*") \},$/gm)) cases.push({ name: JSON.parse(m[1]), html: m[2] === 'NULL' ? null : JSON.parse(m[2]) });
  console.log('cases ' + cases.length);
  const only = process.env.ONLY ? process.env.ONLY.split(',').map(Number) : null;
  const win = !!process.env.WIN;
  let from = 0; const mark = () => { from = t.log.length; };
  let gap = 0, last = Date.now();
  const iv = setInterval(() => { const n = Date.now(); if (n - last > gap) gap = n - last; last = n; }, 20);
  const wait = async (re, ms) => { const end = Date.now() + ms; while (Date.now() < end) { const m = re.exec(t.log.slice(from)); if (m) return m; await t.sleep(100); } return null; };
  await t.sleep(win ? 5000 : 2500); if (win) { await t.tap('Slash', { alt: true }); await t.sleep(500); }
  for (let i = 0; i < cases.length; i++) {
    if (only && !only.includes(i)) continue;
    const c = cases[i];
    mark();
    if (c.html === null) {
      const tag = c.name.includes('div') ? '<div>' : c.name.includes('formatting') ? '<b><i>' : '<table><tr><td>';
      await t.type(`awk 'BEGIN{for(i=0;i<100000;i++)printf "${tag}"}' > /tmp/h${i}.html; echo made${i} > /dev/console\n`);
    } else {
      await t.type(`cat > /tmp/h${i}.html <<'EOF'\n${c.html}\nEOF\necho made${i} > /dev/console\n`);
    }
    if (!await wait(new RegExp('made' + i), 30000)) { console.log(`case ${i} "${c.name}": could not write the page`); continue; }
    mark(); gap = 0; last = Date.now(); const t0 = Date.now();
    if (win) {
      await t.type(`web /tmp/h${i}.html; echo "done${i} rc=$?" > /dev/console\n`);
      // the page gets 25 s; then the window is asked to close (Alt+Q), twice if needed
      let m = await wait(new RegExp(`done${i} rc=(\\d+)`), 25000);
      const tl = Date.now() - t0; const g1 = gap;
      t.shot(`hostile-${String(i).padStart(2, '0')}`);
      if (!m) { await t.tap('KeyQ', { alt: true, shift: true }); m = await wait(new RegExp(`done${i} rc=(\\d+)`), 8000); }
      if (!m) { await t.tap('KeyQ', { alt: true, shift: true }); m = await wait(new RegExp(`done${i} rc=(\\d+)`), 8000); }
      console.log(`case ${i} "${c.name}": ${m ? 'closed rc=' + m[1] : 'DID NOT CLOSE'} after ${Date.now() - t0} ms, longest host stall ${g1} ms (first ${tl} ms)`);
    } else {
      if (process.env.NULLOUT) await t.type(`web --dump-layout /tmp/h${i}.html > /dev/null 2>&1; echo "done${i} rc=$?" > /dev/console\n`); else
      await t.type(`web --dump-layout /tmp/h${i}.html > /tmp/o${i}.txt 2>&1; echo "done${i} rc=$? $(wc -c < /tmp/o${i}.txt) $(tail -c 300 /tmp/o${i}.txt | tr '\\n' ' ')" > /dev/console\n`);
      const m = await wait(new RegExp(`done${i} rc=(\\d+)[^\\n]*`), 120000);
      console.log(`case ${i} "${c.name}": ${m ? m[0].slice(0, 500) : 'NO END in 120 s'}; ${Date.now() - t0} ms, longest host stall ${gap} ms`);
      await t.type(`rm /tmp/h${i}.html /tmp/o${i}.txt\n`);
    }
  }
  clearInterval(iv);
  t.shot('hostile-end');
};
