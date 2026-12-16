// SPDX-License-Identifier: GPL-2.0-or-later
// What the real programs are made to do while tools/bench/alloc/record.mjs records their
// allocator calls (through tools/shot.mjs: the desktop, with keys typed into it).
// SCENARIO=name in the environment. The first three follow the memory study's scenarios
// (tools/mem-proto/scenarios.mjs in the mem stream), so the two sets of numbers can be compared.
//   desktop  five more terminals opened and closed, three times (wm, bar, term, sh)
//   scroll   one terminal prints 30,000 lines twice and clears (5,000 lines of scrollback)
//   vi       vi opens a file of 500,000 lines (3.4 MiB), moves, edits, undoes, writes, quits
export default async (t) => {
  await t.sleep(2500);
  const sc = process.env.SCENARIO || 'desktop';
  if (sc === 'desktop') {
    for (let round = 0; round < 3; round++) {
      for (let i = 0; i < 5; i++) { await t.tap('Enter', { alt: true }); await t.sleep(700); }
      await t.type('ls -l /bin | sort | head -3\n'); await t.sleep(500);
      for (let i = 0; i < 5; i++) { await t.tap('KeyQ', { alt: true, shift: true }); await t.sleep(500); }
      await t.sleep(1000);
    }
  } else if (sc === 'scroll') {
    for (let round = 0; round < 2; round++) {
      await t.type('seq 1 30000\n'); await t.sleep(6000);
      await t.type('clear\n'); await t.sleep(1500);
    }
  } else if (sc === 'vi') {
    await t.type('seq 1 500000 > /tmp/big; wc -c /tmp/big\n'); await t.sleep(5000);
    await t.type('vi /tmp/big\n'); await t.sleep(5000);
    await t.type('G'); await t.sleep(600);
    await t.type('gg'); await t.sleep(600);
    for (let i = 0; i < 5; i++) { await t.type('dd'); await t.sleep(150); }
    await t.type('ihello from the allocator benchmark'); await t.tap('Escape'); await t.sleep(300);
    await t.type('oa new line of text, long enough to grow its buffer more than once'); await t.tap('Escape'); await t.sleep(300);
    await t.type('250000G'); await t.sleep(600);
    for (let i = 0; i < 3; i++) { await t.type('dd'); await t.sleep(150); }
    await t.type('Aappended'); await t.tap('Escape'); await t.sleep(300);
    await t.type('u'); await t.sleep(400);
    await t.type('u'); await t.sleep(400);
    await t.type(':w\n'); await t.sleep(2500);
    await t.type(':q\n'); await t.sleep(2000);
  }
  if (t.log.includes('trap')) console.error('[scenario] the log mentions a trap');
  t.shot('alloc-' + sc);
};
