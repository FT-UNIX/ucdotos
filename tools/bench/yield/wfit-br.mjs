// Chromium: open a terminal on the desktop and run wfit with its output on the console.
export default async (t) => {
  await t.sleep(5000); await t.tap('Slash', { alt: true }); await t.sleep(500);
  await t.tap('Enter', { alt: true }); await t.sleep(2500);
  const from = t.log.length;
  await t.type('wfit > /dev/console 2>&1\n');
  const end = Date.now() + 240000;
  while (Date.now() < end && !t.log.slice(from).includes('wfit done')) await t.sleep(500);
  for (const [ms, cnt] of [[1, 1000], [0.1, 10000]]) {
    await t.eval("window.__g=0;window.__l=performance.now();(function f(){const n=performance.now();if(n-window.__l>window.__g)window.__g=n-window.__l;window.__l=n;window.__r=requestAnimationFrame(f)})();1");
    const f2 = t.log.length;
    await t.type(`wfit stall ${ms} ${cnt} > /dev/console 2>&1\n`);
    const e2 = Date.now() + 60000;
    while (Date.now() < e2 && !t.log.slice(f2).includes('stall_run')) await t.sleep(200);
    const g = await t.eval('cancelAnimationFrame(window.__r);window.__g');
    console.log(`ROW frame_gap_stall_${ms}ms ${Math.round(g)} ms`);
  }
  for (const l of t.log.slice(from).split("\n")) if (/^\S+ [\d.]+ \S+$|failed|done|stall_run/.test(String(l).trim())) console.log('ROW ' + String(l).trim());
};
