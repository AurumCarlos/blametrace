#!/bin/sh
# make check-gui: prepare traces of the toy repository, then drive the GUI
# on them. Needs a display; without one, uses xvfb-run.
#   BT_SHOTS=DIR   also write screenshots to DIR
#   BT_ONLY=NAME   run a single test
BT_JQ=unused
. "$(dirname "$0")/../integration/lib.sh"
: "${BT_GUI:?BT_GUI not set}"
: "${BT_GUI_TEST:?BT_GUI_TEST not set}"

make_toy_repo "$TMP/toy"
build_toy "$TMP/toy"
start_sink
cd "$TMP/toy"
echo "x=1" > toy.conf
TOY_PORT=$PORT bt run --json -o "$TMP/toy.jsonl" -- ./toy > /dev/null
sed "s|\"repo\":\"$TMP/toy\"|\"repo\":\"$TMP/nowhere\"|" "$TMP/toy.jsonl" > "$TMP/moved.jsonl"
assert_grep "$TMP/nowhere" "$TMP/moved.jsonl"

# Same program from a modified work tree: one line edited, others shifted.
cp -R "$TMP/toy" "$TMP/dirty"
cd "$TMP/dirty"
sed -i 's|O_RDONLY);|O_RDONLY); /* edited */|' config.c
sed -i '1i /* shift */' net.c
rm toy
build_toy "$TMP/dirty"
TOY_PORT=$PORT bt run --json -o "$TMP/dirty.jsonl" -- ./toy > /dev/null 2>&1
cd "$TMP/toy"
# Before and after "add telemetry".
make_toy_repo "$TMP/hist"
cd "$TMP/hist"
echo "x=1" > toy.conf
for t in before:fixbuild after:telemetry; do
    git checkout -q "${t#*:}"
    rm -f toy
    build_toy "$TMP/hist"
    TOY_PORT=$PORT bt run --json -o "$TMP/${t%:*}.jsonl" -- ./toy > /dev/null
done
cd "$TMP/toy"
# A warning, without depending on io_uring being allowed here.
sed '$i {"type":"warning","time":"2026-01-01T00:00:00Z","pid":1,"tid":1,"kind":"io_uring","message":"x"}' \
    "$TMP/toy.jsonl" > "$TMP/uring.jsonl"
(cd / && bt run --json -o "$TMP/norepo.jsonl" -- /bin/true 2> /dev/null)
echo "this is not JSON" > "$TMP/garbage.jsonl"
head -c 4000 "$TMP/toy.jsonl" > "$TMP/cut.jsonl"

# No session bus, no settings of the user, and no GPU: the same everywhere.
export LC_ALL=C.UTF-8 GSETTINGS_BACKEND=memory GTK_A11Y=none GDK_BACKEND=x11
export GSK_RENDERER="${GSK_RENDERER:-cairo}" LIBGL_ALWAYS_SOFTWARE=1
# A GTK critical is a bug: stop on it.
export G_DEBUG=fatal-criticals
export BLAMETRACE_BIN="$BT_BIN" TOY_PORT="$PORT"
DISPLAY_RUN=
[ -n "${DISPLAY:-}" ] && [ -z "${BT_XVFB:-}" ] || DISPLAY_RUN="xvfb-run -a -s '-screen 0 1600x1000x24'"

if ! eval "$DISPLAY_RUN" '"$BT_GUI_TEST"' '"$TMP"' 2> "$TMP/gui.err"; then
    cat "$TMP/gui.err" >&2
    fail "test_gui failed"
fi

# The program itself: it opens a trace, and closes when told to. The trace
# is a FIFO, so that writing it waits for the GUI to open it.
if [ -z "${BT_ONLY:-}" ]; then
    mkfifo "$TMP/fifo.jsonl"
    cat > "$TMP/smoke.sh" <<'EOF'
timeout 60 "$BT_GUI" "$1/fifo.jsonl" &
timeout 30 sh -c 'cat "$1/toy.jsonl" > "$1/fifo.jsonl"' sh "$1" || exit 1
kill -TERM $!
wait $!
EOF
    eval "$DISPLAY_RUN" 'sh "$TMP/smoke.sh" "$TMP"' 2> "$TMP/smoke.err" || {
        cat "$TMP/smoke.err" >&2
        fail "blametrace-gui did not open a trace and close"
    }
    cat "$TMP/smoke.err" >> "$TMP/gui.err"
    echo "gui: program    ok" >&2
fi
cat "$TMP/gui.err" >&2
# Warnings about widgets are bugs too (those about the missing session
# services are not).
assert_no_grep '(Gtk|Adwaita|GLib-GObject)-WARNING' "$TMP/gui.err" "GTK warnings"
echo "check-gui: passed" >&2
exit 0
