#!/bin/sh
# Raw tracing: syscalls of every thread and child are seen and decoded,
# signals are delivered, exit codes are propagated.
. "$(dirname "$0")/lib.sh"

make_toy_repo
build_toy "$TMP/repo"
start_sink
cd "$TMP/repo"
echo "x=1" > toy.conf

out=$TMP/trace.txt
TOY_PORT=$PORT bt run --no-blame -o "$out" -- ./toy > "$TMP/stdout" || fail "run exited with $?"
assert_grep '^toy: done$' "$TMP/stdout" "traced program output missing"

assert_grep '^execve\("\./toy", \["\./toy"\]\) = 0$' "$out"
# Dynamic loader: open of the libc, with flags decoded.
assert_grep '^openat\(".*libc\.so\.6", O_RDONLY\|O_CLOEXEC\) = [0-9]+$' "$out"
assert_grep '^openat\("toy\.conf", O_RDONLY\) = [0-9]+$' "$out"
assert_grep "^connect\\(127\\.0\\.0\\.1:$PORT\\) = 0\$" "$out"
# fork + execve in the child process.
assert_grep '^\[pid [0-9]+\] execve\("/bin/true", \["true", "--from-toy"\]\) = 0$' "$out"
# Thread: same pid, other tid; mode shown because of O_CREAT.
assert_grep '^\[tid [0-9]+\] openat\("toy\.state", O_WRONLY\|O_CREAT\|O_TRUNC, 0644\) = [0-9]+$' "$out"

# Failed syscall: errno name.
rm toy.conf
TOY_CONF=/nonexistent/conf bt run --no-blame -o "$out" -- ./toy > /dev/null || fail "run (no conf) failed"
assert_grep '^openat\("/nonexistent/conf", O_RDONLY\) = -1 ENOENT$' "$out"
assert_no_grep '^connect' "$out" "no TOY_PORT: no connect expected"

# Exit code of the traced program is propagated.
set +e
TOY_EXIT=7 bt run --no-blame -o "$out" -- ./toy > /dev/null
rc=$?
set -e
assert_eq "$rc" 7 "exit code propagation"

# Death by signal: 128 + signal number, like a shell.
set +e
bt run --no-blame -o "$out" -- sh -c 'kill -TERM $$' 2>/dev/null
rc=$?
set -e
assert_eq "$rc" 143 "killed by SIGTERM"

# A caught signal is not swallowed by the tracer (toy returns 3 otherwise),
# also when sent from outside.
set +e
bt run --no-blame -o "$out" -- sh -c 'trap "exit 42" USR1; kill -USR1 $$; sleep 5; exit 0' 2>/dev/null
rc=$?
set -e
assert_eq "$rc" 42 "signal delivered to the tracee"

# Missing program: 127 and a message.
set +e
bt run --no-blame -o "$out" -- ./does-not-exist 2> "$TMP/err"
rc=$?
set -e
assert_eq "$rc" 127 "missing program"
assert_grep "cannot execute './does-not-exist'" "$TMP/err"
if [ -z "$BT_RUNNER" ]; then
    # (Under valgrind the pre-exec child is emulated: valgrind opens the
    # file itself and never issues the execve.)
    assert_grep '^execve\("\./does-not-exist", \["\./does-not-exist"\]\) = -1 ENOENT$' "$out"
fi

# --extra adds unlink/rename families.
touch a
bt run --no-blame --extra -o "$out" -- mv a b 2>/dev/null
assert_grep '^renameat2?\(.*"a".*"b".*\) = 0$|^rename\("a", "b"\) = 0$' "$out"
bt run --no-blame --extra -o "$out" -- rm b 2>/dev/null
assert_grep '^unlinkat?\(.*"b".*\) = 0$' "$out"
bt run --no-blame -o "$out" -- rm -f nothing-here 2>/dev/null
assert_no_grep '^unlink' "$out" "unlink traced without --extra"

# Usage errors.
set +e
bt run 2>/dev/null
rc=$?
set -e
assert_eq "$rc" 2 "run without program"
set +e
bt run --no-blame -o /nonexistent/dir/out -- true 2>/dev/null
rc=$?
set -e
assert_eq "$rc" 255 "unwritable output"
exit 0
