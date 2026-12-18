#!/bin/bash
# Builds and runs the voice_assistant_vision host unit tests. Works natively (Linux/macOS) and
# inside the Docker image; needs only cmake, a C/C++ compiler and network access to
# fetch GoogleTest and cJSON the first time.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
BUILD_DIR="${BUILD_DIR:-$SCRIPT_DIR/build}"
CACHE="$BUILD_DIR/CMakeCache.txt"

# A build dir shared between host and container (bind mount) carries a CMakeCache.txt
# for the other side's absolute paths; cmake refuses it, so start over in that case.
if [ -f "$CACHE" ]; then
    cached_home=$(sed -n 's/^CMAKE_HOME_DIRECTORY:INTERNAL=//p' "$CACHE")
    if [ "$cached_home" != "$SCRIPT_DIR" ]; then
        echo "Stale build dir (configured for '$cached_home') - removing."
        rm -rf "$BUILD_DIR"
    fi
fi

NPROC=$(nproc 2>/dev/null || sysctl -n hw.ncpu 2>/dev/null || echo 2)

cmake -S "$SCRIPT_DIR" -B "$BUILD_DIR" -DCMAKE_BUILD_TYPE=Debug
cmake --build "$BUILD_DIR" -j"$NPROC"
ctest --test-dir "$BUILD_DIR" --output-on-failure
