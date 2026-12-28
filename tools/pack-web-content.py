#!/usr/bin/env python3
"""Pack a BIOS image and a cartridge image into one BCPK web content container.

The layout is the magic "BCPK", then little-endian 32-bit version, firmware
length and cartridge length, then the firmware and cartridge bytes. Only the two
named files are read. Run with: python3 -I tools/pack-web-content.py
"""

import argparse
import os
import struct
import sys

FIRMWARE_BYTES = 8192
CART_SIZES = (2048, 4096, 8192)
VERSION = 1


def read_image(path, limit, label):
    """Read at most one byte past the limit, enough to refuse a wrong size."""
    try:
        with open(path, "rb") as image:
            return image.read(limit + 1)
    except OSError as error:
        sys.exit(f"pack-web-content: cannot read the {label}: {error.strerror}")


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--firmware", required=True, help="8192-byte BIOS image")
    parser.add_argument("--cart", required=True, help="2, 4 or 8 KiB cartridge")
    parser.add_argument("--output", required=True, help="container to write")
    arguments = parser.parse_args()

    firmware = read_image(arguments.firmware, FIRMWARE_BYTES, "firmware")
    if len(firmware) != FIRMWARE_BYTES:
        sys.exit("pack-web-content: the firmware must be exactly 8192 bytes")
    cart = read_image(arguments.cart, max(CART_SIZES), "cartridge")
    if len(cart) not in CART_SIZES:
        sys.exit("pack-web-content: the cartridge must be 2048, 4096 or 8192 bytes")

    # Writing over an input would destroy the owner's own file.
    if os.path.exists(arguments.output) and any(
            os.path.samefile(arguments.output, source)
            for source in (arguments.firmware, arguments.cart)):
        sys.exit("pack-web-content: the output must not be the firmware or the cartridge")

    header = struct.pack("<4sIII", b"BCPK", VERSION, len(firmware), len(cart))
    try:
        os.makedirs(os.path.dirname(os.path.abspath(arguments.output)), exist_ok=True)
        with open(arguments.output, "wb") as container:
            container.write(header + firmware + cart)
    except OSError as error:
        sys.exit(f"pack-web-content: cannot write the container: {error.strerror}")


if __name__ == "__main__":
    main()
