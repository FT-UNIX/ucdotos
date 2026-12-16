var p = {}; for (var i = 0; i < 20000; i++) p["k" + i] = i; var o = Object.create(p); for (var i = 0; i < 20000; i++) o["j" + i] = i; for (;;) { for (var k in o) {} }
