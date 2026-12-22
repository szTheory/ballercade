#!/usr/bin/env python3
"""The stuck-draft check must report a stale draft and refuse to be green blind.

Draft releases are only returned to tokens with push access, so a read-only
token would see an empty list and pass forever. Every control runs the tool
against a stub `gh` that answers the repository object and the release list from
fixtures; the token's push permission is one of the inputs. Timestamps are built
at runtime so no fixture ages into a false failure.

Run: python3 -I tests/test_stuck_drafts.py
"""

import json
import os
import shutil
import subprocess
import sys
import tempfile
import unittest
from datetime import datetime, timedelta, timezone
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
TOOL = ROOT / "tools/check-stuck-drafts.py"


def hours_ago(hours: float) -> str:
    moment = datetime.now(timezone.utc) - timedelta(hours=hours)
    return moment.strftime("%Y-%m-%dT%H:%M:%SZ")


class DraftCase(unittest.TestCase):
    def setUp(self) -> None:
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.bin = self.root / "bin"
        self.bin.mkdir()
        self.fixtures = self.root / "fixtures"
        self.fixtures.mkdir()
        self.environment = {k: v for k, v in os.environ.items()
                            if not k.startswith("GIT_")}
        stub = self.bin / "gh"
        stub.write_text(
            "#!/bin/sh\n"
            'case "$*" in\n'
            "  'repo view'*) printf '%s\\n' 'szTheory/ballercade'; exit 0 ;;\n"
            "  *'releases'*) mode=$STUB_RELEASES; "
            '[ -z "${STUB_CALLS:-}" ] || printf "%s\\n" "$*" >> "$STUB_CALLS" ;;\n'
            "  *'api repos/'*) mode=$STUB_REPO ;;\n"
            '  *) echo "unexpected gh arguments: $*" >&2; exit 2 ;;\n'
            "esac\n"
            'case "$mode" in\n'
            '  ok:*) cat "$STUB_DIR/${mode#ok:}" ; exit 0 ;;\n'
            "  403) echo 'gh: Forbidden (HTTP 403)' >&2; exit 1 ;;\n"
            "  bad-json) printf 'not json'; exit 0 ;;\n"
            '  *) echo "unknown stub mode: $mode" >&2; exit 2 ;;\n'
            "esac\n",
            encoding="utf-8")
        stub.chmod(0o755)
        self.environment["PATH"] = (
            str(self.bin) + os.pathsep + os.environ.get("PATH", ""))
        self.environment["STUB_DIR"] = str(self.fixtures)

    def fixture(self, name: str, data) -> str:
        (self.fixtures / name).write_text(json.dumps(data), encoding="utf-8")
        return f"ok:{name}"

    def repo_object(self, push) -> dict:
        permissions = {} if push is None else {"push": push}
        return {"name": "ballercade", "permissions": permissions}

    def run_tool(self, repo_mode: str, releases_mode: str) -> subprocess.CompletedProcess:
        environment = dict(self.environment)
        environment["STUB_REPO"] = repo_mode
        environment["STUB_RELEASES"] = releases_mode
        return subprocess.run(
            [sys.executable, "-I", str(TOOL)],
            cwd=self.root, env=environment, capture_output=True, text=True)

    def test_stale_draft_is_reported(self) -> None:
        repo = self.fixture("repo.json", self.repo_object(True))
        releases = self.fixture("releases.json", [
            {"tag_name": "v1.7-draft", "draft": True, "created_at": hours_ago(30)},
        ])
        result = self.run_tool(repo, releases)
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        self.assertIn("v1.7-draft", result.stderr)
        self.assertIn("older than 24 h", result.stderr)

    def test_fresh_draft_passes(self) -> None:
        repo = self.fixture("repo.json", self.repo_object(True))
        releases = self.fixture("releases.json", [
            {"tag_name": "v1.7-draft", "draft": True, "created_at": hours_ago(2)},
        ])
        result = self.run_tool(repo, releases)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn("OK:", result.stdout)

    def test_no_drafts_with_push_passes(self) -> None:
        repo = self.fixture("repo.json", self.repo_object(True))
        releases = self.fixture("releases.json", [
            {"tag_name": "v1.6", "draft": False, "created_at": hours_ago(500)},
        ])
        result = self.run_tool(repo, releases)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_invisible_drafts_are_refused(self) -> None:
        repo = self.fixture("repo.json", self.repo_object(False))
        releases = self.fixture("releases.json", [])
        result = self.run_tool(repo, releases)
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        self.assertIn("drafts are invisible", result.stderr)

    def test_absent_push_permission_is_refused(self) -> None:
        repo = self.fixture("repo.json", self.repo_object(None))
        releases = self.fixture("releases.json", [])
        result = self.run_tool(repo, releases)
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        self.assertIn("drafts are invisible", result.stderr)

    def test_forbidden_is_refused(self) -> None:
        result = self.run_tool("403", "403")
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        self.assertIn("cannot read", result.stderr)

    def test_stale_draft_on_a_later_page_is_reported(self) -> None:
        # gh --paginate --slurp returns a list of pages. A single unpaginated
        # read would only see the first page and could report OK while a stale
        # draft sat beyond it.
        repo = self.fixture("repo.json", self.repo_object(True))
        releases = self.fixture("releases.json", [
            [{"tag_name": "v1.7-draft", "draft": True, "created_at": hours_ago(2)}],
            [{"tag_name": "v1.8-draft", "draft": True, "created_at": hours_ago(30)}],
        ])
        calls = self.root / "calls.log"
        self.environment["STUB_CALLS"] = str(calls)
        result = self.run_tool(repo, releases)
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        self.assertIn("v1.8-draft", result.stderr)
        self.assertIn("--paginate", calls.read_text(encoding="utf-8"))
        self.assertIn("--slurp", calls.read_text(encoding="utf-8"))

    def test_absent_gh_is_a_clean_refusal(self) -> None:
        empty = self.root / "empty"
        empty.mkdir()
        environment = dict(self.environment)
        environment["PATH"] = str(empty)
        result = subprocess.run(
            [sys.executable, "-I", str(TOOL)],
            cwd=self.root, env=environment, capture_output=True, text=True)
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        self.assertIn("gh is not installed", result.stderr)
        self.assertNotIn("Traceback", result.stderr)

    def test_unparseable_release_json_is_a_usage_error(self) -> None:
        repo = self.fixture("repo.json", self.repo_object(True))
        result = self.run_tool(repo, "bad-json")
        self.assertEqual(result.returncode, 2, result.stdout + result.stderr)
        self.assertIn("cannot parse", result.stderr)


if __name__ == "__main__":
    unittest.main()
