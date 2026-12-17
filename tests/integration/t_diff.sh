#!/bin/sh
# diff: two traces of the toy, before and after "add telemetry", differ by
# exactly the connect, blamed on Carol's commit; run-specific details
# (ephemeral ports, /tmp names) are normalized away.
. "$(dirname "$0")/lib.sh"

make_toy_repo
R=$TMP/repo
start_sink
cd "$R"
echo "x=1" > toy.conf

trace_at() { # REV OUT [env...]
    rev=$1 out=$2
    shift 2
    git checkout -q "$rev"
    rm -f toy
    build_toy "$R"
    env "$@" "$BT_BIN" run --json -o "$out" -- ./toy > /dev/null ||
        fail "trace at $rev failed"
}

trace_at fixbuild "$TMP/a.jsonl" TOY_PORT="$PORT"
trace_at telemetry "$TMP/b.jsonl" TOY_PORT="$PORT"

set +e
bt diff "$TMP/a.jsonl" "$TMP/b.jsonl" > "$TMP/out" 2> "$TMP/err"
rc=$?
set -e
assert_eq "$rc" 1 "diff exit status with differences"
assert_eq "$(wc -l < "$TMP/out" | tr -d ' ')" 1 "exactly one difference"
assert_grep "^\\+ connect\\(127\\.0\\.0\\.1:<eport>\\) = ok  <- net\\.c:23 send_metrics\\(\\)  <- $(rev_of "$R" telemetry | cut -c1-7) \"add telemetry\" \\(Carol, 2024-06-15\\)\$" "$TMP/out"
assert_grep '^1 added, 0 removed$' "$TMP/err"

# Reverse direction: a removal, without blame.
set +e
bt diff "$TMP/b.jsonl" "$TMP/a.jsonl" > "$TMP/out" 2> "$TMP/err"
rc=$?
set -e
assert_eq "$rc" 1 "reverse diff exit status"
assert_eq "$(cat "$TMP/out")" "- connect(127.0.0.1:<eport>) = ok  <- net.c:23 send_metrics()" "removal line"

# Same trace twice: no difference, exit 0.
bt diff "$TMP/b.jsonl" "$TMP/b.jsonl" > "$TMP/out" 2> "$TMP/err" || fail "identical traces must exit 0"
[ ! -s "$TMP/out" ] || fail "identical traces must print nothing"
assert_grep '^0 added, 0 removed$' "$TMP/err"

# JSON output.
set +e
bt diff --json "$TMP/a.jsonl" "$TMP/b.jsonl" > "$TMP/out.jsonl" 2> /dev/null
set -e
"$BT_JQ" "$TMP/out.jsonl" change key count location.file location.line blame.author blame.commit > "$TMP/rows" ||
    fail "diff --json is not valid JSON Lines"
assert_eq "$(cat "$TMP/rows")" "added	connect(127.0.0.1:<eport>) = ok	1	net.c	23	Carol	$(rev_of "$R" telemetry)" "diff --json"

# Ephemeral ports: normalized by default, not with --no-default-rules.
# Nothing listens on those ports: both connects fail the same way.
trace_at telemetry "$TMP/p1.jsonl" TOY_PORT=40001
trace_at telemetry "$TMP/p2.jsonl" TOY_PORT=40002
bt diff "$TMP/p1.jsonl" "$TMP/p2.jsonl" > "$TMP/out" 2> /dev/null || fail "ports must be normalized"
set +e
bt diff --no-default-rules "$TMP/p1.jsonl" "$TMP/p2.jsonl" > "$TMP/out" 2> /dev/null
rc=$?
set -e
assert_eq "$rc" 1 "--no-default-rules exit status"
assert_grep '^\+ connect\(127\.0\.0\.1:40002\) = ECONNREFUSED  <- net\.c:23' "$TMP/out"
assert_grep '^- connect\(127\.0\.0\.1:40001\) = ECONNREFUSED  <- net\.c:23' "$TMP/out"

# Result changes count, unless --ignore-result.
set +e
bt diff "$TMP/b.jsonl" "$TMP/p1.jsonl" > "$TMP/out" 2> /dev/null
rc=$?
set -e
assert_eq "$rc" 1 "result change exit status"
assert_grep '^\+ connect\(127\.0\.0\.1:<eport>\) = ECONNREFUSED  <- net\.c:23 send_metrics\(\)  <- [0-9a-f]{7} "add telemetry"' "$TMP/out"
assert_grep '^- connect\(127\.0\.0\.1:<eport>\) = ok' "$TMP/out"
bt diff --ignore-result "$TMP/b.jsonl" "$TMP/p1.jsonl" > "$TMP/out" 2> /dev/null ||
    fail "--ignore-result must hide a result change"

# User rules: --rule and --rules FILE.
trace_at telemetry "$TMP/c1.jsonl" TOY_CONF=run-1.conf
trace_at telemetry "$TMP/c2.jsonl" TOY_CONF=run-2.conf
set +e
bt diff "$TMP/c1.jsonl" "$TMP/c2.jsonl" > "$TMP/out" 2> /dev/null
rc=$?
set -e
assert_eq "$rc" 1 "different config names"
assert_grep '^\+ openat\("run-2\.conf", O_RDONLY\) = ENOENT  <- config\.c:10 load_config\(\)  <- [0-9a-f]{7} "load config file" \(Bob, 2024-03-02\)$' "$TMP/out"
bt diff --rule 'run-[0-9]+\.conf=>run-N.conf' "$TMP/c1.jsonl" "$TMP/c2.jsonl" > "$TMP/out" 2> /dev/null ||
    fail "--rule must normalize the config name"
printf '# toy rules\n\n"run-([0-9]+)=>"run-<\\1>\nrun-<[0-9]>=>run-<n>\n' > "$TMP/rules"
bt diff --rules "$TMP/rules" "$TMP/c1.jsonl" "$TMP/c2.jsonl" > "$TMP/out" 2> /dev/null ||
    fail "--rules FILE must normalize the config name"

# Errors: exit 2 with a message.
expect_error() { # PATTERN args...
    pat=$1
    shift
    set +e
    bt diff "$@" > /dev/null 2> "$TMP/err"
    rc=$?
    set -e
    assert_eq "$rc" 2 "diff $*"
    assert_grep "$pat" "$TMP/err"
}
expect_error 'expected two trace files' "$TMP/a.jsonl"
expect_error 'cannot open' "$TMP/a.jsonl" "$TMP/missing.jsonl"
expect_error 'invalid rule' --rule 'no arrow' "$TMP/a.jsonl" "$TMP/b.jsonl"
expect_error 'invalid regex' --rule '(=>x' "$TMP/a.jsonl" "$TMP/b.jsonl"
expect_error 'cannot open rules file' --rules "$TMP/nope" "$TMP/a.jsonl" "$TMP/b.jsonl"
printf '{"type":"event"\n' > "$TMP/bad.jsonl"
expect_error 'bad\.jsonl:1: invalid JSON' "$TMP/a.jsonl" "$TMP/bad.jsonl"
expect_error 'usage: blametrace diff' --bogus "$TMP/a.jsonl" "$TMP/b.jsonl"
bt diff --help 2>&1 | grep -q 'usage: blametrace diff' || fail "diff --help"
exit 0
