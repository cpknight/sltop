# Changelog

All notable changes are recorded here. The format follows [Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and versions follow [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

## [0.4.0] - 2026-12-11

### Added

- Internet checks from this computer, alongside what the dish reports: echo probes once a second to the LAN gateway, the dish, 1.1.1.1 and 8.8.8.8 (unprivileged ICMP, raw ICMP, or TCP connect timing as a fallback), and an HTTPS check every 15 seconds with DNS, TCP and TLS timings. `--probe`, `--check-url` and `--offline` control them.
- **path** panel: every hop with round trip, loss and a short trace, plus the HTTPS check.
- **internet** graph, on the same time axis and scale as the dish's latency graph, with loss and the difference from the PoP figure.
- A one-line verdict in **link**, such as "dish up, internet unreachable" or "obstructed".
- **events** log: outages, alerts, reboots, obstructions, lost contact, internet loss and HTTPS failures, with timestamps.
- Outage count and loss strips under the latency graphs.
- `--record FILE` writes one CSV row per second. `--graph braille|block`, the `g` key and `--wait` for `--snapshot`/`--dump`.
- `install.sh`: installs for the current user or for all users, installs missing build tools with pacman, apt, dnf, zypper, apk or xbps, can run as `curl | bash`, and uninstalls.
- A man page and a desktop launcher entry.
- `tests/mock_dish.py`, a gRPC-web mock dish. CI now drives the real TUI against it and round-trips the installer.

### Changed

- New btop-style graphs: solid fills with no dithering or grid dots, max-per-column resampling so spikes aren't lost, round y-axis labels and minute marks.
- Tighter layout: **link**, **path**, **dish** and **sky** on the left; **latency**, **internet**, **throughput** and **events** on the right. It scales from 80×24 to very large terminals.
- Panels use btop-style frames: rounded corners and lowercase titles set into the border.
- Throughput now comes from the dish's 15-minute history, so the graph is full from the start, with download and upload mirrored.
- The sky map is round and drawn with braille cells, so it matches the graphs, and it grows with the terminal.
- **dish** names any ready flag that is off, instead of listing all six.
- The header shows hardware, firmware and uptime instead of the dish serial.
- The minimum terminal size is now 80×24 (was 80×32).

### Removed

- The separate installation and alerts panels. Location moved into **dish**, and alerts moved into **events**.

## [0.3.0] - 2026-12-08

### Added

- First public release of sltop: a btop-style terminal dashboard for a Starlink dish.
- Native gRPC (port 9200) and gRPC-web (port 9201) over libcurl, with no protobuf or gRPC libraries.
- Connection, 15-minute ping history, tilt, throughput, sky map, installation, and alerts panels.
- Automatic dish discovery on 192.168.x, or `--target` / `SLTOP_TARGET`.
- Themes `btop` (default), `starlink`, `aurora`, and `ember`.
- `--dump` and `--snapshot` for non-interactive inspection.

[Unreleased]: https://github.com/cpknight/sltop/compare/v0.4.0...HEAD
[0.4.0]: https://github.com/cpknight/sltop/compare/v0.3.0...v0.4.0
[0.3.0]: https://github.com/cpknight/sltop/releases/tag/v0.3.0
