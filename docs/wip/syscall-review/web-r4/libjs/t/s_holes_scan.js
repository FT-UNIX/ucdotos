var a = []; for (var i = 0; i < 300000; i++) a[i * 5000] = i; for (;;) a.forEach(function(){ a.x = 1; delete a.x; });
