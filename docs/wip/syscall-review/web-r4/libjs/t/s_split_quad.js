var s = "a".repeat(1 << 22); var p = "a".repeat(1 << 20) + "b"; for (;;) s.split(p);
