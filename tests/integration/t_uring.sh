#!/bin/sh
# io_uring_setup: one warning per process, on stderr and as a JSON record.
. "$(dirname "$0")/lib.sh"
cd "$TMP"

# A filter that was there before blametrace's (Docker's default one, for
# example) may refuse io_uring_setup. The kernel then applies that refusal
# without telling the tracer: nothing to report in seccomp mode.
refused=
"$BT_URING" --refused && refused=yes

if [ -n "$refused" ]; then
    bt run --no-blame --json -o refused.jsonl -- "$BT_URING" 2> err ||
        fail "the program must run normally (refused)"
    assert_no_grep 'io_uring|"warning"' refused.jsonl
    set -- --no-seccomp
else
    set -- "" --no-seccomp
fi

for mode in "$@"; do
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
# shellcheck disable=SC2086
bt run $mode --no-blame -o trace.txt -- "$BT_URING" 2> err
assert_grep 'uses io_uring' err
assert_no_grep 'io_uring' trace.txt

# No warning for a program that does not use io_uring.
bt run --no-blame --json -o none.jsonl -- true 2> err
assert_no_grep 'io_uring|"warning"' none.jsonl
assert_no_grep 'io_uring' err

# diff ignores these records.
bt diff uring.jsonl uring.jsonl > /dev/null 2>&1 || fail "diff on a trace with warnings"
exit 0
