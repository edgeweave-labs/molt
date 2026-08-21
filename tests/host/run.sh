#!/bin/sh
# Configure, build and run Molt's host test suite. Out-of-tree, so a failed
# run leaves nothing behind that a retry would pick up stale.
set -eu

molt_root="$(cd "$(dirname "$0")/../.." && pwd)"
build_dir="$molt_root/build-host"

cmake -S "$molt_root/tests/host" -B "$build_dir" \
    -DCMAKE_EXPORT_COMPILE_COMMANDS=ON >/dev/null
cmake --build "$build_dir" --parallel
ctest --test-dir "$build_dir" --output-on-failure
