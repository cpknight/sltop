#!/usr/bin/env python3
"""Rasterise a snapshot from `sltop --snapshot WxH --json` to PNG.

Used to review colours and layout without a real terminal. Braille and block
glyphs are drawn as shapes so they look right regardless of font coverage.

    ./build/sltop --target 127.0.0.1:9200 --snapshot 120x40 --json \
        | python3 tests/render_frame.py - /tmp/frame.png
"""

from __future__ import annotations

import json
import sys

from PIL import Image, ImageDraw, ImageFont

FONT_PATH = "/usr/share/fonts/TTF/JetBrainsMonoNerdFont-Regular.ttf"
CELL_W, CELL_H = 10, 20
FONT_SIZE = 16

BRAILLE_DOTS = [(0, 0, 0x01), (0, 1, 0x02), (0, 2, 0x04), (1, 0, 0x08),
                (1, 1, 0x10), (1, 2, 0x20), (0, 3, 0x40), (1, 3, 0x80)]


def mix(a, b, t):
    return tuple(int(round(a[i] + (b[i] - a[i]) * t)) for i in range(3))


def draw_braille(d, x0, y0, bits, fg):
    dot_w = CELL_W / 2
    dot_h = CELL_H / 4
    r = max(1.0, min(dot_w, dot_h) * 0.42)
    for dx, dy, bit in BRAILLE_DOTS:
        if bits & bit:
            cx = x0 + dx * dot_w + dot_w / 2
            cy = y0 + dy * dot_h + dot_h / 2
            d.ellipse([cx - r, cy - r, cx + r, cy + r], fill=fg)


def draw_block(d, x0, y0, cp, fg, bg):
    w, h = CELL_W, CELL_H
    if cp == 0x2580:  # upper half
        d.rectangle([x0, y0, x0 + w - 1, y0 + h // 2 - 1], fill=fg)
    elif 0x2581 <= cp <= 0x2587:  # lower n/8
        n = cp - 0x2580
        top = y0 + h - round(h * n / 8)
        d.rectangle([x0, top, x0 + w - 1, y0 + h - 1], fill=fg)
    elif cp == 0x2588:
        d.rectangle([x0, y0, x0 + w - 1, y0 + h - 1], fill=fg)
    elif 0x2589 <= cp <= 0x258F:  # left n/8
        n = 8 - (cp - 0x2588)
        d.rectangle([x0, y0, x0 + round(w * n / 8) - 1, y0 + h - 1], fill=fg)
    elif cp in (0x2591, 0x2592, 0x2593):
        t = {0x2591: 0.25, 0x2592: 0.5, 0x2593: 0.75}[cp]
        d.rectangle([x0, y0, x0 + w - 1, y0 + h - 1], fill=mix(bg, fg, t))


def main() -> int:
    src = sys.argv[1] if len(sys.argv) > 1 else "-"
    out_path = sys.argv[2] if len(sys.argv) > 2 else "frame.png"
    data = json.load(sys.stdin if src == "-" else open(src))
    cols, rows = data["w"], data["h"]

    img = Image.new("RGB", (cols * CELL_W, rows * CELL_H), (0, 0, 0))
    d = ImageDraw.Draw(img)
    font = ImageFont.truetype(FONT_PATH, FONT_SIZE)

    for y, row in enumerate(data["rows"]):
        for x, cell in enumerate(row):
            cp, fr, fg_, fb, br, bg_, bb, attr = cell
            fg = (fr, fg_, fb)
            bg = (br, bg_, bb)
            x0, y0 = x * CELL_W, y * CELL_H
            d.rectangle([x0, y0, x0 + CELL_W - 1, y0 + CELL_H - 1], fill=bg)
            if cp == 0x20:
                continue
            if 0x2800 <= cp <= 0x28FF:
                draw_braille(d, x0, y0, cp - 0x2800, fg)
            elif 0x2580 <= cp <= 0x258F or cp in (0x2591, 0x2592, 0x2593):
                draw_block(d, x0, y0, cp, fg, bg)
            else:
                d.text((x0 + 1, y0 + 1), chr(cp), font=font, fill=fg)

    img.save(out_path)
    print(f"wrote {out_path} ({img.width}x{img.height})")
    return 0


if __name__ == "__main__":
    sys.exit(main())
