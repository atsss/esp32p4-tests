#!/usr/bin/env python3
"""Generate main/sample.wav: a C major scale, 16 kHz, mono, 16-bit PCM."""
import math
import struct
import sys
import wave

RATE = 16000
NOTES = [261.63, 293.66, 329.63, 349.23, 392.00, 440.00, 493.88, 523.25]
NOTE_SEC = 0.4

out = sys.argv[1] if len(sys.argv) > 1 else "main/sample.wav"
with wave.open(out, "wb") as w:
    w.setnchannels(1)
    w.setsampwidth(2)
    w.setframerate(RATE)
    for f in NOTES:
        n = int(RATE * NOTE_SEC)
        for i in range(n):
            env = min(1.0, i / 200, (n - i) / 200)  # fade in/out to avoid clicks
            s = int(12000 * env * math.sin(2 * math.pi * f * i / RATE))
            w.writeframes(struct.pack("<h", s))
