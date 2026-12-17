#!/bin/sh
# The demo script (demo/demo.sh) runs to the end and shows what it claims.
. "$(dirname "$0")/lib.sh"
mkdir "$TMP/tmpd"
TMPDIR=$TMP/tmpd DEMO_DELAY=0 sh "$ROOT/demo/demo.sh" > "$TMP/out" 2>&1 || {
    cat "$TMP/out" >&2
    fail "demo.sh failed"
}
assert_grep 'send_metrics\(\).*add telemetry' "$TMP/out"
assert_grep '\+ connect\(127\.0\.0\.1:<eport>\) = ok' "$TMP/out"
assert_grep '^1 added, 0 removed$' "$TMP/out"
assert_grep '^first bad commit: [0-9a-f]{40}$' "$TMP/out"
[ -z "$(ls -A "$TMP/tmpd")" ] || fail "demo.sh left files behind"
exit 0
