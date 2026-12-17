#!/usr/bin/env python3
"""Validate a Ballercade reference claim record.

Usage: python3 -I tools/reference/check-claim.py [--repo DIR] RECORD

Exit 0 and one "valid:" line when the record is accepted, exit 1 and one
"check-claim: refused:" line when it is refused, exit 2 for usage or git errors.
The format is stated in docs/reference-evidence/README.md.
"""

import os
import re
import subprocess
import sys
from pathlib import Path

SCOPE = (
    "Reference-verified only: screen RAM, palette and port 0x08 value equal the "
    "pinned reference at the compared points of the named generated program."
)
EXCLUSIONS = "audio,retail-interrupt-timing,hardware"

HEX40 = re.compile(r"[0-9a-f]{40}")
HEX64 = re.compile(r"[0-9a-f]{64}")
KEYS = (
    ("format", re.compile(r"ballercade-claim-1")),
    ("source_sha", HEX40),
    ("source_state", re.compile(r"clean")),
    ("candidate_kind", re.compile(r"native-build|libretro-core")),
    ("candidate_sha256", HEX64),
    ("reference_name", re.compile(r"[A-Za-z0-9._-]{1,32}")),
    ("reference_commit", HEX40),
    ("program", re.compile(r"generated-[a-z0-9][a-z0-9_-]{0,53}|graphics-cart")),
    ("program_sha256", HEX64),
    ("frames", re.compile(r"[1-9][0-9]{0,5}")),
    ("alignment", re.compile(r"frame|marker:0x[0-9a-f]{4}")),
    ("result", re.compile(r"equal")),
    ("scope", re.compile(re.escape(SCOPE))),
    ("exclusions", re.compile(re.escape(EXCLUSIONS))),
)
REASONS = {
    "format": "format must be ballercade-claim-1",
    "source_sha": "source_sha must be 40 lowercase hex digits",
    "source_state": "source_state must be clean",
    "candidate_kind": "candidate_kind must be native-build or libretro-core",
    "candidate_sha256": "candidate_sha256 must be 64 lowercase hex digits",
    "reference_name": "reference_name must be 1 to 32 letters, digits, dot, underscore or hyphen",
    "reference_commit": "reference_commit must be 40 lowercase hex digits",
    "program": "program must be graphics-cart or generated- followed by a lowercase token of letters, digits, hyphen and underscore",
    "program_sha256": "program_sha256 must be 64 lowercase hex digits",
    "frames": "frames must be a positive integer of up to 6 digits without a leading zero",
    "alignment": "alignment must be frame or marker:0x followed by four lowercase hex digits",
    "result": "result must be equal",
    "scope": "scope is not the fixed sentence",
    "exclusions": "exclusions must be exactly " + EXCLUSIONS,
}
HARDWARE = re.compile(r"hardware[- ]verified", re.IGNORECASE)


class Refused(Exception):
    pass


class Failure(Exception):
    pass


def parse(record: Path) -> dict:
    data = record.read_bytes()
    if any(byte > 127 for byte in data):
        raise Refused("record is not ASCII")
    if b"\r" in data:
        raise Refused("record contains a carriage return")
    text = data.decode("ascii")
    if HARDWARE.search(text):
        raise Refused("record uses hardware-verified wording; the word is reference-verified")
    if not text.endswith("\n"):
        raise Refused("record must end with a single line feed")
    lines = text[:-1].split("\n")
    values = {}
    for number, line in enumerate(lines, 1):
        if number > len(KEYS):
            name = line.split("=", 1)[0]
            raise Refused(f"extra line {number} (key {name or 'blank'}); the record has exactly {len(KEYS)} lines")
        if line == "":
            raise Refused(f"line {number} is blank")
        key, separator, value = line.partition("=")
        name, pattern = KEYS[number - 1]
        if not separator or key != name:
            raise Refused(f"line {number} is not the key {name} in the fixed order")
        if not pattern.fullmatch(value):
            raise Refused(REASONS[name])
        values[name] = value
    if len(lines) < len(KEYS):
        raise Refused(f"missing key {KEYS[len(lines)][0]}; the record has exactly {len(KEYS)} lines")
    expected = f"{values['program']}-{values['source_sha'][:7]}.claim"
    if record.name != expected:
        raise Refused("file name must be <program>-<first 7 of source_sha>.claim")
    return values


def git(repo: str, *arguments: str) -> subprocess.CompletedProcess:
    environment = {k: v for k, v in os.environ.items() if not k.startswith("GIT_")}
    return subprocess.run(
        ["git", "-C", repo, *arguments], env=environment, capture_output=True, text=True,
    )


def currency(repo: str, sha: str) -> None:
    paths = ("src/machine", "include")
    probe = git(repo, "rev-parse", "--is-inside-work-tree")
    if probe.returncode != 0 or probe.stdout.strip() != "true":
        raise Failure("not a git work tree: " + repo)
    if git(repo, "cat-file", "-e", f"{sha}^{{commit}}").returncode != 0:
        raise Refused("source_sha is not a commit in the repository")
    ancestor = git(repo, "merge-base", "--is-ancestor", sha, "HEAD")
    if ancestor.returncode == 1:
        raise Refused("source_sha is not an ancestor of HEAD")
    if ancestor.returncode != 0:
        raise Failure("git merge-base failed: " + ancestor.stderr.strip())
    diff = git(repo, "diff", "--quiet", sha, "--", *paths)
    if diff.returncode == 1:
        raise Refused("stale: src/machine or include changed since source_sha")
    if diff.returncode != 0:
        raise Failure("git diff failed: " + diff.stderr.strip())
    untracked = git(repo, "ls-files", "--others", "--exclude-standard", "--", *paths)
    if untracked.returncode != 0:
        raise Failure("git ls-files failed: " + untracked.stderr.strip())
    if untracked.stdout.strip():
        raise Refused("stale: untracked files under src/machine or include")


def main(arguments: list) -> int:
    repo = None
    if len(arguments) == 3 and arguments[0] == "--repo":
        repo, arguments = arguments[1], arguments[2:]
    if len(arguments) != 1 or arguments[0].startswith("--"):
        print("usage: check-claim.py [--repo DIR] RECORD", file=sys.stderr)
        return 2
    record = Path(arguments[0])
    try:
        values = parse(record)
        if repo is not None:
            currency(repo, values["source_sha"])
    except Refused as error:
        print(f"check-claim: refused: {error}", file=sys.stderr)
        return 1
    except (Failure, OSError) as error:
        print(f"check-claim: error: {error}", file=sys.stderr)
        return 2
    if repo is None:
        print(f"valid: {record.name} (format only; currency not checked)")
    else:
        print(f"valid: {record.name} holds for the machine sources at {values['source_sha'][:7]}")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
