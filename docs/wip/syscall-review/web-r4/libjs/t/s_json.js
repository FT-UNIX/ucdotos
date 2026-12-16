var o = {}; for (var i = 0; i < 1e5; i++) o["k" + i] = {a: [i, "s"]}; for (;;) JSON.stringify(o);
