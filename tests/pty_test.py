#!/usr/bin/env python3
"""Drive the real TUI in a pseudo-terminal and check it restores the terminal.

Uses only Python's standard library. The dish (or tests/mock_dish.py) must
already be running.

    python3 tests/mock_dish.py --port 19201 &
    python3 tests/pty_test.py ./build/sltop --transport grpc-web --target 127.0.0.1:19201
"""

from __future__ import annotations

import fcntl
import os
import pty
import re
import select
import struct
import sys
import termios
import time


def main() -> int:
    if len(sys.argv) < 2:
        print(__doc__)
        return 2
    binary = sys.argv[1]
    args = sys.argv[2:]

    pid, fd = pty.fork()
    if pid == 0:
        os.environ["COLORTERM"] = "truecolor"
        os.environ["TERM"] = "xterm-256color"
        os.execv(binary, [binary, *args])

    def set_size(cols: int, rows: int) -> None:
        fcntl.ioctl(fd, termios.TIOCSWINSZ, struct.pack("HHHH", rows, cols, 0, 0))

    out = bytearray()

    def pump(seconds: float) -> bool:
        end = time.time() + seconds
        while time.time() < end:
            ready, _, _ = select.select([fd], [], [], 0.05)
            if not ready:
                continue
            try:
                data = os.read(fd, 65536)
            except OSError:
                return False
            if not data:
                return False
            out.extend(data)
        return True

    set_size(120, 40)
    if not pump(2.5):
        print("FAIL: process exited during startup")
        return 1
    first_frame = len(out)

    for key in [b"p", b"p", b"c", b"g", b"t", b"h", b"\x1b", b"r", b"o", b"l", b"g"]:
        os.write(fd, key)
        pump(0.4)

    set_size(80, 24)
    pump(1.0)
    set_size(200, 55)
    pump(1.0)
    os.write(fd, b"q")
    pump(1.5)

    status = None
    for _ in range(30):
        wpid, st = os.waitpid(pid, os.WNOHANG)
        if wpid:
            status = st
            break
        time.sleep(0.1)
    if status is None:
        os.kill(pid, 9)
        print("FAIL: process did not exit after q")
        return 1

    raw = bytes(out)
    text = re.sub(rb"\x1b\[[0-9;?]*[A-Za-z]", b"", raw).decode("utf-8", "replace")
    checks = {
        "entered alt screen": b"\x1b[?1049h" in raw,
        "left alt screen": b"\x1b[?1049l" in raw,
        "cursor restored": b"\x1b[?25h" in raw,
        "drew truecolor": b"\x1b[38;2;" in raw,
        "drew link panel": "link" in text and "online" in text,
        "drew latency graph": "latency" in text and "PoP" in text,
        "drew path panel": "path" in text,
        "drew throughput": "throughput" in text,
        "drew sky map": "sky" in text,
        "drew events": "events" in text and "dish online" in text,
        "help overlay shown": "Read-only: nothing here" in text,
        "graph style toggled": "graph: block" in text,
        "theme flash shown": any(name in text for name in ("starlink", "aurora", "ember")),
        "exited zero": os.WIFEXITED(status) and os.WEXITSTATUS(status) == 0,
        "bytes output": first_frame > 1000,
    }
    for name, ok in checks.items():
        print(("ok   " if ok else "FAIL ") + name)
    print(f"output bytes: {len(out)}")
    return 0 if all(checks.values()) else 1


if __name__ == "__main__":
    sys.exit(main())
