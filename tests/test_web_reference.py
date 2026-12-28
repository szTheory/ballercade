#!/usr/bin/env python3
"""Hold the web module's expected hashes to an independent native run.

tests/libfuturo_web/expected.json is what `fp run` compares the web module
against. Its hashes come only from the native reference program, so matching it
means the module equals the native machine.

  --reference PATH --fixtures DIR          compare a native run with the manifest
  --reference PATH --fixtures DIR --print  write the computed manifest to stdout
  --split-expect DIR                       write one `fp run` expect file each

Run with: python3 -I tests/test_web_reference.py
"""

import argparse
import hashlib
import json
import subprocess
import sys
import tempfile
from pathlib import Path

DATA = Path(__file__).resolve().parent / "libfuturo_web"
MANIFEST = DATA / "expected.json"
FRAME_BYTES = 160 * 102 * 4
FIELDS = (("content", "sha256"), ("video", "hash"), ("audio", "hash"))
FIXTURES = {"tone", "graphics", "witness-2k", "witness-4k", "witness-8k"}
SCRIPTS = (None, "tone.input", "witness.input")
ENTRY_KEYS = {"frames", "input", "min_distinct_frames"} | {section for section, _ in FIELDS}
MAX_FRAMES = 10_000


def sha256(data):
    return hashlib.sha256(data).hexdigest()


def unique_keys(pairs):
    """A repeated key would hide its earlier value from every check below."""
    record = dict(pairs)
    if len(record) != len(pairs):
        raise SystemExit("expected.json repeats a key")
    return record


def has_keys(value, keys):
    return isinstance(value, dict) and set(value) == keys


def is_fixture(entry):
    return (has_keys(entry, ENTRY_KEYS)
            and all(has_keys(entry[section], {field}) and isinstance(entry[section][field], str)
                    for section, field in FIELDS)
            and entry["input"] in SCRIPTS
            and type(entry["frames"]) is int and 0 < entry["frames"] <= MAX_FRAMES
            and type(entry["min_distinct_frames"]) is int
            and 0 <= entry["min_distinct_frames"] <= entry["frames"])


def load_fixtures():
    """The manifest's fixtures, refusing anything a run would not check.

    tools/check-public-tree.sh exempts all of expected.json from its identity
    scan, so every string in it must be a known name or a hash that a run
    recomputes and compares.
    """
    manifest = json.loads(MANIFEST.read_text(encoding="utf-8"), object_pairs_hook=unique_keys)
    if not (has_keys(manifest, {"fixtures"}) and has_keys(manifest["fixtures"], FIXTURES)):
        raise SystemExit("expected.json has an unexpected or missing key or fixture")
    for name, entry in manifest["fixtures"].items():
        if not is_fixture(entry):
            raise SystemExit(f"fixture {name}: expected.json has an unexpected field or value")
    return manifest["fixtures"]


def native_run(name, entry, reference, fixtures_directory):
    """Return the hashes of one native run and its count of distinct frames."""
    container = fixtures_directory / f"{name}.bcpk"
    script = entry["input"]
    with tempfile.TemporaryDirectory() as scratch:
        video_path = Path(scratch) / "video.rgba"
        audio_path = Path(scratch) / "audio.s16le"
        subprocess.run(
            [str(reference), str(container), "-" if script is None else str(DATA / script),
             str(entry["frames"]), str(video_path), str(audio_path)],
            check=True, timeout=45)
        video = video_path.read_bytes()
        audio = audio_path.read_bytes()
    if len(video) != entry["frames"] * FRAME_BYTES:
        raise SystemExit(f"fixture {name}: the reference wrote {len(video)} video bytes")
    frames = [sha256(video[start:start + FRAME_BYTES])
              for start in range(0, len(video), FRAME_BYTES)]
    hashes = {
        "content": {"sha256": sha256(container.read_bytes())},
        "video": {"hash": sha256("\n".join(frames).encode())},
        "audio": {"hash": sha256(audio)},
    }
    return hashes, len(set(frames))


def check(arguments):
    failures = []
    computed = {}
    for name, entry in load_fixtures().items():
        hashes, distinct = native_run(name, entry, arguments.reference, arguments.fixtures)
        computed[name] = {key: entry[key]
                          for key in ("frames", "input", "min_distinct_frames")}
        computed[name].update(hashes)
        if distinct < entry["min_distinct_frames"]:
            failures.append(f"fixture {name}: field min_distinct_frames: expected at least "
                            f"{entry['min_distinct_frames']}, got {distinct}")
        if arguments.print:
            continue
        for section, field in FIELDS:
            expected = entry[section][field]
            actual = hashes[section][field]
            if expected != actual:
                failures.append(f"fixture {name}: field {section}.{field}: "
                                f"expected {expected}, got {actual}")
    if arguments.print:
        json.dump({"fixtures": computed}, sys.stdout, indent=2)
        sys.stdout.write("\n")
    for failure in failures:
        print(failure, file=sys.stderr)
    return 1 if failures else 0


def split_expect(directory):
    directory.mkdir(parents=True, exist_ok=True)
    for name, entry in load_fixtures().items():
        expect = {section: {field: entry[section][field]} for section, field in FIELDS}
        (directory / f"{name}.json").write_text(json.dumps(expect) + "\n", encoding="utf-8")
    return 0


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--reference", type=Path, help="the native reference program")
    parser.add_argument("--fixtures", type=Path, help="directory holding NAME.bcpk")
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--print", action="store_true", help="write the computed manifest")
    mode.add_argument("--split-expect", type=Path, metavar="DIR",
                      help="write fp run expect files from the committed manifest")
    arguments = parser.parse_args()
    if arguments.split_expect is not None:
        return split_expect(arguments.split_expect)
    if arguments.reference is None or arguments.fixtures is None:
        parser.error("--reference and --fixtures are required")
    return check(arguments)


if __name__ == "__main__":
    sys.exit(main())
