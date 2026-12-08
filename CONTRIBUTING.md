# Contributing to sltop

Thanks for helping out. sltop is a small, focused tool: one screen showing what a Starlink dish is doing. Changes that keep it that way are the most likely to be accepted, so for anything large, please open an issue to discuss it first.

sltop is read-only. Pull requests that add reboot, stow, config, or other dish-mutating RPCs will not be accepted.

## Development

You need Linux, a C11 compiler, CMake 3.16 or newer, and libcurl development headers.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build -j
ctest --test-dir build --output-on-failure
./build/sltop --help
```

Against a real dish, or a mock that speaks the same gRPC API:

```sh
./build/sltop --target 192.168.100.1
python3 tests/pty_test.py ./build/sltop --target 192.168.100.1
```

`tests/pty_test.py` uses only the Python standard library. It expects the dish (or mock) to already be reachable.

A sanitizer build:

```sh
cmake -S . -B /tmp/sltop-asan -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_C_FLAGS="-fsanitize=address,undefined -fno-omit-frame-pointer -g" \
  -DCMAKE_EXE_LINKER_FLAGS="-fsanitize=address,undefined"
cmake --build /tmp/sltop-asan -j
ASAN_OPTIONS=detect_leaks=1 /tmp/sltop-asan/test_core
```

CI builds the binary and runs the unit tests on every pull request.

## Layout

| File | What it does |
| --- | --- |
| `src/main.c` | Arguments, dump/snapshot, main loop |
| `src/app.c` | Shared state and background polling |
| `src/dish.c` | Protobuf request/response decoding |
| `src/pb.c` | Minimal protobuf wire codec |
| `src/transport.c` | Native gRPC and gRPC-web over libcurl |
| `src/discover.c` | Explicit target, well-known addresses, subnet sweep |
| `src/term.c` | Raw mode, alternate screen, keys, resize |
| `src/canvas.c` | UTF-8 cells, boxes, braille, sparklines |
| `src/theme.c` | Palettes |
| `src/ui.c` | All drawing |
| `src/series.c` | Live sparkline rings |
| `tests/test_core.c` | Codec, decoder, ring and canvas tests |

## Screenshot

`docs/screenshot.png` is rendered from a frozen mock dish by the real drawing code. **Don't replace it with a capture of your own terminal,** because that would publish your dish serial, firmware and, if the dish allows it, coordinates.

```sh
./build/sltop --target 127.0.0.1:19200 --snapshot 120x40 --json \
  | python3 tests/render_frame.py - docs/screenshot.png
```

`tests/render_frame.py` needs Pillow and a monospace font.

## Pull requests

- Keep each pull request to one change.
- Add user-visible changes to `CHANGELOG.md`, under "Unreleased".
- Update the README if behavior changes.

AI-assisted contributions are welcome, as sltop itself was written that way. Please make sure you've read and tested what you submit.

## Releasing (maintainers)

1. Update `VERSION` in `src/main.c` and `project(sltop VERSION …)` in `CMakeLists.txt`, and move "Unreleased" in `CHANGELOG.md` to a dated version.
2. Commit, then tag and push: `git tag vX.Y.Z && git push origin main vX.Y.Z`.
3. Create the GitHub release from the tag notes in `CHANGELOG.md`.
