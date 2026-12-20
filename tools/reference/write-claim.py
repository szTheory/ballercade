#!/usr/bin/env python3
"""Write a Ballercade reference claim record from real artifacts.

The writer hashes the supplied candidate and program, renders the fixed-order
format-2 record using the validator's own key order, scope sentence and
exclusions, validates the rendered record with check-claim.py (including both
artifact digests), and only then writes <program>-<source_sha[:7]>.claim. An
existing target is refused unless --force is given.

Usage: python3 -I tools/reference/write-claim.py
       --kind magic-corpus|interrupt-comparison --source-sha SHA
       --candidate-kind native-build|libretro-core --candidate FILE
       --program FILE --reference NAME --program-name NAME --frames N
       --alignment ALIGN --out DIR [--force]
"""

import argparse
import hashlib
import importlib.util
import re
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
VALIDATOR = HERE / "check-claim.py"


class WriterError(Exception):
    pass


def validator():
    """Load check-claim.py so the writer reuses its key order and constants."""
    sys.dont_write_bytecode = True
    spec = importlib.util.spec_from_file_location("check_claim", VALIDATOR)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def digest(path: Path, label: str) -> str:
    try:
        return hashlib.sha256(path.read_bytes()).hexdigest()
    except OSError as error:
        raise WriterError(f"cannot read the {label} artifact {path}: {error}")


def render(module, values: dict) -> str:
    """Render exactly the validator's keys, in the validator's fixed order."""
    return "".join(f"{name}={values[name]}\n" for name, _ in module.KEYS)


def main(argv: list | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--kind", choices=("magic-corpus", "interrupt-comparison"),
                        required=True, help="claim kind, which selects the scope sentence")
    parser.add_argument("--source-sha", required=True,
                        help="last commit that changed src/machine or include")
    parser.add_argument("--candidate-kind", choices=("native-build", "libretro-core"),
                        required=True, help="how the candidate artifact was built")
    parser.add_argument("--candidate", type=Path, required=True,
                        help="candidate artifact whose SHA-256 the record names")
    parser.add_argument("--program", type=Path, required=True,
                        help="generated program artifact whose SHA-256 the record names")
    parser.add_argument("--reference", required=True,
                        help="exact name of a row in tools/reference/references.tsv")
    parser.add_argument("--program-name", required=True,
                        help="record program field, e.g. generated-magic-04")
    parser.add_argument("--frames", type=int, required=True, help="compared frames")
    parser.add_argument("--alignment", required=True, help="frame or marker:0xNNNN")
    parser.add_argument("--out", type=Path, required=True, help="output directory")
    parser.add_argument("--force", action="store_true",
                        help="overwrite an existing record")
    args = parser.parse_args(argv)

    module = validator()
    try:
        rows = module.registry()
    except module.Refused as error:
        print(f"write-claim: refused: {error}", file=sys.stderr)
        return 1
    except module.Failure as error:
        print(f"write-claim: error: {error}", file=sys.stderr)
        return 2
    if args.reference not in rows:
        print(f"write-claim: refused: {args.reference} is not a declared reference",
              file=sys.stderr)
        return 1

    # The program name and source SHA become a path component below, so reject a
    # separator, "..", or an absolute path before any path is constructed. The
    # shapes match the validator's program and source_sha rules.
    if not re.fullmatch(r"generated-[a-z0-9][a-z0-9_-]{0,53}|graphics-cart",
                        args.program_name):
        print("write-claim: refused: invalid --program-name", file=sys.stderr)
        return 1
    if not re.fullmatch(r"[0-9a-f]{40}", args.source_sha):
        print("write-claim: refused: --source-sha must be 40 lowercase hex",
              file=sys.stderr)
        return 1

    name = f"{args.program_name}-{args.source_sha[:7]}.claim"
    assert name == Path(name).name, "the record name must be a bare file name"
    target = args.out / name
    if target.exists() and not args.force:
        print(f"write-claim: refused: {target} exists; pass --force to overwrite",
              file=sys.stderr)
        return 1

    try:
        candidate_sha = digest(args.candidate, "candidate")
        program_sha = digest(args.program, "program")
    except WriterError as error:
        print(f"write-claim: error: {error}", file=sys.stderr)
        return 2

    values = {
        "format": "ballercade-claim-2",
        "claim_kind": args.kind,
        "source_sha": args.source_sha,
        "source_state": "clean",
        "candidate_kind": args.candidate_kind,
        "candidate_sha256": candidate_sha,
        "reference_name": args.reference,
        "reference_commit": rows[args.reference],
        "program": args.program_name,
        "program_sha256": program_sha,
        "frames": str(args.frames),
        "alignment": args.alignment,
        "result": "equal",
        "scope": module.SCOPES[args.kind],
        "exclusions": module.EXCLUSIONS,
    }
    rendered = render(module, values)
    try:
        payload = rendered.encode("ascii")
    except UnicodeEncodeError:
        print("write-claim: refused: the record must be ASCII", file=sys.stderr)
        return 1

    with tempfile.TemporaryDirectory() as temporary:
        staged = Path(temporary) / name
        try:
            staged.write_bytes(payload)
        except OSError as error:
            print(f"write-claim: error: cannot stage {staged}: {error}", file=sys.stderr)
            return 2
        result = subprocess.run(
            [sys.executable, "-I", str(VALIDATOR),
             "--candidate", str(args.candidate), "--program", str(args.program),
             str(staged)],
            capture_output=True, text=True,
        )
        if result.returncode != 0:
            detail = (result.stderr or result.stdout).strip()
            print(f"write-claim: refused: the rendered record failed validation: {detail}",
                  file=sys.stderr)
            return 1 if result.returncode == 1 else 2

    if target.exists() and not args.force:
        print(f"write-claim: refused: {target} exists; pass --force to overwrite",
              file=sys.stderr)
        return 1
    try:
        args.out.mkdir(parents=True, exist_ok=True)
        target.write_bytes(payload)
    except OSError as error:
        print(f"write-claim: error: cannot write {target}: {error}", file=sys.stderr)
        return 2
    print(f"wrote: {target}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
