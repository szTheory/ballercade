#!/usr/bin/env python3
"""Pure and integration tests for the replay scene assertion.

Run: python3 -I tests/test_replay_scene.py
"""

from __future__ import annotations

import argparse
import hashlib
from pathlib import Path
import runpy
import struct
import subprocess
import tempfile
import unittest
from unittest import mock
import zlib

ROOT = Path(__file__).resolve().parents[1]
REPLAY = runpy.run_path(str(ROOT / "tools/replay-deck-candidate.py"))


def chunk(kind: bytes, payload: bytes) -> bytes:
    return (struct.pack(">I", len(payload)) + kind + payload
            + struct.pack(">I", zlib.crc32(kind + payload) & 0xFFFFFFFF))


def encode_scanline(filter_type: int, row: bytes, previous: bytes) -> bytes:
    out = bytearray(len(row))
    for index, value in enumerate(row):
        left = row[index - 3] if index >= 3 else 0
        up = previous[index]
        upper_left = previous[index - 3] if index >= 3 else 0
        if filter_type == 0:
            predictor = 0
        elif filter_type == 1:
            predictor = left
        elif filter_type == 2:
            predictor = up
        elif filter_type == 3:
            predictor = (left + up) // 2
        elif filter_type == 4:
            predictor = REPLAY["_paeth"](left, up, upper_left)
        else:
            raise ValueError(filter_type)
        out[index] = (value - predictor) & 0xFF
    return bytes(out)


def make_png(rows: list[bytes], filter_type: int = 0, *, bit_depth: int = 8,
             color_type: int = 2, interlace: int = 0) -> bytes:
    width = len(rows[0]) // 3
    raw = bytearray()
    previous = bytes(len(rows[0]))
    for row in rows:
        raw.append(filter_type)
        raw += encode_scanline(filter_type, row, previous)
        previous = row
    header = struct.pack(">IIBBBBB", width, len(rows), bit_depth, color_type,
                         0, 0, interlace)
    return (REPLAY["PNG_SIGNATURE"] + chunk(b"IHDR", header)
            + chunk(b"IDAT", zlib.compress(bytes(raw))) + chunk(b"IEND", b""))


def pixels(*triples: tuple[int, int, int]) -> list[bytes]:
    return [bytes(value for triple in triples for value in triple)]


FIXTURE_BANDS = pixels((0, 0, 0), (75, 75, 75), (145, 145, 145), (255, 255, 255))
PLAIN_PAIR = pixels((0, 0, 0), (255, 255, 255))


def args(**overrides: object) -> argparse.Namespace:
    values = {"repeat": 1, "timeout": 10, "flatpak": False, "retroarch": "retroarch",
              "frames": 10, "cart": None}
    values.update(overrides)
    return argparse.Namespace(**values)


class SceneProblem(unittest.TestCase):
    def test_uniform_last_frame_is_rejected(self) -> None:
        image = make_png(pixels(*[(10, 10, 10)] * 4))
        problem = REPLAY["scene_problem"](image, True)
        self.assertIsNotNone(problem)
        self.assertIn("uniform", problem)

    def test_fixture_marker_bands_are_accepted(self) -> None:
        self.assertIsNone(REPLAY["scene_problem"](make_png(FIXTURE_BANDS), True))

    def test_owner_scene_without_marker_is_accepted(self) -> None:
        self.assertIsNone(REPLAY["scene_problem"](make_png(PLAIN_PAIR), False))

    def test_smoke_scene_without_marker_is_rejected(self) -> None:
        problem = REPLAY["scene_problem"](make_png(PLAIN_PAIR), True)
        self.assertIsNotNone(problem)
        self.assertIn("fixture marker", problem)

    def test_malformed_png_returns_a_problem(self) -> None:
        for image in (b"", b"not a png", REPLAY["PNG_SIGNATURE"] + b"\x00\x00"):
            with self.subTest(image=image):
                self.assertIsNotNone(REPLAY["scene_problem"](image, False))

    def test_sixteen_bit_png_fails_closed(self) -> None:
        image = make_png(PLAIN_PAIR, bit_depth=16)
        self.assertIn("unusable", REPLAY["scene_problem"](image, False))

    def test_interlaced_png_fails_closed(self) -> None:
        image = make_png(PLAIN_PAIR, interlace=1)
        self.assertIn("unusable", REPLAY["scene_problem"](image, False))

    def test_filter_types_roundtrip(self) -> None:
        expected = (pixels((1, 2, 3), (250, 128, 7), (40, 90, 200))
                    + pixels((4, 4, 4), (255, 0, 128), (17, 34, 51)))
        reference = REPLAY["decode_png"](make_png(expected, 0))
        for filter_type in range(5):
            with self.subTest(filter_type=filter_type):
                width, height, channels, rows = REPLAY["decode_png"](
                    make_png(expected, filter_type))
                self.assertEqual((width, height, channels), (3, 2, 3))
                self.assertEqual(rows, reference[3])
                self.assertIsNone(REPLAY["scene_problem"](
                    make_png(expected, filter_type), False))

    def test_smoke_marker_expectation_follows_the_cart(self) -> None:
        self.assertTrue(REPLAY["smoke_marker_expected"](args(cart=None)))
        self.assertFalse(REPLAY["smoke_marker_expected"](args(cart=Path("owner.bin"))))


class RunRetroarchScene(unittest.TestCase):
    def setUp(self) -> None:
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.run_dir = Path(temporary.name)
        self.firmware = self.run_dir / "boot.bin"
        self.firmware.write_bytes(b"firmware")

    def fake_run(self, image: bytes):
        def run(command, **kwargs):
            screenshot = Path(command[command.index("--max-frames-ss-path") + 1])
            screenshot.write_bytes(image)
            log = Path(kwargs["cwd"]) / "logs/retroarch.log"
            log.write_text("\n".join(REPLAY["LOAD_MARKERS"]) + "\n")
            return subprocess.CompletedProcess(command, 0)
        return run

    def call(self, image: bytes, **overrides: object):
        run_dir = Path(tempfile.mkdtemp(dir=self.run_dir))
        with mock.patch("subprocess.run", side_effect=self.fake_run(image)):
            return REPLAY["run_retroarch"](
                args(**overrides), run_dir, run_dir / "core.so",
                run_dir / "content.bin", self.firmware)

    def test_uniform_capture_fails_the_replay(self) -> None:
        uniform = make_png(pixels(*[(0, 0, 0)] * 4))
        self.assertIsNone(self.call(uniform))

    def test_fixture_capture_yields_one_digest(self) -> None:
        image = make_png(FIXTURE_BANDS)
        digests = self.call(image)
        self.assertEqual(digests, [hashlib.sha256(image).hexdigest()])

    def test_owner_cart_accepts_a_plain_non_uniform_frame(self) -> None:
        image = make_png(PLAIN_PAIR)
        self.assertEqual(self.call(image, cart=Path("owner.bin")),
                         [hashlib.sha256(image).hexdigest()])
        self.assertIsNone(self.call(image))


if __name__ == "__main__":
    unittest.main()
