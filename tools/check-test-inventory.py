#!/usr/bin/env python3
"""Refuse a lane whose executed CTest set differs from its committed manifest.

The manifest records the exact sorted names a lane executed, so a test that is
silently dropped from ctest, or a registration that never runs, fails the lane
instead of passing. The evidence is the JUnit report ctest writes after
execution (`--output-junit`), never `ctest -N` / `--show-only=json-v1`, which
lists what would run rather than what did.

Run: python3 -I tools/check-test-inventory.py --lane {linux,windows} --junit PATH

Exit 0: every executed <testcase> name matches the lane manifest. Exit 1: the
executed set differs from the manifest (a dropped or unexpected test). Exit 2:
usage, an unreadable or malformed report, or an empty manifest.
"""

import argparse
import sys
import xml.etree.ElementTree as ElementTree
from pathlib import Path


def fail(message: str, code: int = 1) -> "NoReturn":
    print(message, file=sys.stderr)
    raise SystemExit(code)


def load_manifest(path: str) -> list[str]:
    text = Path(path).read_text(encoding="utf-8")
    names = []
    for line in text.splitlines():
        line = line.strip()
        if line and not line.startswith("#"):
            names.append(line)
    if not names:
        fail(f"test inventory manifest is empty: {path}", 2)
    return names


def executed_names(junit_path: str) -> list[str]:
    try:
        root = ElementTree.parse(junit_path).getroot()
    except (OSError, ElementTree.ParseError) as error:
        fail(f"cannot read the JUnit report {junit_path}: {error}", 2)
    names = []
    for element in root.iter("testcase"):
        # A skipped test (e.g. a SKIP_RETURN_CODE test, which ctest counts as
        # success and keeps the lane green) never executed its body, so it must
        # not satisfy the manifest. Refuse a nameless testcase rather than drop
        # it silently: either way the lane's executed set is not what it claims.
        if element.find("skipped") is not None or element.get("status") == "disabled":
            continue
        name = element.get("name")
        if name is None:
            fail(f"a <testcase> in {junit_path} has no name attribute", 2)
        names.append(name)
    return sorted(names)


def inventory_problems(executed: list[str], expected: list[str]) -> list[str]:
    problems = []
    if executed != sorted(expected):
        missing = sorted(set(expected) - set(executed))
        extra = sorted(set(executed) - set(expected))
        problems.append(
            f"expected {len(expected)} names, executed {len(executed)}; "
            f"not executed={missing} unexpected={extra}")
    return problems


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--lane", choices=("linux", "windows"), required=True)
    parser.add_argument("--junit", required=True)
    args = parser.parse_args()

    manifest = f"ci/test-inventory-{args.lane}.txt"
    expected = load_manifest(manifest)
    executed = executed_names(args.junit)
    problems = inventory_problems(executed, expected)
    if problems:
        fail(f"REFUSE: {args.lane} executed test set does not match {manifest}: "
             + "; ".join(problems))

    print(f"OK: {len(executed)} executed tests match the {args.lane} manifest")
    return 0


if __name__ == "__main__":
    sys.exit(main())
