#!/bin/sh
# Reproducible demo: rebuilds the toy repository of the tests in a temporary
# directory, then shows run, diff and bisect on it.
#
#   demo/demo.sh                  play it in the terminal
#   DEMO_DELAY=0 demo/demo.sh     no typing effect, no pause
#
# Record it (from the top of the repository):
#   asciinema rec --overwrite --window-size 136x34 -c demo/demo.sh demo/demo.cast
#   agg --idle-time-limit 2 --cols 112 --rows 34 --font-size 18 demo/demo.cast demo/demo.gif
set -eu

ROOT=$(cd "$(dirname "$0")/.." && pwd)
DEMO_DELAY=${DEMO_DELAY:-1}
BT_BIN=${BT_BIN:-$ROOT/build/blametrace}
BT_TCP_SINK=${BT_TCP_SINK:-$ROOT/build/tcp_sink}
[ -x "$BT_BIN" ] && [ -x "$BT_TCP_SINK" ] ||
    make -s -C "$ROOT" build/blametrace build/tcp_sink >&2

WORK=$(mktemp -d "${TMPDIR:-/tmp}/blametrace-demo.XXXXXX")
SINK=
cleanup() {
    [ -z "$SINK" ] || kill "$SINK" 2>/dev/null || true
    rm -rf "$WORK"
}
trap cleanup EXIT
trap 'exit 130' INT TERM

pause() { # SECONDS
    [ "$DEMO_DELAY" = 0 ] || sleep "$1"
}

comment() {
    printf '\n\033[1;34m# %s\033[0m\n' "$*"
    pause 1
}

# Show a command as if it were typed, then run exactly that command.
run() {
    printf '\033[32m$\033[0m '
    rest=$1
    while [ -n "$rest" ]; do
        tail=${rest#?}
        printf '%s' "${rest%"$tail"}"
        rest=$tail
        pause 0.02
    done
    echo
    pause 0.3
    # (diff exits with 1 when it finds differences)
    eval "$1" || [ $? -eq 1 ]
    pause 2
}

# Setup: the toy repository, a server on 127.0.0.1, blametrace in PATH.
sh "$ROOT/tests/fixtures/make_repo.sh" "$WORK/toy" > /dev/null
"$BT_TCP_SINK" "$WORK/port" &
SINK=$!
while [ ! -s "$WORK/port" ]; do
    kill -0 "$SINK" 2>/dev/null || { echo "demo: the local server did not start" >&2; exit 1; }
    sleep 0.05
done
TOY_PORT=$(cat "$WORK/port")
mkdir "$WORK/bin"
ln -s "$BT_BIN" "$WORK/bin/blametrace"
PATH=$WORK/bin:$PATH
LC_ALL=C
export TOY_PORT PATH LC_ALL
cd "$WORK/toy"
echo "x=1" > toy.conf
make -s

comment "Which commit is behind each file opened, connection and program started?"
run "blametrace run --color always -- ./toy | grep -v 'no frame in repo'"

comment "What does the new version do that the old one did not?"
run "git checkout -q fixbuild && make -s && blametrace run --json -o ../old.jsonl -- ./toy"
run "git checkout -q telemetry && make -s && blametrace run --json -o ../new.jsonl -- ./toy"
run "blametrace diff --color always ../old.jsonl ../new.jsonl"

comment "Since when does it connect somewhere?"
run "blametrace bisect --good skeleton --bad main --build 'make -s' --match '^connect' -- ./toy"
pause 2
