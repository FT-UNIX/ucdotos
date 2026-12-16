var f = function(){ return 1 }; for (var i = 0; i < 200000; i++) f = f.bind(null); for (;;) f();
