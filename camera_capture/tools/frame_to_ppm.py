#!/usr/bin/env python3
"""Convert the FRAME_BEGIN..FRAME_END base64 dump from the serial log into a PPM image.

Usage: frame_to_ppm.py monitor.log out.ppm   (no third-party dependencies)
"""
import base64
import sys

lines = open(sys.argv[1], errors="ignore").read().splitlines()
start = next(i for i, l in enumerate(lines) if l.startswith("FRAME_BEGIN"))
_, fmt, w, h = lines[start].split()
assert fmt == "rgb565"
w, h = int(w), int(h)
b64 = []
for l in lines[start + 1:]:
    if l.startswith("FRAME_END"):
        break
    b64.append(l.strip())
raw = base64.b64decode("".join(b64))
assert len(raw) == w * h * 2, f"expected {w*h*2} bytes, got {len(raw)}"
out = bytearray()
for i in range(0, len(raw), 2):
    p = raw[i] | (raw[i + 1] << 8)
    r, g, b = (p >> 11) & 0x1F, (p >> 5) & 0x3F, p & 0x1F
    out += bytes((r << 3 | r >> 2, g << 2 | g >> 4, b << 3 | b >> 2))
with open(sys.argv[2], "wb") as f:
    f.write(f"P6\n{w} {h}\n255\n".encode() + out)
print(f"wrote {sys.argv[2]} ({w}x{h})")
