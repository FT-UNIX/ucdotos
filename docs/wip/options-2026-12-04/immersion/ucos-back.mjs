// UC.OS page: does the mouse back button navigate away? (boot/page.mjs, pointerup preventDefault)
export default async (t) => {
  await t.sleep(5000);
  await t.eval("history.pushState({}, '', location.search + '&pushed=1'); window.marker = 42; 1");
  const before = await t.eval('location.search');
  for (const [type, buttons] of [['mousePressed', 8], ['mouseReleased', 0]])
    await t.send('Input.dispatchMouseEvent', { type, x: 640, y: 400, button: 'back', buttons, clickCount: 1 });
  await t.sleep(800);
  const after = await t.eval('location.search + " marker=" + window.marker');
  console.log('UCOS-BACK before=' + before + ' after=' + after);
  // and the same on the page's log box (outside the canvas)?
};
