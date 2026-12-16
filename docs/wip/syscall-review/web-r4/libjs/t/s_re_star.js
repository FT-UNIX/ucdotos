var s = "a".repeat(1 << 22) + "b"; for (;;) /(a*)*b$/.test(s) ;
