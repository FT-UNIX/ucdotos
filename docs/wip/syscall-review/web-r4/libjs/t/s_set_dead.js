var m = new Set(); for (var i = 0; i < 4e6; i++) m.add(i); for (var i = 0; i < 4e6; i++) m.delete(i); for (;;) m.forEach(function(){});
