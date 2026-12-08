# sltop

[![CI](https://github.com/cpknight/sltop/actions/workflows/ci.yml/badge.svg)](https://github.com/cpknight/sltop/actions/workflows/ci.yml)
[![Latest release](https://img.shields.io/github/v/release/cpknight/sltop)](https://github.com/cpknight/sltop/releases/latest)
[![License: MIT](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE)

A [btop](https://github.com/aristocratos/btop)-style terminal monitor for a [Starlink](https://www.starlink.com) dish. It talks to the user terminal on your LAN and shows ping, throughput, pointing, the obstruction map and alerts on one screen.

![sltop showing connection status, a 15-minute ping chart, tilt, throughput, installation and a sky map](docs/screenshot.png)

*The screenshot uses a frozen mock dish.*

## Features

- **Ping as the headline:** a large pop-ping reading, drop rate, signal, and a 15-minute braille history with min / avg / p95 / max.
- **What the dish is doing:** down/up rates with sparklines, Ethernet speed, class of service, mobility, firmware and disablement state, and the six ready flags.
- **Pointing and sky:** tilt, azimuth/elevation versus the target, attitude, and the 123×123 obstruction map as a heatmap.
- **Read-only:** sltop never reboots, stows, or writes dish configuration.
- **Light and self-contained:** a single binary. The only library is libcurl. No Python, ncurses, protobuf or gRPC runtime.

sltop shows what the dish reports. For traffic per process or per connection, use a tool like `nethogs` or `iftop`.

## Install

sltop runs on Linux only. You need a C11 compiler, CMake 3.16+, and libcurl development headers.

```sh
sudo apt install build-essential cmake libcurl4-openssl-dev   # Debian/Ubuntu
# sudo pacman -S cmake gcc curl                                # Arch

git clone https://github.com/cpknight/sltop.git
cd sltop
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
sudo cmake --install build
```

The binary is `build/sltop` before install.

## Usage

```sh
sltop                         # find a dish on 192.168.x
sltop --target 192.168.100.1  # skip discovery
sltop --transport grpc-web    # same API the dish web UI uses (:9201)
```

`SLTOP_TARGET=192.168.100.1:9200` is the same as `--target`. The minimum terminal size is 80×32. Truecolour is used when `COLORTERM` says so; otherwise it falls back to 256 colours, or `--256`.

| Key | Action |
| --- | --- |
| `q`, Ctrl-C | Quit |
| `r` | Refresh every panel now |
| `l` | Ask the dish for location |
| `o` | Fetch the obstruction map |
| `p` | Pause / resume polling |
| `c` | Clear the ping chart |
| `t` | Cycle themes (`btop`, `starlink`, `aurora`, `ember`) |
| `h` | Help overlay |
| Esc | Close help |

## Reading the display

- **Ping** is the dish's pop ping (dish to Starlink's ground network), not ping to a game server. 20–50 ms is a healthy hop; brief spikes about every 15 seconds are normal satellite reconfiguration.
- **Charts** use their own scale, shown in the corner.
- **Installation** shows coordinates only when the dish returns them. Most consumer plans refuse `get_location` on the LAN (`PERMISSION_DENIED`). GPS lock and sat count still come from status.
- **Alerts** lists every active dish alert, persistently low signal, and an in-progress firmware update.

## Good to know

- **Nothing is mutated.** Requests used: `get_status`, `get_history`, `dish_get_obstruction_map`, `get_location`, `get_device_info`, `get_diagnostics`.
- **Discovery** without `--target` probes `192.168.100.1`, `.1.1`, `.0.1`, `.50.1`, then SYN-scans local 192.168.x/24 networks on TCP 9200. Pass `--target` on a large lab LAN if you do not want that.
- **The local API has no TLS.** That is how the dish works. Only use sltop on a network you trust.
- **Location** is a Starlink account/plan policy, not something sltop can unlock. It never writes dish config to try.
- **Unknown protobuf fields** from newer firmware are skipped, so the dashboard keeps working as the dish software moves on.

## Contributing

Bug reports and pull requests are welcome. See [CONTRIBUTING.md](CONTRIBUTING.md).

## Credits

sltop is maintained by [@cpknight](https://github.com/cpknight). It began as an experiment in [OpenCode](https://opencode.ai) with a free LLM; later review, the sltop name, layout work, and this public release were done by [Grok](https://x.ai), xAI's coding agent, with the same maintainer. The look comes from [btop](https://github.com/aristocratos/btop). The dish API is undocumented; field numbers were taken from a live user terminal.

## License

[MIT](LICENSE)
