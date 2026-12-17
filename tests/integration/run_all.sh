#!/bin/sh
# Run every tests/integration/t_*.sh; report and fail if any fails.
set -u
dir=$(cd "$(dirname "$0")" && pwd)
pass=0
failed=""
for t in "$dir"/t_*.sh; do
    name=$(basename "$t" .sh)
    if sh "$t"; then
        echo "integration: $name ok" >&2
        pass=$((pass + 1))
    else
        echo "integration: $name FAILED" >&2
        failed="$failed $name"
    fi
done
if [ -n "$failed" ]; then
    echo "integration: failed:$failed" >&2
    exit 1
fi
echo "integration: $pass tests passed" >&2
