#!/usr/bin/env python3
"""Correlate a Ballercade audio dump with a reference WAV, segment by segment."""

import argparse
import array
import math
from pathlib import Path
import runpy
import sys
import wave


RATE = 48000
SOUND = runpy.run_path(str(Path(__file__).with_name("generate-sound-cart.py")))
WINDOW = 9600  # 0.2 s from the middle of each segment
MAX_LAG = 1200
# Ballercade averages each output sample and MAME filters as it resamples.
# Smoothing both over the same span narrows that difference on wideband noise.
SMOOTHING = 6


def smooth(samples):
    total, out = 0, array.array("d")
    for index, value in enumerate(samples):
        total += value - (samples[index - SMOOTHING] if index >= SMOOTHING else 0)
        out.append(total / SMOOTHING)
    return out


def correlation(a, b):
    mean_a, mean_b = sum(a) / len(a), sum(b) / len(b)
    da = [v - mean_a for v in a]
    db = [v - mean_b for v in b]
    scale = math.sqrt(sum(v * v for v in da) * sum(v * v for v in db))
    return sum(x * y for x, y in zip(da, db)) / scale if scale else 0.0


def best_lag(candidate, reference, start):
    """Search coarsely, then around the best coarse lags."""
    head = candidate[start:start + 2400]

    def score(lag):
        return correlation(head, reference[start + lag:start + lag + len(head)])

    coarse = sorted(range(-MAX_LAG, MAX_LAG + 1, 3), key=score, reverse=True)[:4]
    return max((lag + d for lag in coarse for d in (-2, -1, 0, 1, 2)), key=score)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("candidate", type=Path, help="signed 16-bit mono dump")
    parser.add_argument("reference", type=Path, help="48 kHz 16-bit WAV")
    parser.add_argument("--minimum", type=float, default=0.9)
    args = parser.parse_args()
    candidate = array.array("h", args.candidate.read_bytes())
    with wave.open(str(args.reference)) as handle:
        if handle.getframerate() != RATE or handle.getsampwidth() != 2:
            parser.error("the reference must be a 48 kHz 16-bit WAV")
        reference = array.array("h", handle.readframes(handle.getnframes()))[::handle.getnchannels()]
    if sys.byteorder == "big":
        candidate.byteswap()
        reference.byteswap()

    candidate, reference = smooth(candidate), smooth(reference)

    segment = SOUND["DELAY"] * 26 * RATE * 8 // 14318181
    # One capture has one offset. Find it on the noise segment, which cannot
    # lock onto the wrong cycle as a periodic tone can.
    names = [name for name, _ in SOUND["SEGMENTS"]]
    noise = names.index("noise") * segment + (segment - WINDOW) // 2
    if noise + WINDOW + MAX_LAG > min(len(candidate), len(reference)):
        parser.error("a capture is too short to align")
    lag = best_lag(candidate, reference, noise)
    failed = 0
    for index, name in enumerate(names):
        start = index * segment + (segment - WINDOW) // 2
        if start + WINDOW + MAX_LAG > min(len(candidate), len(reference)):
            parser.error(f"a capture is too short for segment {name}")
        value = correlation(candidate[start:start + WINDOW],
                            reference[start + lag:start + lag + WINDOW])
        failed += value < args.minimum
        print(f"segment={name} correlation={value:.3f} lag={lag}")
    print(f"segments={len(names)} below_minimum={failed} minimum={args.minimum}")
    return 1 if failed else 0


if __name__ == "__main__":
    raise SystemExit(main())
