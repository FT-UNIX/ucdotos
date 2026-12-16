var s = "a".repeat(1 << 22); var p = "b" + "a".repeat(1 << 20); for (;;) s.lastIndexOf(p);
