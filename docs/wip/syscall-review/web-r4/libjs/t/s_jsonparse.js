var a = []; for (var i = 0; i < 1e6; i++) a.push(i); var big = a.join(","); for (;;) JSON.parse("[" + big + "]");
