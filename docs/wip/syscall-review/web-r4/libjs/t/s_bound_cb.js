var f = function(){}; for (var i = 0; i < 200000; i++) f = f.bind(null); var a = [1,2,3]; for (;;) a.forEach(f);
