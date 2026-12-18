#!/bin/sh
# Reproducible demo of the GUI: rebuilds the toy repository of the tests in a
# temporary directory, drives blametrace-gui on it under Xvfb, and records
# the screen as a GIF.
#
#   demo/gui-demo.sh [FILE]       default: docs/screenshots/gui-demo.gif
#
# Needs xvfb-run, xdotool and ffmpeg (Arch: xorg-server-xvfb xdotool ffmpeg).
set -eu

SIZE=1280x800
FPS=12
MAX_SECONDS=30
MAX_BYTES=8000000

ROOT=$(cd "$(dirname "$0")/.." && pwd)
BT_BIN=$ROOT/build/blametrace
BT_GUI=$ROOT/build/blametrace-gui

die() {
    echo "gui-demo: $*" >&2
    exit 1
}

# ---- on the virtual screen: "$0 --record", started by the end of this file --

# Wait for a visible window by its title, and give it the keyboard: there is
# no window manager to do it.
window() { # TITLE
    id=$(timeout 20 xdotool search --sync --onlyvisible --name "$1" | head -n 1)
    [ -n "$id" ] || die "no window named $1"
    xdotool windowfocus --sync "$id"
    echo "$id"
}

keys() { # KEY... : one at a time, at a readable pace
    for k in "$@"; do
        xdotool key "$k"
        sleep 0.35
    done
}

# Open a dialog with a key and choose the Nth file. Nothing is filmed until
# the dialog is drawn and centred, which a window manager would do at once.
choose() { # KEY TITLE N
    kill -STOP "$FFMPEG"
    xdotool key "$1"
    shift
    dialog=$(window "^$1\$")
    eval "$(xdotool getwindowgeometry --shell "$dialog")" # WIDTH, HEIGHT
    xdotool windowmove "$dialog" $(((${SIZE%x*} - WIDTH) / 2)) $(((${SIZE#*x} - HEIGHT) / 2))
    sleep 0.4
    kill -CONT "$FFMPEG"
    sleep 0.8
    keys alt+Home Tab # the home directory, and its first file
    i=1
    while [ $i -lt "$2" ]; do
        keys Down
        i=$((i + 1))
    done
    sleep 0.7
    xdotool key Return
    timeout 20 sh -c 'while xdotool search --onlyvisible --name "$1" > /dev/null 2>&1; do sleep 0.05; done' \
        sh "^$1\$" || die "the dialog did not close"
    window "Blametrace$" > /dev/null
}

scroll() { # BUTTON COUNT
    i=0
    while [ $i -lt "$2" ]; do
        xdotool click "$1"
        sleep 0.12
        i=$((i + 1))
    done
}

record() {
    GUI= FFMPEG=
    # If something fails (KILL: the recording may be suspended).
    trap 'for p in $FFMPEG $GUI; do kill -KILL "$p" 2> /dev/null || true; done' EXIT
    cd "$HOME"
    "$BT_GUI" &
    GUI=$!
    main=$(window "^Blametrace$")
    xdotool windowmove "$main" 0 0 windowsize --sync "$main" "${SIZE%x*}" "${SIZE#*x}"
    # Not filmed, the pointer only serves to scroll: in the margin of the
    # detail, where it highlights nothing.
    xdotool mousemove 872 700
    sleep 1

    ffmpeg -v error -y -f x11grab -draw_mouse 0 -framerate "$FPS" -video_size "$SIZE" -i "$DISPLAY" \
        -c:v libx264rgb -qp 0 -preset ultrafast "$WORK/screen.mkv" < /dev/null &
    FFMPEG=$!
    sleep 1

    # Open a trace, and go down to the connection.
    choose ctrl+o "Open Trace" 1 # after.jsonl
    sleep 1.2
    xdotool key alt+1 # the keyboard to the list, on the first blamed event
    sleep 0.6
    i=0
    while [ $i -lt "$DOWN" ]; do
        keys Down
        i=$((i + 1))
    done
    sleep 2

    # The detail: stack and blame, then the source.
    scroll 5 8
    sleep 2.2

    xdotool key alt+2
    sleep 1.2
    keys Down Down
    sleep 1.8

    # Diff: the trace just opened is "after"; choose the one before.
    xdotool key alt+3
    sleep 1.2
    choose Return "Open Trace Before" 2 # before.jsonl
    sleep 2.8

    kill -INT "$FFMPEG"
    wait "$FFMPEG" || true # 255 when interrupted
    kill -TERM "$GUI"
    wait "$GUI" || die "blametrace-gui failed"
    trap - EXIT
}

if [ "${1:-}" = --record ]; then
    : "${WORK:?}" "${DOWN:?}"
    record
    exit 0
fi

# ---- preparation and conversion ---------------------------------------------

OUT=${1:-$ROOT/docs/screenshots/gui-demo.gif}
for tool in xvfb-run xdotool ffmpeg ffprobe; do
    command -v "$tool" > /dev/null || die "$tool is not installed"
done
make -s -C "$ROOT" gui build/tcp_sink >&2

WORK=$(mktemp -d /tmp/demo.XXXX)
SINK=
cleanup() {
    [ -z "$SINK" ] || kill "$SINK" 2> /dev/null || true
    rm -rf "$WORK"
}
trap cleanup EXIT
trap 'exit 130' INT TERM

sh "$ROOT/tests/fixtures/make_repo.sh" "$WORK/toy" > /dev/null
"$ROOT/build/tcp_sink" "$WORK/port" &
SINK=$!
while [ ! -s "$WORK/port" ]; do
    kill -0 "$SINK" 2> /dev/null || die "the local server did not start"
    sleep 0.05
done
TOY_PORT=$(cat "$WORK/port")
export TOY_PORT LC_ALL=C
echo "x=1" > "$WORK/toy/toy.conf"
mkdir "$WORK/home"
for t in before:fixbuild after:main; do
    (
        cd "$WORK/toy"
        git checkout -q "${t#*:}"
        rm -f toy
        make -s
        "$BT_BIN" run --json -o "$WORK/home/${t%:*}.jsonl" -- ./toy > /dev/null
    )
done
# The GUI selects the first event that has a blame: how far is the connection?
seq_of() { # ERE
    grep -E "$1" "$WORK/home/after.jsonl" | sed -n '1s/.*"seq":\([0-9]*\),.*/\1/p'
}
DOWN=$(($(seq_of '"syscall":"connect"') - $(seq_of '"blame":[{]')))

# The same everywhere: no settings of the user and no GPU. No portal either:
# it would open the file dialogs on the screen of the user. They start in the
# home directory, which only has the two traces, and draw their title bar
# themselves, since there is no window manager.
mkdir -p "$WORK/config/gtk-4.0"
printf '[Settings]\ngtk-dialogs-use-header=true\n' > "$WORK/config/gtk-4.0/settings.ini"
export WORK DOWN HOME="$WORK/home" XDG_CONFIG_HOME="$WORK/config" XDG_DATA_HOME="$WORK/data"
export LC_ALL=C.UTF-8 GSETTINGS_BACKEND=memory GTK_A11Y=none
export GDK_BACKEND=x11 GDK_DEBUG=no-portals
export GSK_RENDERER=cairo GSK_DEBUG=full-redraw
env -u DBUS_SESSION_BUS_ADDRESS -u WAYLAND_DISPLAY \
    xvfb-run -a -s "-screen 0 ${SIZE}x24" sh "$0" --record

# One palette for the whole film; no dithering, which would blur the text.
ffmpeg -v error -y -i "$WORK/screen.mkv" -filter_complex \
    "fps=$FPS,split[a][b];[a]palettegen=stats_mode=full[p];[b][p]paletteuse=dither=none:diff_mode=rectangle" \
    "$WORK/demo.gif"
seconds=$(ffprobe -v error -show_entries format=duration -of csv=p=0 "$WORK/demo.gif")
bytes=$(wc -c < "$WORK/demo.gif")
[ "${seconds%.*}" -lt "$MAX_SECONDS" ] || die "too long: $seconds s"
[ "$bytes" -lt "$MAX_BYTES" ] || die "too big: $bytes bytes"
cp "$WORK/demo.gif" "$OUT"
echo "$OUT: $seconds s, $bytes bytes"
