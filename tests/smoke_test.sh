#!/usr/bin/env bash
# Build, run the unit tests, then drive the real TUI against the mock dish.
set -euo pipefail

HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/.." && pwd)
BUILD=${BUILD_DIR:-"$ROOT/build"}
PORT=${MOCK_PORT:-19201}

cmake -S "$ROOT" -B "$BUILD" -DCMAKE_BUILD_TYPE=Release
cmake --build "$BUILD" -j"${JOBS:-8}"
ctest --test-dir "$BUILD" --output-on-failure
"$BUILD/sltop" --version

python3 "$HERE/mock_dish.py" --port "$PORT" >/dev/null &
MOCK=$!
trap 'kill "$MOCK" 2>/dev/null || true' EXIT
sleep 1
"$BUILD/sltop" --transport grpc-web --target "127.0.0.1:$PORT" --dump --offline >/dev/null
python3 "$HERE/pty_test.py" "$BUILD/sltop" --transport grpc-web --target "127.0.0.1:$PORT"
echo "smoke test passed"
