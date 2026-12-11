# sltop

[![CI](https://github.com/cpknight/sltop/actions/workflows/ci.yml/badge.svg)](https://github.com/cpknight/sltop/actions/workflows/ci.yml)
[![Latest release](https://img.shields.io/github/v/release/cpknight/sltop)](https://github.com/cpknight/sltop/releases/latest)
[![License: MIT](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE)

A [btop](https://github.com/aristocratos/btop)-style terminal monitor for a [Starlink](https://www.starlink.com) dish. It shows what the dish reports next to what your own computer measures, so you can tell a Starlink problem from a Wi-Fi problem from an internet problem at a glance.

![sltop showing link status, the path from the LAN to the internet, dish details, a sky map, 15-minute latency, internet and throughput graphs, and an event log](docs/screenshot.png)

*The screenshot uses the mock dish in `tests/mock_dish.py`.*

## Features

- **Ping as the headline:** the dish's PoP latency in large digits, with 15-minute loss, signal, sky state, and a one-line verdict such as `all good`, `obstructed` or `dish up, internet unreachable`.
- **Checks the dish's numbers independently:** once a second, sltop pings your gateway, the dish, 1.1.1.1 and 8.8.8.8. Every 15 seconds it times an HTTPS request (DNS, TCP, TLS). The **path** panel lists every hop with its round trip, loss and a short trace.
- **Sharp, btop-style graphs:** latency as the dish sees it, latency from your computer, and throughput, all on the same 15-minute time axis, so a spike or outage lines up across them. Each column shows the worst sample it covers, so a one-second spike never disappears. Press `g` to switch between braille and block graphs.
- **Loss and outages:** a loss strip under each latency graph, an outage count, and a timestamped event log of outages, alerts, reboots, obstructions and internet drops.
- **The dish's own state:** ready flags, uptime, Ethernet speed, plan, tilt and aim, attitude, GPS, rate limits, update state, and the obstruction map as a round sky plot.
- **Recording:** `--record file.csv` writes one row per second for later analysis.
- **Read-only:** sltop never reboots, stows, or writes dish configuration.
- **Light and self-contained:** a single binary that needs no root. The only library is libcurl. No Python, ncurses, protobuf or gRPC runtime.

## Install

sltop runs on Linux. The installer builds from source, runs the tests, and installs the binary, a man page and a desktop launcher entry, so sltop also shows up in app launchers such as Omarchy's.

```sh
git clone https://github.com/cpknight/sltop.git
cd sltop
./install.sh            # asks: just you (~/.local) or all users (/usr/local, uses sudo)
./install.sh --user     # or choose up front
./install.sh --system
```

Or without cloning first:

```sh
curl -fsSL https://raw.githubusercontent.com/cpknight/sltop/main/install.sh | bash -s -- --user
```

Run this way, the installer builds the latest release (`--ref main` builds the current development version).

If a compiler, CMake or the libcurl headers are missing, the installer offers to install them with `pacman` (Arch, Omarchy), `apt`, `dnf`, `zypper`, `apk` or `xbps`. Other options are `--prefix DIR`, `--deps`/`--no-deps`, `--setcap`, `--ref TAG` and `-y`. To remove sltop, run `./install.sh --uninstall`, adding `--system` for a system-wide install.

<details>
<summary>Building by hand</summary>

You need a C11 compiler, CMake 3.16+, and the libcurl development headers.

```sh
sudo pacman -S --needed gcc make cmake curl                    # Arch, Omarchy
# sudo apt install build-essential cmake libcurl4-openssl-dev  # Debian, Ubuntu
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
sudo cmake --install build
```

</details>

## Usage

```sh
sltop                          # find a dish on 192.168.x
sltop --target 192.168.100.1   # skip discovery
sltop --probe 9.9.9.9          # probe your own choice of hosts (up to 4)
sltop --offline                # talk to the dish only
sltop --record starlink.csv    # keep a per-second log
```

`SLTOP_TARGET=192.168.100.1:9200` is the same as `--target`. The minimum terminal size is 80×24; larger terminals get bigger graphs and a bigger sky map. sltop uses truecolour when `COLORTERM` says the terminal supports it, and otherwise falls back to 256 colours (or use `--256`). Run `sltop --help` or `man sltop` for every option.

| Key | Action |
| --- | --- |
| `q`, Ctrl-C | Quit |
| `r` | Refresh every panel now |
| `g` | Graph style: braille or block |
| `t` | Cycle themes (`btop`, `starlink`, `aurora`, `ember`) |
| `p` | Pause / resume polling and probing |
| `c` | Clear the latency graphs |
| `o` | Fetch the obstruction map now |
| `l` | Ask the dish for its location |
| `h`, `?` | Help overlay (Esc closes it) |

## Reading the display

- **PoP ping** is reported by the dish. It's the round trip from the dish to Starlink's ground network. 20–50 ms is healthy, and brief spikes about every 15 seconds are normal satellite handovers.
- **path** shows each hop as measured from your computer: the gateway (your router or Wi-Fi), the dish, the dish's own PoP figure, then the public hosts and the HTTPS check. A slow or lossy gateway points at your LAN. A clean PoP with a lossy internet points beyond Starlink.
- **internet** graphs the best round trip to the probe hosts each second, on the same scale as **latency**. `vs PoP` shows how much the internet adds over the dish's own figure for the same window. This graph starts when sltop starts, while the dish's history fills the other graphs with the full 15 minutes straight away.
- **Loss strips** sit under each latency graph. `─` means no loss, taller orange and red marks mean more loss, and a blank means no data yet.
- **throughput** comes from the dish's history. Download grows up and upload grows down, each on its own scale.
- **dish:** a healthy dish usually shows `ready 5/6 (cady)`, because that flag is normally off. **location** usually reads "blocked by dish policy": most consumer plans refuse `get_location` on the LAN. That is account policy, and sltop can't unlock it.

## Good to know

- **Nothing is mutated.** The dish requests used are `get_status`, `get_history`, `dish_get_obstruction_map`, `get_location`, `get_device_info` and `get_diagnostics`.
- **Internet checks** send one ICMP echo a second to each probe host and one HTTPS request every 15 seconds, by default to `cp.cloudflare.com/generate_204` (change it with `--check-url`). `--offline` turns them off. See [SECURITY.md](SECURITY.md).
- **No root needed.** Probes use Linux's unprivileged ICMP sockets. If your distribution disables those (`net.ipv4.ping_group_range`), sltop times TCP connects instead, and the **path** panel's border shows which method is in use. `install.sh --setcap` enables real ICMP in that case.
- **Discovery** without `--target` probes `192.168.100.1`, `.1.1`, `.0.1` and `.50.1`, then SYN-scans local 192.168.x/24 networks on TCP 9200. Pass `--target` on a large lab LAN if you don't want that.
- **The local API has no TLS.** That is how the dish works. Only use sltop on a network you trust.
- **Unknown protobuf fields** from newer firmware are skipped, so the dashboard keeps working as the dish software changes.

## Contributing

Bug reports and pull requests are welcome. See [CONTRIBUTING.md](CONTRIBUTING.md). You can develop and test without a dish by using `tests/mock_dish.py`.

## Credits

sltop is maintained by [@cpknight](https://github.com/cpknight). It began as an experiment in [OpenCode](https://opencode.ai) with a free LLM. Later review, the sltop name, layout work and the first public release were done by [Grok](https://x.ai), xAI's coding agent. Version 0.4 (the new graphs, internet checks, layout and installer) was written with [Claude Code](https://claude.com/claude-code). The maintainer worked on every stage. The look comes from [btop](https://github.com/aristocratos/btop). The dish API is undocumented; field numbers were taken from a live user terminal.

## License

[MIT](LICENSE)
