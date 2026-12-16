#!/bin/sh
# list initrd.tar contents grouped; tar cost = 512 header + data rounded up to 512
T=${1:-initrd.tar}
tar tvf "$T" | awk '$1 !~ /^d/ { sz=$3; p=$6; cost=512+int((sz+511)/512)*512;
 g="other";
 if (p ~ /^\.\/bin\//) g="programs /bin";
 else if (p ~ /\/fonts\//) g="fonts";
 else if (p ~ /\/themes\//) g="themes";
 else if (p ~ /\/man\//) g="man pages";
 else if (p ~ /^\.\/usr\/include\// || p ~ /^\.\/usr\/lib\/cc\//) g="cc headers";
 else if (p ~ /^\.\/usr\/lib\//) g="cc libraries";
 else if (p ~ /trusted.gpg.d/) g="apt keyrings";
 else if (p ~ /^\.\/home\//) g="home dotfiles";
 else if (p ~ /\/club|blueprint|slides/) g="club pages";
 else if (p ~ /\/licenses\//) g="licenses";
 else if (p ~ /\/fetch\//) g="fetch art";
 else if (p ~ /\/games\//) g="games";
 else if (p ~ /\/applications\//) g="launcher entries";
 else if (p ~ /^\.\/etc\//) g="etc";
 n[g]++; s[g]+=sz; c[g]+=cost; N++; S+=sz; C+=cost }
 END { for (g in n) printf "%-18s %5d files %10d bytes %10d in tar\n", g, n[g], s[g], c[g]; printf "%-18s %5d files %10d bytes %10d in tar\n","TOTAL",N,S,C }' | sort -k5 -n -r
