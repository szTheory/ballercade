#!/usr/bin/env python3
"""Generate straight-line Astrocade carts and their screen-address map."""

import argparse
from itertools import product
import json
from pathlib import Path


CART_BYTES = 8192
DONE_ADDRESS = 0x4004
DONE_VALUE = 0xA5
SOURCE = (0x8E, 0xD1, 0x37, 0x4B, 0x92, 0x63, 0xB5, 0x2C)
BACKGROUND = (0xC0, 0x30, 0x0C, 0x03, 0x08, 0x20, 0x01, 0x80)
RESET_SOURCE = (0x5E, 0xAC, 0x87, 0x29, 0xD4)


def store(address):
    return (0x32, address & 0xFF, address >> 8)  # LD (address),A


def load(value):
    return (0x3E, value)  # LD A,value


def write_port(port, value):
    return (*load(value), 0xD3, port)


def read_intercept(address):
    return (0xDB, 0x08, *store(address))


def draw(program, address, background, source):
    program.extend((*load(background), *store(address)))
    program.extend((*load(source), *store(address - 0x4000)))


def build_cart(shift, rotate):
    program = bytearray((0xF3,))  # DI
    program.extend(write_port(0x19, 0x09))  # expand bits to colors 1 and 2
    cases = []
    for index, (expand, flop, blend) in enumerate(product((0, 8), (0, 64), (0, 16, 32, 48))):
        control = shift | rotate | expand | flop | blend
        base = 0x4020 + index * 0x20
        program.extend(write_port(0x0C, control))
        for phase, (background, source) in enumerate(zip(BACKGROUND, SOURCE)):
            draw(program, base + phase, background, source)
        program.extend(read_intercept(base + 8))
        program.extend(read_intercept(base + 9))

        # Advance into the next cycle, then rewrite control partway through it.
        for offset, source in enumerate((0x53, 0xE8, 0)):
            draw(program, base + 10 + offset, 0x96, source)
        program.extend(write_port(0x0C, control))
        for offset, source in enumerate(RESET_SOURCE):
            draw(program, base + 13 + offset, 0x69, source)
        program.extend(read_intercept(base + 18))
        program.extend(read_intercept(base + 19))
        cases.append({"control": control, "screen_start": base, "screen_bytes": 20})

    if rotate and shift == 0:
        # Bally System Description, pp. 98–99. Sample each destination
        # after its collection write and again after all four output writes.
        program.extend(write_port(0x0C, 4))
        for row, source in enumerate((0xC0, 0, 0, 0)):
            address = 0x4400 + 80 * row
            draw(program, address, 0xA5, source)
            program.extend((0x3A, address & 0xFF, address >> 8, *store(0x4600 + row)))
        for row in range(4):
            program.extend((*load(0), *store(0x0400 + 80 * row)))

    program.extend((*load(DONE_VALUE), *store(DONE_ADDRESS), 0x18, 0xFE))  # JR to itself
    if len(program) > CART_BYTES:
        raise ValueError("generated code exceeds cartridge capacity")
    return bytes(program).ljust(CART_BYTES, b"\0"), cases


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path, help="directory for generated images and manifest")
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    manifest = {}
    for shift, rotate in product(range(4), (0, 4)):
        name = f"magic-{shift | rotate:02x}.bin"
        image, cases = build_cart(shift, rotate)
        (args.output / name).write_bytes(image)
        manifest[name] = cases
    (args.output / "magic-corpus.json").write_text(json.dumps(manifest, indent=2) + "\n")


if __name__ == "__main__":
    main()
