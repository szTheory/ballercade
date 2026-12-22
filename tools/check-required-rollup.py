#!/usr/bin/env python3
"""Assert that every required lane ran and succeeded.

`toJSON(needs)` is the only runtime fact about which lanes ran. Comparing it to
the rollup's own `needs:` list is tautological, so the expected set lives in
ci/required-lanes.txt. This checker refuses a runtime set that differs in either
direction (a missing lane and an extra lane both fail) and any lane whose result
is not `success`, which covers skipped, cancelled and failed lanes alike.

Run: python3 -I tools/check-required-rollup.py [--expected PATH]

Exit 0: the runtime set equals the expected set and every lane succeeded.
Exit 1: refuse (a missing/extra lane, or a non-success result).
Exit 2: usage or unreadable input (NEEDS absent, empty or invalid JSON; an
        empty expected list).
"""

import argparse
import json
import os
import sys
from pathlib import Path

DEFAULT_EXPECTED = "ci/required-lanes.txt"


def fail(message: str, code: int = 1) -> "NoReturn":
    print(message, file=sys.stderr)
    raise SystemExit(code)


def load_expected(path: str) -> list[str]:
    try:
        text = Path(path).read_text(encoding="utf-8")
    except OSError as error:
        fail(f"cannot read the expected lane list {path}: {error}", 2)
    lanes = [
        line.strip()
        for line in text.splitlines()
        if line.strip() and not line.strip().startswith("#")
    ]
    if not lanes:
        fail(f"the expected lane list is empty: {path}", 2)
    return sorted(lanes)


def rollup_problems(needs: dict, expected: list[str]) -> list[str]:
    problems = []
    actual = sorted(needs)
    if actual != expected:
        problems.append(
            f"job set mismatch: expected {expected}, actual {actual}")
    bad = {
        name: entry.get("result")
        for name, entry in needs.items()
        if entry.get("result") != "success"
    }
    if bad:
        problems.append(f"non-success lane results: {bad}")
    return problems


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--expected", default=DEFAULT_EXPECTED)
    args = parser.parse_args()

    expected = load_expected(args.expected)
    raw = os.environ.get("NEEDS", "")
    if not raw.strip():
        fail("NEEDS is absent or empty; the rollup did not receive toJSON(needs).", 2)
    try:
        needs = json.loads(raw)
    except json.JSONDecodeError as error:
        fail(f"NEEDS is not valid JSON: {error}", 2)
    if not isinstance(needs, dict):
        fail("NEEDS is not a JSON object of job results.", 2)

    problems = rollup_problems(needs, expected)
    if problems:
        fail("REFUSE: " + "; ".join(problems))
    print(f"OK: {len(expected)} lanes succeeded")
    return 0


if __name__ == "__main__":
    sys.exit(main())
