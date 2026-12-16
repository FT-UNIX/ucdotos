var f = function(){}; for (var i = 0; i < 200000; i++) f = f.bind(null); for (;;) f instanceof Object;
