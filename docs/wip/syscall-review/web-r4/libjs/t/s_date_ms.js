var s = "2020-01-01T00:00:00." + "1".repeat(1 << 27); for (;;) Date.parse(s);
