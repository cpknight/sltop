# Security policy

Please report vulnerabilities privately through [GitHub's private reporting](https://github.com/cpknight/sltop/security/advisories/new), not in a public issue.

Fixes go into the latest release only. sltop is maintained in spare time, so there's no guaranteed response time, but reports are taken seriously.

## What sltop talks to

sltop is a read-only monitor. It never sends configuration, reboot, or stow commands to the dish.

- **The dish**, over unencrypted gRPC on your LAN (the dish does not use TLS there). Without `--target`, it SYN-scans well-known 192.168.x addresses and local 192.168.x/24 interfaces on TCP port 9200 to find one.
- **Your default gateway and the dish**, with one ICMP echo request a second each.
- **Public hosts**, to check that the internet works beyond the dish: one ICMP echo a second to 1.1.1.1 and 8.8.8.8 (or the hosts given with `--probe`), and an HTTPS request every 15 seconds to `https://cp.cloudflare.com/generate_204` (or `--check-url`). These carry no data about you or your dish beyond what any connection reveals.

`--offline` turns off everything except the dish API. `--check-url off` turns off only the HTTPS request.

Echo probes use an unprivileged ICMP socket where Linux allows it. sltop needs no root. `install.sh --setcap` grants `CAP_NET_RAW` to the binary only if you ask for it.
