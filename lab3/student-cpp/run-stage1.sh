#!/usr/bin/env bash
# Usage: run-stage1.sh [schedule.bin [queries.txt [mode [mode arguments...]]]]
# Modes: sequential, parallel-by-first-flight, parallel-by-pending.
set -euo pipefail

script_dir="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
mkdir -p "$script_dir/out"
"${CXX:-c++}" -std=c++20 -O2 -Wall -Wextra -pthread \
    "$script_dir/src/stage1.cpp" "$script_dir/src/schedule.cpp" \
    -o "$script_dir/out/stage1"

if [ "$#" -eq 0 ]; then
    set -- "$script_dir/../data/schedule.bin"
fi
if [ "$#" -eq 1 ]; then
    set -- "$1" "$script_dir/../data/stage1/queries.txt"
fi

exec "$script_dir/out/stage1" "$@"
