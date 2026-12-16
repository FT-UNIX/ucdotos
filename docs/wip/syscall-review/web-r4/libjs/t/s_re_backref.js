var s = "a".repeat(1 << 22); for (;;) /(a*)\1x/.test(s);
