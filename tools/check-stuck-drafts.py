#!/usr/bin/env python3
"""Report draft releases older than 24 h, and never be green while blind.

Draft releases are returned only to tokens with push access. A read-only token
sees an empty list and would report success forever, so this tool first asserts
that the token can push (`permissions.push` on the repository object) and exits
1 when it cannot. Only then does it trust the draft list.

Run: python3 -I tools/check-stuck-drafts.py

Exit 0: the token can see drafts and none is older than 24 h.
Exit 1: refuse (the token cannot see drafts, a gh read failed, or a draft is
        older than 24 h).
Exit 2: usage or unreadable input (unparseable JSON, or a draft timestamp with
        no timezone offset).
"""

import argparse
import json
import subprocess
import sys
from datetime import datetime, timedelta, timezone

# A gh 404 is the only accepted absence; every other failure is a refusal.
ABSENT = object()
STALE_AFTER = timedelta(hours=24)


def fail(message: str, code: int = 1) -> "NoReturn":
    print(message, file=sys.stderr)
    raise SystemExit(code)


def gh_api(path: str, *options: str):
    """One JSON read per object, parsed here; only HTTP 404 is an absence."""
    try:
        result = subprocess.run(
            ["gh", "api", *options, path], capture_output=True, text=True,
        )
    except FileNotFoundError:
        fail("REFUSE: gh is not installed", 1)
    if result.returncode != 0:
        if "HTTP 404" in result.stderr:
            return ABSENT
        fail(f"REFUSE: cannot read {path}: {result.stderr.strip()}")
    try:
        return json.loads(result.stdout)
    except json.JSONDecodeError as error:
        fail(f"cannot parse {path}: {error}", 2)


def flatten_pages(value):
    """Flatten `gh api --paginate --slurp`, which wraps each array page in a list.

    A single page still arrives as a one-element list of pages, so flatten one
    level either way; a flat list (no slurp) passes through unchanged.
    """
    if not isinstance(value, list):
        return value
    flattened = []
    for page in value:
        if isinstance(page, list):
            flattened.extend(page)
        else:
            flattened.append(page)
    return flattened


def repository() -> str:
    try:
        result = subprocess.run(
            ["gh", "repo", "view", "--json", "nameWithOwner", "-q",
             ".nameWithOwner"],
            capture_output=True, text=True,
        )
    except FileNotFoundError:
        fail("REFUSE: gh is not installed", 1)
    if result.returncode != 0:
        fail(f"REFUSE: gh cannot resolve the repository: {result.stderr.strip()}")
    name = result.stdout.strip()
    if "/" not in name:
        fail("REFUSE: gh returned no repository name.")
    return name


def age_of(release: dict) -> timedelta:
    created = release.get("created_at")
    if not created:
        fail("REFUSE: a draft release has no created_at.", 2)
    try:
        moment = datetime.fromisoformat(created.replace("Z", "+00:00"))
    except ValueError as error:
        fail(f"cannot parse the draft created_at {created!r}: {error}", 2)
    # A timestamp without an offset parses but cannot be compared to an aware
    # now(): that is unparseable input, not a traceback.
    if moment.tzinfo is None:
        fail(f"cannot compare the draft created_at {created!r}: no timezone offset", 2)
    return datetime.now(timezone.utc) - moment


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.parse_args()

    name = repository()

    repo = gh_api(f"repos/{name}")
    if repo is ABSENT:
        fail(f"REFUSE: cannot read repos/{name}.")
    permissions = repo.get("permissions") or {}
    if permissions.get("push") is not True:
        fail("REFUSE: drafts are invisible to this token (permissions.push is "
             "not true); grant contents: write so an empty list means none.")

    # Read every page: a single unpaginated read would silently ignore a stale
    # draft beyond the first 100 releases and still print OK. --slurp wraps the
    # pages, so flatten them before trusting the list.
    releases = flatten_pages(gh_api(
        f"repos/{name}/releases?per_page=100", "--paginate", "--slurp"))
    if releases is ABSENT:
        fail(f"REFUSE: cannot read repos/{name}/releases.")
    if not isinstance(releases, list):
        fail(f"repos/{name}/releases is not a JSON list.", 2)

    drafts = [release for release in releases if release.get("draft") is True]
    stale = []
    for release in drafts:
        age = age_of(release)
        if age > STALE_AFTER:
            tag = release.get("tag_name") or release.get("name") or "<unnamed>"
            hours = age.total_seconds() / 3600
            stale.append(f"{tag} (open {hours:.1f} h)")

    if stale:
        fail("REFUSE: draft release(s) older than 24 h: " + "; ".join(stale))

    print(f"OK: {len(drafts)} draft release(s) visible, none older than 24 h")
    return 0


if __name__ == "__main__":
    sys.exit(main())
