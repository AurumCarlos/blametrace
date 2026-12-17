#!/bin/bash
# Median wall-clock time of the benchmark workload, untraced and under both
# tracing modes. Rounds are interleaved so that a drift of the machine's
# speed affects the three configurations alike. Run by `make bench`.
set -eu
: "${BT_BIN:?}" "${BT_BENCH:?}"
runs=${BENCH_RUNS:-7}
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

measure() { # NAME command...
    local name=$1 t0 t1
    shift
    t0=$EPOCHREALTIME
    "$@"
    t1=$EPOCHREALTIME
    echo $((${t1/[.,]/} - ${t0/[.,]/})) >> "$tmp/$name"
}

median() {
    sort -n "$tmp/$1" | awk '{ v[NR] = $1 } END { print v[int((NR + 1) / 2)] }'
}

for ((i = 0; i <= runs; i++)); do
    measure none "$BT_BENCH"
    measure ptrace "$BT_BIN" run --no-seccomp --no-blame -o "$tmp/out" -- "$BT_BENCH"
    measure seccomp "$BT_BIN" run --no-blame -o "$tmp/out" -- "$BT_BENCH"
    # Round 0 only warms the caches up.
    if ((i == 0)); then rm "$tmp/none" "$tmp/ptrace" "$tmp/seccomp"; fi
done

base=$(median none)
echo "| mode | median of $runs runs | vs untraced |"
echo "|---|---|---|"
for m in none ptrace seccomp; do
    awk -v m="$m" -v t="$(median "$m")" -v b="$base" 'BEGIN {
        n["none"] = "untraced"
        n["ptrace"] = "`--no-seccomp`"
        n["seccomp"] = "seccomp-BPF (default)"
        printf "| %s | %.1f ms | x%.1f |\n", n[m], t / 1000, t / b
    }'
done
