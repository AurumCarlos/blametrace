# lib.sh - helpers sourced by the integration tests.
# Environment (set by `make integration`):
#   BT_BIN       absolute path of the blametrace binary under test
#   BT_TCP_SINK  absolute path of the tcp_sink helper
#   BT_RUNNER    optional wrapper (valgrind ...) prepended to blametrace

set -eu

: "${BT_BIN:?BT_BIN not set}"
: "${BT_TCP_SINK:?BT_TCP_SINK not set}"
: "${BT_JQ:?BT_JQ not set}"
: "${BT_URING:?BT_URING not set}"
BT_RUNNER=${BT_RUNNER:-}

ROOT=$(cd "$(dirname "$0")/../.." && pwd)
TMP=$(mktemp -d "${TMPDIR:-/tmp}/bt-test.XXXXXX")
SINK_PID=

cleanup() {
    if [ -n "$SINK_PID" ]; then
        kill "$SINK_PID" 2>/dev/null || true
        wait "$SINK_PID" 2>/dev/null || true
    fi
    rm -rf "$TMP"
}
trap cleanup EXIT
trap 'exit 130' INT TERM

# Run blametrace (through the optional runner).
bt() {
    # shellcheck disable=SC2086
    $BT_RUNNER "$BT_BIN" "$@"
}

fail() {
    echo "FAIL [$(basename "$0")]: $*" >&2
    exit 1
}

# assert_grep ERE FILE [message]
assert_grep() {
    if ! grep -Eq -- "$1" "$2"; then
        echo "---- $2 ----" >&2
        cat "$2" >&2
        echo "----" >&2
        fail "${3:-pattern not found: $1}"
    fi
}

assert_no_grep() {
    if grep -Eq -- "$1" "$2"; then
        echo "---- $2 ----" >&2
        cat "$2" >&2
        echo "----" >&2
        fail "${3:-unexpected pattern: $1}"
    fi
}

# assert_eq GOT WANT message
assert_eq() {
    [ "$1" = "$2" ] || fail "$3: expected '$2', got '$1'"
}

# Create the toy repository in $TMP/repo (or $1).
make_toy_repo() {
    sh "$ROOT/tests/fixtures/make_repo.sh" "${1:-$TMP/repo}" >/dev/null
}

build_toy() {
    make -s -C "$1" >/dev/null 2>&1 || fail "toy build failed in $1"
}

start_sink() {
    "$BT_TCP_SINK" "$TMP/port" &
    SINK_PID=$!
    i=0
    while [ ! -s "$TMP/port" ]; do
        i=$((i + 1))
        [ $i -le 100 ] || fail "tcp_sink did not start"
        sleep 0.05
    done
    PORT=$(cat "$TMP/port")
}

# event_block ERE FILE: print the first event line matching ERE and the
# indented stack lines that follow it (output of `run --stack`).
event_block() {
    # The regex goes through the environment: awk -v would interpret
    # backslash escapes in it.
    BLOCK_RE=$1 awk '
        found && /^    / { print; next }
        found { exit }
        $0 ~ ENVIRON["BLOCK_RE"] { found = 1; print }
    ' "$2"
}

# Extract the hash of a tag of the toy repo.
rev_of() { # REPO TAG
    git -C "$1" rev-parse "$2^{commit}"
}
