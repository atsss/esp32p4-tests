#!/usr/bin/env python3
"""Extract the JPEG_BEGIN..JPEG_END base64 dump from the serial log into a .jpg file.

Usage: jpeg_from_log.py monitor.log out.jpg   (no third-party dependencies)
"""
import base64
import sys

lines = open(sys.argv[1], errors="ignore").read().splitlines()
start = next(i for i, l in enumerate(lines) if l.startswith("JPEG_BEGIN"))
_, name, length = lines[start].split()
b64 = []
for l in lines[start + 1:]:
    if l.startswith("JPEG_END"):
        break
    b64.append(l.strip())
data = base64.b64decode("".join(b64))
assert len(data) == int(length), f"expected {length} bytes, got {len(data)}"
open(sys.argv[2], "wb").write(data)
print(f"wrote {sys.argv[2]} ({name}, {len(data)} bytes)")
