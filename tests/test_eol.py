#!/usr/bin/env python3
"""The tracked-file EOL scan must accept a clean global-rule checkout and refuse
every planted bad state, including the pre-6c9859f attribute set.

Most controls build a temp repository from the committed global rule and run in
a depth-1 checkout. The exception is test_attrs_source_pre_fix_fails, which
needs the historical commit 6c9859f^ in this checkout; it skips where that
commit is absent (every shallow CI checkout) or where Git lacks
check-attr --source, so the --attrs-source plumbing is covered locally rather
than in CI.

Run: python3 -I tests/test_eol.py (needs git and sh).
"""

import os
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SCRIPT = ROOT / "tools/check-eol.sh"
FIXTURE = ROOT / "tests/fixtures/gitattributes-pre-6c9859f"
GLOBAL = "* text=auto eol=lf\n"
PRE_FIX_COMMIT = "6c9859f"


def cr_offenders(root: Path, relatives: list[str]) -> list[str]:
    """Tracked paths that hold a CR and that `git grep -I` would not exempt.

    Mirrors check-eol.sh step 3: `git grep -I` skips content whose first 8000
    bytes hold a NUL, declared binary or not, so the byte scan must use the same
    criterion or the test and the gate can disagree on an undeclared binary
    asset.
    """
    offenders = []
    for relative in relatives:
        data = (root / relative).read_bytes()
        if b"\0" in data[:8000]:
            continue
        if b"\r" in data:
            offenders.append(relative)
    return offenders


class EolCase(unittest.TestCase):
    def setUp(self) -> None:
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.repo = Path(temporary.name) / "repo"
        self.repo.mkdir()
        self.environment = {k: v for k, v in os.environ.items() if not k.startswith("GIT_")}
        self.environment.update(
            GIT_CONFIG_GLOBAL=os.devnull, GIT_CONFIG_NOSYSTEM="1",
            GIT_AUTHOR_NAME="Test", GIT_AUTHOR_EMAIL="test@example.invalid",
            GIT_COMMITTER_NAME="Test", GIT_COMMITTER_EMAIL="test@example.invalid",
        )
        self.git("init", "-q", "-b", "main")
        # Every control starts from the committed global rule and has files for
        # each scan to classify; only then does the control plant its bad state.
        # Pin the newline: Path.write_text defaults to newline=None, which
        # writes CRLF on Windows and would fail the "clean" control there.
        (self.repo / ".gitattributes").write_text(GLOBAL, newline="\n")
        (self.repo / "README.md").write_text("public\n", newline="\n")
        (self.repo / "notes.txt").write_text("notes\n", newline="\n")
        self.git("add", ".gitattributes", "README.md", "notes.txt")
        self.git("commit", "-q", "-m", "global rule")

    def git(self, *arguments: str) -> str:
        return subprocess.run(
            ["git", *arguments], cwd=self.repo, env=self.environment,
            check=True, capture_output=True, text=True,
        ).stdout.strip()

    def run_scan(self, *arguments: str, repo: Path | None = None) -> subprocess.CompletedProcess:
        return subprocess.run(
            ["sh", str(SCRIPT), *arguments], cwd=repo or self.repo,
            env=self.environment, capture_output=True, text=True,
        )

    def plant_index(self, relative: str, data: bytes) -> None:
        # Bypass normalization so the index blob itself carries the bad bytes.
        blob = subprocess.run(
            ["git", "hash-object", "-w", "--no-filters", "--stdin"],
            cwd=self.repo, env=self.environment, input=data, check=True,
            capture_output=True,
        ).stdout.decode().strip()
        self.git("update-index", "--add", "--cacheinfo", f"100644,{blob},{relative}")

    def assert_failed(self, result: subprocess.CompletedProcess, fragment: str) -> None:
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        self.assertIn(fragment, result.stderr)


class EolScan(EolCase):
    def test_clean_checkout_passes(self) -> None:
        result = self.run_scan()
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn("check-eol: passed", result.stdout)

    def test_index_crlf_fails(self) -> None:
        self.plant_index("planted.txt", b"a\r\nb\r\n")
        self.assert_failed(self.run_scan(), "planted.txt")

    def test_index_mixed_fails(self) -> None:
        self.plant_index("planted.txt", b"a\r\nb\n")
        self.assert_failed(self.run_scan(), "planted.txt")

    def test_worktree_crlf_fails(self) -> None:
        (self.repo / "notes.txt").write_bytes(b"a\r\nb\r\n")
        self.git("add", "-f", "notes.txt")
        self.assert_failed(self.run_scan(), "notes.txt")

    def test_worktree_mixed_fails(self) -> None:
        (self.repo / "notes.txt").write_bytes(b"a\r\nb\n")
        self.git("add", "-f", "notes.txt")
        self.assert_failed(self.run_scan(), "notes.txt")

    def test_lone_cr_in_index_fails(self) -> None:
        # A lone CR makes git classify the blob i/-text w/-text, which the
        # four-state scan cannot see; only the byte scan catches it.
        self.plant_index("planted.txt", b"a\rb\nc\n")
        self.assert_failed(self.run_scan(), "planted.txt")

    def test_lone_cr_in_worktree_fails(self) -> None:
        (self.repo / "notes.txt").write_bytes(b"a\rb\n")
        self.assert_failed(self.run_scan(), "notes.txt")

    def test_pre_fix_fixture_fails(self) -> None:
        # The fixture has no global rule, so every path outside its three rules
        # is unspecified; references.tsv is the path the v1.6 fix was written for.
        (self.repo / ".gitattributes").write_bytes(FIXTURE.read_bytes())
        for relative in (
            "tools/reference/references.tsv",
            "docs/reference-evidence/generated-example-abababa.claim",
            "docs/reference-evidence/graphics-cart-abababa.claim",
        ):
            path = self.repo / relative
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text("clean\n", newline="\n")
            self.git("add", "-f", relative)
        self.assert_failed(self.run_scan(), "tools/reference/references.tsv")

    def test_over_broad_binary_glob_fails(self) -> None:
        # `binary` leaves eol=lf and only unsets text, so an eol-only assertion
        # would accept a markdown file swallowed by *.md binary. Its bytes are
        # text (no NUL), so the text=unset exemption must refuse it.
        with (self.repo / ".gitattributes").open("a", newline="\n") as attributes:
            attributes.write("*.md binary\n")
        self.assert_failed(self.run_scan(), "text=unset")

    def test_declared_binary_with_nul_passes(self) -> None:
        # A binary glob exists to let a real asset be tracked. A NUL-bearing
        # file is genuinely binary, so the text=unset rule exempts it, and the
        # CR bytes prove step 1 and the lone-CR scan exempt it too. This is the
        # positive counterpart to test_over_broad_binary_glob_fails.
        with (self.repo / ".gitattributes").open("a", newline="\n") as attributes:
            attributes.write("*.png binary\n")
        (self.repo / "shot.png").write_bytes(b"\x89PNG\r\n\x1a\n\x00\x00\r")
        self.git("add", "-f", "shot.png")
        result = self.run_scan()
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn("check-eol: passed", result.stdout)

    def test_declared_binary_index_text_not_masked_by_worktree_nul(self) -> None:
        # WR-01: tracked-content decisions must read the index blob. A text index
        # blob carrying CRLF must not be excused by a NUL-bearing working-tree
        # copy. Step 1 exempts the declared binary, so the refusal has to come
        # from step 2's index-based NUL test, not from step 1.
        with (self.repo / ".gitattributes").open("a", newline="\n") as attributes:
            attributes.write("*.png binary\n")
        self.plant_index("shot.png", b"a\r\nb\r\n")
        (self.repo / "shot.png").write_bytes(b"\x00\x00")
        result = self.run_scan()
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        self.assertIn("shot.png text=unset", result.stderr)
        self.assertNotIn("CRLF or mixed line endings in tracked files", result.stderr)

    def test_cr_scan_exempts_nul_exactly_like_git_grep(self) -> None:
        # WR-02: the fresh-clone byte scan must exempt exactly what `git grep -I`
        # exempts — any NUL-bearing content, declared or not. An undeclared
        # binary asset (extension outside every glob) with a CR passes the gate,
        # so it must not be reported by the scan.
        (self.repo / "asset.dat").write_bytes(b"\x00\r")
        self.git("add", "asset.dat")
        (self.repo / "notes.txt").write_bytes(b"a\rb\n")
        relatives = [r for r in self.git("ls-files", "-z").split("\0") if r]
        self.assertEqual(cr_offenders(self.repo, relatives), ["notes.txt"])
        self.assertEqual(
            self.git("grep", "-I", "-l", "-e", "\r").splitlines(), ["notes.txt"]
        )

    @unittest.skipIf(
        os.name == "nt",
        "colon is not a legal Windows filename (open() would target an NTFS "
        "alternate data stream on a missing base file)",
    )
    def test_colon_space_path_is_not_skipped(self) -> None:
        # Step 2 parses check-attr output positionally. awk -F': ' gave NF == 4
        # for a path containing ": " and silently ignored its eol rule, letting
        # a non-lf rule hide behind the filename.
        with (self.repo / ".gitattributes").open("a", newline="\n") as attributes:
            attributes.write("x*.txt text eol=crlf\n")
        (self.repo / "x: y.txt").write_text("a\nb\n", newline="\n")
        self.git("add", "-f", "x: y.txt")
        self.assert_failed(self.run_scan(), "x: y.txt eol=crlf")

    def test_attrs_source_pre_fix_fails(self) -> None:
        # git check-attr --source landed in Git 2.40; an older Git fails
        # argument parsing rather than skipping, so probe the capability first.
        capability = subprocess.run(
            ["git", "-C", str(ROOT), "check-attr", "--source=HEAD", "text", "--", "."],
            env=self.environment, capture_output=True,
        )
        if capability.returncode != 0:
            self.skipTest("git check-attr --source is unsupported by this Git")
        guard = subprocess.run(
            ["git", "-C", str(ROOT), "cat-file", "-e", f"{PRE_FIX_COMMIT}^^{{commit}}"],
            env=self.environment, capture_output=True,
        )
        if guard.returncode != 0:
            self.skipTest(f"{PRE_FIX_COMMIT}^ is absent from this checkout")
        result = self.run_scan("--attrs-source", f"{PRE_FIX_COMMIT}^", repo=ROOT)
        self.assert_failed(result, "tools/reference/references.tsv")


class FreshClone(unittest.TestCase):
    """EOL-01: a fresh core.autocrlf=true checkout of this repository is LF."""

    def setUp(self) -> None:
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.clone = Path(temporary.name) / "clone"
        self.environment = {k: v for k, v in os.environ.items() if not k.startswith("GIT_")}
        self.environment.update(GIT_CONFIG_GLOBAL=os.devnull, GIT_CONFIG_NOSYSTEM="1")
        # Skip only when ROOT is not a git repository at all (e.g. an extracted
        # source tree). Any other clone failure must fail the lane rather than
        # silently dropping the fresh-checkout control.
        probe = subprocess.run(
            ["git", "-C", str(ROOT), "rev-parse", "--git-dir"],
            env=self.environment, capture_output=True, text=True,
        )
        if probe.returncode != 0:
            self.skipTest(f"{ROOT} is not a git repository")
        # A local file:// clone reads committed objects only, so this measures
        # the repository as a fresh checkout would see it. Pass autocrlf
        # explicitly because the clean environment has no user config.
        cloned = subprocess.run(
            ["git", "-c", "core.autocrlf=true", "clone", "-q", "--depth", "1",
             ROOT.as_uri(), str(self.clone)],
            env=self.environment, capture_output=True, text=True,
        )
        if cloned.returncode != 0:
            self.fail(f"cannot clone {ROOT} locally: {cloned.stderr.strip()}")

    def git(self, *arguments: str) -> str:
        return subprocess.run(
            ["git", "-C", str(self.clone), *arguments], env=self.environment,
            check=True, capture_output=True, text=True,
        ).stdout

    def test_fresh_autocrlf_checkout_is_lf_without_lone_cr(self) -> None:
        eol = self.git("ls-files", "--eol").splitlines()
        offenders = [
            line for line in eol
            if set(line.split()[:2]) & {"i/crlf", "i/mixed", "w/crlf", "w/mixed"}
        ]
        self.assertEqual(offenders, [], "\n".join(offenders))
        # A lone CR makes git classify the file -text, so the four-state scan
        # above cannot see it; read the checked-out bytes directly. Exempt any
        # NUL-bearing content, exactly as `git grep -I` does, so the test and
        # the gate cannot disagree on an undeclared binary asset.
        relatives = [r for r in self.git("ls-files", "-z").split("\0") if r]
        with_cr = cr_offenders(self.clone, relatives)
        self.assertEqual(with_cr, [], "lone CR in tracked files: " + ", ".join(with_cr))

    def test_renormalize_stages_no_tracked_blob_change(self) -> None:
        # At the committed HEAD a fresh clone needs no renormalization; any
        # status line here means a tracked blob still carries CRLF.
        self.git("add", "--renormalize", ".")
        self.assertEqual(self.git("status", "--porcelain"), "")


if __name__ == "__main__":
    unittest.main()
