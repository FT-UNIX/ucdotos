var f = function(){ return 1 }; for (var i = 0; i < 20000; i++) f = f.bind(null); for (;;) f();
