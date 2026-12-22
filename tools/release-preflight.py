#!/usr/bin/env python3
"""Refuse a wrong, expired or already-published release before any gate runs.

The tagged tree answers what the package contains, but it cannot answer whether
the accepted candidate artifact still exists, still belongs to the recorded run
and head, or whether a release is already live. Those are server facts, so this
tool reads them once per object and refuses on any ambiguity.

The local mode runs on the maintainer's checkout before the tag exists: it
checks the record and notes, the accepted status, candidate ancestry, unchanged
package inputs, that the live branch policy matches the checked-in ruleset, the
closeout suite when present and, with gh, that the tag is not already published.
The ci mode runs in the preflight job and again at the top of publish, where it
refuses a deleted, expired, replaced or wrong-run candidate artifact and an
already-published release. Publish repeats the external-state checks because the
tagged tree cannot change between the two jobs; only the server facts can.

Run: python3 -I tools/release-preflight.py --mode local --tag TAG [--repo PATH]
     [--commit REF] [--github-repo OWNER/NAME]
     python3 -I tools/release-preflight.py --mode ci --tag TAG [--repo PATH]
     [--github-repo OWNER/NAME]

Exit 0: every check passed (a documented skip in the local mode still passes).
Exit 1: refuse (a malformed tag, a wrong record, a deleted, expired, replaced
        or wrong-run candidate, branch-policy drift, an unprivileged policy
        token, or an already-published release).
Exit 2: usage or unreadable input (an unreadable record or repository, or
        unparseable gh JSON).
"""

import argparse
import importlib.util
import json
import os
import re
import shutil
import subprocess
import sys
from datetime import datetime, timezone
from pathlib import Path

TAG_SHAPE = re.compile(r"^v[0-9]+(\.[0-9]+)*$")
# A gh 404 is the only accepted absence; every other failure is a refusal.
ABSENT = object()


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


def gh_api(github_repo: str, path: str):
    """One JSON read per object, parsed here; only HTTP 404 is an absence."""
    try:
        result = subprocess.run(
            ["gh", "api", f"repos/{github_repo}/{path}"],
            capture_output=True, text=True,
        )
    except FileNotFoundError:
        fail("REFUSE: gh is not installed")
    if result.returncode != 0:
        if "HTTP 404" in result.stderr:
            return ABSENT
        fail(f"REFUSE: cannot read {path} for {github_repo}: {result.stderr.strip()}")
    try:
        return json.loads(result.stdout)
    except json.JSONDecodeError as error:
        fail(f"cannot parse {path}: {error}", 2)


def ci(args) -> None:
    """Refuse a candidate that cannot be re-downloaded, or a live release."""
    tag = args.tag
    repo = Path(args.repo).resolve()
    record_rel = f"docs/release-evidence-{tag}.md"
    try:
        fields = release_record.parse_record(
            git(repo, "show", f"{tag}:{record_rel}"))
        artifact_id = release_record.require(fields, "candidate_artifact_id")
        run_id = release_record.require(fields, "candidate_run_id")
        source_sha = release_record.require(fields, "candidate_source_sha")
        archive_sha = release_record.require(fields, "candidate_archive_sha256")
    except release_record.RecordError as error:
        fail(f"REFUSE: {error}")

    artifact = gh_api(args.github_repo, f"actions/artifacts/{artifact_id}")
    if artifact is ABSENT:
        fail(f"REFUSE: candidate_artifact_id {artifact_id} is absent; the artifact "
             "was deleted or its retention elapsed, so the accepted bytes cannot be "
             "re-downloaded.")
    if artifact.get("expired") is True:
        fail(f"REFUSE: candidate_artifact_id {artifact_id} is expired (expired=true).")
    expires_at = artifact.get("expires_at")
    if expires_at:
        try:
            expires = datetime.fromisoformat(expires_at.replace("Z", "+00:00"))
        except ValueError as error:
            fail(f"cannot parse the artifact expires_at {expires_at!r}: {error}", 2)
        # A timestamp without an offset parses but cannot be compared to an
        # aware now(): that is unparseable input, not a traceback.
        if expires.tzinfo is None:
            fail(f"cannot compare the artifact expires_at {expires_at!r}: "
                 "no timezone offset", 2)
        if expires <= datetime.now(timezone.utc):
            fail(f"REFUSE: candidate_artifact_id {artifact_id} expired at {expires_at}, "
                 "which is not after now.")
    run = artifact.get("workflow_run") or {}
    if str(run.get("id")) != run_id:
        fail(f"REFUSE: the candidate artifact workflow_run.id is {run.get('id')}, "
             f"but candidate_run_id is {run_id}.")
    if run.get("head_sha") != source_sha:
        fail(f"REFUSE: the candidate artifact workflow_run.head_sha is "
             f"{run.get('head_sha')}, but candidate_source_sha is {source_sha}.")
    expected_digest = f"sha256:{archive_sha}"
    if artifact.get("digest") != expected_digest:
        fail(f"REFUSE: the candidate artifact digest is {artifact.get('digest')}, "
             f"but candidate_archive_sha256 is {archive_sha} (expected "
             f"{expected_digest}).")

    release = gh_api(args.github_repo, f"releases/tags/{tag}")
    if release is ABSENT:
        print(f"OK: {tag} has a live candidate and no published release")
        return
    if release.get("draft") is True:
        print(f"OK: {tag} has a live candidate and a mutable draft release")
        return
    fail(f"REFUSE: release {tag} is already published (draft is "
         f"{release.get('draft')}); there is nothing to publish.")


def local(args) -> None:
    """Check everything the maintainer's checkout can answer before the tag."""
    tag = args.tag
    repo = Path(args.repo).resolve()
    record_rel = f"docs/release-evidence-{tag}.md"
    notes_rel = f"docs/release-notes-{tag}.md"
    for relative in (record_rel, notes_rel):
        path = repo / relative
        try:
            text = path.read_text(encoding="utf-8")
        except OSError as error:
            fail(f"REFUSE: {relative} is missing: {error}")
        if not text.strip():
            fail(f"REFUSE: {relative} is empty; a release needs both the evidence "
                 "record and the tracked notes.")

    try:
        fields = release_record.read_record(repo / record_rel)
        status = release_record.require(fields, "status")
        candidate = release_record.require(fields, "candidate_source_sha")
    except release_record.RecordError as error:
        fail(f"REFUSE: {error}")
    except OSError as error:
        fail(f"cannot read {record_rel}: {error}", 2)
    if status != "accepted":
        fail(f"REFUSE: the evidence record status is '{status}', not 'accepted'.")

    # The checker proves ancestry, unchanged package inputs and release_tag. Its
    # exit code is propagated unchanged so a refusal stays a refusal and a usage
    # error stays a usage error.
    checker = repo / "tools/check-release-inputs.py"
    checked = subprocess.run(
        [sys.executable, "-I", str(checker), "--record", record_rel,
         "--tag", tag, "--tag-ref", args.commit, "--candidate-sha", candidate,
         "--repo", str(repo)],
        cwd=repo, capture_output=True, text=True,
    )
    if checked.returncode != 0:
        sys.stdout.write(checked.stdout)
        sys.stderr.write(checked.stderr)
        raise SystemExit(checked.returncode)

    # POL-03: the live branch policy must match the checked-in ruleset. A 403 is
    # a refusal, not a skip; only a genuinely absent sh or gh is the documented
    # skip, because the ci mode stays authoritative for the published-state
    # checks. The tool refuses without gh, so gate on gh too rather than letting
    # it fail before the documented skip can be reached.
    policy = repo / "tools/apply-branch-policy.sh"
    shell = shutil.which("sh")
    gh = shutil.which("gh")
    if shell is None:
        print("skipped: sh not available", file=sys.stderr)
    elif gh is None:
        print("skipped: gh not available", file=sys.stderr)
    else:
        checked_policy = subprocess.run(
            [shell, str(policy), "--check"],
            cwd=repo, capture_output=True, text=True,
        )
        sys.stdout.write(checked_policy.stdout)
        sys.stderr.write(checked_policy.stderr)
        if checked_policy.returncode != 0:
            raise SystemExit(checked_policy.returncode)

    closeout = repo / "tests/test_release_closeout.py"
    if closeout.is_file():
        environment = dict(os.environ)
        environment["BALLERCADE_RELEASE_TAG"] = tag
        gate = subprocess.run(
            [sys.executable, "-I", str(closeout)],
            cwd=repo, env=environment, capture_output=True, text=True,
        )
        if gate.returncode != 0:
            sys.stdout.write(gate.stdout)
            sys.stderr.write(gate.stderr)
            raise SystemExit(gate.returncode)
    else:
        print(f"skipped: no closeout suite in {repo}", file=sys.stderr)

    if gh is None:
        # When the policy check above already reported the absent gh, do not
        # repeat it; when sh was the absent tool, report gh here.
        if shell is None:
            print("skipped: gh not available", file=sys.stderr)
    else:
        # A temp tree has no GitHub remote; that is a documented skip, because
        # the ci mode remains the authoritative published-state check.
        view = subprocess.run(
            ["gh", "repo", "view", "--json", "nameWithOwner", "-q",
             ".nameWithOwner"],
            cwd=repo, capture_output=True, text=True,
        )
        if view.returncode != 0:
            print("skipped: gh cannot resolve the repository", file=sys.stderr)
        else:
            github_repo = view.stdout.strip()
            release = gh_api(github_repo, f"releases/tags/{tag}")
            if release is not ABSENT:
                fail(f"REFUSE: release {tag} already exists on {github_repo} "
                     f"(draft is {release.get('draft')}); a published tag is never "
                     "re-cut, so publish a new version instead.")

    # A tag that already exists on origin is a re-tag, which a release tag never
    # allows. A checkout with no origin cannot answer, and the ci mode covers it.
    origin = subprocess.run(
        ["git", "-C", str(repo), "remote", "get-url", "origin"],
        capture_output=True, text=True,
    )
    if origin.returncode == 0:
        listed = subprocess.run(
            ["git", "-C", str(repo), "ls-remote", "--tags", "origin",
             f"refs/tags/{tag}"],
            capture_output=True, text=True,
        )
        if listed.returncode != 0:
            fail(f"cannot read tags from origin: {listed.stderr.strip()}", 2)
        if listed.stdout.strip():
            fail(f"REFUSE: the tag {tag} already exists on origin; a release tag is "
                 "never moved, so publish a new version instead.")

    print(f"OK: {tag} is ready to tag")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--mode", choices=("local", "ci"), required=True)
    parser.add_argument("--tag", required=True)
    parser.add_argument("--repo", default=".")
    parser.add_argument("--github-repo", default=os.environ.get("GITHUB_REPOSITORY", ""))
    parser.add_argument("--commit", default="HEAD")
    args = parser.parse_args()

    # The shape is checked before any path or gh argument sees the value.
    if TAG_SHAPE.fullmatch(args.tag) is None:
        fail(f"REFUSE: not a release tag: {args.tag!r}; expected vN or vN.N.N.")
    if args.mode == "ci" and not args.github_repo:
        fail("cannot determine the GitHub repository; pass --github-repo OWNER/NAME "
             "or set GITHUB_REPOSITORY.", 2)

    if args.mode == "local":
        local(args)
    else:
        ci(args)
    return 0


if __name__ == "__main__":
    sys.exit(main())
