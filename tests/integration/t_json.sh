#!/bin/sh
# JSON Lines output: every line is a valid JSON object; events carry the
# syscall, decoded arguments, return value, pid/tid, symbolized stack,
# retained frame and blame.
. "$(dirname "$0")/lib.sh"

make_toy_repo
R=$TMP/repo
build_toy "$R"
start_sink
cd "$R"
echo "x=1" > toy.conf
out=$TMP/trace.jsonl

TOY_PORT=$PORT bt run --json -o "$out" -- ./toy > "$TMP/stdout" || fail "run failed"
"$BT_JQ" "$out" || fail "invalid JSON Lines"
assert_grep '^toy: done$' "$TMP/stdout"

q() { "$BT_JQ" "$out" "$@"; }

# First record: meta; last: exit status.
assert_eq "$(q type | head -1)" meta "first record"
assert_eq "$(q type | tail -1)" exit "last record"
assert_eq "$(q status | tail -1)" 0 "exit status"
assert_eq "$(q repo | head -1)" "$R" "meta repo"
assert_eq "$(q commit | head -1)" "$(git rev-parse HEAD)" "meta commit"
assert_eq "$(q dirty | head -1)" false "meta dirty"
assert_eq "$(q argv.0 | head -1)" ./toy "meta argv"

q type syscall location.file location.line location.function blame.author blame.summary \
    blame.date blame.commit > "$TMP/rows"
assert_grep "^event	openat	config\\.c	10	load_config	Bob	load config file	2024-03-02	$(rev_of "$R" config)\$" "$TMP/rows"
assert_grep "^event	connect	net\\.c	23	send_metrics	Carol	add telemetry	2024-06-15	$(rev_of "$R" telemetry)\$" "$TMP/rows"
assert_grep "^event	execve	helper\\.c	11	run_helper	Erin	run helper in child	2024-09-01	" "$TMP/rows"
assert_grep "^event	openat	worker\\.c	12	worker_main	Frank	background worker	2025-01-20	" "$TMP/rows"
# Unattributed events: null frame, location and blame.
q type syscall frame location blame > "$TMP/rows"
assert_grep '^event	openat	null	null	null$' "$TMP/rows"

# Decoded arguments and return values.
q syscall args.1.value.family args.1.value.address args.1.value.port ret errno > "$TMP/rows"
assert_grep "^connect	AF_INET	127\\.0\\.0\\.1	$PORT	0	null\$" "$TMP/rows"
q syscall call args.1.value args.2.value args.2.raw ret > "$TMP/rows"
assert_grep '^openat	openat\("toy\.conf", O_RDONLY\)	toy\.conf	O_RDONLY	0	[0-9]+$' "$TMP/rows"
q syscall args.1.value args.3.value > "$TMP/rows"
assert_grep '^openat	toy\.state	0644$' "$TMP/rows"
q syscall args.0.value args.1.value.1 > "$TMP/rows"
assert_grep '^execve	/bin/true	--from-toy$' "$TMP/rows"

# pid/tid: the worker thread shares the pid, the helper has its own.
q syscall args.1.value pid tid > "$TMP/rows"
main_pid=$(awk -F'\t' '$2 == "toy.conf" { print $3 }' "$TMP/rows")
assert_grep "^openat	toy\\.state	$main_pid	[0-9]+\$" "$TMP/rows"
assert_no_grep "^openat	toy\\.state	$main_pid	$main_pid\$" "$TMP/rows" "worker tid == pid"
q syscall args.0.value pid > "$TMP/rows"
assert_no_grep "^execve	/bin/true	$main_pid\$" "$TMP/rows" "helper must be another pid"

# Stack: retained frame index points at the attributed function.
# (its index depends on the number of libc frames above the syscall)
frame=$(q syscall args.1.value frame | sed -n 's/^openat	toy\.conf	//p')
assert_grep '^[1-9]$' "$(echo "$frame" > "$TMP/frame"; echo "$TMP/frame")" "frame index"
q syscall args.1.value frame "stack.$frame.function" "stack.$frame.file" "stack.$frame.line" stack.0.module > "$TMP/rows"
assert_grep "^openat	toy\\.conf	$frame	load_config	$R/config\\.c	10	[^	]*/libc\\.so\\.6\$" "$TMP/rows"
# Launcher execve: flagged, empty stack.
q syscall flags.0 stack > "$TMP/rows"
assert_grep '^execve	launcher	<array:0>$' "$TMP/rows"
assert_no_grep '	launcher	<array:[1-9]' "$TMP/rows" "launcher events must not be unwound"

# Failure: errno name and negative ret.
TOY_CONF=/nonexistent bt run --json -o "$out" -- ./toy > /dev/null
q syscall args.1.value ret errno > "$TMP/rows"
assert_grep '^openat	/nonexistent	-2	ENOENT$' "$TMP/rows"

# Exit status of the traced program in the last record.
set +e
TOY_EXIT=5 bt run --json -o "$out" -- ./toy > /dev/null
set -e
assert_eq "$(q status | tail -1)" 5 "exit record status"

# Non-UTF-8 path bytes survive (surrogateescape).
bad=$(printf 'bad\377name')
touch "$bad"
bt run --json --no-blame -o "$out" -- cat "$bad" > /dev/null 2>&1
"$BT_JQ" "$out" || fail "invalid JSON with non-UTF-8 path"
assert_grep '"bad\\udcffname"' "$out"
assert_eq "$(q syscall args.1.value | grep -a "^openat	bad" | cut -f2)" "$bad" "non-UTF-8 round trip"

# --json to stdout, without -o; no meta "repo" with --no-blame.
bt run --json --no-blame -- true > "$TMP/stdout.jsonl" 2>/dev/null
"$BT_JQ" "$TMP/stdout.jsonl" || fail "invalid JSON on stdout"
assert_eq "$("$BT_JQ" "$TMP/stdout.jsonl" repo | head -1)" null "repo with --no-blame"
assert_no_grep "$(printf '\033')" "$TMP/stdout.jsonl" "no colour codes in JSON"

# --output-fd: the trace goes to an inherited descriptor, which the traced
# program does not get. (Without blametrace, it does: the check is able to
# fail.)
ls -l /proc/self/fd 9> "$TMP/fd.jsonl" > "$TMP/fds"
assert_grep ' 9 -> .*fd\.jsonl' "$TMP/fds" "descriptor 9 not inherited by a plain ls"
bt run --json --no-blame --output-fd 9 -- ls -l /proc/self/fd 9> "$TMP/fd.jsonl" > "$TMP/fds"
"$BT_JQ" "$TMP/fd.jsonl" || fail "invalid JSON on --output-fd"
assert_eq "$("$BT_JQ" "$TMP/fd.jsonl" type | tail -1)" exit "last record on --output-fd"
assert_grep ' 1 -> ' "$TMP/fds"
assert_no_grep ' 9 -> |fd\.jsonl' "$TMP/fds" "the traced program inherits --output-fd"
# Nor without seccomp, nor does a program it starts.
bt run --json --no-blame --no-seccomp --output-fd 9 -- sh -c 'ls -l /proc/$$/fd; ls -l /proc/self/fd' \
    9> "$TMP/fd.jsonl" > "$TMP/fds"
assert_grep ' 1 -> ' "$TMP/fds"
assert_no_grep 'fd\.jsonl' "$TMP/fds" "a child of the traced program inherits --output-fd"
for args in "--output-fd 2" "--output-fd x" "--output-fd 9 -o $TMP/x"; do
    rc=0
    # shellcheck disable=SC2086
    bt run --json --no-blame $args -- true 9> /dev/null 2> "$TMP/err" || rc=$?
    assert_eq "$rc" 2 "exit status of $args"
    assert_grep 'output-fd' "$TMP/err"
done
rc=0
bt run --json --no-blame --output-fd 9 -- true 9>&- 2> "$TMP/err" || rc=$?
assert_eq "$rc" 255 "exit status with a closed descriptor"
assert_grep 'cannot write to descriptor 9' "$TMP/err"
exit 0
