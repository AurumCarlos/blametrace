#!/bin/sh
# bisect: finds the commit that introduced a behaviour, skips commits that
# do not build (predicate 125), never touches the user's checkout and
# always removes its worktree, also when interrupted.
. "$(dirname "$0")/lib.sh"

make_toy_repo
R=$TMP/repo
start_sink
cd "$R"
mkdir "$TMP/tmpd"
export TMPDIR="$TMP/tmpd" TOY_PORT="$PORT"
head_before=$(git rev-parse HEAD)

# Nothing may be left behind: worktree, bisect state, temporary files.
assert_clean() {
    assert_eq "$(git worktree list | wc -l | tr -d ' ')" 1 "worktree left after $1"
    assert_eq "$(git rev-parse HEAD)" "$head_before" "HEAD moved after $1"
    assert_eq "$(git status --porcelain)" "" "checkout modified after $1"
    [ -z "$(git for-each-ref refs/bisect)" ] || fail "bisect refs left after $1"
    [ ! -e "$(git rev-parse --git-path BISECT_LOG)" ] || fail "BISECT_LOG left after $1"
    [ -z "$(ls -A "$TMP/tmpd")" ] || fail "temporary files left after $1: $(ls -A "$TMP/tmpd")"
}

# 1. The connect comes from "add telemetry". From skeleton, git tests
#    "wip" first: its build fails, the predicate returns 125, git skips it.
bt bisect --good skeleton --bad telemetry --build make --match '^connect\(127\.0\.0\.1:' \
    -- ./toy > "$TMP/out" 2> "$TMP/err" || { cat "$TMP/err" >&2; fail "bisect failed"; }
T=$(rev_of "$R" telemetry)
assert_grep "^first bad commit: $T\$" "$TMP/out"
assert_grep '^    add telemetry$' "$TMP/out"
assert_grep '^    Carol <carol@example\.com>, 2024-06-15$' "$TMP/out"
assert_grep "^behaviour: connect\\(127\\.0\\.0\\.1:$PORT\\)\$" "$TMP/out"
assert_grep "^    <- net\\.c:23 send_metrics\\(\\)  <- $(echo "$T" | cut -c1-7) \"add telemetry\" \\(Carol, 2024-06-15\\)\$" "$TMP/out"
assert_grep "^bisect: $(rev_of "$R" wip | cut -c1-7) build failed \\(exit [0-9]+\\): skipped\$" "$TMP/err"
assert_grep "^bisect: $(rev_of "$R" fixbuild | cut -c1-7) absent\$" "$TMP/err"
assert_grep '^bisect: [0-9a-f]{7} present: connect\(127\.0\.0\.1:<eport>\) = ok$' "$TMP/err"
assert_clean "bisect 1"

# 2. The state file comes from "background worker"; absolute program path
#    (mapped into the worktree), a subset of argv, a match on errno-less
#    open with O_CREAT.
bt bisect --good skeleton --bad worker --build 'make CFLAGS="-g -O0"' \
    --match '^openat\("toy\.state", O_WRONLY\|O_CREAT\|O_TRUNC, 0644\) = ok$' \
    -- "$R/toy" > "$TMP/out" 2> "$TMP/err" || { cat "$TMP/err" >&2; fail "bisect 2 failed"; }
assert_grep "^first bad commit: $(rev_of "$R" worker)\$" "$TMP/out"
assert_grep '^    <- worker\.c:12 worker_main\(\)  <- [0-9a-f]{7} "background worker" \(Frank, 2025-01-20\)$' "$TMP/out"
assert_clean "bisect 2"

# 3. Wrong endpoints: no answer (exit 1), before any bisection.
expect_status() { # STATUS PATTERN args...
    want=$1 pat=$2
    shift 2
    set +e
    bt bisect "$@" > "$TMP/out" 2> "$TMP/err"
    rc=$?
    set -e
    assert_eq "$rc" "$want" "bisect $*"
    assert_grep "$pat" "$TMP/err"
    assert_clean "bisect $*"
}
expect_status 1 'does not occur at --bad helper' \
    --good skeleton --bad helper --build make --match 'toy\.state' -- ./toy
expect_status 1 'already occurs at --good config' \
    --good config --bad telemetry --build make --match '^openat\("toy\.conf"' -- ./toy
expect_status 1 'cannot test --bad wip: the build fails \(the predicate returns 125\)' \
    --good skeleton --bad wip --build make --match 'connect' -- ./toy
assert_grep '^bisect: [0-9a-f]{7} build failed \(exit [0-9]+\): skipped$' "$TMP/err"

# 4. Usage errors (exit 2), nothing created.
expect_status 2 'required' --good skeleton --bad telemetry -- ./toy
expect_status 2 "'nope' is not a valid revision" --good nope --bad telemetry --match x -- ./toy
expect_status 2 "'--all' is not a valid revision" --good --all --bad telemetry --match x -- ./toy
expect_status 2 'same commit' --good telemetry --bad "$(rev_of "$R" telemetry)" --match x -- ./toy
expect_status 2 'invalid --match regex' --good skeleton --bad telemetry --match '(' -- ./toy
expect_status 2 'invalid rule' --good skeleton --bad telemetry --match x --rule 'nope' -- ./toy
expect_status 2 'no program given' --good skeleton --bad telemetry --match x
expect_status 2 'not in a git work tree' --repo / --good skeleton --bad telemetry --match x -- ./toy
expect_status 2 'usage: blametrace bisect' --bogus
bt bisect --help 2>&1 | grep -q 'usage: blametrace bisect' || fail "bisect --help"

# 5. Interrupted during a build: the whole process tree is stopped and the
#    worktree removed; blametrace dies of the same signal.
# (exec: $! must be blametrace itself, not a subshell running it.)
# shellcheck disable=SC2086
(exec $BT_RUNNER "$BT_BIN" bisect --good skeleton --bad telemetry --match connect \
    --build "touch '$TMP/started'; exec sleep 37" -- ./toy > /dev/null 2> "$TMP/err") &
pid=$!
i=0
while [ ! -e "$TMP/started" ]; do
    i=$((i + 1))
    [ $i -le 600 ] || { kill "$pid"; fail "the build never started"; }
    sleep 0.05
done
kill -TERM "$pid"
set +e
wait "$pid"
rc=$?
set -e
assert_eq "$rc" 143 "status after SIGTERM"
assert_grep 'interrupted by signal 15; worktree removed' "$TMP/err"
sleep 0.2
if command -v pgrep > /dev/null && pgrep -f 'sleep 37' > /dev/null; then
    fail "the build survived the interruption"
fi
assert_clean "interruption"
exit 0
