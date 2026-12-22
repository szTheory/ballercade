#!/usr/bin/env python3
"""Parse the single ~~~text field block of a release evidence record.

The release workflow, tools/check-release-inputs.py, the pre-tag preflight and
the closeout test all read the same evidence bytes. They share this one strict
parser so they cannot disagree on the same input: the fence must sit at column
0, every non-blank line must be `key: value` with exactly one space after the
colon, duplicate keys are refused, and a value keeps its trailing spaces. A
record that is malformed in any of those ways is refused rather than read
leniently. A whitespace-only value is treated as missing.

Run: python3 -I tools/release_record.py --record PATH --field KEY

Exit 0: the key exists and is non-empty.
Exit 1: refuse (no field block, an unclosed block, a malformed line, a
        duplicate key, or the key is missing or empty).
Exit 2: usage or an unreadable record (a missing file or a non-UTF-8 record).
"""

import argparse
import re
import sys
from pathlib import Path

FENCE = "~~~text"
KEY_LINE = re.compile(r"^([a-z][a-z0-9_]*): (.*)$")


class RecordError(ValueError):
    pass


def parse_record(text: str) -> dict[str, str]:
    """Strict: fence at column 0, one space after the key, no duplicates."""
    lines = text.splitlines()
    try:
        start = next(i for i, line in enumerate(lines) if line == FENCE)
    except StopIteration:
        raise RecordError("the evidence record has no ~~~text field block")
    fields: dict[str, str] = {}
    for line in lines[start + 1:]:
        if line == "~~~":
            return fields
        if not line.strip():
            continue
        match = KEY_LINE.match(line)
        if match is None:
            raise RecordError(f"malformed evidence field: {line!r}")
        key, value = match.groups()
        if key in fields:
            raise RecordError(f"duplicate evidence field: {key}")
        fields[key] = value
    raise RecordError("the ~~~text field block is not closed")


def read_record(path: Path) -> dict[str, str]:
    return parse_record(Path(path).read_text(encoding="utf-8"))


def require(fields: dict[str, str], key: str) -> str:
    value = fields.get(key, "")
    # A value of only spaces is not a value: the parser keeps trailing spaces,
    # so test the content, not the raw length.
    if not value.strip():
        raise RecordError(f"the evidence record has no {key}")
    return value


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--record", required=True)
    parser.add_argument("--field", required=True)
    args = parser.parse_args()
    try:
        fields = read_record(Path(args.record))
        print(require(fields, args.field))
    except RecordError as error:
        print(f"REFUSE: {error}", file=sys.stderr)
        return 1
    except (OSError, UnicodeDecodeError) as error:
        print(f"cannot read {args.record}: {error}", file=sys.stderr)
        return 2
    return 0


if __name__ == "__main__":
    sys.exit(main())
