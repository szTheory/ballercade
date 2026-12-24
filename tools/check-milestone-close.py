#!/usr/bin/env python3
"""Check a published Ballercade release from an up-to-date public checkout."""

import argparse
import importlib.util
import json
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import time
import zipfile

ROOT = Path(__file__).resolve().parents[1]
REPO = "szTheory/ballercade"
TOOLS = ROOT / "tools"


def load_module(name):
    spec = importlib.util.spec_from_file_location(name, TOOLS / f"{name}.py")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


record = load_module("release_record")
candidate = load_module("verify-deck-candidate")


def require(condition, message):
    if not condition:
        raise ValueError(message)


def run(*args):
    result = subprocess.run(args, cwd=ROOT, capture_output=True, text=True)
    if result.returncode:
        raise ValueError(f"{args[0]} {args[1]} failed: {result.stderr.strip()}")
    return result.stdout.strip()


def tag_commit(tag):
    ref = f"refs/tags/{tag}"
    remote = run("git", "ls-remote", f"https://github.com/{REPO}.git",
                 "refs/heads/main", ref, f"{ref}^{{}}")
    refs = {name: sha for sha, name in (line.split() for line in remote.splitlines())}
    require(ref in refs and "refs/heads/main" in refs, "missing remote tag or main")
    commit = refs.get(f"{ref}^{{}}", refs[ref])
    require(run("git", "rev-parse", "--verify", f"{ref}^{{commit}}") == commit,
            "local tag differs from GitHub")
    require(run("git", "merge-base", commit, refs["refs/heads/main"]) == commit,
            "tag is not on main")
    return commit


def check_record(tag, commit):
    path = f"docs/release-evidence-{tag}.md"
    fields = record.read_record(ROOT / path)
    accepted = record.parse_record(run("git", "show", f"{commit}:{path}"))
    require(fields["status"] == "published" and fields["release_tag"] == tag
            and fields["public_download_verified"].startswith("verified "),
            "expected a verified publication record for this tag")
    require(accepted["status"] == "accepted", "tag lacks acceptance")
    require(accepted.keys() == fields.keys(), "publication record fields changed")
    for key, value in accepted.items():
        if key not in ("status", "release_tag", "release_run_id", "public_download_verified",
                       "public_archive_sha256", "public_core_sha256"):
            require(fields[key] == value, f"{key} differs from tagged acceptance")
    for kind in ("archive", "core"):
        digest = fields[f"public_{kind}_sha256"]
        require(re.fullmatch("[a-f0-9]{64}", digest) and
                digest == fields[f"candidate_{kind}_sha256"], f"{kind} digest mismatch")
    run(sys.executable, "-I", str(TOOLS / "check-release-inputs.py"),
        "--record", path, "--tag", tag, "--tag-ref", commit)
    return fields


def check_run(tag, commit, run_id):
    require(re.fullmatch("[0-9]+", run_id), "invalid release run ID")
    job = json.loads(run("gh", "api", f"repos/{REPO}/actions/runs/{run_id}"))
    require(str(job["id"]) == run_id and job["head_sha"] == commit
            and job["head_branch"] == tag and job["path"] == ".github/workflows/release.yml"
            and job["event"] in ("push", "workflow_dispatch")
            and job["status"] == "completed" and job["conclusion"] == "success",
            "recorded release run did not succeed on this tag and commit")


def check_asset(tag, profile, fields, directory):
    release = json.loads(run("gh", "release", "view", tag, "-R", REPO,
                             "--json", "tagName,isDraft,isImmutable,assets"))
    require(release["tagName"] == tag and release["isDraft"] is False,
            "release is not published")
    require(release["isImmutable"] is (profile == "full"), "unexpected immutability")
    name = f"ballercade-{tag}-linux-x86_64.zip"
    assets = release["assets"]
    require(len(assets) == 1 and assets[0]["name"] == name
            and assets[0]["state"] == "uploaded", "unexpected release asset set")
    archive_sha = fields["public_archive_sha256"]
    require(assets[0]["digest"] == f"sha256:{archive_sha}", "API asset digest mismatch")
    archive = directory / name
    run("gh", "release", "download", tag, "-R", REPO, "--pattern", name,
        "--output", str(archive))
    candidate.verify(archive, archive_sha, fields["public_core_sha256"])
    with zipfile.ZipFile(archive) as package:
        manifest = json.loads(package.read("candidate-manifest.json"))
    require(manifest["source_sha"] == fields["candidate_source_sha"],
            "manifest source differs from accepted candidate")
    return archive


def verify_attestation(*args):
    for attempt in range(30):
        try:
            run("gh", "release", *args, "-R", REPO)
            return
        except ValueError as error:
            if "no attestations" not in str(error) or attempt == 29:
                raise
            time.sleep(20)


def close(tag, profile):
    require(re.fullmatch(r"v[0-9]+(?:\.[0-9]+)*", tag), "invalid release tag")
    version = tuple(map(int, tag[1:].split(".")))
    require((version >= (1, 7)) == (profile == "full"), "wrong profile for release tag")
    commit = tag_commit(tag)
    fields = check_record(tag, commit)
    check_run(tag, commit, fields["release_run_id"])
    with tempfile.TemporaryDirectory(prefix="ballercade-close-") as directory:
        archive = check_asset(tag, profile, fields, Path(directory))
        if profile == "full":
            verify_attestation("verify", tag)
            verify_attestation("verify-asset", tag, str(archive))
            print("Attestation: verified")
        else:
            print("Attestation: not applicable (legacy release)")
    print(f"OK: {tag} {profile} closeout passed")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--tag", required=True)
    parser.add_argument("--profile", choices=("full", "legacy"), required=True)
    args = parser.parse_args()
    try:
        close(args.tag, args.profile)
    except (OSError, ValueError, KeyError, TypeError, candidate.CandidateError,
            zipfile.BadZipFile) as error:
        print(f"REFUSE: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
