# Security policy

Please report vulnerabilities privately through [GitHub's private reporting](https://github.com/cpknight/sltop/security/advisories/new), not in a public issue.

Fixes go into the latest release only. sltop is maintained in spare time, so there's no guaranteed response time, but reports are taken seriously.

sltop is a read-only monitor. It talks to a Starlink dish on your local network over unencrypted gRPC (the dish does not use TLS on the LAN) and never sends configuration, reboot, or stow commands. Without `--target`, it SYN-scans well-known 192.168.x addresses and local 192.168.x/24 interfaces on TCP port 9200 to find a dish.
