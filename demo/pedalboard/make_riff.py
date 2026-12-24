"""Renders the demo's audio files: a short Karplus-Strong riff (riff.wav), so it
has a source without a microphone, and an impulse response for the cabinet
(cab_ir.wav). Deterministic; the output is not committed."""
import math
import os
import random
import struct
import wave
from pathlib import Path

SR = 44100
NOTES = {"E2": 82.41, "G2": 98.00, "A2": 110.00, "B2": 123.47, "D3": 146.83, "E3": 164.81}
RIFF = ["E2", "E2", "G2", "A2", "E2", "E2", "D3", "B2"]
STEP = 0.5
RING = 1.2
IR_SECONDS = 0.04


def pluck(freq, seconds, decay=0.996):
    n = int(SR / freq)
    ring = [random.uniform(-1.0, 1.0) for _ in range(n)]
    out = []
    for i in range(int(seconds * SR)):
        j = i % n
        v = ring[j]
        ring[j] = decay * 0.5 * (v + ring[(j + 1) % n])
        out.append(v)
    return out


def render():
    random.seed(1)
    total = int((len(RIFF) * STEP + RING) * SR)
    mix = [0.0] * total
    for k, name in enumerate(RIFF):
        start = int(k * STEP * SR)
        for voice in (NOTES[name], NOTES[name] * 1.5):
            for i, v in enumerate(pluck(voice, RING)):
                mix[start + i] += v
    peak = max(abs(v) for v in mix)
    return [v / peak * 0.8 for v in mix]


def render_ir():
    """Decaying low-passed noise: dull, short, vaguely speaker-like."""
    random.seed(2)
    n = int(IR_SECONDS * SR)
    ir, low = [], 0.0
    for i in range(n):
        x = 1.0 if i == 0 else random.uniform(-0.5, 0.5) * math.exp(-8.0 * i / n)
        low += 0.45 * (x - low)
        ir.append(low)
    energy = math.sqrt(sum(v * v for v in ir))
    return [0.7 * v / energy for v in ir]


def write(path, samples):
    # rename into place, so an interrupted run can't leave half a file behind
    tmp = path.with_suffix(".tmp")
    with wave.open(str(tmp), "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(SR)
        w.writeframes(struct.pack(f"<{len(samples)}h", *(int(v * 32767) for v in samples)))
    os.replace(tmp, path)


def ensure(path=Path(__file__).with_name("riff.wav")):
    if not path.exists():
        write(path, render())
    return path


def ensure_ir(path=Path(__file__).with_name("cab_ir.wav")):
    if not path.exists():
        write(path, render_ir())
    return path


if __name__ == "__main__":
    print(ensure())
    print(ensure_ir())
