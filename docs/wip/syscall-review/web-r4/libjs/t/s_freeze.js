var o = {}; for (var i = 0; i < 200000; i++) o["k" + i] = i; for (;;) Object.freeze(Object.assign({}, o));
