#!/usr/bin/env python3
"""Self-test for the sound comparator, with fabricated captures."""

import array
import math
from pathlib import Path
import runpy
import subprocess
import sys
import tempfile
import unittest
import wave


TOOLS = Path(__file__).resolve().parents[1] / "tools" / "reference"
SOUND = runpy.run_path(str(TOOLS / "generate-sound-cart.py"))
NAMES = [name for name, _ in SOUND["SEGMENTS"]]
SEGMENT = SOUND["DELAY"] * 26 * 48000 * 8 // 14318181
# Amplitudes follow the ladder; every other sounding segment uses the tone-a one.
LEVELS = {"volume-4": 2000, "volume-8": 4000, "volume-15": 7500, "ultrasonic": 0, "silence": 0}


def capture(change=None):
    samples, noise = array.array("h"), 1
    for index, name in enumerate(NAMES):
        level = LEVELS.get(name, 6000)
        for position in range(SEGMENT):
            noise = (noise * 75 + 74) % 65537
            if name == "noise":
                value = level * (noise & 1)
            else:
                value = level * ((position // (40 + 3 * index)) & 1)
            samples.append(change(name, position, value) if change else value)
    return samples


class CompareAudio(unittest.TestCase):
    def run_compare(self, candidate, reference):
        with tempfile.TemporaryDirectory() as directory:
            dump, wav = Path(directory, "candidate.s16"), Path(directory, "reference.wav")
            if sys.byteorder == "big":
                candidate, reference = candidate[:], reference[:]
                candidate.byteswap()
                reference.byteswap()
            dump.write_bytes(candidate.tobytes())
            with wave.open(str(wav), "wb") as handle:
                handle.setnchannels(1)
                handle.setsampwidth(2)
                handle.setframerate(48000)
                handle.writeframes(reference.tobytes())
            return subprocess.run([sys.executable, "-I", str(TOOLS / "compare-audio.py"),
                                   str(dump), str(wav)], capture_output=True, text=True)

    def test_equal_captures_pass_at_any_reference_gain(self):
        quieter = array.array("h", (value // 2 for value in capture()))
        result = self.run_compare(capture(), quieter)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn(f"segments={len(NAMES)} below_minimum=0", result.stdout)

    def assert_fails(self, segment, change):
        result = self.run_compare(
            capture(lambda name, position, value:
                    change(position, value) if name == segment else value), capture())
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        self.assertIn(f"segment={segment} ", result.stdout)
        self.assertIn("below_minimum=1 ", result.stdout)

    def test_wrong_shape_fails(self):
        self.assert_fails("tone-b", lambda position, value: 6000 * ((position // 61) & 1))

    def test_wrong_level_fails(self):
        self.assert_fails("volume-8", lambda position, value: value * 3 // 2)

    def test_sound_in_a_silent_segment_fails(self):
        self.assert_fails("silence", lambda position, value: 3000 * ((position // 50) & 1))

    def test_loud_alias_of_an_ultrasonic_tone_fails(self):
        self.assert_fails("ultrasonic", lambda position, value: 6000 * ((position // 30) & 1))

    def test_short_capture_is_an_error(self):
        result = self.run_compare(capture()[:SEGMENT], capture())
        self.assertEqual(result.returncode, 2, result.stdout + result.stderr)


if __name__ == "__main__":
    unittest.main()
