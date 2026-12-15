#!/usr/bin/env python3
"""Summarize local retail captures at boot-relative frame checkpoints."""

import argparse
from collections import Counter
from pathlib import Path
import runpy


CHECKPOINTS = (1, 2, 8, 32, 120)
TRACE_HEADER = "frame control_writes rotate_bit_writes magic_writes modes"
COMPARATOR = runpy.run_path(str(Path(__file__).with_name("compare.py")))


def read_dump(path, frames):
    records = COMPARATOR["parse_dump"](path.read_text(encoding="ascii"))
    if tuple(record["frame"] for record in records) != tuple(frames):
        raise ValueError("missing or unexpected state checkpoint")
    return {record["frame"]: record for record in records}


def read_trace(path):
    header, *rows = path.read_text(encoding="ascii").splitlines()
    if header != TRACE_HEADER:
        raise ValueError("unrecognized Magic trace header")
    trace = {}
    for expected, row in enumerate(rows, 1):
        frame, controls, rotates, writes, modes = map(int, row.split())
        if (frame != expected or not 0 <= rotates <= controls or
                writes < 0 or not 0 <= modes <= 7 or (writes == 0 and modes != 0)):
            raise ValueError("invalid Magic trace row")
        trace[frame] = (controls, rotates, writes, modes)
    if len(trace) != CHECKPOINTS[-1]:
        raise ValueError("incomplete Magic trace")
    return trace


def mode_names(mask, writes):
    if not writes:
        return "no-writes"
    return ",".join(name for bit, name in ((1, "shift"), (2, "flop"), (4, "rotate"))
                    if mask & bit) or "untransformed"


def summarize(run):
    candidate = read_dump(run / "candidate-dump.txt", range(1, CHECKPOINTS[-1] + 1))
    reference = read_dump(run / "mame-dump.txt", CHECKPOINTS)
    candidate_trace = read_trace(run / "candidate-magic.txt")
    reference_trace = read_trace(run / "mame-magic.txt")
    results = Counter()
    for frame in CHECKPOINTS:
        cand, ref = candidate[frame], reference[frame]
        screen_diff = sum(a != b for a, b in zip(cand["screen"], ref["screen"]))
        palette_diff = sum(a != b for a, b in zip(cand["palette"], ref["palette"]))
        results["different" if screen_diff or palette_diff else "equal"] += 1
        _, _, cw, cm = candidate_trace[frame]
        _, _, rw, rm = reference_trace[frame]
        print(f"ordinal={frame} screen_difference_bytes={screen_diff} "
              f"palette_difference_bytes={palette_diff} "
              f"candidate_modes={mode_names(cm, cw)} reference_modes={mode_names(rm, rw)}")
    print(f"checkpoints={len(CHECKPOINTS)} equal={results['equal']} different={results['different']} "
          "alignment=boot-frame-ordinal")
    for label, trace in (("candidate", candidate_trace), ("reference", reference_trace)):
        controls, rotates, writes = (sum(row[index] for row in trace.values()) for index in range(3))
        print(f"engine={label} controls={controls} rotate_bit_writes={rotates} magic_writes={writes}")
    return 1 if results["different"] else 0


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("run", type=Path)
    args = parser.parse_args()
    try:
        return summarize(args.run)
    except (ValueError, OSError, COMPARATOR["DumpError"]) as exc:
        parser.exit(2, f"owner capture rejected: {exc}\n")


if __name__ == "__main__":
    raise SystemExit(main())
