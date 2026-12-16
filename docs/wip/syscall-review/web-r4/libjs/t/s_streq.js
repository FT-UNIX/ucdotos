var s = "x".repeat(1<<25); var t = s + "y"; for (;;) s === t.slice(0, -1);
