#!/bin/sh
# Attribution and blame: each behaviour of the toy program is attributed
# to the commit (and author) that introduced it.
. "$(dirname "$0")/lib.sh"

make_toy_repo
R=$TMP/repo
build_toy "$R"
start_sink
cd "$R"
echo "x=1" > toy.conf
out=$TMP/trace.txt

short() { git -C "$R" rev-parse --short=7 "$1^{commit}"; }
CONFIG=$(short config)
TELEMETRY=$(short telemetry)
HELPER=$(short helper)
WORKER=$(short worker)

TOY_PORT=$PORT bt run -o "$out" -- ./toy > /dev/null 2> "$TMP/err" || fail "run failed"
assert_no_grep 'warning' "$TMP/err" "clean tree: no warning expected"

assert_grep "^openat\\(\"toy\\.conf\", O_RDONLY\\) = [0-9]+  <- config\\.c:10 load_config\\(\\)  <- $CONFIG \"load config file\" \\(Bob, 2024-03-02\\)\$" "$out"
assert_grep "^connect\\(127\\.0\\.0\\.1:$PORT\\) = 0  <- net\\.c:23 send_metrics\\(\\)  <- $TELEMETRY \"add telemetry\" \\(Carol, 2024-06-15\\)\$" "$out"
assert_grep "^\\[pid [0-9]+\\] execve\\(\"/bin/true\", .*\\) = 0  <- helper\\.c:11 run_helper\\(\\)  <- $HELPER \"run helper in child\" \\(Erin, 2024-09-01\\)\$" "$out"
assert_grep "^\\[tid [0-9]+\\] openat\\(\"toy\\.state\", .*\\) = [0-9]+  <- worker\\.c:12 worker_main\\(\\)  <- $WORKER \"background worker\" \\(Frank, 2025-01-20\\)\$" "$out"
# Loader and launcher activity is not the repository's.
assert_grep '^openat\(".*libc\.so\.6", .*\) = [0-9]+  <- <no frame in repo>$' "$out"
assert_grep '^execve\("\./toy", \["\./toy"\]\) = 0  <- <no frame in repo>$' "$out"
# No commit of Alice (skeleton) or Dave issues a traced syscall.
assert_no_grep 'Alice|Dave' "$out"

# --repo from another directory, program given by path.
cd "$TMP"
TOY_PORT=$PORT bt run --repo "$R" -o "$out" -- "$R/toy" > /dev/null
assert_grep "<- net\\.c:23 send_metrics\\(\\)  <- $TELEMETRY " "$out"

# A repository that does not contain the sources: nothing attributed.
mkdir other && git -C other init -q && \
    git -C other -c user.name=x -c user.email=x@x commit -q --allow-empty -m init
TOY_PORT=$PORT bt run --repo other -o "$out" -- "$R/toy" > /dev/null
assert_no_grep '<- [a-z]+\.c:' "$out" "unrelated repo must not attribute"
assert_grep '^connect.*  <- <no frame in repo>$' "$out"

# Not a repository: warning, trace without attribution.
mkdir plain
(cd plain && bt run -o "$out" -- "$R/toy" > /dev/null 2> "$TMP/err")
assert_grep "not in a git work tree" "$TMP/err"
assert_grep '^connect\(127\.0\.0\.1:[0-9]+\) = -1 ECONNREFUSED$|^openat\("toy\.conf"' "$out"
assert_no_grep '<-' "$out"
# ...but an explicit bad --repo or --rev is an error.
set +e
bt run --repo plain -- true 2>/dev/null
rc=$?
set -e
assert_eq "$rc" 2 "--repo outside a work tree"
set +e
bt run --repo "$R" --rev no-such-rev -- true 2> "$TMP/err"
rc=$?
set -e
assert_eq "$rc" 2 "invalid --rev"
assert_grep "'no-such-rev' is not a valid revision" "$TMP/err"
# A revision that looks like an option is not taken as one.
set +e
bt run --repo "$R" --rev=--output=/tmp/x -- true 2>/dev/null
rc=$?
set -e
assert_eq "$rc" 2 "option-looking --rev"

# --rev: blame against an older commit (the open line already existed).
cd "$R"
TOY_PORT=$PORT bt run --rev telemetry -o "$out" -- ./toy > /dev/null 2> "$TMP/err"
assert_grep "<- config\\.c:10 load_config\\(\\)  <- $CONFIG \"load config file\"" "$out"
# worker.c does not exist at that revision: uncommitted relative to it.
assert_grep '<- worker\.c:12 worker_main\(\)  <- Not Committed Yet$' "$out"

# Dirty work tree: warning; modified lines are "Not Committed Yet"; lines
# shifted by uncommitted edits keep their original commit.
sed -i 's/O_RDONLY);/O_RDONLY | O_CLOEXEC);/' config.c
sed -i '1i /* uncommitted header comment */' net.c
cat > extra.c <<'EOF'
#include <fcntl.h>
#include <unistd.h>

void extra(void)
{
    int fd = open("extra.txt", O_RDONLY);
    if (fd >= 0)
        close(fd);
}
EOF
sed -i '/end of features/i\    extra();' main.c
sed -i '/endif/i\void extra(void);' toy.h
build_toy "$R"
TOY_PORT=$PORT bt run -o "$out" -- ./toy > /dev/null 2> "$TMP/err"
assert_grep 'warning: the work tree of .* differs from' "$TMP/err"
assert_grep '^openat\("toy\.conf", O_RDONLY\|O_CLOEXEC\) = [0-9]+  <- config\.c:10 load_config\(\)  <- Not Committed Yet$' "$out"
assert_grep "^connect\\(.*\\) = 0  <- net\\.c:24 send_metrics\\(\\)  <- $TELEMETRY \"add telemetry\" \\(Carol, 2024-06-15\\)\$" "$out"
# Untracked file.
assert_grep '^openat\("extra\.txt", O_RDONLY\) = -1 ENOENT  <- extra\.c:6 extra\(\)  <- Not Committed Yet$' "$out"
exit 0
