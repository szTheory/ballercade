#!/usr/bin/env python3
"""Generator guards: pin values cannot break out of the generated header's
block comment, and generated C string literals cannot form trigraphs or carry
control characters.

Run: python3 -I tests/test_control_table_generator.py
"""

import hashlib
import importlib.util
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

    def inputs(self, *, license: str = "CC0-1.0", xml: bytes | None = None,
               source: str = "https://example.invalid/source") -> tuple[Path, Path, Path, Path]:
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
        return mame_path, pin, assignments, generated

    def run_with(self, actions: list[str], *, license: str = "CC0-1.0",
                 xml: bytes | None = None,
                 source: str = "https://example.invalid/source") -> subprocess.CompletedProcess:
        mame_path, pin, assignments, generated = self.inputs(
            license=license, xml=xml, source=source)
        return subprocess.run(
            [sys.executable, "-I", str(GENERATOR),
             "--mame", str(mame_path), "--pin", str(pin),
             "--assignments", str(assignments), "--generated", str(generated),
             *actions],
            capture_output=True, text=True,
        )

    def run_assigned(self, assignments_text: str, actions: list[str],
                     *, xml: bytes | None = None) -> subprocess.CompletedProcess:
        mame_path, pin, assignments, generated = self.inputs(xml=xml)
        assignments.write_text(assignments_text, encoding="utf-8", newline="\n")
        return subprocess.run(
            [sys.executable, "-I", str(GENERATOR),
             "--mame", str(mame_path), "--pin", str(pin),
             "--assignments", str(assignments), "--generated", str(generated),
             *actions],
            capture_output=True, text=True,
        )

    def run_generator(self, *, license: str = "CC0-1.0", xml: bytes | None = None,
                      source: str = "https://example.invalid/source") -> tuple[subprocess.CompletedProcess, Path]:
        output = self.directory / "out.inc"
        result = self.run_with(["--output", str(output)], license=license, xml=xml,
                               source=source)
        return result, output

    def doc(self, body: str | None = None) -> Path:
        begin = "<!-- BEGIN GENERATED CONTROL TABLE: tools/generate-control-table.py -->"
        end = "<!-- END GENERATED CONTROL TABLE -->"
        inner = begin + "\n" + end if body is None else body
        return self.write("control-profiles.md",
                          "# Control profiles\n\nIntro.\n\n" + inner + "\n\nTail.\n")

    def test_assignment_without_a_table_row_is_refused(self) -> None:
        # A supported entry whose rom size is outside 2/4/8 KiB never produces a
        # row. Accepting its assignment would silently drop the binding, so the
        # generator must refuse it instead.
        mame = mame_xml(size=7376)
        mame_path, pin, assignments, generated = self.inputs(xml=mame)
        assignments.write_text(
            "test-game\tdefault\tdata/controls/README.md\n",
            encoding="utf-8", newline="\n")
        result = subprocess.run(
            [sys.executable, "-I", str(GENERATOR),
             "--mame", str(mame_path), "--pin", str(pin),
             "--assignments", str(assignments), "--generated", str(generated),
             "--output", str(self.directory / "out.inc")],
            capture_output=True, text=True,
        )
        self.assertEqual(result.returncode, 1, result.stderr)
        self.assertIn("has no table row", result.stderr)

    def test_doc_action_requires_one_action(self) -> None:
        result = self.run_with([])
        self.assertEqual(result.returncode, 2, result.stderr)
        self.assertIn("required", result.stderr)

    def test_empty_doc_block_says_no_title_is_qualified(self) -> None:
        path = self.doc()
        result = self.run_with(["--doc", str(path)])
        self.assertEqual(result.returncode, 0, result.stderr)
        text = path.read_text(encoding="utf-8")
        self.assertIn("No title is qualified in this release.", text)
        self.assertIn("safe `default` preset", text)
        self.assertIn("resolves by identity (reason `identity`)", text)
        self.assertIn("falls back (reason `fallback`)", text)
        self.assertIn("| Title | Preset | Verification source |", text)
        self.assertEqual(text.count("<!-- BEGIN GENERATED CONTROL TABLE"), 1)
        self.assertEqual(text.count("<!-- END GENERATED CONTROL TABLE"), 1)
        # The generated block is idempotent and checks clean.
        self.assertEqual(self.run_with(["--check-doc", str(path)]).returncode, 0)

    def test_qualified_row_renders_through_render_doc(self) -> None:
        spec = importlib.util.spec_from_file_location("generate_control_table", GENERATOR)
        module = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(module)
        rows = [{
            "name": "qualified-game",
            "description": "Qualified | Game",
            "size": 2048,
            "sha1": SHA1,
            "cloneof": None,
            "preset": "default",
            "source": "observer:qualified_game",
            "provenance": "mame:bbbbbbbb:qualified-game;assign:default",
        }]
        text = module.render_doc(rows)
        self.assertIn("Qualified titles only.", text)
        self.assertNotIn("No title is qualified", text)
        self.assertIn(
            "| Qualified \\| Game | default | observer:qualified_game |", text)

    def test_assigned_default_row_is_qualified(self) -> None:
        # The safe default is a shipped preset; the rule is the assignment and
        # its source, not the preset id, so a default row with a source is
        # qualified.
        path = self.doc()
        result = self.run_assigned(
            "test-game\tdefault\tobserver:test_game\n", ["--doc", str(path)])
        self.assertEqual(result.returncode, 0, result.stderr)
        text = path.read_text(encoding="utf-8")
        self.assertIn("Qualified titles only.", text)
        self.assertIn("| Test Game | default | observer:test_game |", text)
        self.assertNotIn("No title is qualified", text)

    def test_unassigned_row_is_not_qualified(self) -> None:
        # The same title without an assignment still reaches the shipped table
        # but must not appear in the qualified list.
        output = self.directory / "out.inc"
        path = self.doc()
        result = self.run_assigned("", ["--output", str(output), "--doc", str(path)])
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("test-game", output.read_text(encoding="utf-8"))
        text = path.read_text(encoding="utf-8")
        self.assertIn("No title is qualified in this release.", text)
        self.assertNotIn("Test Game", text)

    def test_non_token_verification_source_is_refused(self) -> None:
        # Paths, bare filenames, drive-relative values and leading-dot forms all
        # publish something a reader cannot resolve to evidence.
        for source in ("data/controls/README.md", "docs\\notes.md",
                       "~/notes.md", "./observer.txt", "README.md",
                       "owner-notes.txt", "C:notes", "c:notes", ".hidden"):
            with self.subTest(source):
                result = self.run_assigned(
                    f"test-game\tdefault\t{source}\n",
                    ["--output", str(self.directory / "out.inc")])
                self.assertEqual(result.returncode, 1, result.stderr)
                self.assertIn("verification source must be a namespaced token",
                              result.stderr)

    def test_namespaced_verification_source_is_accepted(self) -> None:
        result = self.run_assigned(
            "test-game\tdefault\tobserver:wizard_qualified_on_default\n",
            ["--output", str(self.directory / "out.inc")])
        self.assertEqual(result.returncode, 0, result.stderr)

    def test_whitespace_only_verification_source_is_refused(self) -> None:
        result = self.run_assigned(
            "test-game\tdefault\t   \n",
            ["--output", str(self.directory / "out.inc")])
        self.assertEqual(result.returncode, 1, result.stderr)
        self.assertIn("empty verification source", result.stderr)

    def test_crlf_doc_checkout_is_not_stale(self) -> None:
        # A Windows checkout may carry CRLF; the generated block is LF. An
        # otherwise identical doc must not fail the check on that platform.
        path = self.doc()
        result = self.run_with(["--doc", str(path)])
        self.assertEqual(result.returncode, 0, result.stderr)
        path.write_bytes(path.read_bytes().replace(b"\n", b"\r\n"))
        result = self.run_with(["--check-doc", str(path)])
        self.assertEqual(result.returncode, 0, result.stderr)

    def test_stale_doc_block_is_refused(self) -> None:
        begin = "<!-- BEGIN GENERATED CONTROL TABLE: tools/generate-control-table.py -->"
        end = "<!-- END GENERATED CONTROL TABLE -->"
        stale = begin + "\n\nA hand edit that no longer matches the inputs.\n\n" + end
        path = self.doc(body=stale)
        result = self.run_with(["--check-doc", str(path)])
        self.assertEqual(result.returncode, 1, result.stderr)
        self.assertIn("stale", result.stderr)

    def test_missing_doc_sentinels_are_refused(self) -> None:
        path = self.write("control-profiles.md", "# Control profiles\n\nNo sentinels.\n")
        result = self.run_with(["--check-doc", str(path)])
        self.assertEqual(result.returncode, 1, result.stderr)
        self.assertIn("sentinels", result.stderr)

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
