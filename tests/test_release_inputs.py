#!/usr/bin/env python3
"""The release-input checker must accept an acceptance-only descendant commit
and refuse a changed package input or a tag that does not descend from the
accepted candidate.

Run: python3 -I tests/test_release_inputs.py (needs git)
"""

import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
CHECKER = ROOT / "tools/check-release-inputs.py"
INPUTS = ROOT / "tools/release-package-inputs.txt"
RECORD = "docs/release-evidence-v1.5.md"
NOTES = "docs/release-notes-v1.5.md"

BASE_RECORD = """# Evidence

~~~text
status: {status}
candidate_source_sha: {candidate}
candidate_archive_sha256: {archive}
candidate_core_sha256: {core}
release_tag: pending
public_download_verified: pending
~~~
"""


class ReleaseInputCase(unittest.TestCase):
    def setUp(self) -> None:
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.repo = Path(temporary.name) / "repo"
        self.repo.mkdir()
        self.environment = {k: v for k, v in __import__("os").environ.items()
                            if not k.startswith("GIT_")}
        self.environment.update(
            GIT_CONFIG_GLOBAL="/dev/null", GIT_CONFIG_NOSYSTEM="1",
            GIT_AUTHOR_NAME="Test", GIT_AUTHOR_EMAIL="test@example.invalid",
            GIT_COMMITTER_NAME="Test", GIT_COMMITTER_EMAIL="test@example.invalid",
        )
        self.git("init", "-q", "-b", "main")
        self.write("README.md", "public\n")
        self.write("src/host/example.c", "int main(void) { return 0; }\n")
        self.write("docs/release-notes-v1.5.md", "notes\n")
        self.write("tools/release-package-inputs.txt",
                   INPUTS.read_text(encoding="utf-8"))
        self.write(RECORD, self.record("pending", "0" * 40))
        self.git("add", "-A")
        self.git("commit", "-q", "-m", "candidate")
        self.candidate = self.git("rev-parse", "HEAD")

    def git(self, *arguments: str) -> str:
        return subprocess.run(
            ["git", *arguments], cwd=self.repo, env=self.environment,
            check=True, capture_output=True, text=True).stdout.strip()

    def write(self, relative: str, text: str) -> None:
        path = self.repo / relative
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8")

    def record(self, status: str, candidate: str) -> str:
        return BASE_RECORD.format(
            status=status, candidate=candidate, archive="a" * 64, core="b" * 64)

    def accept(self, candidate: str | None = None) -> None:
        self.write(RECORD, self.record("accepted", candidate or self.candidate))
        self.git("add", "-A")
        self.git("commit", "-q", "-m", "acceptance record")

    def run_checker(self, *extra: str) -> subprocess.CompletedProcess:
        return subprocess.run(
            [sys.executable, "-I", str(CHECKER),
             "--record", RECORD, "--inputs", "tools/release-package-inputs.txt",
             *extra],
            cwd=self.repo, env=self.environment, capture_output=True, text=True)

    def test_acceptance_only_commit_is_accepted(self) -> None:
        # The positive control: the record (and the notes) change, nothing else.
        self.write(NOTES, "notes with the accepted outcome\n")
        self.accept()
        result = self.run_checker()
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn("no package input changed", result.stdout)

    def test_tag_equal_to_the_candidate_is_accepted(self) -> None:
        self.accept()
        result = self.run_checker("--tag-ref", "HEAD")
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_changed_package_input_is_refused(self) -> None:
        self.write("src/host/example.c", "int main(void) { return 1; }\n")
        self.accept()
        result = self.run_checker()
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        self.assertIn("REFUSE: package inputs changed", result.stderr)
        self.assertIn("src/host/example.c", result.stderr)

    def test_non_ascii_input_path_is_refused(self) -> None:
        # git quotes a non-ASCII path by default, so an unquoted comparison
        # would see no match and let the input through.
        self.write("src/caf\u00e9.c", "int main(void) { return 2; }\n")
        self.accept()
        result = self.run_checker()
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        self.assertIn("src/caf\u00e9.c", result.stderr)

    def test_input_renamed_out_of_the_set_is_refused(self) -> None:
        # Rename detection would report only the destination, hiding that the
        # source input left the set.
        self.git("mv", "src/host/example.c", "docs/example.c")
        self.accept()
        result = self.run_checker()
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        self.assertIn("src/host/example.c", result.stderr)

    def test_record_outside_the_field_block_is_ignored(self) -> None:
        # The closeout gate parses only the ~~~text block; a divergent line
        # elsewhere must not satisfy the release checker.
        self.write("docs/side.md", "later\n")
        self.git("add", "-A")
        self.git("commit", "-q", "-m", "later")
        self.write(RECORD, "status: accepted\ncandidate_source_sha: "
                   + self.candidate + "\n\n~~~text\nstatus: pending\n~~~\n")
        self.git("add", "-A")
        self.git("commit", "-q", "-m", "outside block")
        result = self.run_checker()
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        self.assertIn("not 'accepted'", result.stderr)

    def test_changed_packaged_doc_is_refused(self) -> None:
        self.write("docs/stock-home.md", "changed claim\n")
        self.accept()
        result = self.run_checker()
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        self.assertIn("docs/stock-home.md", result.stderr)

    def test_tag_that_does_not_descend_is_refused(self) -> None:
        # An unrelated root commit can carry an accepted record naming the
        # candidate, but it does not descend from it.
        self.git("checkout", "-q", "--orphan", "side")
        self.git("rm", "-q", "-rf", "--cached", ".")
        for path in ("README.md", "src/host/example.c",
                     "docs/release-notes-v1.5.md"):
            self.write(path, "side\n")
        self.write("tools/release-package-inputs.txt",
                   INPUTS.read_text(encoding="utf-8"))
        self.write(RECORD, self.record("accepted", self.candidate))
        self.git("add", "-A")
        self.git("commit", "-q", "-m", "unrelated root")
        result = self.run_checker("--tag-ref", "HEAD")
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        self.assertIn("does not descend", result.stderr)

    def test_pending_record_is_refused(self) -> None:
        self.write("docs/side.md", "later\n")
        self.git("add", "-A")
        self.git("commit", "-q", "-m", "later")
        result = self.run_checker()
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        self.assertIn("not 'accepted'", result.stderr)

    def test_mismatched_candidate_argument_is_refused(self) -> None:
        self.accept()
        result = self.run_checker("--candidate-sha", "1" * 40)
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        self.assertIn("does not match the evidence record", result.stderr)


if __name__ == "__main__":
    unittest.main()
