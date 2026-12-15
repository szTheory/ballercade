#!/usr/bin/env python3
"""Compare two ballercade-state-dump-1 files and print one typed verdict.

Run: python3 -I tools/reference/compare.py [--align frame] CANDIDATE REFERENCE

Exit 0 equal, 1 difference, 2 malformed input or usage, 3 no-alignment.
Standard library only. Never runs or links the machine.
"""

import argparse
import re
import sys

FORMAT_LINE = "format=ballercade-state-dump-1"
KEYS = ("frame", "screen", "screen_fnv1a64", "palette", "port08")
SCREEN_BYTES = 4096
SCREEN_BASE = 0x4000
LOWER_HEX = re.compile(r"[0-9a-f]+")


class DumpError(Exception):
    def __init__(self, line, message):
        Exception.__init__(self, message)
        self.line = line
        self.message = message


def fnv1a64(data):
    h = 0xCBF29CE484222325
    for b in data:
        h ^= b
        h = (h * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return h


def _hex(value, digits, line, name):
    if len(value) != digits or not LOWER_HEX.fullmatch(value):
        raise DumpError(line, "%s must be %d lowercase hex digits" % (name, digits))
    return value


def parse_dump(text):
    try:
        text.encode("ascii")
    except UnicodeEncodeError:
        raise DumpError(1, "non-ASCII byte")
    if not text.endswith("\n"):
        raise DumpError(max(1, text.count("\n") + 1), "missing final newline")
    lines = text[:-1].split("\n")
    if lines[0] != FORMAT_LINE:
        raise DumpError(1, "first line must be %s" % FORMAT_LINE)
    body = lines[1:]
    if len(body) % 5 != 0:
        raise DumpError(len(lines), "incomplete block")
    records = []
    for i in range(0, len(body), 5):
        rec = {}
        for j, key in enumerate(KEYS):
            n = 2 + i + j
            name, sep, value = body[i + j].partition("=")
            if sep != "=" or name != key:
                raise DumpError(n, "expected key %s" % key)
            rec[key] = (n, value)
        n, v = rec["frame"]
        if not re.fullmatch(r"0|[1-9][0-9]*", v):
            raise DumpError(n, "frame must be a decimal without leading zeros")
        frame = int(v)
        n, v = rec["screen"]
        screen = bytes.fromhex(_hex(v, SCREEN_BYTES * 2, n, "screen"))
        n, v = rec["screen_fnv1a64"]
        digest = int(_hex(v, 16, n, "screen_fnv1a64"), 16)
        if digest != fnv1a64(screen):
            raise DumpError(n, "screen digest does not match the screen bytes")
        n, v = rec["palette"]
        palette = bytes.fromhex(_hex(v, 16, n, "palette"))
        n, v = rec["port08"]
        port08 = int(_hex(v, 2, n, "port08"), 16)
        records.append({"frame": frame, "screen": screen, "palette": palette,
                        "port08": port08})
    return records


class NoAlignment(Exception):
    pass


def _key(rec, mode):
    return rec["frame"] if mode == "frame" else rec["screen"][mode - SCREEN_BASE]


def _index(records, mode, side):
    if not records:
        raise NoAlignment("no records in %s" % side)
    out = {}
    for rec in records:
        k = _key(rec, mode)
        if k in out:
            raise NoAlignment("duplicate key %d in %s" % (k, side))
        out[k] = rec
    return out


def align(candidate, reference, mode, at):
    """Return [(key, cand_rec, ref_rec)] ordered by key, or raise NoAlignment."""
    c = _index(candidate, mode, "candidate")
    r = _index(reference, mode, "reference")
    if at is not None:
        for side, idx in (("candidate", c), ("reference", r)):
            if at not in idx:
                raise NoAlignment("%s lacks key %d" % (side, at))
        return [(at, c[at], r[at])]
    missing = sorted(set(c) ^ set(r))
    if missing:
        k = missing[0]
        raise NoAlignment("%s lacks key %d" % ("reference" if k in c else "candidate", k))
    return [(k, c[k], r[k]) for k in sorted(c)]


def differences(pairs):
    for key, c, r in pairs:
        for i in range(SCREEN_BYTES):
            if c["screen"][i] != r["screen"][i]:
                yield key, "screen", SCREEN_BASE + i, c["screen"][i], r["screen"][i]
        for i in range(8):
            if c["palette"][i] != r["palette"][i]:
                yield key, "palette", i, c["palette"][i], r["palette"][i]
        if c["port08"] != r["port08"]:
            yield key, "port08", 8, c["port08"], r["port08"]


def _int(text):
    return int(text, 0)


def _read(path):
    try:
        with open(path, "rb") as f:
            raw = f.read()
    except OSError as e:
        print("compare: %s: %s" % (path, e.strerror or e), file=sys.stderr)
        return None
    try:
        return parse_dump(raw.decode("ascii", errors="strict"))
    except UnicodeDecodeError:
        print("compare: %s: line 1: non-ASCII byte" % path, file=sys.stderr)
    except DumpError as e:
        print("compare: %s: line %d: %s" % (path, e.line, e.message), file=sys.stderr)
    return None


class _Parser(argparse.ArgumentParser):
    def error(self, message):
        raise ValueError(message)


def main(argv):
    p = _Parser(prog="compare.py", add_help=False)
    p.add_argument("--align", default="frame")
    p.add_argument("--at", type=_int, default=None)
    p.add_argument("--max-differences", type=_int, default=16)
    p.add_argument("candidate")
    p.add_argument("reference")
    try:
        a = p.parse_args(argv)
        if a.align == "frame":
            mode = "frame"
        else:
            m = re.fullmatch(r"marker:(0[xX][0-9a-fA-F]+)", a.align)
            if not m:
                raise ValueError("unknown --align value %s" % a.align)
            mode = int(m.group(1), 16)
            if not SCREEN_BASE <= mode < SCREEN_BASE + SCREEN_BYTES:
                raise ValueError("marker address outside the screen")
        if a.max_differences < 1:
            raise ValueError("--max-differences must be at least 1")
    except (ValueError, SystemExit) as e:
        print("compare: usage: %s" % e, file=sys.stderr)
        return 2
    cand = _read(a.candidate)
    if cand is None:
        return 2
    ref = _read(a.reference)
    if ref is None:
        return 2
    try:
        pairs = align(cand, ref, mode, a.at)
    except NoAlignment as e:
        print("verdict=no-alignment reason=%s" % e)
        return 3
    text = "frame" if mode == "frame" else "marker:0x%04x" % mode
    if a.at is not None:
        text_at = " at=%d" % a.at
    else:
        text_at = ""
    diffs = list(differences(pairs))
    if not diffs:
        print("verdict=equal records=%d align=%s%s" % (len(pairs), text, text_at))
        return 0
    print("verdict=difference records=%d align=%s%s differences_total=%d"
          % (len(pairs), text, text_at, len(diffs)))
    for key, field, addr, cv, rv in diffs[:a.max_differences]:
        astr = "0x%04x" % addr if field == "screen" else "0x%02x" % addr
        print("difference key=%d field=%s address=%s candidate=0x%02x reference=0x%02x"
              % (key, field, astr, cv, rv))
    return 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
