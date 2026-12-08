#!/usr/bin/env bash
# Build and run the unit tests.
set -euo pipefail

HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/.." && pwd)
BUILD=${BUILD_DIR:-"$ROOT/build"}

cmake -S "$ROOT" -B "$BUILD" -DCMAKE_BUILD_TYPE=Release
cmake --build "$BUILD" -j"${JOBS:-8}"
ctest --test-dir "$BUILD" --output-on-failure
"$BUILD/sltop" --version
echo "smoke test passed"
