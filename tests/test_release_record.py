#!/usr/bin/env python3
"""The one strict evidence-record parser: it accepts every tracked record and
refuses the malformed shapes a release path must not read.

The parser is loaded by explicit path because the suites run under `python3 -I`,
which keeps no sibling directory on `sys.path`. The `--field` CLI is exercised
as a subprocess so its 0/1/2 exit contract is proven the way the workflow and
the checker use it.

Run: python3 -I tests/test_release_record.py
"""

import importlib.util
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
TOOL = ROOT / "tools/release_record.py"
EVIDENCE_V1_5 = ROOT / "docs/release-evidence-v1.5.md"
EVIDENCE_V1_6 = ROOT / "docs/release-evidence-v1.6.md"

# Identity literals are built at runtime in the tests below, never written as a
# literal here: tools/check-public-tree.sh scans tests/ for unprovenanced runs.
SOURCE_SHA = "a" * 40
ARCHIVE_SHA = "b" * 64

FIXTURE = """# Evidence

~~~text
status: accepted
candidate_source_sha: {source}
candidate_archive_sha256: {archive}
release_tag: pending
~~~
"""


def load_module():
    path = TOOL
    spec = importlib.util.spec_from_file_location("release_record", path)
    if spec is None or spec.loader is None:
        raise AssertionError(f"cannot load {path}")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


release_record = load_module()


class RecordParsing(unittest.TestCase):
    def test_existing_fixture_shape_still_parses(self) -> None:
        # The shape tests/test_release_inputs.py already writes is the
        # "still accepted" control: one space after each key, no duplicates.
        fields = release_record.parse_record(
            FIXTURE.format(source=SOURCE_SHA, archive=ARCHIVE_SHA))
        self.assertEqual(fields["status"], "accepted")
        self.assertEqual(fields["candidate_source_sha"], SOURCE_SHA)
        self.assertEqual(fields["release_tag"], "pending")

    def test_every_tracked_record_parses(self) -> None:
        for path in (EVIDENCE_V1_5, EVIDENCE_V1_6):
            with self.subTest(path=path.name):
                fields = release_record.read_record(path)
                for key in ("status", "candidate_source_sha", "release_tag"):
                    self.assertIn(key, fields)
                    self.assertTrue(fields[key], f"{path.name}: {key} is empty")

    def test_trailing_spaces_in_a_value_survive(self) -> None:
        # The strict contract keeps the value verbatim; only the key grammar
        # and the single separating space are enforced.
        fields = release_record.parse_record(
            "~~~text\nnote: value   \n~~~\n")
        self.assertEqual(fields["note"], "value   ")

    def test_whitespace_only_value_is_not_a_value(self) -> None:
        # The parser keeps trailing spaces, so `require` tests the content:
        # a value of only spaces is treated as missing, not as a real value.
        fields = release_record.parse_record("~~~text\nstatus:    \n~~~\n")
        self.assertEqual(fields["status"], "   ")
        with self.assertRaises(release_record.RecordError) as caught:
            release_record.require(fields, "status")
        self.assertIn("status", str(caught.exception))

    def test_record_without_a_fence_is_refused(self) -> None:
        with self.assertRaises(release_record.RecordError) as caught:
            release_record.parse_record("status: accepted\n")
        self.assertIn("no ~~~text field block", str(caught.exception))

    def test_unclosed_fence_is_refused(self) -> None:
        with self.assertRaises(release_record.RecordError) as caught:
            release_record.parse_record("~~~text\nstatus: accepted\n")
        self.assertIn("not closed", str(caught.exception))

    def test_key_without_a_space_after_the_colon_is_refused(self) -> None:
        with self.assertRaises(release_record.RecordError) as caught:
            release_record.parse_record("~~~text\nstatus:accepted\n~~~\n")
        self.assertIn("malformed evidence field", str(caught.exception))

    def test_duplicate_key_is_refused(self) -> None:
        with self.assertRaises(release_record.RecordError) as caught:
            release_record.parse_record(
                "~~~text\nstatus: accepted\nstatus: pending\n~~~\n")
        self.assertIn("duplicate evidence field: status", str(caught.exception))

    def test_indented_fence_is_refused(self) -> None:
        # A fence must sit at column 0; an indented one is not a field block,
        # so the record is refused rather than read with a different fence.
        with self.assertRaises(release_record.RecordError) as caught:
            release_record.parse_record("  ~~~text\nstatus: accepted\n~~~\n")
        self.assertIn("no ~~~text field block", str(caught.exception))

    def test_non_key_line_is_refused(self) -> None:
        with self.assertRaises(release_record.RecordError) as caught:
            release_record.parse_record(
                "~~~text\nstatus: accepted\nnot a field\n~~~\n")
        self.assertIn("malformed evidence field", str(caught.exception))


class FieldCli(unittest.TestCase):
    def setUp(self) -> None:
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.directory = Path(temporary.name)
        self.record = self.directory / "record.md"
        self.record.write_text(
            FIXTURE.format(source=SOURCE_SHA, archive=ARCHIVE_SHA),
            encoding="utf-8")

    def run_cli(self, *arguments: str) -> subprocess.CompletedProcess:
        return subprocess.run(
            [sys.executable, "-I", str(TOOL), *arguments],
            capture_output=True, text=True)

    def test_reads_a_value(self) -> None:
        result = self.run_cli("--record", str(self.record),
                              "--field", "candidate_source_sha")
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual(result.stdout.strip(), SOURCE_SHA)

    def test_missing_key_is_refused(self) -> None:
        result = self.run_cli("--record", str(self.record), "--field", "absent")
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        self.assertIn("REFUSE:", result.stderr)

    def test_duplicate_key_is_refused(self) -> None:
        self.record.write_text(
            "~~~text\nstatus: accepted\nstatus: pending\n~~~\n", encoding="utf-8")
        result = self.run_cli("--record", str(self.record), "--field", "status")
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        self.assertIn("duplicate evidence field: status", result.stderr)

    def test_missing_file_cannot_be_read(self) -> None:
        result = self.run_cli(
            "--record", str(self.directory / "absent.md"), "--field", "status")
        self.assertEqual(result.returncode, 2, result.stdout + result.stderr)
        self.assertIn("cannot read", result.stderr)

    def test_non_utf8_record_cannot_be_read(self) -> None:
        # A decode error is a ValueError, so it must be caught explicitly or a
        # non-UTF-8 record escapes as a traceback instead of exit 2.
        self.record.write_bytes(b"\xff\xfe")
        result = self.run_cli("--record", str(self.record), "--field", "status")
        self.assertEqual(result.returncode, 2, result.stdout + result.stderr)
        self.assertIn("cannot read", result.stderr)

    def test_missing_record_argument_is_a_usage_error(self) -> None:
        result = self.run_cli("--field", "status")
        self.assertEqual(result.returncode, 2, result.stdout + result.stderr)


if __name__ == "__main__":
    unittest.main()
