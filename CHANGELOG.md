# Changelog

All notable changes are recorded here. The format follows [Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and versions follow [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

## [0.3.0] - 2026-12-08

### Added

- First public release of sltop: a btop-style terminal dashboard for a Starlink dish.
- Native gRPC (port 9200) and gRPC-web (port 9201) over libcurl, with no protobuf or gRPC libraries.
- Connection, 15-minute ping history, tilt, throughput, sky map, installation, and alerts panels.
- Automatic dish discovery on 192.168.x, or `--target` / `SLTOP_TARGET`.
- Themes `btop` (default), `starlink`, `aurora`, and `ember`.
- `--dump` and `--snapshot` for non-interactive inspection.

[Unreleased]: https://github.com/cpknight/sltop/compare/v0.3.0...HEAD
[0.3.0]: https://github.com/cpknight/sltop/releases/tag/v0.3.0
