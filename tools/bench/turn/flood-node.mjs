// SPDX-License-Identifier: GPL-2.0-or-later
// tools/shot.mjs script (with --init=/bin/term --quiet): three runs of `term --demo flood 1`
// in the terminal that is pid 1, one after the other. The demo prints lines as fast as it can
// for one second and reports the bytes it wrote; the terminal has to take them all.
// Prints {"results":[...]}: flood1..3 in milliseconds per megabyte (lower is faster, so the
// ratios read like every other row), in the form tools/bench/ab3.mjs collects.
// flood1 is the cold run: the engine has not optimised the code yet.
export default async (t) => {
  const { waitFor, waitPrompt } = await import(`file://${process.cwd()}/bin/term/tests/os/lib.mjs`);
  await waitPrompt(t, 8000);
  const results = [];
  for (let i = 1; i <= 3; i++) {
    const from = t.log.length;
    await t.type('term --demo flood 1\n');
    if (!await waitFor(t, () => t.log.slice(from).includes('[demo-flood]'), 20000)) throw new Error(`flood ${i} did not finish`);
    const m = t.log.slice(from).match(/\[demo-flood\] (\d+) lines, (\d+) bytes in (\d+) ms/);
    results.push({ name: `flood${i}`, unit: 'ms/MB', value: Number(m[3]) / (Number(m[2]) / 1e6) });
    await waitPrompt(t, 8000);
  }
  console.log(JSON.stringify({ results }));
};
