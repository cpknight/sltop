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

Without a dish, use the mock in `tests/mock_dish.py`. It speaks gRPC-web, uses only the Python standard library, and serves synthetic data with handover spikes, a short outage, traffic bursts and an obstruction:

```sh
python3 tests/mock_dish.py --port 19201 &
./build/sltop --transport grpc-web --target 127.0.0.1:19201
python3 tests/pty_test.py ./build/sltop --transport grpc-web --target 127.0.0.1:19201
```

`tests/smoke_test.sh` builds, runs the unit tests, starts the mock and runs the PTY test in one go. Against a real dish, use `--target 192.168.100.1`.

`SLTOP_PROBE_METHOD=tcp` forces the TCP-connect fallback for the internet probes, so you can test it on a machine where ICMP works.

A sanitizer build:

```sh
cmake -S . -B /tmp/sltop-asan -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_C_FLAGS="-fsanitize=address,undefined -fno-omit-frame-pointer -g" \
  -DCMAKE_EXE_LINKER_FLAGS="-fsanitize=address,undefined"
cmake --build /tmp/sltop-asan -j
ASAN_OPTIONS=detect_leaks=1 /tmp/sltop-asan/test_core
```

CI builds the binary, runs the unit tests, drives the TUI against the mock dish, lints `install.sh` with shellcheck, and round-trips the installer on every pull request.

## Layout

| File | What it does |
| --- | --- |
| `src/main.c` | Arguments, dump/snapshot, main loop |
| `src/app.c` | Shared state, dish polling, probe and HTTPS threads, events, CSV recording |
| `src/dish.c` | Protobuf request/response decoding |
| `src/pb.c` | Minimal protobuf wire codec |
| `src/transport.c` | Native gRPC and gRPC-web over libcurl |
| `src/discover.c` | Explicit target, well-known addresses, subnet sweep |
| `src/probe.c` | ICMP/TCP echo probes, default gateway lookup, timed HTTPS check |
| `src/term.c` | Raw mode, alternate screen, keys, resize |
| `src/canvas.c` | UTF-8 cells, boxes, btop-style graphs (braille and block) |
| `src/theme.c` | Palettes |
| `src/ui.c` | Layout and all panels |
| `src/series.c` | 15-minute sample rings |
| `tests/test_core.c` | Codec, decoder, ring, graph, probe-helper and canvas tests |
| `tests/mock_dish.py` | A gRPC-web mock dish for tests and screenshots |
| `tests/pty_test.py` | Drives the real TUI in a pseudo-terminal |
| `install.sh` | User or system install from source, with dependencies |
| `docs/sltop.1` | Man page |

## Screenshot

`docs/screenshot.png` is rendered from a frozen mock dish by the real drawing code. **Don't replace it with a capture of your own terminal,** because that would publish your dish serial, firmware and, if the dish allows it, coordinates.

```sh
python3 tests/mock_dish.py --port 19201 &
./build/sltop --transport grpc-web --target 127.0.0.1:19201 --snapshot 120x40 --json --wait 240 \
  | python3 tests/render_frame.py - docs/screenshot.png
```

`--wait 240` gives the internet graph a few minutes of history.

`tests/render_frame.py` needs Pillow and a monospace font.

## Pull requests

- Keep each pull request to one change.
- Add user-visible changes to `CHANGELOG.md`, under "Unreleased".
- Update the README if behavior changes.

AI-assisted contributions are welcome, as sltop itself was written that way. Please make sure you've read and tested what you submit.

## Releasing (maintainers)

1. Update `VERSION` in `src/main.c`, `project(sltop VERSION …)` in `CMakeLists.txt` and the version in `docs/sltop.1`, and move "Unreleased" in `CHANGELOG.md` to a dated version.
2. Commit, then tag and push: `git tag vX.Y.Z && git push origin main vX.Y.Z`.
3. Create the GitHub release from the tag notes in `CHANGELOG.md`. `install.sh` run through `curl | bash` builds the latest release, so it picks the new version up from then on.
