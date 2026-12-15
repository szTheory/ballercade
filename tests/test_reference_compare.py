#!/usr/bin/env python3
"""Self-test of tools/reference/compare.py on fabricated and real dumps.

Run: python3 -I tests/test_reference_compare.py [-v]

Inputs are built by this file's own writer and FNV-1a; expected output text is
written as literals, never read back from the comparator.
"""

import importlib.util
import os
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
TOOL = os.path.join(HERE, "..", "tools", "reference", "compare.py")
spec = importlib.util.spec_from_file_location("compare_under_test", TOOL)
compare = importlib.util.module_from_spec(spec)
spec.loader.exec_module(compare)


def fnv(data):
    h = 0xCBF29CE484222325
    for b in data:
        h ^= b
        h = (h * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return "%016x" % h


def screen_for(frame):
    return bytearray((frame * 31 + off * 7 + (off >> 8)) & 0xFF for off in range(4096))


def make_block(frame, screen=None, palette=None, port08=0, digest=None):
    screen = screen_for(frame) if screen is None else screen
    palette = bytes(range(8)) if palette is None else palette
    return ("frame=%d\nscreen=%s\nscreen_fnv1a64=%s\npalette=%s\nport08=%02x\n"
            % (frame, bytes(screen).hex(), fnv(screen) if digest is None else digest,
               bytes(palette).hex(), port08))


HEADER = "format=ballercade-state-dump-1\n"


def make_dump(blocks):
    return HEADER + "".join(blocks)


class Base(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)

    def write(self, name, text):
        path = os.path.join(self.tmp.name, name)
        with open(path, "w", newline="") as f:
            f.write(text)
        return path

    def cli(self, *args, cwd=None):
        r = subprocess.run([sys.executable, "-I", TOOL, *args],
                           capture_output=True, text=True, cwd=cwd)
        return r.returncode, r.stdout, r.stderr

    def pair(self, cand_text, ref_text, *opts):
        c = self.write("cand.dump", cand_text)
        r = self.write("ref.dump", ref_text)
        return self.cli(*opts, c, r)


class KnownAnswers(unittest.TestCase):
    def test_fnv_known_answers(self):
        self.assertEqual(compare.fnv1a64(b""), 0xCBF29CE484222325)
        self.assertEqual(compare.fnv1a64(b"a"), 0xAF63DC4C8601EC8C)
        self.assertEqual(compare.fnv1a64(b"foobar"), 0x85944171F73967E8)

    def test_test_writer_fnv_matches(self):
        self.assertEqual(fnv(b""), "cbf29ce484222325")
        self.assertEqual(fnv(b"a"), "af63dc4c8601ec8c")
        self.assertEqual(fnv(b"foobar"), "85944171f73967e8")


class Verdicts(Base):
    def test_noop_is_equal(self):
        d = make_dump([make_block(1), make_block(2), make_block(3)])
        code, out, err = self.pair(d, d)
        self.assertEqual((code, out, err), (0, "verdict=equal records=3 align=frame\n", ""))

    def test_one_byte_change(self):
        ref_screen = screen_for(2)
        ref_screen[0x123] = 0x5A
        cand_screen = screen_for(2)
        cand_screen[0x123] = 0x00
        cand = make_dump([make_block(1), make_block(2, cand_screen), make_block(3)])
        ref = make_dump([make_block(1), make_block(2, ref_screen), make_block(3)])
        code, out, err = self.pair(cand, ref)
        self.assertEqual(code, 1)
        self.assertEqual(
            out,
            "verdict=difference records=3 align=frame differences_total=1\n"
            "difference key=2 field=screen address=0x4123 candidate=0x00 reference=0x5a\n")


def changed(frame, off, value):
    s = screen_for(frame)
    s[off] = value
    return s


class Fields(Base):
    def test_palette_and_port(self):
        cand = make_dump([make_block(1, palette=bytes([0, 1, 2, 3, 4, 5, 6, 0x11]), port08=0x01)])
        ref = make_dump([make_block(1, palette=bytes([0, 1, 2, 3, 4, 5, 6, 0x22]), port08=0x10)])
        code, out, _ = self.pair(cand, ref)
        self.assertEqual(code, 1)
        self.assertEqual(
            out,
            "verdict=difference records=1 align=frame differences_total=2\n"
            "difference key=1 field=palette address=0x07 candidate=0x11 reference=0x22\n"
            "difference key=1 field=port08 address=0x08 candidate=0x01 reference=0x10\n")

    def test_screen_edges(self):
        base = screen_for(1)
        cand_s = bytearray(base)
        ref_s = bytearray(base)
        cand_s[0] = base[0] ^ 1
        cand_s[4095] = base[4095] ^ 2
        code, out, _ = self.pair(make_dump([make_block(1, cand_s)]),
                                 make_dump([make_block(1, ref_s)]))
        self.assertEqual(code, 1)
        lines = out.splitlines()
        self.assertEqual(lines[1], "difference key=1 field=screen address=0x4000 candidate=0x%02x reference=0x%02x"
                         % (base[0] ^ 1, base[0]))
        self.assertEqual(lines[2], "difference key=1 field=screen address=0x4fff candidate=0x%02x reference=0x%02x"
                         % (base[4095] ^ 2, base[4095]))

    def test_order_screen_then_palette_then_port(self):
        s = bytearray(screen_for(1))
        s[10] ^= 1
        s[5] ^= 1
        cand = make_dump([make_block(1, s, palette=bytes(8), port08=1)])
        ref = make_dump([make_block(1, palette=bytes([0, 0, 0, 0, 0, 0, 0, 0]), port08=0)])
        # screen_for differs from s only at offsets 5 and 10
        code, out, _ = self.pair(cand, ref)
        fields = [l.split()[2] for l in out.splitlines()[1:]]
        self.assertEqual(fields, ["field=screen", "field=screen", "field=port08"])
        addrs = [l.split()[3] for l in out.splitlines()[1:3]]
        self.assertEqual(addrs, ["address=0x4005", "address=0x400a"])

    def test_limit_and_total(self):
        s = bytearray(screen_for(1))
        for i in range(20):
            s[i] ^= 0xFF
        cand = make_dump([make_block(1, s)])
        ref = make_dump([make_block(1)])
        code, out, _ = self.pair(cand, ref, "--max-differences", "5")
        self.assertEqual(len(out.splitlines()), 6)
        self.assertIn("differences_total=20", out.splitlines()[0])
        code, out, _ = self.pair(cand, ref)
        self.assertEqual(len(out.splitlines()), 17)
        self.assertIn("differences_total=20", out.splitlines()[0])

    def test_swap_swaps_values(self):
        a = make_dump([make_block(1, changed(1, 9, 0x01))])
        b = make_dump([make_block(1, changed(1, 9, 0x02))])
        _, out1, _ = self.pair(a, b)
        _, out2, _ = self.pair(b, a)
        self.assertIn("address=0x4009 candidate=0x01 reference=0x02", out1)
        self.assertIn("address=0x4009 candidate=0x02 reference=0x01", out2)


class Alignment(Base):
    def test_reference_lacks_frame(self):
        cand = make_dump([make_block(1), make_block(2), make_block(3)])
        ref = make_dump([make_block(1), make_block(2)])
        code, out, _ = self.pair(cand, ref)
        self.assertEqual((code, out), (3, "verdict=no-alignment reason=reference lacks key 3\n"))

    def test_candidate_lacks_frame(self):
        cand = make_dump([make_block(1), make_block(3)])
        ref = make_dump([make_block(1), make_block(2), make_block(3)])
        code, out, _ = self.pair(cand, ref)
        self.assertEqual((code, out), (3, "verdict=no-alignment reason=candidate lacks key 2\n"))

    def test_empty_dumps_not_equal(self):
        code, out, _ = self.pair(HEADER, HEADER)
        self.assertEqual((code, out), (3, "verdict=no-alignment reason=no records in candidate\n"))
        code, out, _ = self.pair(make_dump([make_block(1)]), HEADER)
        self.assertEqual((code, out), (3, "verdict=no-alignment reason=no records in reference\n"))

    def test_duplicate_frame(self):
        ref = make_dump([make_block(1), make_block(1)])
        code, out, _ = self.pair(make_dump([make_block(1)]), ref)
        self.assertEqual((code, out), (3, "verdict=no-alignment reason=duplicate key 1 in reference\n"))

    @staticmethod
    def counted(frames, counters):
        blocks = []
        for f, c in zip(frames, counters):
            s = screen_for(0)
            s[3] = c
            blocks.append(make_block(f, s))
        return make_dump(blocks)

    def test_marker_alignment(self):
        cand = self.counted([1, 2, 3], [1, 2, 3])
        ref = self.counted([10, 11, 12], [1, 2, 3])
        code, out, _ = self.pair(cand, ref, "--align", "marker:0x4003")
        self.assertEqual((code, out), (0, "verdict=equal records=3 align=marker:0x4003\n"))
        code, out, _ = self.pair(cand, ref)
        self.assertEqual(code, 3)
        self.assertEqual(out, "verdict=no-alignment reason=reference lacks key 1\n")

    def test_marker_duplicate(self):
        cand = self.counted([1, 2], [1, 2])
        ref = self.counted([1, 2], [1, 1])
        code, out, _ = self.pair(cand, ref, "--align", "marker:0x4003")
        self.assertEqual((code, out), (3, "verdict=no-alignment reason=duplicate key 1 in reference\n"))

    def test_at(self):
        cand_blocks, ref_blocks = [], []
        for c in (1, 2, 3):
            s = screen_for(0)
            s[3] = c
            cand_blocks.append(make_block(c, s))
            r = bytearray(s)
            if c == 3:
                r[100] ^= 0xFF
            ref_blocks.append(make_block(c, r))
        cand, ref = make_dump(cand_blocks), make_dump(ref_blocks)
        code, out, _ = self.pair(cand, ref, "--align", "marker:0x4003", "--at", "2")
        self.assertEqual((code, out),
                         (0, "verdict=equal records=1 align=marker:0x4003 at=2\n"))
        code, out, _ = self.pair(cand, ref, "--align", "marker:0x4003", "--at", "3")
        self.assertEqual(code, 1)
        code, out, _ = self.pair(cand, ref, "--align", "marker:0x4003", "--at", "9")
        self.assertEqual((code, out), (3, "verdict=no-alignment reason=candidate lacks key 9\n"))


class Malformed(Base):
    def assert_malformed(self, cand, ref=None, *opts):
        code, out, err = self.pair(cand, make_dump([make_block(1)]) if ref is None else ref, *opts)
        self.assertEqual(code, 2, (out, err))
        self.assertTrue(err.startswith("compare:"), err)
        self.assertNotIn("verdict=", out)

    def test_bad_inputs(self):
        good = make_block(1)
        cases = {
            "wrong format": "format=ballercade-state-dump-2\n" + good,
            "truncated screen": HEADER + good.replace(
                bytes(screen_for(1)).hex(), bytes(screen_for(1)).hex()[:-2], 1),
            # first screen byte of frame 1 is 0x1f, so this really is uppercase
            "uppercase screen hex": HEADER + good.replace("screen=1f", "screen=1F", 1),
            "unknown key": HEADER + good.replace("port08=", "port09="),
            "missing key": HEADER + "".join(good.splitlines(True)[:-1]),
            "keys out of order": HEADER + "".join(
                [good.splitlines(True)[i] for i in (1, 0, 2, 3, 4)]),
            "no final newline": (HEADER + good)[:-1],
            "non-ascii": HEADER + good.replace("port08=00", "port08=0é"),
            "leading zero": HEADER + good.replace("frame=1", "frame=01"),
        }
        for name, text in cases.items():
            with self.subTest(name):
                self.assert_malformed(text)

    def test_uppercase_palette(self):
        text = HEADER + make_block(1, palette=bytes(8)).replace(
            "palette=0000000000000000", "palette=000000000000000A")
        self.assert_malformed(text)

    def test_digest_mismatch(self):
        self.assert_malformed(HEADER + make_block(1, digest="0000000000000000"))

    def test_candidate_digest_mismatch_even_when_screens_same(self):
        s = screen_for(1)
        bad = HEADER + make_block(1, s, digest="%016x" % (int(fnv(s), 16) ^ 1))
        self.assert_malformed(bad, make_dump([make_block(1, s)]))

    def test_nonexistent_path(self):
        code, out, err = self.cli("/nonexistent/a", "/nonexistent/b")
        self.assertEqual(code, 2)
        self.assertTrue(err.startswith("compare:"))
        self.assertNotIn("verdict=", out)

    def test_usage(self):
        d = make_dump([make_block(1)])
        for opts in (["--align", "bogus"], ["--align", "marker:0x5000"],
                     ["--align", "marker:0x3fff"], ["--max-differences", "0"]):
            with self.subTest(opts):
                self.assert_malformed(d, d, *opts)

    def test_no_arguments_and_empty_file(self):
        code, out, err = self.cli()
        self.assertEqual(code, 2)
        self.assertNotIn("verdict=", out)
        code, out, err = self.cli("/dev/null", "/dev/null")
        self.assertEqual(code, 2)
        self.assertNotIn("verdict=", out)


class Isolation(Base):
    def test_decoy_module_in_cwd_is_ignored(self):
        decoy = os.path.join(self.tmp.name, "decoy")
        os.mkdir(decoy)
        for mod in ("argparse", "re", "sys"):
            if mod == "sys":
                continue
            with open(os.path.join(decoy, mod + ".py"), "w") as f:
                f.write("raise RuntimeError('decoy imported')\n")
        d = self.write("d.dump", make_dump([make_block(1)]))
        code, out, err = self.cli(d, d, cwd=decoy)
        self.assertEqual((code, out, err), (0, "verdict=equal records=1 align=frame\n", ""))


class RunnerCrossCheck(Base):
    @classmethod
    def setUpClass(cls):
        cls.runner = os.environ.get("BALLERCADE_RUNNER")
        cls.boot = os.environ.get("BALLERCADE_BOOT")
        cls.cart = os.environ.get("BALLERCADE_GRAPHICS_CART")
        have = all((cls.runner, cls.boot, cls.cart))
        if os.environ.get("BALLERCADE_REQUIRE_RUNNER") == "1":
            if not have:
                raise AssertionError("BALLERCADE_RUNNER, BALLERCADE_BOOT and "
                                     "BALLERCADE_GRAPHICS_CART are required")
        elif not have:
            raise unittest.SkipTest("runner cross-check was NOT run: runner environment not set")

    def dump(self, frames, name):
        path = os.path.join(self.tmp.name, name)
        r = subprocess.run([self.runner, "--firmware", self.boot, "--cart", self.cart,
                            "--frames", str(frames), "--dump-state", path],
                           capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, r.stderr)
        with open(path) as f:
            return path, f.read()

    def perturbed(self, text, digest_ok):
        lines = text.split("\n")
        # frame 2 block starts at line 1 + 5; screen line is the second line of it
        idx = 1 + 5 + 1
        self.assertEqual(lines[idx - 1], "frame=2")
        screen = bytearray(bytes.fromhex(lines[idx][len("screen="):]))
        self.assertEqual(screen[0x28], 0x01)
        screen[0x28] = 0x02
        lines[idx] = "screen=" + screen.hex()
        if digest_ok:
            lines[idx + 1] = "screen_fnv1a64=" + fnv(screen)
        return "\n".join(lines)

    def test_equal_to_copy(self):
        path, text = self.dump(3, "real.dump")
        copy = self.write("copy.dump", text)
        self.assertEqual(self.cli(path, copy), (0, "verdict=equal records=3 align=frame\n", ""))

    def test_equal_by_marker(self):
        path, text = self.dump(3, "real.dump")
        copy = self.write("copy.dump", text)
        self.assertEqual(self.cli("--align", "marker:0x4003", path, copy),
                         (0, "verdict=equal records=3 align=marker:0x4003\n", ""))

    def test_one_byte_difference(self):
        path, text = self.dump(3, "real.dump")
        mut = self.write("mut.dump", self.perturbed(text, True))
        code, out, err = self.cli(path, mut)
        self.assertEqual(code, 1, err)
        self.assertEqual(
            out,
            "verdict=difference records=3 align=frame differences_total=1\n"
            "difference key=2 field=screen address=0x4028 candidate=0x01 reference=0x02\n")

    def test_stale_digest_is_malformed(self):
        path, text = self.dump(3, "real.dump")
        mut = self.write("mut.dump", self.perturbed(text, False))
        code, out, err = self.cli(path, mut)
        self.assertEqual(code, 2)
        self.assertNotIn("verdict=", out)

    def test_shorter_dump_is_no_alignment(self):
        path3, _ = self.dump(3, "three.dump")
        path2, _ = self.dump(2, "two.dump")
        code, out, _ = self.cli(path3, path2)
        self.assertEqual((code, out), (3, "verdict=no-alignment reason=reference lacks key 3\n"))


if __name__ == "__main__":
    unittest.main()
