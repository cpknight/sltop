#!/usr/bin/env python3
"""A fake Starlink dish speaking gRPC-web, for tests and screenshots.

Uses only the Python standard library. It answers the read-only requests
sltop makes with synthetic but plausible data: a 15-minute history with the
usual 15-second reconfiguration spikes, one short outage, bursts of traffic,
and an obstruction map with a blocked patch.

    python3 tests/mock_dish.py --port 19201 &
    ./build/sltop --transport grpc-web --target 127.0.0.1:19201

Nothing here is real dish data: the serial, firmware and coordinates are made
up, which is why the README screenshot is rendered from this mock.
"""

from __future__ import annotations

import argparse
import base64
import math
import struct
import sys
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

HISTORY = 900
START = time.time()

# ---------- protobuf encoding ----------


def varint(n: int) -> bytes:
    n &= (1 << 64) - 1
    out = bytearray()
    while True:
        b = n & 0x7F
        n >>= 7
        if n:
            out.append(b | 0x80)
        else:
            out.append(b)
            return bytes(out)


def tag(field: int, wire: int) -> bytes:
    return varint((field << 3) | wire)


def f_varint(field: int, v: int) -> bytes:
    return tag(field, 0) + varint(int(v))


def f_float(field: int, v: float) -> bytes:
    return tag(field, 5) + struct.pack("<f", v)


def f_double(field: int, v: float) -> bytes:
    return tag(field, 1) + struct.pack("<d", v)


def f_bytes(field: int, b: bytes) -> bytes:
    return tag(field, 2) + varint(len(b)) + b


def f_str(field: int, s: str) -> bytes:
    return f_bytes(field, s.encode())


def f_packed_floats(field: int, vals) -> bytes:
    return f_bytes(field, b"".join(struct.pack("<f", v) for v in vals))


# ---------- synthetic signal ----------


def noise(i: int, salt: int = 0) -> float:
    """Deterministic value in [0, 1) for sample i."""
    x = (i * 2654435761 + salt * 40503) & 0xFFFFFFFF
    x ^= x >> 13
    x = (x * 1274126177) & 0xFFFFFFFF
    return (x & 0xFFFF) / 65536.0


def sample(i: int):
    """(ping_ms, drop_rate, down_bps, up_bps) for absolute second i."""
    ping = 24.0 + 5.0 * math.sin(i / 47.0) + 3.0 * noise(i)
    if i % 15 == 0:
        ping += 9.0 + 6.0 * noise(i, 1)  # satellite handover
    if i % 311 == 150:
        ping += 70.0
    drop = 0.0
    if 640 <= i % 900 <= 644:
        drop = 1.0  # a five-second outage, once per 15 minutes
    elif noise(i, 2) > 0.985:
        drop = 0.04
    burst = (i % 240) < 30
    down = 3.0e5 + 2.0e5 * noise(i, 3)
    up = 1.2e5 + 1.0e5 * noise(i, 4)
    if burst:
        shape = math.sin(math.pi * (i % 240) / 30.0)
        down += 1.6e8 * shape * (0.7 + 0.3 * noise(i, 5))
        up += 1.4e7 * shape * (0.6 + 0.4 * noise(i, 6))
    return ping, drop, down, up


def now_index() -> int:
    return 3_600_000 + int(time.time() - START)


# ---------- responses ----------

DEVICE = (
    f_str(1, "ut01000000-00000000-00c0ffee")
    + f_str(2, "rev4_mock")
    + f_str(3, "2026.12.1.mr00000")
    + f_str(4, "XX")
    + f_varint(8, 42)
)


def device_info() -> bytes:
    return f_bytes(1004, f_bytes(1, DEVICE))


def status() -> bytes:
    i = now_index()
    ping, drop, down, up = sample(i)
    obstruction = f_float(1, 0.0021) + f_float(4, 86400.0 * 3) + f_varint(5, 0) + f_varint(10, 1180) + f_varint(11, 1)
    alignment = (
        f_varint(1, 2)
        + f_float(3, 14.8)
        + f_varint(6, 2)
        + f_float(7, 0.41)
        + f_float(8, 2.5)
        + f_float(9, 71.0)
    )
    gps = f_varint(1, 1) + f_varint(2, 12)
    ready = b"".join(f_varint(n, 1) for n in range(2, 7))  # cady is off on healthy dishes
    msg = (
        f_bytes(1, DEVICE)
        + f_bytes(2, f_varint(1, 3 * 86400 + 4 * 3600 + 17 * 60))
        + f_float(1003, drop)
        + f_bytes(1004, obstruction)
        + f_bytes(1005, b"")
        + f_float(1007, down)
        + f_float(1008, up)
        + f_float(1009, ping)
        + f_float(1011, 4.1)
        + f_float(1012, 72.6)
        + f_bytes(1015, gps)
        + f_varint(1016, 1000)
        + f_varint(1017, 0)
        + f_varint(1018, 1)
        + f_bytes(1019, ready)
        + f_varint(1020, 1)
        + f_varint(1021, 1)
        + f_varint(1024, 1)
        + f_bytes(1027, alignment)
        + f_float(1057, 0.93)
    )
    return f_bytes(2004, msg)


def history() -> bytes:
    cur = now_index()
    ping = [0.0] * HISTORY
    drop = [0.0] * HISTORY
    down = [0.0] * HISTORY
    up = [0.0] * HISTORY
    for i in range(cur - HISTORY, cur):
        p, d, dn, u = sample(i)
        k = i % HISTORY
        ping[k], drop[k], down[k], up[k] = p, d, dn, u
    msg = (
        f_varint(1, cur)
        + f_packed_floats(1001, drop)
        + f_packed_floats(1002, ping)
        + f_packed_floats(1003, down)
        + f_packed_floats(1004, up)
    )
    return f_bytes(2006, msg)


def obstruction_map() -> bytes:
    n = 123
    c = (n - 1) / 2.0
    vals = []
    for r in range(n):
        for col in range(n):
            dx, dy = col - c, r - c
            dist = math.hypot(dx, dy)
            angle = math.degrees(math.atan2(dy, dx)) % 360
            if dist > 44 + 6 * math.sin(math.radians(angle * 2)):
                vals.append(-1.0)  # never observed
            elif 200 <= angle <= 232 and dist > 26:
                vals.append(0.0)  # a tree
            elif 180 <= angle <= 250 and dist > 20:
                vals.append(0.35)
            else:
                vals.append(0.92 + 0.08 * noise(r * n + col, 7))
    msg = f_varint(1, n) + f_varint(2, n) + f_packed_floats(3, vals) + f_float(4, 25.0) + f_float(5, 65.0) + f_varint(6, 1)
    return f_bytes(2008, msg)


# Request field -> handler. Location and diagnostics behave like a consumer
# dish: refused by policy.
HANDLERS = {
    1008: device_info,
    1004: status,
    1007: history,
    2008: obstruction_map,
}
DENIED = {
    1017: (7, "Failed to get location: Disabled due to policy"),
    6000: (12, "diagnostics not available"),
}


def request_field(body: bytes) -> int:
    i = 0
    shift = 0
    key = 0
    while i < len(body):
        b = body[i]
        key |= (b & 0x7F) << shift
        i += 1
        if not b & 0x80:
            break
        shift += 7
    return key >> 3


def frame(flag: int, payload: bytes) -> bytes:
    return bytes([flag]) + struct.pack(">I", len(payload)) + payload


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, fmt, *args):  # quiet
        pass

    def do_POST(self):
        length = int(self.headers.get("content-length", "0"))
        raw = base64.b64decode(self.rfile.read(length))
        payload = raw[5:] if len(raw) >= 5 else b""
        field = request_field(payload)
        parts = []
        if field in HANDLERS:
            parts.append(base64.b64encode(frame(0, HANDLERS[field]())))
            trailer = b"grpc-status:0\r\n"
        else:
            code, msg = DENIED.get(field, (12, "unimplemented in mock"))
            trailer = f"grpc-status:{code}\r\ngrpc-message:{msg.replace(' ', '%20')}\r\n".encode()
        parts.append(base64.b64encode(frame(0x80, trailer)))
        body = b"".join(parts)
        self.send_response(200)
        self.send_header("content-type", "application/grpc-web-text")
        self.send_header("content-length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--port", type=int, default=19201)
    ap.add_argument("--host", default="127.0.0.1")
    args = ap.parse_args()
    server = ThreadingHTTPServer((args.host, args.port), Handler)
    print(f"mock dish on http://{args.host}:{args.port} (grpc-web)", flush=True)
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass
    return 0


if __name__ == "__main__":
    sys.exit(main())
