var s = "x".repeat(1<<25); for (;;) s.startsWith("y") + s.endsWith("y") + s.includes("y");
