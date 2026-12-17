#!/bin/sh
# The seccomp-BPF mode (default) and the PTRACE_SYSCALL mode (--no-seccomp)
# produce exactly the same JSON trace, once the values that change from one
# run to the next are neutralized: timestamps, pid/tid numbers (renumbered
# in order of appearance) and code addresses (ASLR).
. "$(dirname "$0")/lib.sh"

make_toy_repo
R=$TMP/repo
build_toy "$R"
start_sink
cd "$R"
echo "x=1" > toy.conf

normalize() { # FILE
    awk '{
        gsub(/"(time|start)":"[^"]*",?/, "")
        gsub(/"pc":"0x[0-9a-f]+",/, "")
        out = ""
        s = $0
        while (match(s, /"(pid|tid)":[0-9]+/)) {
            tok = substr(s, RSTART, RLENGTH)
            split(tok, kv, ":")
            if (!(kv[2] in seen))
                seen[kv[2]] = ++count
            out = out substr(s, 1, RSTART - 1) kv[1] ":" seen[kv[2]]
            s = substr(s, RSTART + RLENGTH)
        }
        print out s
    }' "$1"
}

compare_modes() { # NAME run-args...
    name=$1
    shift
    bt run --json -o "$TMP/$name.seccomp.jsonl" "$@" > /dev/null 2>&1 || true
    bt run --no-seccomp --json -o "$TMP/$name.ptrace.jsonl" "$@" > /dev/null 2>&1 || true
    "$BT_JQ" "$TMP/$name.seccomp.jsonl" || fail "$name: invalid JSON (seccomp)"
    normalize "$TMP/$name.seccomp.jsonl" > "$TMP/$name.a"
    normalize "$TMP/$name.ptrace.jsonl" > "$TMP/$name.b"
    if ! cmp -s "$TMP/$name.a" "$TMP/$name.b"; then
        diff "$TMP/$name.b" "$TMP/$name.a" >&2 || true
        fail "$name: traces differ between --no-seccomp and seccomp"
    fi
    [ "$(wc -l < "$TMP/$name.a")" -gt 2 ] || fail "$name: empty trace"
}

# The toy: threads, fork + exec, a signal handled, a connect, blame.
TOY_PORT=$PORT compare_modes toy -- ./toy
assert_grep '"syscall":"connect".*"author":"Carol"' "$TMP/toy.a"
assert_grep '"syscall":"openat".*"author":"Frank"' "$TMP/toy.a"
# A failing open and a non-zero exit status.
TOY_CONF=/nonexistent TOY_EXIT=4 compare_modes fail -- ./toy
assert_grep '"errno":"ENOENT"' "$TMP/fail.a"
assert_grep '^\{"type":"exit","status":4\}$' "$TMP/fail.a"
# --extra: the unlink/rename families are in the filter only then.
compare_modes extra --extra --no-blame -- sh -c 'touch a && mv a b && rm b && ln -s x l && rm l'
assert_grep '"syscall":"rename' "$TMP/extra.a"
assert_grep '"syscall":"unlink' "$TMP/extra.a"
compare_modes noextra --no-blame -- sh -c 'touch a && mv a b && rm b'
assert_no_grep '"syscall":"(rename|unlink)' "$TMP/noextra.a"
# Killed by a signal while inside the program.
compare_modes killed --no-blame -- sh -c 'kill -TERM $$'
assert_grep '^\{"type":"exit","status":143\}$' "$TMP/killed.a"

# io_uring warnings: same records, at the same place (unless an outer filter
# refuses the syscall, see t_uring.sh).
if ! "$BT_URING" --refused; then
    compare_modes uring --no-blame -- "$BT_URING"
    assert_grep '^\{"type":"warning",.*"kind":"io_uring"' "$TMP/uring.a"
fi

# Only the seccomp mode sets no_new_privs on the traced program.
bt run --no-blame -o "$TMP/trace" -- grep -E '^(NoNewPrivs|Seccomp):' /proc/self/status > "$TMP/status" 2>/dev/null
assert_grep '^NoNewPrivs:[[:space:]]+1$' "$TMP/status"
assert_grep '^Seccomp:[[:space:]]+2$' "$TMP/status"
bt run --no-seccomp --no-blame -o "$TMP/trace" -- grep -E '^(NoNewPrivs|Seccomp):' /proc/self/status > "$TMP/status" 2>/dev/null
# (a container may already run everything under its own filter)
grep -E '^(NoNewPrivs|Seccomp):' /proc/self/status > "$TMP/untraced"
assert_eq "$(cat "$TMP/status")" "$(cat "$TMP/untraced")" "--no-seccomp must not change the privileges"
exit 0
