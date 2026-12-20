#!/usr/bin/env python3
"""Validate a Ballercade reference claim record.

Usage: python3 -I tools/reference/check-claim.py
       [--repo DIR] [--candidate FILE] [--program FILE] [--artifacts DIR] RECORD

Exit 0 and one "valid:" line when the record is accepted, exit 1 and one
"check-claim: refused:" line when it is refused, exit 2 for usage or git errors.
The format is stated in docs/reference-evidence/README.md.
"""

import hashlib
import os
import re
import subprocess
import sys
from pathlib import Path

SCOPE = (
    "Reference-verified only: screen RAM, palette and port 0x08 value equal the "
    "pinned reference at the compared points of the named generated program."
)
INTERRUPT_SCOPE = (
    "Reference-verified only: the interrupt counter at screen address 0x4003 and "
    "the screen RAM and palette equal the pinned reference at the compared points "
    "of the shared graphics cart."
)
SCOPES = {"magic-corpus": SCOPE, "interrupt-comparison": INTERRUPT_SCOPE}
# Alias kept for the README constants test until plan 22-05 rewrites the README.
SCOPE = SCOPES["magic-corpus"]
EXCLUSIONS = "audio,retail-interrupt-timing,hardware"

HEX40 = re.compile(r"[0-9a-f]{40}")
HEX64 = re.compile(r"[0-9a-f]{64}")
NAME = re.compile(r"[A-Za-z0-9._-]{1,32}")
KEYS = (
    ("format", re.compile(r"ballercade-claim-2")),
    ("claim_kind", re.compile(r"magic-corpus|interrupt-comparison")),
    ("source_sha", HEX40),
    ("source_state", re.compile(r"clean")),
    ("candidate_kind", re.compile(r"native-build|libretro-core")),
    ("candidate_sha256", HEX64),
    ("reference_name", NAME),
    ("reference_commit", HEX40),
    ("program", re.compile(r"generated-[a-z0-9][a-z0-9_-]{0,53}|graphics-cart")),
    ("program_sha256", HEX64),
    ("frames", re.compile(r"[1-9][0-9]{0,5}")),
    ("alignment", re.compile(r"frame|marker:0x[0-9a-f]{4}")),
    ("result", re.compile(r"equal")),
    ("scope", None),
    ("exclusions", re.compile(re.escape(EXCLUSIONS))),
)
REASONS = {
    "format": "format must be ballercade-claim-2",
    "claim_kind": "claim_kind must be magic-corpus or interrupt-comparison",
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
    "scope": "scope is not the fixed sentence for the record's claim_kind",
    "exclusions": "exclusions must be exactly " + EXCLUSIONS,
}
HARDWARE = re.compile(r"hardware[- ]verified", re.IGNORECASE)
REGISTRY = Path(__file__).resolve().parent / "references.tsv"
REGISTRY_HEADER = "name\tcommit\tdelivers\tlimits"


class Refused(Exception):
    pass


class Failure(Exception):
    pass


def registry() -> dict:
    """Read the reference registry beside this validator.

    A missing or unreadable file is a Failure (exit 2); a malformed registry is a
    Refused (exit 1), so a broken registry can never read as a clean validation.
    """
    try:
        data = REGISTRY.read_bytes()
    except OSError as error:
        raise Failure(f"cannot read the reference registry: {error}")
    if any(byte > 127 for byte in data):
        raise Refused("reference registry is not ASCII")
    if b"\r" in data:
        raise Refused("reference registry contains a carriage return")
    text = data.decode("ascii")
    if not text.endswith("\n"):
        raise Refused("reference registry must end with a single line feed")
    lines = text[:-1].split("\n")
    if not lines or lines[0] != REGISTRY_HEADER:
        raise Refused("reference registry must start with the header row name, commit, delivers, limits")
    rows = {}
    for number, line in enumerate(lines[1:], 2):
        if line == "":
            raise Refused(f"reference registry line {number} is blank")
        parts = line.split("\t")
        if len(parts) != 4:
            raise Refused(f"reference registry line {number} does not have four tab-separated columns")
        name, commit, delivers, limits = parts
        if not NAME.fullmatch(name):
            raise Refused(
                f"reference registry line {number} name is not 1 to 32 letters, digits, dot, underscore or hyphen"
            )
        if name in rows:
            raise Refused(f"reference registry line {number} repeats the name {name}")
        if not HEX40.fullmatch(commit):
            raise Refused(f"reference registry line {number} commit is not 40 lowercase hex digits")
        if not delivers or not limits:
            raise Refused(f"reference registry line {number} is missing delivers or limits text")
        rows[name] = commit
    if not rows:
        raise Refused("reference registry has no data rows")
    return rows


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
        if name == "scope":
            sentence = SCOPES.get(values.get("claim_kind"))
            if sentence is None:
                raise Refused(REASONS["claim_kind"])
            if not re.fullmatch(re.escape(sentence), value):
                raise Refused(REASONS["scope"])
        elif not pattern.fullmatch(value):
            raise Refused(REASONS[name])
        values[name] = value
    if len(lines) < len(KEYS):
        raise Refused(f"missing key {KEYS[len(lines)][0]}; the record has exactly {len(KEYS)} lines")
    # The scope sentence is selected by claim_kind, so the kind and the program
    # must agree with the pairing docs/reference-evidence/README.md states.
    if values["claim_kind"] == "interrupt-comparison" and values["program"] != "graphics-cart":
        raise Refused("interrupt-comparison must name the shared graphics-cart")
    if values["claim_kind"] == "magic-corpus" and not values["program"].startswith("generated-"):
        raise Refused("magic-corpus must name a generated program")
    expected = f"{values['program']}-{values['source_sha'][:7]}.claim"
    if record.name != expected:
        raise Refused("file name must be <program>-<first 7 of source_sha>.claim")
    rows = registry()
    if values["reference_name"] not in rows:
        raise Refused("reference_name is not a declared reference")
    if values["reference_commit"] != rows[values["reference_name"]]:
        raise Refused("reference_commit does not match the declared reference")
    return values


def verify_artifact(path: Path, expected: str, field: str) -> None:
    try:
        data = path.read_bytes()
    except OSError as error:
        raise Refused(f"{field} artifact is missing or unreadable: {error}")
    if hashlib.sha256(data).hexdigest() != expected:
        raise Refused(f"{field} does not match the supplied artifact")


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


USAGE = (
    "usage: check-claim.py [--repo DIR] [--candidate FILE] [--program FILE] "
    "[--artifacts DIR] RECORD"
)


def main(arguments: list) -> int:
    repo = candidate = program = artifacts = None
    record = None
    index = 0
    while index < len(arguments):
        argument = arguments[index]
        if argument in ("--repo", "--candidate", "--program", "--artifacts"):
            if index + 1 >= len(arguments):
                print(USAGE, file=sys.stderr)
                return 2
            value = arguments[index + 1]
            if argument == "--repo":
                repo = value
            elif argument == "--candidate":
                candidate = value
            elif argument == "--program":
                program = value
            else:
                artifacts = value
            index += 2
        elif argument.startswith("--"):
            print(USAGE, file=sys.stderr)
            return 2
        else:
            if record is not None:
                print(USAGE, file=sys.stderr)
                return 2
            record = Path(argument)
            index += 1
    if record is None:
        print(USAGE, file=sys.stderr)
        return 2
    if artifacts is not None and (candidate is not None or program is not None):
        print(
            "check-claim: refused: --artifacts cannot be combined with --candidate or --program",
            file=sys.stderr,
        )
        return 1
    if artifacts is not None:
        candidate = str(Path(artifacts) / "candidate")
        program = str(Path(artifacts) / "program")
    try:
        values = parse(record)
        if candidate is not None:
            verify_artifact(Path(candidate), values["candidate_sha256"], "candidate_sha256")
        if program is not None:
            verify_artifact(Path(program), values["program_sha256"], "program_sha256")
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
