#!/usr/bin/env bash
# Builds (incrementally) and starts Plasma LLM's window: no install. Run it
# again after every update. Arguments are passed on, e.g.
# `scripts/run.sh --cwd ~/Projects/foo` or `scripts/run.sh --resume none`.
set -euo pipefail

cd "$(dirname "$0")/.."
BUILD_DIR="${BUILD_DIR:-build}"

if [[ ! -f "$BUILD_DIR/CMakeCache.txt" ]]; then
    cmake -S . -B "$BUILD_DIR" -DCMAKE_BUILD_TYPE=RelWithDebInfo
fi
# Quiet when nothing changed; the full output when the build fails. Two
# threads are left free, so the computer stays usable while it builds.
if ! log=$(cmake --build "$BUILD_DIR" -j"$(nproc --ignore=2)" 2>&1); then
    echo "$log" >&2
    exit 1
fi

exec "$BUILD_DIR/bin/plasmallm-preview" "$@"
