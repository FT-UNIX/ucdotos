// SPDX-License-Identifier: GPL-2.0-or-later
// Workloads for the memory traces (tools/mem-proto/trace.mjs). SCENARIO=name in the environment:
//   desktop  windows opened and closed three times (wm, bar, term, sh)
//   scroll   one terminal fills its 5000-line scrollback twice, then clears
//   vi       vi opens a 4.8 MiB file, jumps around, quits; done twice
//   shell    the shell runs a loop that builds big variables and pipelines
export default async (t) => {
  const tr = globalThis.__memTrace;
  const mark = (s) => tr.mark(s);
  tr.start(t.sys);
  await t.sleep(2500);
  mark('booted');
  const sc = process.env.SCENARIO || 'desktop';
  if (sc === 'desktop') {
    for (let round = 0; round < 3; round++) {
      for (let i = 0; i < 5; i++) { await t.tap('Enter', { alt: true }); await t.sleep(700); }
      mark(`round ${round}: 6 terminals`);
      await t.type('ls -l /bin | sort | head -3\n'); await t.sleep(500);
      for (let i = 0; i < 5; i++) { await t.tap('KeyQ', { alt: true, shift: true }); await t.sleep(500); }
      mark(`round ${round}: back to 1`);
      await t.sleep(2000);
    }
  } else if (sc === 'scroll') {
    for (let round = 0; round < 2; round++) {
      await t.type('seq 1 30000\n'); await t.sleep(6000);
      mark(`round ${round}: scrollback full`);
      await t.type('clear\n'); await t.sleep(1500);
    }
    await t.sleep(3000);
  } else if (sc === 'vi') {
    await t.type('seq 1 700000 > /tmp/big; wc -c /tmp/big\n'); await t.sleep(6000);
    mark('file made');
    for (let round = 0; round < 2; round++) {
      await t.type('vi /tmp/big\n'); await t.sleep(5000);
      mark(`round ${round}: vi open`);
      await t.type('G'); await t.sleep(800); await t.type('gg'); await t.sleep(800);
      await t.type(':q!\n'); await t.sleep(2000);
      mark(`round ${round}: vi closed`);
    }
  } else if (sc === 'shell') {
    await t.type('i=0; while [ $i -lt 300 ]; do x="$x$i-abcdefghijklmnopqrstuvwxyz"; i=$((i+1)); done; echo ${#x}\n'); await t.sleep(6000);
    mark('big variable');
    await t.type('x=; seq 1 20000 | sort -rn | uniq | wc -l\n'); await t.sleep(4000);
    mark('pipeline');
    await t.sleep(3000);
  }
  mark('end');
  tr.stop();
};
