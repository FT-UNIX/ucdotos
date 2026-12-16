// SPDX-License-Identifier: GPL-2.0-or-later
// Boot profile prototype (mem-boot, the memory research stream) in Chromium: the terminal as pid 1.
// Needs --browser-arg=--preload=opt-mem/tools/bench/mem/bootpre.js (their page-side timer, copied)
// and ?bench=term in the query. Prints {"results":[...]} for ab3's browser mode (--prog= empty):
//   term_main     the terminal's own figure: first frame, ms after its main()
//   term_inhand   its first-frame line reached the page, ms after the "fetched" mark (kernel and
//                 image or index in hand)
//   term_kup      the same, ms after the "kernelUp" mark
//   inhand_kup    "kernelUp" minus "fetched" (what happens before kmain returns, profile read included)
//   term_nav      the first-frame line reached the page, ms since navigation
//   fetches       image requests the kernel made (imageStats), for a check of the mode
export default async (t) => {
  await Promise.race([t.eval('window.ucosBench.promise'), t.sleep(40000)]);
  const r = JSON.parse(await t.eval(`JSON.stringify((() => { const s = window.ucos && ucos.imageStats ? ucos.imageStats() : null; return { b: { ...window.ucosBench, promise: undefined }, fetches: s && s.use ? s.use.fetches : 0 }; })())`));
  const b = r.b;
  if (!b.done || b.error || !b.termFirst) throw new Error('no result: ' + JSON.stringify(b).slice(0, 400));
  const m = /first frame at ([\d.]+) ms after main/.exec(b.termFirst);
  const v = (name, unit, value) => ({ name, unit, value: +(+value).toFixed(3) });
  console.log(JSON.stringify({ results: [v('term_main', 'ms', m[1]), v('term_inhand', 'ms', b.termFirstAt - b.marks.fetched), v('term_kup', 'ms', b.termFirstAt - b.marks.kernelUp),
    v('inhand_kup', 'ms', b.marks.kernelUp - b.marks.fetched), v('term_nav', 'ms', b.termFirstAt), v('fetches', 'n', r.fetches || 0)] }));
};
