#!/bin/sh
# io_uring_setup: one warning per process, on stderr and as a JSON record.
. "$(dirname "$0")/lib.sh"
cd "$TMP"

for mode in "" --no-seccomp; do
    # shellcheck disable=SC2086
    bt run $mode --no-blame --json -o uring.jsonl -- "$BT_URING" 2> err ||
        fail "the program must run normally ($mode)"
    # The main process calls it three times (two threads), its child once.
    assert_eq "$(grep -c 'uses io_uring: I/O going through io_uring is not visible' err)" 2 "stderr warnings $mode"
    "$BT_JQ" uring.jsonl type kind pid message > rows || fail "invalid JSON"
    grep '^warning	' rows > warnings || fail "no warning record"
    assert_eq "$(wc -l < warnings | tr -d ' ')" 2 "JSON warnings $mode"
    assert_eq "$(cut -f3 warnings | sort -u | wc -l | tr -d ' ')" 2 "one warning per process $mode"
    assert_eq "$(cut -f2,4 warnings | sort -u)" "io_uring	I/O going through io_uring is not visible" "record $mode"
done

# Text mode: on stderr only, the trace itself is unchanged.
bt run --no-blame -o trace.txt -- "$BT_URING" 2> err
assert_grep 'uses io_uring' err
assert_no_grep 'io_uring' trace.txt

# No warning for a program that does not use io_uring.
bt run --no-blame --json -o none.jsonl -- true 2> err
assert_no_grep 'io_uring|"warning"' none.jsonl
assert_no_grep 'io_uring' err

# diff ignores these records.
bt diff uring.jsonl uring.jsonl > /dev/null 2>&1 || fail "diff on a trace with warnings"
exit 0
