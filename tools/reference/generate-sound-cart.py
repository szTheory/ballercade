#!/usr/bin/env python3
"""Generate a straight-line Astrocade cart that steps through the sound voices."""

import argparse
from pathlib import Path


CART_BYTES = 8192
# Delay-loop count for about half a second: 26 T-states each at 1.79 MHz.
DELAY = 34418
FRAMES_PER_SEGMENT = 30

# Ports 0x10..0x17: master, tone A, tone B, tone C, vibrato, tone C volume and
# noise controls, tone A and B volumes, noise volume and mask.
SEGMENTS = (
    ("tone-a", (71, 63, 0, 0, 0, 0x00, 0x0C, 0x00)),
    ("tone-b", (71, 0, 95, 0, 0, 0x00, 0xC0, 0x00)),
    ("tone-c", (71, 0, 0, 39, 0, 0x0C, 0x00, 0x00)),
    ("three-tones", (71, 63, 95, 39, 0, 0x0A, 0xAA, 0x00)),
    ("vibrato-fast", (120, 31, 47, 23, 0x30, 0x0A, 0xAA, 0x00)),
    ("vibrato-slow", (120, 31, 47, 23, 0xF0, 0x0A, 0xAA, 0x00)),
    ("noise", (71, 0, 0, 0, 0, 0x20, 0x00, 0xF0)),
    ("noise-modulation", (71, 31, 47, 23, 0, 0x1A, 0xAA, 0x7F)),
    ("all-voices", (71, 63, 95, 39, 0x20, 0x2F, 0xFF, 0xF0)),
    # Tone A at master 35, divider 0, is 24.9 kHz: above the output Nyquist rate.
    ("ultrasonic", (35, 0, 0, 0, 0, 0x00, 0x0F, 0x00)),
    ("volume-4", (71, 63, 0, 0, 0, 0x00, 0x04, 0x00)),
    ("volume-8", (71, 63, 0, 0, 0, 0x00, 0x08, 0x00)),
    ("volume-15", (71, 63, 0, 0, 0, 0x00, 0x0F, 0x00)),
    ("silence", (71, 63, 95, 39, 0, 0x00, 0x00, 0x00)),
)


def build_cart():
    program = bytearray((0xF3,))  # DI
    for _, registers in SEGMENTS:
        for index, value in enumerate(registers):
            program.extend((0x3E, value, 0xD3, 0x10 + index))  # LD A,n; OUT (port),A
        # LD DE,count; DEC DE; LD A,D; OR E; JR NZ,-5
        program.extend((0x11, DELAY & 0xFF, DELAY >> 8, 0x1B, 0x7A, 0xB3, 0x20, 0xFB))
    program.extend((0x76, 0x18, 0xFD))  # HALT; JR back to it
    return bytes(program).ljust(CART_BYTES, b"\x00")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("cart", type=Path)
    args = parser.parse_args()
    args.cart.write_bytes(build_cart())
    print(f"segments={len(SEGMENTS)} frames={FRAMES_PER_SEGMENT * len(SEGMENTS)}")


if __name__ == "__main__":
    main()
