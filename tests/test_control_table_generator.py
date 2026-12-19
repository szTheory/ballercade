#!/usr/bin/env python3
"""Generator guards: pin values cannot break out of the generated header's
block comment, and generated C string literals cannot form trigraphs or carry
control characters.

Run: python3 -I tests/test_control_table_generator.py
"""

import hashlib
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
GENERATOR = ROOT / "tools/generate-control-table.py"
SHA1 = "a" * 40
COMMIT = "b" * 40


def xml_text(value: str) -> str:
    return value.replace("&", "&amp;").replace("<", "&lt;").replace(">", "&gt;")


def xml_attr(value: str) -> str:
    return (xml_text(value).replace('"', "&quot;")
            .replace("\n", "&#10;").replace("\r", "&#13;").replace("\t", "&#9;"))


def mame_xml(*, name: str = "test-game", description: str = "Test Game",
             cloneof: str | None = None, size: int = 2048) -> bytes:
    clone = "" if cloneof is None else f' cloneof="{xml_attr(cloneof)}"'
    return (
        '<?xml version="1.0"?>\n'
        '<softwarelist name="astrocde">\n'
        f'  <software name="{xml_attr(name)}" supported="yes"{clone}>\n'
        f'    <description>{xml_text(description)}</description>\n'
        '    <part><dataarea>\n'
        f'      <rom name="{xml_attr(name)}" size="{size}" sha1="{SHA1}"/>\n'
        '    </dataarea></part>\n'
        '  </software>\n'
        '</softwarelist>\n'
    ).encode("utf-8")


class GeneratorCase(unittest.TestCase):
    def setUp(self) -> None:
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.directory = Path(temporary.name)

    def write(self, name: str, data: bytes | str) -> Path:
        path = self.directory / name
        path.write_bytes(data if isinstance(data, bytes) else data.encode("utf-8"))
        return path

    def run_generator(self, *, license: str = "CC0-1.0", xml: bytes | None = None,
                      source: str = "https://example.invalid/source") -> tuple[subprocess.CompletedProcess, Path]:
        mame = mame_xml() if xml is None else xml
        pin = self.write(
            "PIN.txt",
            f"mame_commit: {COMMIT}\n"
            f"mame_xml_sha256: {hashlib.sha256(mame).hexdigest()}\n"
            f"mame_xml_bytes: {len(mame)}\n"
            f"license: {license}\n"
            f"source: {source}\n",
        )
        mame_path = self.write("astrocde.xml", mame)
        assignments = self.write("assignments.tsv", "")
        generated = self.write("generated_fixtures.tsv", "")
        output = self.directory / "out.inc"
        result = subprocess.run(
            [sys.executable, "-I", str(GENERATOR),
             "--mame", str(mame_path), "--pin", str(pin),
             "--assignments", str(assignments), "--generated", str(generated),
             "--output", str(output)],
            capture_output=True, text=True,
        )
        return result, output

    def test_valid_pin_renders_the_row(self) -> None:
        result, output = self.run_generator()
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("BALLERCADE_TABLE_ROW", output.read_text(encoding="utf-8"))

    def test_comment_terminator_in_license_is_refused(self) -> None:
        injected = 'CC0-1.0 */ BALLERCADE_TABLE_ROW(2048u, "deadbeef", "x", "y", "default", NULL, "p") /*'
        result, output = self.run_generator(license=injected)
        self.assertEqual(result.returncode, 1, result.stderr)
        self.assertIn("comment terminator", result.stderr)
        self.assertFalse(output.exists())

    def test_unknown_license_is_refused(self) -> None:
        result, output = self.run_generator(license="Proprietary-1.0")
        self.assertEqual(result.returncode, 1, result.stderr)
        self.assertIn("license", result.stderr)
        self.assertFalse(output.exists())

    def test_comment_terminator_in_another_pin_value_is_refused(self) -> None:
        result, output = self.run_generator(source="https://example.invalid/*/")
        self.assertEqual(result.returncode, 1, result.stderr)
        self.assertIn("comment terminator", result.stderr)
        self.assertFalse(output.exists())

    def test_trigraph_in_a_generated_string_is_escaped(self) -> None:
        result, output = self.run_generator(xml=mame_xml(description="Bad ??/ trigraph"))
        self.assertEqual(result.returncode, 0, result.stderr)
        text = output.read_text(encoding="utf-8")
        self.assertNotIn("??/", text)
        self.assertIn("\\?\\?/", text)

    def test_control_character_in_a_name_is_refused(self) -> None:
        result, output = self.run_generator(xml=mame_xml(name="bad\nname"))
        self.assertEqual(result.returncode, 1, result.stderr)
        self.assertIn("control character", result.stderr)
        self.assertFalse(output.exists())

    def test_control_character_in_cloneof_is_refused(self) -> None:
        result, output = self.run_generator(xml=mame_xml(cloneof="bad\nclone"))
        self.assertEqual(result.returncode, 1, result.stderr)
        self.assertIn("control character", result.stderr)
        self.assertFalse(output.exists())


if __name__ == "__main__":
    unittest.main()
