#!/usr/bin/env python3
"""Generate src/content/control_table.inc from the pinned CC0 MAME list.

The generator verifies the pinned XML by SHA-256 and byte count, parses it with
the standard library, joins the hand-authored assignment file, appends the
rights-cleared generated fixture rows, and renders deterministic LF-only C data.
"""

import argparse
import hashlib
import re
import sys
import xml.etree.ElementTree as ET
from pathlib import Path

TABLE_VERSION = 1
ACCEPTED_SIZES = (2048, 4096, 8192)
PRESETS = ("default",)
MAME_XML_PATH = "data/mame/astrocde.xml"
ASSIGNMENTS_PATH = "data/controls/assignments.tsv"
GENERATED_PATH = "data/controls/generated_fixtures.tsv"
HEX_DIGITS = frozenset("0123456789abcdef")
KNOWN_LICENSES = frozenset({"CC0-1.0"})
# A verification source is a namespaced token, never a path or bare filename.
# The namespace is at least two lowercase characters so a drive-relative value
# such as "C:notes" (or "c:notes" on a case-insensitive host) cannot qualify.
SOURCE_TOKEN = re.compile(r"^[a-z][a-z0-9-]+:[a-z0-9][a-z0-9._-]*$")
DOC_BEGIN = "<!-- BEGIN GENERATED CONTROL TABLE: tools/generate-control-table.py -->"
DOC_END = "<!-- END GENERATED CONTROL TABLE -->"


class GeneratorError(Exception):
    pass


def fail(message: str) -> None:
    raise GeneratorError(message)


def read_bytes(path: Path, label: str) -> bytes:
    try:
        return path.read_bytes()
    except OSError as error:
        fail(f"cannot read {label} {path}: {error}")
    raise AssertionError("unreachable")


def reject_cr(data: bytes, label: str) -> None:
    if b"\r" in data:
        fail(f"{label} contains a carriage return; store it with LF line endings")


def reject_control(text: str, label: str) -> None:
    for char in text:
        code = ord(char)
        if (code < 0x20 and char != "\t") or code == 0x7F:
            fail(f"{label} contains a control character")


def is_sha1(value: str) -> bool:
    return len(value) == 40 and all(char in HEX_DIGITS for char in value)


def parse_pin(path: Path) -> dict:
    data = read_bytes(path, "pin file")
    reject_cr(data, "pin file")
    values = {}
    for number, line in enumerate(data.decode("utf-8").split("\n"), 1):
        if line == "":
            continue
        key, separator, value = line.partition(": ")
        if separator == "" or key == "" or value == "":
            fail(f"{path}:{number}: expected 'key: value'")
        values[key] = value
    for key in ("mame_commit", "mame_xml_sha256", "mame_xml_bytes", "license", "source"):
        if not values.get(key):
            fail(f"{path}: missing {key}")
    if not values["mame_xml_bytes"].isdigit():
        fail(f"{path}: mame_xml_bytes is not numeric")
    if not is_sha1(values["mame_commit"]):
        fail(f"{path}: mame_commit is not 40 lowercase hex")
    if len(values["mame_xml_sha256"]) != 64 or not all(
        char in HEX_DIGITS for char in values["mame_xml_sha256"]
    ):
        fail(f"{path}: mame_xml_sha256 is not 64 lowercase hex")
    # Pin values are interpolated into the generated header's block comment.
    # A comment terminator would end the comment and inject C tokens, so every
    # value must be comment-safe before it is rendered.
    for key, value in values.items():
        reject_control(value, f"{path}: {key}")
        if "*/" in value:
            fail(f"{path}: {key} contains a C comment terminator")
    if values["license"] not in KNOWN_LICENSES:
        fail(f"{path}: license {values['license']!r} is not one of {sorted(KNOWN_LICENSES)}")
    return values


def parse_mame(path: Path, pin: dict) -> tuple[set[str], list[dict]]:
    data = read_bytes(path, "MAME software list")
    actual = hashlib.sha256(data).hexdigest()
    if actual != pin["mame_xml_sha256"]:
        fail(f"MAME XML SHA-256 mismatch: {actual} != {pin['mame_xml_sha256']}")
    if len(data) != int(pin["mame_xml_bytes"]):
        fail(f"MAME XML byte count mismatch: {len(data)} != {pin['mame_xml_bytes']}")
    reject_cr(data, "MAME XML")
    try:
        root = ET.fromstring(data)
    except ET.ParseError as error:
        fail(f"MAME XML parse failed: {error}")

    names: set[str] = set()
    rows = []
    for software in root.findall("software"):
        name = software.get("name")
        if not name:
            fail("MAME XML has a software entry without a name")
        reject_control(name, "MAME XML software name")
        if name in names:
            fail(f"MAME XML has a duplicate name: {name}")
        names.add(name)
        if software.get("supported") == "no":
            continue
        roms = software.findall("part/dataarea/rom")
        if len(roms) != 1:
            fail(f"{name}: expected exactly one rom, found {len(roms)}")
        rom = roms[0]
        if rom.get("status") is not None:
            fail(f"{name}: supported entry has rom status={rom.get('status')}")
        size_text = rom.get("size")
        sha1 = (rom.get("sha1") or "").lower()
        if size_text is None or not size_text.isdigit():
            fail(f"{name}: rom has no numeric size")
        if not is_sha1(sha1):
            fail(f"{name}: rom sha1 is not 40 lowercase hex")
        size = int(size_text)
        if size not in ACCEPTED_SIZES:
            continue
        description = software.findtext("description")
        if description is None or not description.strip():
            fail(f"{name}: missing description")
        reject_control(description, f"{name} description")
        cloneof = software.get("cloneof")
        if cloneof is not None:
            reject_control(cloneof, f"{name} cloneof")
        rows.append({
            "name": name,
            "size": size,
            "sha1": sha1,
            "description": description,
            "cloneof": cloneof,
        })
    return names, rows


def parse_assignments(path: Path, mame_names: set[str],
                      row_names: set[str]) -> dict[str, tuple[str, str]]:
    data = read_bytes(path, "assignment file")
    reject_cr(data, "assignment file")
    assignments: dict[str, tuple[str, str]] = {}
    for number, line in enumerate(data.decode("utf-8").split("\n"), 1):
        if line == "" or line.startswith("#"):
            continue
        parts = line.split("\t")
        if len(parts) != 3:
            fail(f"{path}:{number}: expected three tab-separated columns")
        name, preset, source = parts
        reject_control(line, f"{path}:{number}")
        if name not in mame_names:
            fail(f"{path}:{number}: unknown MAME name {name}")
        # A supported entry whose rom size is outside 2/4/8 KiB never produces a
        # row, so its assignment would be silently dropped. Refuse it instead:
        # a binding that cannot be emitted is a stale assignment, not a no-op.
        if name not in row_names:
            fail(f"{path}:{number}: {name} has no table row "
                 "(its rom size is outside the accepted 2/4/8 KiB set)")
        if name in assignments:
            fail(f"{path}:{number}: duplicate assignment for {name}")
        if preset not in PRESETS:
            fail(f"{path}:{number}: unknown preset {preset}")
        # The source names where the binding was verified and ships publicly, so
        # it must be a namespaced token, never a path or bare filename. Checked
        # after the row and duplicate checks so a stale assignment still reports
        # the more specific error.
        if not source.strip():
            fail(f"{path}:{number}: empty verification source")
        if SOURCE_TOKEN.fullmatch(source) is None:
            fail(f"{path}:{number}: verification source must be a namespaced token "
                 "(namespace:identifier), never a path")
        assignments[name] = (preset, source)
    return assignments


def parse_generated(path: Path) -> list[dict]:
    data = read_bytes(path, "generated fixture file")
    reject_cr(data, "generated fixture file")
    rows = []
    seen: set[str] = set()
    for number, line in enumerate(data.decode("utf-8").split("\n"), 1):
        if line == "" or line.startswith("#"):
            continue
        parts = line.split("\t")
        if len(parts) != 5:
            fail(f"{path}:{number}: expected five tab-separated columns")
        name, size_text, sha1, preset, provenance = parts
        reject_control(line, f"{path}:{number}")
        if not name:
            fail(f"{path}:{number}: empty name")
        if name in seen:
            fail(f"{path}:{number}: duplicate generated name {name}")
        seen.add(name)
        if not size_text.isdigit():
            fail(f"{path}:{number}: size is not numeric")
        size = int(size_text)
        if size not in ACCEPTED_SIZES:
            fail(f"{path}:{number}: size {size} is outside the accepted set")
        if not is_sha1(sha1):
            fail(f"{path}:{number}: sha1 is not 40 lowercase hex")
        if preset not in PRESETS:
            fail(f"{path}:{number}: unknown preset {preset}")
        if not provenance.startswith("generated:"):
            fail(f"{path}:{number}: provenance must start with 'generated:'")
        rows.append({
            "name": name,
            "size": size,
            "sha1": sha1,
            "description": name,
            "cloneof": None,
            "preset": preset,
            "provenance": provenance,
        })
    return rows


def build_rows(mame_rows: list[dict], assignments: dict[str, tuple[str, str]],
               generated_rows: list[dict], commit: str) -> list[dict]:
    prefix = commit[:8]
    rows = []
    for row in mame_rows:
        assigned = assignments.get(row["name"])
        preset = assigned[0] if assigned is not None else "default"
        suffix = preset if assigned is not None else "none"
        rows.append({
            **row,
            "preset": preset,
            "source": assigned[1] if assigned is not None else None,
            "provenance": f"mame:{prefix}:{row['name']};assign:{suffix}",
        })
    rows.extend(generated_rows)

    names: set[str] = set()
    keys: set[tuple[int, str]] = set()
    for row in rows:
        if row["name"] in names:
            fail(f"duplicate row name: {row['name']}")
        names.add(row["name"])
        key = (row["size"], row["sha1"])
        if key in keys:
            fail(f"duplicate (size, sha1) for {row['name']}")
        keys.add(key)

    rows.sort(key=lambda row: row["name"])
    return rows


def c_string(value: str) -> str:
    out = ['"']
    for char in value:
        if char == "\\":
            out.append("\\\\")
        elif char == '"':
            out.append('\\"')
        elif char == "?":
            # C17 compilers still form trigraphs, so an unescaped ??/ can
            # become a backslash and escape the closing quote.
            out.append("\\?")
        else:
            out.append(char)
    out.append('"')
    return "".join(out)


def comment_value(value: str) -> str:
    """Neutralize a comment terminator even if a caller bypasses parse_pin."""
    return value.replace("*/", "* /")


def render(rows: list[dict], pin: dict, assignments_sha256: str,
           generated_sha256: str) -> str:
    lines = [
        "/* Generated by tools/generate-control-table.py. Do not edit by hand.",
        f" * table_version: {TABLE_VERSION}",
        f" * mame_commit: {comment_value(pin['mame_commit'])}",
        f" * mame_xml: {MAME_XML_PATH}",
        f" * mame_xml_sha256: {comment_value(pin['mame_xml_sha256'])}",
        f" * license: {comment_value(pin['license'])}",
        f" * assignments: {ASSIGNMENTS_PATH}",
        f" * assignments_sha256: {assignments_sha256}",
        f" * generated_fixtures: {GENERATED_PATH}",
        f" * generated_fixtures_sha256: {generated_sha256}",
        f" * rows: {len(rows)}",
        " */",
    ]
    for row in rows:
        clone = "NULL" if row["cloneof"] is None else c_string(row["cloneof"])
        lines.append(
            f"BALLERCADE_TABLE_ROW({row['size']}u, {c_string(row['sha1'])},\n"
            f"                     {c_string(row['name'])}, {c_string(row['description'])},\n"
            f"                     {c_string(row['preset'])}, {clone},\n"
            f"                     {c_string(row['provenance'])})"
        )
    return "\n".join(lines) + "\n"


def doc_cell(value: str) -> str:
    """Keep one Markdown table cell on one line and literal."""
    return (value.replace("\\", "\\\\").replace("|", "\\|")
            .replace("\r", " ").replace("\n", " "))


def render_doc(rows: list[dict]) -> str:
    """Render the per-title table from the same rows as the shipped table.

    A title is qualified only when it has an assignment with a non-empty,
    namespaced verification source. Every other title resolves to the safe
    default: a title with a shipped table row resolves by identity, and only a
    cart with no table row, map entry or option falls back.
    """
    qualified = [row for row in rows if row.get("source")]
    lines = [
        DOC_BEGIN,
        "",
        "_Generated by tools/generate-control-table.py from the same pinned MAME "
        "list, assignment file and generated fixtures as the shipped table. Do "
        "not edit by hand._",
        "",
    ]
    resolution = ("a title with a shipped table row resolves by identity "
                  "(reason `identity`), and only a cart with no table row, map "
                  "entry or option falls back (reason `fallback`)")
    if qualified:
        lines.append("Qualified titles only. Every other title resolves to the "
                     f"safe `default` preset: {resolution}.")
    else:
        lines.append("No title is qualified in this release. Every title resolves "
                     f"to the safe `default` preset: {resolution}.")
    lines.append("")
    lines.append("| Title | Preset | Verification source |")
    lines.append("| --- | --- | --- |")
    for row in qualified:
        lines.append(f"| {doc_cell(row['description'])} | {doc_cell(row['preset'])} "
                     f"| {doc_cell(row['source'])} |")
    lines.append(DOC_END)
    return "\n".join(lines) + "\n"


def replace_doc_block(text: str, block: str) -> str:
    lines = text.split("\n")
    begin = None
    end = None
    for index, line in enumerate(lines):
        stripped = line.strip()
        if begin is None and stripped == DOC_BEGIN:
            begin = index
        elif begin is not None and stripped == DOC_END:
            end = index
            break
    if begin is None or end is None:
        fail("control profile doc is missing the generated table sentinels")
    replacement = block.rstrip("\n").split("\n")
    return "\n".join(lines[:begin] + replacement + lines[end + 1:])


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--mame", type=Path, required=True, help="pinned MAME software list")
    parser.add_argument("--pin", type=Path, required=True, help="pin record for the XML")
    parser.add_argument("--assignments", type=Path, required=True, help="assignment TSV")
    parser.add_argument("--generated", type=Path, required=True, help="generated fixture TSV")
    output = parser.add_mutually_exclusive_group()
    output.add_argument("--check", type=Path, help="compare against this checked-in table")
    output.add_argument("--output", type=Path, help="write the table here")
    doc = parser.add_mutually_exclusive_group()
    doc.add_argument("--doc", type=Path,
                     help="write the generated table block into this doc")
    doc.add_argument("--check-doc", type=Path,
                     help="verify the generated table block in this doc")
    args = parser.parse_args(argv)

    if (args.check is None and args.output is None and
            args.doc is None and args.check_doc is None):
        print("generate-control-table: one of --check, --output, --doc or "
              "--check-doc is required", file=sys.stderr)
        return 2

    try:
        pin = parse_pin(args.pin)
        mame_names, mame_rows = parse_mame(args.mame, pin)
        assignments = parse_assignments(
            args.assignments, mame_names, {row["name"] for row in mame_rows})
        generated_rows = parse_generated(args.generated)
        rows = build_rows(mame_rows, assignments, generated_rows, pin["mame_commit"])
        if args.check is not None or args.output is not None:
            assignments_sha256 = hashlib.sha256(
                read_bytes(args.assignments, "assignment file")).hexdigest()
            generated_sha256 = hashlib.sha256(
                read_bytes(args.generated, "generated fixture file")).hexdigest()
            rendered = render(rows, pin, assignments_sha256, generated_sha256).encode("utf-8")
            if args.check is not None:
                existing = read_bytes(args.check, "checked-in table")
                if existing != rendered:
                    fail(f"checked-in table {args.check} is stale; regenerate it")
            else:
                try:
                    args.output.write_bytes(rendered)
                except OSError as error:
                    fail(f"cannot write {args.output}: {error}")
        if args.doc is not None or args.check_doc is not None:
            block = render_doc(rows)
            path = args.check_doc if args.check_doc is not None else args.doc
            existing_text = read_bytes(path, "control profile doc").decode("utf-8")
            # A Windows checkout may carry CRLF; the generated block is LF, so
            # normalize BOTH sides before comparing rather than calling an
            # identical doc stale on one platform only.
            normalized = existing_text.replace("\r\n", "\n")
            expected = replace_doc_block(normalized, block)
            if args.check_doc is not None:
                if normalized != expected:
                    fail(f"generated control table in {path} is stale; regenerate it")
            else:
                try:
                    path.write_bytes(expected.encode("utf-8"))
                except OSError as error:
                    fail(f"cannot write {path}: {error}")
    except GeneratorError as error:
        print(f"generate-control-table: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
