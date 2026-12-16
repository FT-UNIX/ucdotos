var m = new Map(); for (var i = 0; i < 4e6; i++) m.set(i, i); for (var i = 0; i < 4e6; i++) m.delete(i); for (;;) m.keys().next();
