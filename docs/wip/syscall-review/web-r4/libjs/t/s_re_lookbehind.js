var s = "a".repeat(1 << 22); for (;;) /(?<=(a*)\1)x/.test(s);
