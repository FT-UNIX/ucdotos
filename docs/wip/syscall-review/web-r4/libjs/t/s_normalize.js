var s = "ab".repeat(1<<23); for (;;) s.normalize ? s.normalize() : s.localeCompare(s);
