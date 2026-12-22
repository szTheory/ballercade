#!/usr/bin/env python3
"""Refuse a release tag that changes any candidate package input.

The candidate archive embeds the commit it was built from, so committing the
acceptance record necessarily changes the archive. The release path therefore
tags a DESCENDANT of the accepted candidate and proves, mechanically, that
nothing which can reach the package changed in between.

Run: python3 -I tools/check-release-inputs.py --record PATH [--tag TAG]
     [--candidate-sha SHA] [--tag-ref REF] [--inputs PATH] [--repo PATH]

Exit 0: the tag descends from the accepted candidate and no package input
changed. Exit 1: refuse (a package input changed, the tag is not a descendant,
the record is not accepted, or its release_tag names another tag). Exit 2:
usage or unreadable input.
"""

import argparse
import importlib.util
import re
import subprocess
import sys
from pathlib import Path

DEFAULT_INPUTS = "tools/release-package-inputs.txt"


def _load_record_module():
    """Load the shared parser by path: -I puts no sibling on sys.path."""
    path = Path(__file__).resolve().parent / "release_record.py"
    spec = importlib.util.spec_from_file_location("release_record", path)
    if spec is None or spec.loader is None:
        raise SystemExit(f"cannot load {path}")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


release_record = _load_record_module()


def fail(message: str, code: int = 1) -> "NoReturn":
    print(message, file=sys.stderr)
    raise SystemExit(code)


def git(repo: Path, *arguments: str) -> str:
    result = subprocess.run(
        ["git", "-C", str(repo), *arguments],
        capture_output=True, text=True,
    )
    if result.returncode != 0:
        fail(f"git {' '.join(arguments)} failed: {result.stderr.strip()}", 2)
    return result.stdout.strip()


def parse_inputs(text: str, source: str) -> list[str]:
    patterns = []
    for line in text.splitlines():
        line = line.strip()
        if line and not line.startswith("#"):
            patterns.append(line)
    if not patterns:
        fail(f"package input list is empty: {source}", 2)
    return patterns


def matches(path: str, pattern: str) -> bool:
    if pattern.endswith("/**"):
        return path.startswith(pattern[:-3] + "/")
    return path == pattern


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--record", required=True)
    parser.add_argument("--tag", default="")
    parser.add_argument("--candidate-sha", default="")
    parser.add_argument("--tag-ref", default="HEAD")
    parser.add_argument("--inputs", default=DEFAULT_INPUTS)
    parser.add_argument("--repo", default=".")
    args = parser.parse_args()

    repo = Path(args.repo).resolve()
    # Both files are read at the commit that must carry them, never from the
    # working tree: an acceptance commit cannot weaken its own rules, and a
    # checkout of the wrong ref cannot answer for the tag.
    record_rel = args.record
    inputs_rel = args.inputs

    tag = git(repo, "rev-parse", "--verify", f"{args.tag_ref}^{{commit}}")
    try:
        fields = release_record.parse_record(
            git(repo, "show", f"{tag}:{record_rel}"))
        status = release_record.require(fields, "status")
    except release_record.RecordError as error:
        fail(f"REFUSE: {error}")

    if status != "accepted":
        fail(f"REFUSE: the evidence record status is '{status}', not 'accepted'.")

    # The record name is the only tag convention the workflow uses, so derive
    # the expected tag from it; --tag may restate it but must agree.
    match = re.fullmatch(
        r"docs/release-evidence-(v[0-9]+(?:\.[0-9]+)*)\.md", record_rel)
    expected = match.group(1) if match else ""
    if not expected:
        fail("cannot determine the tag; pass --tag TAG or name the record "
             "docs/release-evidence-<tag>.md.", 2)
    if args.tag and args.tag != expected:
        fail(f"--tag {args.tag} does not match the record {record_rel}, "
             f"which names {expected}.", 2)

    try:
        release_tag = release_record.require(fields, "release_tag")
    except release_record.RecordError as error:
        fail(f"REFUSE: {error}")
    if release_tag not in ("pending", expected):
        fail(f"REFUSE: the evidence record release_tag is '{release_tag}', "
             f"neither pending nor the tag being checked ({expected}).")

    try:
        candidate = release_record.require(fields, "candidate_source_sha")
    except release_record.RecordError as error:
        fail(f"REFUSE: {error}")
    if len(candidate) != 40 or any(c not in "0123456789abcdef" for c in candidate):
        fail("REFUSE: the evidence record has no valid candidate_source_sha.")
    if args.candidate_sha and args.candidate_sha != candidate:
        fail("REFUSE: --candidate-sha does not match the evidence record.")

    if subprocess.run(
        ["git", "-C", str(repo), "merge-base", "--is-ancestor", candidate, tag],
        capture_output=True,
    ).returncode != 0:
        # A squash or rebase merge rewrites the accepted candidate, so the tag
        # can never descend from it. The tag commit's parent count names that
        # cause; only a merge commit can carry the candidate as an ancestor.
        # `tag` is a resolved commit SHA here, so rev-list accepts it directly.
        parents = subprocess.run(
            ["git", "-C", str(repo), "rev-list", "--parents", "-n", "1", tag],
            capture_output=True, text=True,
        ).stdout.split()
        if len(parents) == 2:  # the commit itself plus exactly one parent
            fail(f"REFUSE: the tag {tag[:12]} is not a merge commit (one parent) "
                 f"and does not descend from the accepted candidate "
                 f"{candidate[:12]}. A squash or rebase merge rewrote the "
                 "accepted candidate, so it can never be an ancestor; land the "
                 "candidate with a merge commit on main and re-run.")
        fail(f"REFUSE: the tag {tag[:12]} does not descend from the accepted "
             f"candidate {candidate[:12]}.")

    # -z + core.quotepath=off: a non-ASCII path is otherwise printed quoted and
    # C-escaped, so it matches no input pattern. --no-renames: rename detection
    # reports only the destination, so a rename out of the input set would be
    # invisible.
    changed_raw = subprocess.run(
        ["git", "-C", str(repo), "-c", "core.quotepath=off", "diff",
         "--no-renames", "--name-only", "-z", f"{candidate}..{tag}"],
        capture_output=True)
    if changed_raw.returncode != 0:
        fail(f"git diff failed: {changed_raw.stderr.decode('utf-8', 'replace').strip()}", 2)
    changed = [path for path in changed_raw.stdout.decode("utf-8", "surrogateescape").split("\0") if path]
    # The accepted candidate defines which paths can reach the package; read
    # the list there so a later commit cannot edit the rules it is judged by.
    listed = subprocess.run(
        ["git", "-C", str(repo), "show", f"{candidate}:{inputs_rel}"],
        capture_output=True, text=True)
    if listed.returncode != 0:
        fail(f"REFUSE: the accepted candidate {candidate[:12]} predates the "
             f"package input list ({inputs_rel}); re-accept on a candidate that "
             "carries it, so the unchanged-input claim can be proven.")
    patterns = parse_inputs(listed.stdout, f"{candidate}:{inputs_rel}")
    changed_inputs = sorted(
        path for path in changed
        if any(matches(path, pattern) for pattern in patterns))

    print(f"candidate {candidate[:12]} -> tag {tag[:12]}: "
          f"{len(changed)} changed path(s)")
    for path in changed:
        marker = "INPUT " if path in changed_inputs else "record"
        print(f"  {marker} {path}")

    if changed_inputs:
        fail("REFUSE: package inputs changed since the accepted candidate; "
             "rebuild and requalify the affected behavior on the new bytes:\n  "
             + "\n  ".join(changed_inputs))

    print("OK: no package input changed; the tag carries only non-input changes.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
