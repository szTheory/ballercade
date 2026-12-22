#!/usr/bin/env python3
"""The pre-tag preflight must refuse a wrong, expired or already-published
release in both modes.

The local mode runs against a temp git repo with only `git` on PATH, so no
ambient `gh` can decide a control; a case that needs `gh` adds a stub to the
same directory. The ci mode branches a stub `gh` on the API path, because one
run makes two independent reads (artifact, release) that must be able to answer
differently. Identity values are built at runtime: tools/check-public-tree.sh
scans tests/ for unprovenanced 40/64-hex runs.

Run: python3 -I tests/test_release_preflight.py (needs git)
"""

import importlib.util
import os
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
TOOL = ROOT / "tools/release-preflight.py"
CHECKER = ROOT / "tools/check-release-inputs.py"
RECORD_MODULE = ROOT / "tools/release_record.py"
INPUTS = ROOT / "tools/release-package-inputs.txt"
RECORD = "docs/release-evidence-v1.5.md"
NOTES = "docs/release-notes-v1.5.md"

BASE_RECORD = """# Evidence

~~~text
status: {status}
candidate_source_sha: {candidate}
candidate_archive_sha256: {archive}
candidate_core_sha256: {core}
candidate_run_id: {run}
candidate_artifact_id: {artifact}
release_tag: {release_tag}
~~~
"""


class RepoCase(unittest.TestCase):
    """A temp git repo with a sanitized environment, shared by both modes."""

    def setUp(self) -> None:
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.repo = self.root / "repo"
        self.repo.mkdir()
        self.environment = {k: v for k, v in os.environ.items()
                            if not k.startswith("GIT_")}
        self.environment.update(
            GIT_CONFIG_GLOBAL="/dev/null", GIT_CONFIG_NOSYSTEM="1",
            GIT_AUTHOR_NAME="Test", GIT_AUTHOR_EMAIL="test@example.invalid",
            GIT_COMMITTER_NAME="Test", GIT_COMMITTER_EMAIL="test@example.invalid",
        )
        self.git("init", "-q", "-b", "main")

    def git(self, *arguments: str) -> str:
        return subprocess.run(
            ["git", *arguments], cwd=self.repo, env=self.environment,
            check=True, capture_output=True, text=True).stdout.strip()

    def write(self, relative: str, text: str) -> None:
        path = self.repo / relative
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8")

    def record(self, status: str, candidate: str,
               release_tag: str = "pending") -> str:
        return BASE_RECORD.format(
            status=status, candidate=candidate, archive="b" * 64,
            core="c" * 64, run="1234567890", artifact="424242",
            release_tag=release_tag)


class LocalMode(RepoCase):
    def setUp(self) -> None:
        super().setUp()
        # PATH holds only a symlink to the real git: no ambient gh can decide a
        # control, and the tool's "gh not available" branch is deterministic.
        git_path = shutil.which("git")
        self.assertIsNotNone(git_path, "git must be on PATH for this suite")
        self.bin = self.root / "bin"
        self.bin.mkdir()
        (self.bin / "git").symlink_to(git_path)
        self.environment["PATH"] = str(self.bin)

        self.write("README.md", "public\n")
        self.write("src/host/example.c", "int main(void) { return 0; }\n")
        self.write(NOTES, "notes\n")
        self.write("tools/release-package-inputs.txt",
                   INPUTS.read_text(encoding="utf-8"))
        self.write("tools/check-release-inputs.py",
                   CHECKER.read_text(encoding="utf-8"))
        self.write("tools/release_record.py",
                   RECORD_MODULE.read_text(encoding="utf-8"))
        self.write(RECORD, self.record("pending", "0" * 40))
        self.git("add", "-A")
        self.git("commit", "-q", "-m", "candidate")
        self.candidate = self.git("rev-parse", "HEAD")

    def accept(self, candidate: str | None = None) -> None:
        self.write(RECORD, self.record("accepted", candidate or self.candidate))
        self.git("add", "-A")
        self.git("commit", "-q", "-m", "acceptance record")

    def add_gh_stub(self, *, repo_view: int, release: str = "{}") -> None:
        stub = self.bin / "gh"
        stub.write_text(
            "#!/bin/sh\n"
            'case "$1" in\n'
            "  repo) printf '%s\\n' 'szTheory/ballercade'; "
            f"exit {repo_view} ;;\n"
            f"  api) printf '%s\\n' '{release}'; exit 0 ;;\n"
            "  *) exit 2 ;;\n"
            "esac\n",
            encoding="utf-8")
        stub.chmod(0o755)

    def run_tool(self) -> subprocess.CompletedProcess:
        return subprocess.run(
            [sys.executable, "-I", str(TOOL), "--mode", "local",
             "--tag", "v1.5", "--repo", str(self.repo)],
            cwd=self.repo, env=self.environment, capture_output=True, text=True)

    def test_accepted_ancestor_passes_and_skips_absent_gh(self) -> None:
        # The positive control: an accepted record on a descendant commit, no
        # closeout suite in the temp tree, and no gh to ask.
        self.write(NOTES, "notes with the accepted outcome\n")
        self.accept()
        result = self.run_tool()
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn("skipped: no closeout suite in", result.stderr)
        self.assertIn("skipped: gh not available", result.stderr)
        self.assertIn("OK: v1.5 is ready to tag", result.stdout)

    def test_missing_notes_file_is_refused(self) -> None:
        (self.repo / NOTES).unlink()
        result = self.run_tool()
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        self.assertIn(NOTES, result.stderr)
        self.assertIn("is missing", result.stderr)

    def test_pending_status_is_refused(self) -> None:
        result = self.run_tool()
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        self.assertIn("not 'accepted'", result.stderr)

    def test_non_ancestor_candidate_is_refused(self) -> None:
        self.git("checkout", "-q", "--orphan", "side")
        self.git("rm", "-q", "-rf", "--cached", ".")
        for path in ("README.md", "src/host/example.c", NOTES):
            self.write(path, "side\n")
        self.write("tools/release-package-inputs.txt",
                   INPUTS.read_text(encoding="utf-8"))
        self.write(RECORD, self.record("accepted", self.candidate))
        self.git("add", "-A")
        self.git("commit", "-q", "-m", "unrelated root")
        result = self.run_tool()
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        self.assertIn("does not descend", result.stderr)
        # A root commit has zero parents, so the parent-count diagnostic cannot
        # call it a squash-like single-parent commit and says only that the tag
        # does not descend.
        self.assertNotIn("is not a merge commit", result.stderr)

    def test_single_parent_non_ancestor_tag_names_the_merge_commit_cause(self) -> None:
        # A squash or rebase merge leaves one ordinary commit on main, so the
        # accepted candidate can never be an ancestor. The diagnostic must name
        # that cause instead of reporting only the ancestry failure.
        self.git("checkout", "-q", "--orphan", "side")
        self.git("rm", "-q", "-rf", "--cached", ".")
        for path in ("README.md", "src/host/example.c", NOTES):
            self.write(path, "side\n")
        self.write("tools/release-package-inputs.txt",
                   INPUTS.read_text(encoding="utf-8"))
        self.write(RECORD, self.record("accepted", self.candidate))
        self.git("add", "-A")
        self.git("commit", "-q", "-m", "unrelated root")
        # One further commit gives the tag tip exactly one parent: the
        # squash-like shape, not the zero-parent root above.
        self.write("docs/scratch.md", "squashed onto main\n")
        self.git("add", "-A")
        self.git("commit", "-q", "-m", "squash-like commit")
        tip = self.git("rev-parse", "HEAD")
        self.assertEqual(
            len(self.git("rev-list", "--parents", "-n", "1", tip).split()), 2)

        result = self.run_tool()
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        self.assertIn("is not a merge commit", result.stderr)
        self.assertIn("squash or rebase", result.stderr)
        self.assertIn("merge commit on main", result.stderr)
        # The generic branch would be this exact sentence and nothing else.
        generic = (f"REFUSE: the tag {tip[:12]} does not descend from the "
                   f"accepted candidate {self.candidate[:12]}.")
        self.assertNotIn(generic, result.stderr)

    def test_two_parent_merge_commit_that_descends_passes(self) -> None:
        # The positive control: the candidate is accepted on main, a topic
        # branch changes only a non-package-input path, and a merge commit
        # brings it back. The tag tip then has two parents and the candidate is
        # an ancestor, so nothing about the merge is refused.
        self.write(NOTES, "notes with the accepted outcome\n")
        self.accept()
        self.git("switch", "-q", "-c", "topic")
        self.write("docs/scratch.md", "a change that reaches no package input\n")
        self.git("add", "-A")
        self.git("commit", "-q", "-m", "topic change")
        self.git("switch", "-q", "main")
        self.git("merge", "-q", "--no-ff", "-m", "merge topic", "topic")
        self.assertEqual(
            len(self.git("rev-list", "--parents", "-n", "1", "HEAD").split()), 3)

        result = self.run_tool()
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        # The preflight forwards the checker's output only on a refusal, so the
        # local success line is the proof the ancestry check passed.
        self.assertIn("OK: v1.5 is ready to tag", result.stdout)
        self.assertNotIn("merge commit", result.stderr)

    def test_changed_package_input_is_refused(self) -> None:
        self.write("src/host/example.c", "int main(void) { return 1; }\n")
        self.accept()
        result = self.run_tool()
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        self.assertIn("REFUSE: package inputs changed", result.stderr)

    def test_published_tag_is_refused(self) -> None:
        self.write(NOTES, "notes with the accepted outcome\n")
        self.accept()
        self.add_gh_stub(repo_view=0, release='{"draft": false}')
        result = self.run_tool()
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        self.assertIn("already exists on szTheory/ballercade", result.stderr)

    def test_gh_without_a_remote_is_skipped(self) -> None:
        self.write(NOTES, "notes with the accepted outcome\n")
        self.accept()
        self.add_gh_stub(repo_view=1)
        result = self.run_tool()
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn("skipped: gh cannot resolve the repository", result.stderr)
        self.assertIn("OK: v1.5 is ready to tag", result.stdout)

    def test_existing_origin_tag_is_refused(self) -> None:
        self.write(NOTES, "notes with the accepted outcome\n")
        self.accept()
        self.git("tag", "v1.5")
        self.git("remote", "add", "origin", self.repo.as_uri())
        result = self.run_tool()
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        self.assertIn("already exists on origin", result.stderr)


class CiMode(RepoCase):
    def setUp(self) -> None:
        super().setUp()
        self.write(RECORD, self.record("accepted", "a" * 40))
        self.git("add", "-A")
        self.git("commit", "-q", "-m", "accepted record")
        self.git("tag", "v1.5")
        self.fixtures = self.root / "fixtures"
        self.fixtures.mkdir()
        self.bin = self.root / "bin"
        self.bin.mkdir()
        stub = self.bin / "gh"
        stub.write_text(
            "#!/bin/sh\n"
            'case "$*" in\n'
            "  *actions/artifacts/*) mode=$STUB_ARTIFACT ;;\n"
            "  *releases/tags/*) mode=$STUB_RELEASE ;;\n"
            '  *) echo "unexpected gh arguments: $*" >&2; exit 2 ;;\n'
            "esac\n"
            'case "$mode" in\n'
            '  ok:*) cat "$STUB_DIR/${mode#ok:}"; exit 0 ;;\n'
            "  404) echo 'gh: Not Found (HTTP 404)' >&2; exit 1 ;;\n"
            "  403) echo 'gh: Forbidden (HTTP 403)' >&2; exit 1 ;;\n"
            "  bad-json) printf 'not json'; exit 0 ;;\n"
            '  *) echo "unknown stub mode: $mode" >&2; exit 2 ;;\n'
            "esac\n",
            encoding="utf-8")
        stub.chmod(0o755)
        self.environment["PATH"] = (
            str(self.bin) + os.pathsep + os.environ.get("PATH", ""))

    def artifact(self, **overrides) -> dict:
        data = {
            "id": 424242,
            "expired": False,
            "expires_at": "2099-01-01T00:00:00Z",
            "digest": "sha256:" + "b" * 64,
            "workflow_run": {"id": 1234567890, "head_sha": "a" * 40},
        }
        data.update(overrides)
        return data

    def fixture(self, name: str, data) -> str:
        (self.fixtures / name).write_text(
            __import__("json").dumps(data), encoding="utf-8")
        return f"ok:{name}"

    def run_ci(self, artifact_mode: str, release_mode: str) -> subprocess.CompletedProcess:
        environment = dict(self.environment)
        environment["STUB_ARTIFACT"] = artifact_mode
        environment["STUB_RELEASE"] = release_mode
        environment["STUB_DIR"] = str(self.fixtures)
        return subprocess.run(
            [sys.executable, "-I", str(TOOL), "--mode", "ci",
             "--tag", "v1.5", "--repo", str(self.repo),
             "--github-repo", "szTheory/ballercade"],
            cwd=self.repo, env=environment, capture_output=True, text=True)

    def test_live_candidate_and_absent_release_pass(self) -> None:
        live = self.fixture("live.json", self.artifact())
        result = self.run_ci(live, "404")
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn("no published release", result.stdout)

    def test_expired_artifact_is_refused(self) -> None:
        expired = self.fixture("expired.json", self.artifact(expired=True))
        result = self.run_ci(expired, "404")
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        self.assertIn("expired", result.stderr)

    def test_past_expires_at_is_refused(self) -> None:
        past = self.fixture(
            "past.json", self.artifact(expires_at="2000-01-01T00:00:00Z"))
        result = self.run_ci(past, "404")
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        self.assertIn("expired at", result.stderr)

    def test_naive_expires_at_is_a_usage_error(self) -> None:
        # A timestamp without an offset parses but cannot be compared to an
        # aware now(); that is unparseable input (exit 2), not a traceback.
        naive = self.fixture(
            "naive.json", self.artifact(expires_at="2099-01-01T00:00:00"))
        result = self.run_ci(naive, "404")
        self.assertEqual(result.returncode, 2, result.stdout + result.stderr)
        self.assertIn("no timezone", result.stderr)

    def test_absent_artifact_is_refused(self) -> None:
        result = self.run_ci("404", "404")
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        self.assertIn("is absent", result.stderr)

    def test_wrong_run_is_refused(self) -> None:
        wrong = self.fixture(
            "wrong-run.json",
            self.artifact(workflow_run={"id": 999, "head_sha": "a" * 40}))
        result = self.run_ci(wrong, "404")
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        self.assertIn("candidate_run_id", result.stderr)

    def test_wrong_head_is_refused(self) -> None:
        wrong = self.fixture(
            "wrong-head.json",
            self.artifact(workflow_run={"id": 1234567890, "head_sha": "d" * 40}))
        result = self.run_ci(wrong, "404")
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        self.assertIn("candidate_source_sha", result.stderr)

    def test_wrong_digest_is_refused(self) -> None:
        wrong = self.fixture(
            "wrong-digest.json", self.artifact(digest="sha256:" + "e" * 64))
        result = self.run_ci(wrong, "404")
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        self.assertIn("candidate_archive_sha256", result.stderr)

    def test_draft_release_passes(self) -> None:
        live = self.fixture("live.json", self.artifact())
        draft = self.fixture("draft.json", {"draft": True})
        result = self.run_ci(live, draft)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn("mutable draft release", result.stdout)

    def test_published_release_is_refused(self) -> None:
        live = self.fixture("live.json", self.artifact())
        published = self.fixture("published.json", {"draft": False})
        result = self.run_ci(live, published)
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        self.assertIn("already published", result.stderr)

    def test_forbidden_release_read_is_refused(self) -> None:
        live = self.fixture("live.json", self.artifact())
        result = self.run_ci(live, "403")
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        self.assertIn("cannot read", result.stderr)

    def test_absent_gh_is_a_clean_refusal(self) -> None:
        # The ci mode must refuse cleanly, not raise a FileNotFoundError
        # traceback, when gh is not installed.
        git_path = shutil.which("git")
        self.assertIsNotNone(git_path, "git must be on PATH for this suite")
        git_only = self.root / "git-only"
        git_only.mkdir()
        (git_only / "git").symlink_to(git_path)
        environment = dict(self.environment)
        environment["PATH"] = str(git_only)
        result = subprocess.run(
            [sys.executable, "-I", str(TOOL), "--mode", "ci",
             "--tag", "v1.5", "--repo", str(self.repo),
             "--github-repo", "szTheory/ballercade"],
            cwd=self.repo, env=environment, capture_output=True, text=True)
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        self.assertIn("gh is not installed", result.stderr)
        self.assertNotIn("Traceback", result.stderr)

    def test_unparseable_artifact_json_is_a_usage_error(self) -> None:
        result = self.run_ci("bad-json", "404")
        self.assertEqual(result.returncode, 2, result.stdout + result.stderr)
        self.assertIn("cannot parse", result.stderr)


class TagShape(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        spec = importlib.util.spec_from_file_location("release_preflight", TOOL)
        if spec is None or spec.loader is None:
            raise AssertionError(f"cannot load {TOOL}")
        module = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(module)
        cls.module = module

    def test_release_shapes_are_accepted(self) -> None:
        for tag in ("v1", "v1.6", "v1.7.0"):
            with self.subTest(tag=tag):
                self.assertIsNotNone(self.module.TAG_SHAPE.fullmatch(tag))

    def test_malformed_tags_are_refused(self) -> None:
        # The value is passed as --tag=--repo so argparse does not read it as an
        # option; the tool must still refuse it by shape, not usage.
        cases = {
            "1.6": ["--tag", "1.6"],
            "v1..2": ["--tag", "v1..2"],
            "v1/2": ["--tag", "v1/2"],
            "option-shaped": ["--tag=--repo"],
            "empty": ["--tag", ""],
        }
        for label, arguments in cases.items():
            with self.subTest(label=label):
                result = subprocess.run(
                    [sys.executable, "-I", str(TOOL), "--mode", "local",
                     "--repo", ".", *arguments],
                    cwd=ROOT, capture_output=True, text=True)
                self.assertEqual(
                    result.returncode, 1, result.stdout + result.stderr)
                self.assertIn("not a release tag", result.stderr)


if __name__ == "__main__":
    unittest.main()
