#!/bin/sh
# Unwinding and symbolization: each traced syscall carries the symbolized
# stack of the thread that issued it, in threads and child processes,
# for PIE and non-PIE executables.
. "$(dirname "$0")/lib.sh"

make_toy_repo
build_toy "$TMP/repo"
start_sink
R=$TMP/repo
cd "$R"
out=$TMP/trace.txt

TOY_PORT=$PORT bt run --stack -o "$out" -- ./toy > /dev/null || fail "run failed"

check_frame() { # EVENT_RE FRAME_RE
    event_block "$1" "$out" > "$TMP/block"
    [ -s "$TMP/block" ] || fail "no event matching $1"
    assert_grep "$2" "$TMP/block" "event '$1': no frame matching '$2'"
}

# How many frames libc has above the syscall depends on its version (recent
# ones add __syscall_cancel), and so does what is known about them.
check_frame '^openat\("toy\.conf"' "^    #[1-9]  0x[0-9a-f]+ load_config at $R/config\\.c:10\$"
check_frame '^openat\("toy\.conf"' "main at $R/main\\.c:21\$"
check_frame '^openat\("toy\.conf"' "^    #[0-9]  0x[0-9a-f]+ __open(64)? "
check_frame '^connect\(' "send_metrics at $R/net\\.c:23\$"
check_frame '^connect\(' "main at $R/main\\.c:22\$"
# Child process (after fork, before exec).
check_frame '^\[pid [0-9]+\] execve\("/bin/true"' "run_helper at $R/helper\\.c:11\$"
# Thread: stack of the worker, not of main.
check_frame 'openat\("toy\.state"' "worker_main at $R/worker\\.c:12\$"
event_block 'openat\("toy\.state"' "$out" > "$TMP/block"
assert_no_grep ' main at ' "$TMP/block" "thread stack must not contain main"
# The first execve is issued by blametrace's own fork: no stack.
event_block '^execve\("\./toy"' "$out" > "$TMP/block"
assert_eq "$(wc -l < "$TMP/block")" 1 "launcher execve has no stack"
assert_no_grep 'stack incomplete' "$out"

# The toy is PIE (Arch's default): its load address is randomized.
readelf -h toy | grep -q 'DYN' || fail "toy is expected to be PIE"

# --depth limits the number of frames.
bt run --stack --depth 2 -o "$out" -- ./toy > /dev/null
event_block '^openat\("toy\.conf"' "$out" > "$TMP/block"
assert_eq "$(wc -l < "$TMP/block")" 3 "--depth 2: event line + 2 frames"
set +e
bt run --depth 0 -- true 2>/dev/null
rc=$?
set -e
assert_eq "$rc" 2 "--depth 0 rejected"

# Non-PIE executable.
make -s -B CFLAGS="-g -O0 -no-pie" >/dev/null 2>&1 || fail "non-PIE build failed"
readelf -h toy | grep -q 'EXEC' || fail "toy is expected to be non-PIE"
bt run --stack -o "$out" -- ./toy > /dev/null
check_frame '^openat\("toy\.conf"' "load_config at $R/config\\.c:10\$"

# Source paths are canonical even when built through a symlink (gcc then
# records the symlinked directory as DW_AT_comp_dir).
ln -s "$R" "$TMP/link"
(cd "$TMP/link" && PWD=$TMP/link make -s -B >/dev/null 2>&1) || fail "build via symlink failed"
bt run --stack -o "$out" -- "$TMP/link/toy" > /dev/null
check_frame '^openat\("toy\.conf"' "load_config at $R/config\\.c:10\$"
assert_no_grep " at $TMP/link/" "$out" "symlinked source path not canonicalized"

# Stripped executable: a warning, events still traced.
cp toy toy.stripped
strip toy.stripped
bt run --stack -o "$out" -- ./toy.stripped > /dev/null 2> "$TMP/err"
assert_grep 'toy\.stripped has no debug information' "$TMP/err"
assert_grep '^openat\("toy\.conf", O_RDONLY\)' "$out"
assert_no_grep 'config\.c' "$out" "stripped binary must not resolve lines"
exit 0
