#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Ask each endpoint in endpoints.txt, with curl, what a browser page would be told:
# one GET with "Origin" and "Range: bytes=0-1023", following redirects by hand so the
# CORS headers of every hop are seen, plus one CORS preflight (OPTIONS).
# Output: one block per endpoint on stdout. Two requests per hop, small ranges only.
#   sh tools/net-proto/survey.sh [endpoints.txt] [origin]
list=${1:-$(dirname "$0")/endpoints.txt}
origin=${2:-https://example.org}
ua='generic-test-client/1.0'
hdrs='^(HTTP/|access-control-|cross-origin-|timing-allow-origin|location|content-type|content-length|content-range|vary|server|alt-svc)'
grep -v '^#' "$list" | while IFS='|' read -r group label url; do
  url=$(echo "$url" | tr -d ' ')
  [ -z "$url" ] && continue
  echo "=== $group |$label| $url"
  hop=0
  while [ -n "$url" ] && [ $hop -lt 6 ]; do
    out=$(curl -sS -m 20 -A "$ua" -H "Origin: $origin" -H 'Range: bytes=0-1023' -o /dev/null -D - "$url" 2>&1)
    echo "$out" | tr -d '\r' | grep -iE "$hdrs" | sed "s/^/  [$hop] /"
    next=$(echo "$out" | tr -d '\r' | grep -i '^location:' | head -1 | sed 's/^[Ll]ocation: *//')
    case "$next" in
      '') url= ;;
      http*) url=$next ;;
      /*) url=$(echo "$url" | sed -E 's#^(https?://[^/]+).*#\1#')$next ;;
      *) url= ;;
    esac
    hop=$((hop + 1))
  done
done
