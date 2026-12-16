// SPDX-License-Identifier: GPL-2.0-or-later
// tools/browser.mjs script (query scale=1&stats, the desktop): three runs of
// `term --demo flood 1` typed into the desktop's first terminal, in real Chromium.
// Per run: the flood's speed in milliseconds per megabyte (lower is faster), the page's
// animation frames per second while the flood ran (requestAnimationFrame callbacks), and the
// frames per second the page drew from the system's framebuffer (window.ucosStats.frames).
// The frame window runs from just before Enter to the first poll that sees the demo's report,
// so it is a little longer than the flood's own second.
// Prints {"results":[...]} in the form tools/bench/ab3.mjs collects.
export default async (t) => {
  const logHas = async (text, from, ms) => {
    for (const t0 = Date.now(); Date.now() - t0 < ms; await t.sleep(20)) if (t.log.slice(from).includes(text)) return true;
    return false;
  };
  const read = () => t.eval('[window.floodFrames, window.ucosStats ? window.ucosStats.frames : -1, performance.now()]');
  await t.sleep(4000); // the desktop and its first terminal
  await t.eval('window.floodFrames = 0; (function f() { window.floodFrames++; requestAnimationFrame(f); })(); 0');
  const results = [];
  for (let i = 1; i <= 3; i++) {
    const from = t.log.length;
    await t.type('term --demo flood 1');
    await t.sleep(200);
    const a = await read();
    await t.type('\n');
    if (!await logHas('[demo-flood]', from, 30000)) throw new Error(`flood ${i} did not finish`);
    const b = await read();
    const m = t.log.slice(from).match(/\[demo-flood\] (\d+) lines, (\d+) bytes in (\d+) ms/);
    const secs = (b[2] - a[2]) / 1000;
    results.push({ name: `flood${i}`, unit: 'ms/MB', value: Number(m[3]) / (Number(m[2]) / 1e6) });
    results.push({ name: `page_frames${i}`, unit: 'frames/s', value: (b[0] - a[0]) / secs });
    results.push({ name: `drawn_frames${i}`, unit: 'frames/s', value: (b[1] - a[1]) / secs });
    results.push({ name: `window${i}`, unit: 'ms', value: b[2] - a[2] });
    await t.sleep(500);
  }
  console.log(JSON.stringify({ results }));
};
