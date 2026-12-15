#!/usr/bin/env python3
"""The public-tree guard and the candidate verifier must refuse reserved paths
and inputs other than the generated pair.

Run: python3 tests/test_public_boundary.py (needs git, sh and a C compiler).
"""

import hashlib
import json
import os
import subprocess
import sys
import tempfile
import unittest
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
GUARD = ROOT / "tools/check-public-tree.sh"
VERIFIER = ROOT / "tools/verify-deck-candidate.py"
BOOT = "smoke/system/ballercade-boot.bin"
CART = "smoke/ballercade-cart.bin"
CORE = "core/ballercade_libretro.so"
DOCUMENTS = (
    "THIRD-PARTY-NOTICES.md",
    "docs/stock-home.md",
    "docs/libretro-harness.md",
    "docs/steam-deck-candidate.md",
)


def digest(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


class PublicTreeGuard(unittest.TestCase):
    def setUp(self) -> None:
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.scratch = Path(temporary.name)
        self.environment = {k: v for k, v in os.environ.items() if not k.startswith("GIT_")}
        self.environment.update(
            GIT_CONFIG_GLOBAL=os.devnull, GIT_CONFIG_NOSYSTEM="1",
            GIT_AUTHOR_NAME="Test", GIT_AUTHOR_EMAIL="test@example.invalid",
            GIT_COMMITTER_NAME="Test", GIT_COMMITTER_EMAIL="test@example.invalid",
        )
        self.repo = self.new_repo("repo")

    def git(self, *arguments: str, repo: Path | None = None) -> str:
        return subprocess.run(
            ["git", *arguments], cwd=repo or self.repo, env=self.environment,
            check=True, capture_output=True, text=True,
        ).stdout.strip()

    def new_repo(self, name: str) -> Path:
        repo = self.scratch / name
        repo.mkdir()
        self.git("init", "-q", "-b", "main", repo=repo)
        (repo / "README.md").write_text("public\n")
        self.git("add", "README.md", repo=repo)
        self.git("commit", "-q", "-m", "public", repo=repo)
        return repo

    def add(self, relative: str, repo: Path | None = None) -> None:
        path = (repo or self.repo) / relative
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text("synthetic\n")
        self.git("add", "-f", relative, repo=repo)

    def accepts(self, *arguments: str, repo: Path | None = None) -> bool:
        result = subprocess.run(
            ["sh", str(GUARD), *arguments], cwd=repo or self.repo,
            env=self.environment, capture_output=True, text=True,
        )
        if result.returncode != 0:
            self.assertEqual(result.returncode, 1, result.stderr)
        return result.returncode == 0

    def test_public_tree_is_accepted(self) -> None:
        self.add("src/machine.c")
        self.git("commit", "-q", "-m", "source")
        self.assertTrue(self.accepts("--index"))
        self.assertTrue(self.accepts("--history", "HEAD"))

    def test_reserved_paths_are_refused(self) -> None:
        paths = (".planning/notes.md", ".local/input.bin", ".gsd/state.json", ".Local/input.bin")
        for number, relative in enumerate(paths):
            with self.subTest(relative):
                repo = self.new_repo(f"reserved-{number}")
                self.add(relative, repo)
                self.assertFalse(self.accepts("--index", repo=repo))
                self.git("commit", "-q", "-m", "leak", repo=repo)
                self.assertFalse(self.accepts("--history", "HEAD", repo=repo))

    def test_deleted_private_file_is_still_refused_in_history(self) -> None:
        self.add(".local/input.bin")
        self.git("commit", "-q", "-m", "leak")
        self.git("rm", "-q", ".local/input.bin")
        self.git("commit", "-q", "-m", "remove")
        self.assertTrue(self.accepts("--index"))
        self.assertFalse(self.accepts("--history", "HEAD"))

    def test_private_file_removed_on_a_merged_branch_is_still_refused(self) -> None:
        # The merged tree matches main, so simplified history would skip the branch.
        self.git("checkout", "-q", "-b", "side")
        self.add(".local/input.bin")
        self.git("commit", "-q", "-m", "leak")
        self.git("rm", "-q", ".local/input.bin")
        self.git("commit", "-q", "-m", "remove")
        self.git("checkout", "-q", "main")
        self.git("merge", "-q", "--no-ff", "-m", "merge", "side")
        self.assertFalse(self.accepts("--history", "HEAD"))

    def test_path_introduced_by_a_merge_commit_is_refused(self) -> None:
        self.git("checkout", "-q", "-b", "side")
        self.add("side.txt")
        self.git("commit", "-q", "-m", "side")
        self.git("checkout", "-q", "main")
        self.add("main.txt")
        self.git("commit", "-q", "-m", "main")
        self.git("merge", "-q", "--no-commit", "--no-ff", "side")
        self.add(".local/input.bin")
        self.git("commit", "-q", "-m", "merge")
        self.assertFalse(self.accepts("--history", "HEAD"))

    def test_planning_gitlink_is_refused(self) -> None:
        commit = self.git("rev-parse", "HEAD")
        self.git("update-index", "--add", "--cacheinfo", f"160000,{commit},.planning")
        self.assertFalse(self.accepts("--index"))

    def test_shallow_history_is_refused(self) -> None:
        self.add("second.txt")
        self.git("commit", "-q", "-m", "second")
        self.git("clone", "-q", "--depth", "1", self.repo.as_uri(), "shallow", repo=self.scratch)
        self.assertFalse(self.accepts("--history", "HEAD", repo=self.scratch / "shallow"))


class CandidateVerifier(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            generator = Path(temporary) / "generate"
            boot, cart = Path(temporary) / "boot.bin", Path(temporary) / "cart.bin"
            subprocess.run(
                [os.environ.get("CC", "cc"), "-std=c17", "-o", str(generator),
                 str(ROOT / "tests/generate_fixture.c")], check=True,
            )
            subprocess.run([str(generator), str(boot), str(cart)], check=True)
            cls.boot, cls.cart = boot.read_bytes(), cart.read_bytes()

    def setUp(self) -> None:
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.scratch = Path(temporary.name)

    def candidate(self, boot: bytes | None = None, cart: bytes | None = None) -> dict[str, bytes]:
        """A package whose manifest and checksums agree with the bytes it holds.
        The verifier does not parse the core, so synthetic bytes stand in."""
        files = {name: (ROOT / name).read_bytes() for name in DOCUMENTS}
        files.update({CORE: b"synthetic core", BOOT: boot or self.boot, CART: cart or self.cart})
        manifest = {
            "schema_version": 1,
            "source_sha": "0" * 40,
            "target": {"os": "linux", "architecture": "x86_64"},
            "files": sorted([*files, "candidate-manifest.json", "SHA256SUMS"]),
            "fixture": {
                key: {"path": path, "size": 8192, "sha256": digest(files[path])}
                for key, path in (("boot", BOOT), ("cart", CART))
            },
            "harness": [
                {"mode": mode, "status": "passed", "module": CORE, "boot": BOOT, "cart": CART}
                for mode in ("normal", "boundaries")
            ],
            "core_sha256": digest(files[CORE]),
        }
        files["candidate-manifest.json"] = json.dumps(manifest).encode()
        files["SHA256SUMS"] = "".join(
            f"{digest(files[name])}  {name}\n" for name in sorted(files)
        ).encode()
        return files

    def verify(self, files: dict[str, bytes], archive: bool = False) -> subprocess.CompletedProcess:
        if archive:
            target = self.scratch / "candidate.zip"
            with zipfile.ZipFile(target, "w") as package:
                for name, data in files.items():
                    package.writestr(name, data)
        else:
            target = Path(tempfile.mkdtemp(dir=self.scratch))
            for name, data in files.items():
                (target / name).parent.mkdir(parents=True, exist_ok=True)
                (target / name).write_bytes(data)
        return subprocess.run(
            [sys.executable, "-I", str(VERIFIER), str(target)], capture_output=True, text=True,
        )

    def assert_refused(self, result: subprocess.CompletedProcess, reason: str) -> None:
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        self.assertIn(reason, result.stderr)

    def test_generated_inputs_are_accepted_and_match_the_packaging_pins(self) -> None:
        for archive in (False, True):
            result = self.verify(self.candidate(), archive)
            self.assertEqual(result.returncode, 0, result.stderr)
        workflow = (ROOT / ".github/workflows/deck-candidate.yml").read_text()
        self.assertIn(digest(self.boot), workflow)
        self.assertIn(digest(self.cart), workflow)

    def test_unlisted_file_is_refused(self) -> None:
        files = self.candidate()
        files["smoke/other.bin"] = bytes(8192)
        self.assert_refused(self.verify(files), "unexpected file")
        self.assert_refused(self.verify(files, archive=True), "unexpected ZIP file")

    def test_substituted_input_is_refused_even_with_matching_records(self) -> None:
        for name in ("boot", "cart"):
            with self.subTest(name):
                files = self.candidate(**{name: bytes(8192)})
                self.assert_refused(self.verify(files), "fixture")


if __name__ == "__main__":
    unittest.main()
