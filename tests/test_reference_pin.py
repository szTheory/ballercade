#!/usr/bin/env python3
"""Reference-pin regression: the moved pin is byte-identical and the control
table's key/preset/SHA-1 mapping is unchanged.

The suite reads every repository input from the repository root, so it passes
when CTest runs it from the build directory. Both commits are read from files
at runtime; this file carries no 40-hex literal.

Run: python3 -I tests/test_reference_pin.py
"""

import hashlib
import importlib.util
import re
import subprocess
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
PIN = ROOT / "data/mame/PIN.txt"
MAME_XML = ROOT / "data/mame/astrocde.xml"
ASSIGNMENTS = ROOT / "data/controls/assignments.tsv"
GENERATED = ROOT / "data/controls/generated_fixtures.tsv"
TABLE = ROOT / "src/content/control_table.inc"
REGISTRY = ROOT / "tools/reference/references.tsv"
GENERATOR = ROOT / "tools/generate-control-table.py"
HARNESS = ROOT / "tools/run-reference-compare.sh"

# The generator renders one row across four lines. Each C string may carry the
# generator's escapes for backslash, quote and question mark.
ROW = re.compile(
    r"BALLERCADE_TABLE_ROW\((\d+)u, \"((?:[^\"\\]|\\.)*)\",\s*"
    r"\"((?:[^\"\\]|\\.)*)\", \"((?:[^\"\\]|\\.)*)\",\s*"
    r"\"((?:[^\"\\]|\\.)*)\", (NULL|\"(?:[^\"\\]|\\.)*\"),\s*"
    r"\"((?:[^\"\\]|\\.)*)\"\)"
)


def unescape(text: str) -> str:
    out = []
    index = 0
    while index < len(text):
        character = text[index]
        if character == "\\" and index + 1 < len(text):
            following = text[index + 1]
            if following in ("\\", '"', "?"):
                out.append(following)
                index += 2
                continue
        out.append(character)
        index += 1
    return "".join(out)


def pin_values(path: Path) -> dict:
    values = {}
    for line in path.read_text(encoding="utf-8").split("\n"):
        if line == "":
            continue
        key, separator, value = line.partition(": ")
        if separator:
            values[key] = value
    return values


def registry_rows(path: Path) -> list[tuple[str, str]]:
    rows = []
    for number, line in enumerate(path.read_text(encoding="utf-8").split("\n"), 1):
        if line == "" or number == 1:
            continue
        parts = line.split("\t")
        rows.append((parts[0], parts[1]))
    return rows


def table_rows(path: Path) -> dict[str, dict]:
    text = path.read_text(encoding="utf-8")
    rows = {}
    for match in ROW.finditer(text):
        clone_text = match.group(6)
        rows[unescape(match.group(3))] = {
            "size": int(match.group(1)),
            "sha1": match.group(2),
            "description": unescape(match.group(4)),
            "preset": unescape(match.group(5)),
            "cloneof": None if clone_text == "NULL" else unescape(clone_text[1:-1]),
            "provenance": unescape(match.group(7)),
        }
    return rows


class ReferencePinCase(unittest.TestCase):
    def setUp(self) -> None:
        self.pin = pin_values(PIN)
        self.commit = self.pin["mame_commit"]
        self.prefix = f"mame:{self.commit[:8]}:"
        self.table_text = TABLE.read_text(encoding="utf-8")
        self.rows = table_rows(TABLE)

    def generator(self):
        spec = importlib.util.spec_from_file_location("generate_control_table", GENERATOR)
        module = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(module)
        return module

    def expected_rows(self) -> list[dict]:
        module = self.generator()
        pin = module.parse_pin(PIN)
        names, mame_rows = module.parse_mame(MAME_XML, pin)
        assignments = module.parse_assignments(
            ASSIGNMENTS, names, {row["name"] for row in mame_rows})
        generated_rows = module.parse_generated(GENERATED)
        return module.build_rows(mame_rows, assignments, generated_rows, pin["mame_commit"])

    def test_xml_digest_and_byte_count_match_the_pin(self) -> None:
        data = MAME_XML.read_bytes()
        self.assertEqual(hashlib.sha256(data).hexdigest(), self.pin["mame_xml_sha256"])
        self.assertEqual(len(data), int(self.pin["mame_xml_bytes"]))

    def test_registry_first_row_names_the_pinned_commit(self) -> None:
        rows = registry_rows(REGISTRY)
        self.assertTrue(rows)
        name, commit = rows[0]
        self.assertEqual(commit, self.commit)
        self.assertEqual(name, f"mame-{self.commit[:7]}")

    def test_harness_default_reference_names_the_pinned_row(self) -> None:
        # The orchestrator's default is a literal in the script. On the next pin
        # move, updating the registry and the citations could leave it pointing
        # at the superseded row with no failing test; tie it to both sources.
        match = re.search(r"(?m)^default_reference=(\S+)$",
                          HARNESS.read_text(encoding="utf-8"))
        self.assertIsNotNone(match, "run-reference-compare.sh has no default_reference")
        rows = registry_rows(REGISTRY)
        self.assertTrue(rows, "the reference registry has no data row")
        self.assertEqual(match.group(1), rows[0][0])
        self.assertEqual(match.group(1), f"mame-{self.commit[:7]}")

    def test_every_mame_row_carries_the_pin_prefix(self) -> None:
        mame_rows = [row for row in self.rows.values()
                     if row["provenance"].startswith("mame:")]
        self.assertTrue(mame_rows)
        for row in mame_rows:
            self.assertTrue(row["provenance"].startswith(self.prefix),
                            f"{row['provenance']!r} lacks {self.prefix!r}")
            self.assertIn(";assign:", row["provenance"])

    def test_header_comment_names_the_pin(self) -> None:
        header = self.table_text.split("*/", 1)[0]
        self.assertIn(f"mame_commit: {self.commit}", header)

    def test_mapping_and_provenance_match_an_independent_derivation(self) -> None:
        expected = self.expected_rows()
        self.assertEqual(set(self.rows), {row["name"] for row in expected})
        for row in expected:
            checked = self.rows[row["name"]]
            self.assertEqual(checked["size"], row["size"], row["name"])
            self.assertEqual(checked["sha1"], row["sha1"], row["name"])
            self.assertEqual(checked["description"], row["description"], row["name"])
            self.assertEqual(checked["preset"], row["preset"], row["name"])
            self.assertEqual(checked["cloneof"], row["cloneof"], row["name"])
            self.assertEqual(checked["provenance"], row["provenance"], row["name"])


class PinCitations(unittest.TestCase):
    """Every tracked pin citation names the current commit, and the superseded
    commit survives only where it is deliberate. Both commits are read from the
    pin and the registry, so this file carries no 40-hex literal."""

    def setUp(self) -> None:
        self.new = pin_values(PIN)["mame_commit"]
        self.old = dict(registry_rows(REGISTRY))["mame-148ff81"]

    def citing_files(self, commit: str) -> set[str]:
        result = subprocess.run(
            ["git", "-C", str(ROOT), "grep", "-l", "-e", commit],
            capture_output=True, text=True, check=False)
        self.assertIn(result.returncode, (0, 1), result.stderr)
        return {line for line in result.stdout.splitlines() if line}

    def test_superseded_commit_appears_only_in_the_allow_list(self) -> None:
        allowed = {
            "tools/reference/references.tsv",
            "docs/reference-oracle-spike.md",
            # The old record may already be deleted by plan 22-06 in the same
            # wave, so its presence is permitted and its absence is not a
            # failure.
            "docs/reference-evidence/generated-magic-04-2439e80.claim",
        }
        self.assertEqual(self.citing_files(self.old) - allowed, set())

    def test_new_commit_covers_every_citing_file(self) -> None:
        required = {
            "data/mame/PIN.txt",
            "src/content/control_table.inc",
            "THIRD-PARTY-NOTICES.md",
            "docs/stock-home.md",
            "docs/reference-oracle-spike.md",
            "tools/reference/README.md",
            "tools/reference/references.tsv",
        }
        # Claim records are written by plan 22-06 in the same wave, so they are
        # not required here.
        self.assertEqual(required - self.citing_files(self.new), set())


if __name__ == "__main__":
    unittest.main()
