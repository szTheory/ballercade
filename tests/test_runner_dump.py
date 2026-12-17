#!/usr/bin/env python3
"""End-to-end tests of ballercade-run --frames / --dump-state.

Run: python3 -I tests/test_runner_dump.py RUNNER BOOT GRAPHICS_CART POLLED_CART

Expected values are literals derived by hand (see tests/graphics_cart.h), never
read back from the candidate. This file has its own strict dump parser.
"""

import os
import re
import subprocess
import sys
import tempfile
import unittest

RUNNER = BOOT = CART = POLLED = None
HEX = re.compile(r"[0-9a-f]*")


def fnv1a64(data):
    h = 0xCBF29CE484222325
    for b in data:
        h ^= b
        h = (h * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return "%016x" % h


def parse_dump(text):
    assert text.endswith("\n") and "\n\n" not in text
    lines = text[:-1].split("\n")
    assert lines[0] == "format=ballercade-state-dump-1", lines[0]
    body = lines[1:]
    assert len(body) % 5 == 0
    blocks = []
    for i in range(0, len(body), 5):
        block = {}
        for line, key in zip(body[i:i + 5],
                             ("frame", "screen", "screen_fnv1a64", "palette", "port08")):
            name, sep, value = line.partition("=")
            assert sep == "=" and name == key, (key, line[:40])
            block[key] = value
        assert HEX.fullmatch(block["screen"]) and len(block["screen"]) == 8192
        assert len(block["screen_fnv1a64"]) == 16 and HEX.fullmatch(block["screen_fnv1a64"])
        assert len(block["palette"]) == 16 and HEX.fullmatch(block["palette"])
        assert len(block["port08"]) == 2 and HEX.fullmatch(block["port08"])
        block["frame"] = int(block["frame"])
        block["bytes"] = bytes.fromhex(block["screen"])
        blocks.append(block)
    return blocks


def run(*args):
    return subprocess.run([RUNNER, "--firmware", BOOT, "--cart", CART, *args],
                          capture_output=True, text=True)


def run_polled(*args):
    return subprocess.run([RUNNER, "--firmware", BOOT, "--cart", POLLED, *args],
                          capture_output=True, text=True)


class RunnerDump(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)

    def path(self, name):
        return os.path.join(self.tmp.name, name)

    def test_fnv_known_answers(self):
        self.assertEqual(fnv1a64(b""), "cbf29ce484222325")
        self.assertEqual(fnv1a64(b"a"), "af63dc4c8601ec8c")
        self.assertEqual(fnv1a64(b"foobar"), "85944171f73967e8")

    def test_graphics_cart_three_frames(self):
        dump = self.path("g.dump")
        r = run("--frames", "3", "--dump-state", dump)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(r.stdout, "frames=3 cumulative_tstates=89408 complete_frames=3\n")
        blocks = parse_dump(open(dump).read())
        self.assertEqual([b["frame"] for b in blocks], [1, 2, 3])
        for n, b in enumerate(blocks, start=1):
            data = b["bytes"]
            self.assertEqual(b["screen_fnv1a64"], fnv1a64(data))
            self.assertEqual(b["palette"], "0002040700000000")
            self.assertEqual(b["port08"], "00")
            self.assertEqual(list(data[0:3]), [0x48, 0x22, 0x02])
            self.assertEqual(data[3], n)
            self.assertEqual(data[0x28], 0x01)
            for off in range(4080):
                if off in (0, 1, 2, 3, 0x28):
                    continue
                self.assertEqual(data[off], 0, "frame %d offset %d" % (n, off))

    def test_polled_cart_one_frame(self):
        dump = self.path("p.dump")
        r = run_polled("--frames", "1", "--dump-state", dump)
        self.assertEqual(r.returncode, 0, r.stderr)
        blocks = parse_dump(open(dump).read())
        self.assertEqual([b["frame"] for b in blocks], [1])
        b = blocks[0]
        data = b["bytes"]
        self.assertEqual(b["screen_fnv1a64"], fnv1a64(data))
        self.assertEqual(b["palette"], "0002040700000000")
        self.assertEqual(b["port08"], "00")
        self.assertEqual(list(data[0:3]), [0x48, 0x22, 0x02])
        self.assertEqual(data[3], 0x00)
        self.assertEqual(data[4], 0xA5)
        self.assertEqual(data[0x28], 0x01)
        for off in range(4080):
            if off in (0, 1, 2, 4, 0x28):
                continue
            self.assertEqual(data[off], 0, "offset %d" % off)

    def test_polled_cart_idle_after_frame_one(self):
        dump = self.path("p3.dump")
        magic = self.path("p3.magic")
        r = run_polled("--frames", "3", "--dump-state", dump, "--dump-magic", magic)
        self.assertEqual(r.returncode, 0, r.stderr)
        blocks = parse_dump(open(dump).read())
        self.assertEqual([b["frame"] for b in blocks], [1, 2, 3])
        self.assertEqual(blocks[0]["bytes"][4], 0xA5)
        for b in blocks[1:]:
            self.assertEqual(b["bytes"], blocks[0]["bytes"])
            self.assertEqual(b["palette"], "0002040700000000")
            self.assertEqual(b["port08"], "00")
        with open(magic, encoding="ascii") as capture:
            self.assertEqual(capture.read().splitlines(), [
                "frame control_writes rotate_bit_writes magic_writes modes",
                "1 1 0 3 3",
                "2 0 0 0 0",
                "3 0 0 0 0",
            ])

    def test_rotate_collection_is_visible_in_trace(self):
        cart = self.path("rotate.bin")
        program = bytes((0x3E, 4, 0xD3, 0x0C, 0x32, 0x00, 0x00, 0x76))
        with open(cart, "wb") as image:
            image.write(program.ljust(8192, b"\0"))
        magic = self.path("rotate.magic")
        result = subprocess.run([RUNNER, "--firmware", BOOT, "--cart", cart,
                                 "--frames", "1", "--dump-magic", magic],
                                capture_output=True, text=True)
        self.assertEqual(result.returncode, 0, result.stderr)
        with open(magic, encoding="ascii") as capture:
            self.assertEqual(capture.read().splitlines()[-1], "1 1 1 1 4")

    def test_dump_does_not_clear_port08(self):
        cart = bytearray(8192)
        prog = [0x3E, 0x10, 0xD3, 0x0C, 0x3E, 0xC0, 0x32, 0x01, 0x41,
                0x3E, 0x40, 0x32, 0x01, 0x01, 0x76]
        cart[:len(prog)] = bytes(prog)
        cart_path = self.path("flags.bin")
        with open(cart_path, "wb") as f:
            f.write(cart)
        dump = self.path("f.dump")
        r = subprocess.run([RUNNER, "--firmware", BOOT, "--cart", cart_path,
                            "--frames", "2", "--dump-state", dump],
                           capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, r.stderr)
        blocks = parse_dump(open(dump).read())
        self.assertEqual(len(blocks), 2)
        for b in blocks:
            self.assertEqual(b["port08"], "11")
            self.assertEqual(b["bytes"][0x101], 0xC0)
            self.assertEqual(b["palette"], "0000000000000000")

    def test_audio_dump(self):
        pcm = self.path("audio.s16")
        r = run_polled("--frames", "3", "--dump-audio", pcm)
        self.assertEqual(r.returncode, 0, r.stderr)
        # Three 29,802.5 T-state frames end at T 89,408: floor(89408 * 384000 / 14318181).
        with open(pcm, "rb") as handle:
            self.assertEqual(len(handle.read()), 2 * 2397)
        refused = run_polled("--ticks", "100", "--dump-audio", self.path("unused.s16"))
        self.assertEqual(refused.returncode, 1)
        self.assertFalse(os.path.exists(self.path("unused.s16")))

    def test_deterministic(self):
        a, b = self.path("a.dump"), self.path("b.dump")
        self.assertEqual(run("--frames", "3", "--dump-state", a).returncode, 0)
        self.assertEqual(run("--frames", "3", "--dump-state", b).returncode, 0)
        self.assertEqual(open(a, "rb").read(), open(b, "rb").read())

    def test_refusals(self):
        x = self.path("x.dump")
        for args in (["--frames", "2", "--ticks", "5", "--dump-state", x],
                     ["--frames", "2", "--trace", "--dump-state", x],
                     ["--dump-state", x],
                     ["--dump-magic", x],
                     ["--frames", "1", "--dump-state", x, "--dump-magic", x],
                     ["--frames", "0", "--dump-state", x],
                     ["--frames", "10001", "--dump-state", x]):
            r = run(*args)
            self.assertEqual(r.returncode, 1, args)
            self.assertTrue(r.stderr.startswith("ballercade-run:"), (args, r.stderr))
            self.assertFalse(os.path.exists(x), args)
        missing = os.path.join(self.tmp.name, "nodir", "x.dump")
        r = run("--frames", "1", "--dump-state", missing)
        self.assertEqual(r.returncode, 1)
        self.assertFalse(os.path.exists(missing))
        r = subprocess.run([RUNNER, "--firmware", self.path("none.bin"), "--cart", CART,
                            "--frames", "1", "--dump-state", x],
                           capture_output=True, text=True)
        self.assertEqual(r.returncode, 1)
        self.assertFalse(os.path.exists(x))

    def test_old_ticks_behavior(self):
        r = run("--ticks", "29803")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertTrue(r.stdout.startswith("stop=frame"))


if __name__ == "__main__":
    if len(sys.argv) != 5:
        print("usage: test_runner_dump.py RUNNER BOOT GRAPHICS_CART POLLED_CART",
              file=sys.stderr)
        sys.exit(2)
    RUNNER, BOOT, CART, POLLED = sys.argv[1:5]
    unittest.main(argv=[sys.argv[0]])
