var s = "a".repeat(1<<24) + "!"; for (;;) /^(a|a)*$/.test(s.slice(0, 30));
