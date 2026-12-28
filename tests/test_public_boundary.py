#!/usr/bin/env python3
"""The public-tree guard and the candidate verifier must refuse reserved paths
and inputs other than the generated pair.

Run: python3 tests/test_public_boundary.py (needs git, sh and a C compiler).
"""

import hashlib
import importlib.util
import json
import os
import re
import subprocess
import sys
import tempfile
import unittest
import zipfile
from functools import lru_cache
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
GUARD = ROOT / "tools/check-public-tree.sh"
VERIFIER = ROOT / "tools/verify-deck-candidate.py"
CLAIM = ROOT / "tools/reference/check-claim.py"
REGISTRY = ROOT / "tools/reference/references.tsv"
README = ROOT / "docs/reference-evidence/README.md"
SCOPE = (
    "Reference-verified only: screen RAM, palette and port 0x08 value equal the "
    "pinned reference at the compared points of the named generated program."
)
INTERRUPT_SCOPE = (
    "Reference-verified only: the interrupt counter at screen address 0x4003 and "
    "the screen RAM and palette equal the pinned reference at the compared points "
    "of the shared graphics cart."
)
EXCLUSIONS = "audio,retail-interrupt-timing,hardware"
BOOT = "smoke/system/ballercade-boot.bin"
CART = "smoke/ballercade-cart.bin"
CORE = "core/ballercade_libretro.so"
INFO = "core/ballercade_libretro.info"
DOCUMENTS = (
    "THIRD-PARTY-NOTICES.md",
    "docs/stock-home.md",
    "docs/libretro-harness.md",
    "docs/steam-deck-candidate.md",
)
CONTROL_PROFILES = "docs/control-profiles.md"
DOCUMENTS_V5 = DOCUMENTS + (CONTROL_PROFILES,)


def digest(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


class GitCase(unittest.TestCase):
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

    def add_text(self, relative: str, text: str, repo: Path | None = None) -> None:
        path = (repo or self.repo) / relative
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text)
        self.git("add", "-f", relative, repo=repo)

    def run_guard(self, *arguments: str, repo: Path | None = None) -> subprocess.CompletedProcess:
        return subprocess.run(
            ["sh", str(GUARD), *arguments], cwd=repo or self.repo,
            env=self.environment, capture_output=True, text=True,
        )

    def accepts(self, *arguments: str, repo: Path | None = None) -> bool:
        result = self.run_guard(*arguments, repo=repo)
        if result.returncode != 0:
            self.assertEqual(result.returncode, 1, result.stderr)
        return result.returncode == 0



class PublicTreeGuard(GitCase):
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

    def test_nested_reserved_private_paths_are_refused(self) -> None:
        # :(top) alone matches only the root, so a nested src/.local or
        # docs/.planning used to pass both modes.
        for number, relative in enumerate(("src/.local/cart.bin",
                                           "docs/.planning/STATE.md",
                                           "tools/.gsd/state.json")):
            with self.subTest(relative):
                repo = self.new_repo(f"nested-{number}")
                self.add_text(relative, "secret\n", repo)
                self.assertFalse(self.accepts("--index", repo=repo))
                self.git("commit", "-q", "-m", "nested", repo=repo)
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

    def evidence(self, name: str, text: str, repo: Path | None = None) -> None:
        path = (repo or self.repo) / "docs/reference-evidence" / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text)
        self.git("add", "-f", f"docs/reference-evidence/{name}", repo=repo)

    def test_clean_record_and_documenting_readme_are_accepted(self) -> None:
        self.evidence("README.md", "Record names look like /x/example.bin (1999) and ~/y\n")
        self.evidence("generated-example-abababa.claim", "\n".join(record_lines()) + "\n")
        self.assertTrue(self.accepts("--index"))
        self.git("commit", "-q", "-m", "evidence")
        self.assertTrue(self.accepts("--history", "HEAD"))

    def test_records_with_paths_or_retail_names_are_refused(self) -> None:
        leaks = {
            "absolute": "program=/Users/example/title",
            "tilde": "program=~/example",
            "drive": "program=C:\\example\\title",
            "parent": "program=../example",
            "bin": "program=example.bin",
            "zip-year": "program=example-title.zip (1983)",
            "region": "program=example-title (USA)",
            "local": "note=.local",
        }
        for label, line in leaks.items():
            with self.subTest(label):
                repo = self.new_repo(f"leak-{label}")
                self.evidence("generated-example-abababa.claim", line + "\n", repo)
                self.assertFalse(self.accepts("--index", repo=repo))
                self.git("commit", "-q", "-m", "leak", repo=repo)
                self.assertFalse(self.accepts("--history", "HEAD", repo=repo))

    def test_history_scan_sees_added_lines_that_begin_with_plus_signs(self) -> None:
        # A line "++x" is diffed as "+++x"; it must not be mistaken for a file header.
        self.evidence("generated-example-abababa.claim", "++example.bin\n")
        self.git("commit", "-q", "-m", "leak")
        self.evidence("generated-example-abababa.claim", "format=ballercade-claim-1\n")
        self.git("commit", "-q", "-m", "clean")
        self.assertTrue(self.accepts("--index"))
        self.assertFalse(self.accepts("--history", "HEAD"))

    def drop_blob(self, relative: str, repo: Path | None = None) -> None:
        blob = self.git("rev-parse", f"HEAD:{relative}", repo=repo)
        loose = (repo or self.repo) / ".git/objects" / blob[:2] / blob[2:]
        loose.chmod(0o600)
        loose.unlink()

    def test_binary_evidence_record_in_history_is_refused(self) -> None:
        # A NUL-containing .claim must not hide a path from the history scan;
        # without --text the diff says only "Binary files differ".
        repo = self.new_repo("binary-claim")
        relative = "docs/reference-evidence/generated-example-abababa.claim"
        path = repo / relative
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(b"format=ballercade-claim-1\n\x00"
                         b"program=/Users/example/title.bin\n")
        self.git("add", "-f", relative, repo=repo)
        self.git("commit", "-q", "-m", "claim", repo=repo)
        self.assertFalse(self.accepts("--index", repo=repo))
        self.assertFalse(self.accepts("--history", "HEAD", repo=repo))
        self.git("rm", "-q", relative, repo=repo)
        self.git("commit", "-q", "-m", "remove", repo=repo)
        self.assertFalse(self.accepts("--history", "HEAD", repo=repo))

    def test_unreadable_history_object_is_not_a_clean_scan(self) -> None:
        self.evidence("generated-example-abababa.claim", "program=example.bin\n")
        self.git("commit", "-q", "-m", "leak")
        self.drop_blob("docs/reference-evidence/generated-example-abababa.claim")
        self.assertFalse(self.accepts("--history", "HEAD"))

    def test_unreadable_index_object_is_not_a_clean_scan(self) -> None:
        self.evidence("generated-example-abababa.claim", "program=example.bin\n")
        self.git("commit", "-q", "-m", "leak")
        self.drop_blob("docs/reference-evidence/generated-example-abababa.claim")
        self.assertFalse(self.accepts("--index"))

    def test_unreadable_source_object_is_not_a_clean_index_scan(self) -> None:
        # git grep exits 1 for both "no match" and "could not read an object".
        # Deleting a src/, tests/ or data/ blob must not read as a clean scan.
        for number, relative in enumerate(("src/host/example.c", "tests/example.c",
                                           "data/example.tsv")):
            with self.subTest(relative):
                repo = self.new_repo(f"unreadable-{number}")
                self.add_text(relative, "int main(void) { return 0; }\n", repo)
                self.git("commit", "-q", "-m", "source", repo=repo)
                self.drop_blob(relative, repo)
                result = self.run_guard("--index", repo=repo)
                self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
                self.assertIn("could not read Git objects", result.stderr)

    def test_allow_listed_match_does_not_mask_an_unreadable_blob(self) -> None:
        # git grep exits 0 when it matches one readable file even though another
        # tracked blob could not be read; the error reaches only stderr. The
        # allow-listed generated table always matches, so the mixed case must
        # still fail closed rather than report a clean scan.
        repo = self.new_repo("mixed-unreadable")
        self.add_text("src/content/control_table.inc",
                      "pin=" + "ab" * 20 + "\n", repo)
        self.add_text("src/leak.c",
                      'const char *digest = "' + "cafe" * 10 + '";\n',
                      repo)
        self.git("commit", "-q", "-m", "mixed", repo=repo)
        self.drop_blob("src/leak.c", repo)
        result = self.run_guard("--index", repo=repo)
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        self.assertIn("could not read Git objects", result.stderr)

    def test_unreadable_source_object_in_history_reports_the_scan_failure(self) -> None:
        # scan_failed must be defined before the hex scan uses it, so the
        # unreadable blob reports the intended message instead of exit 127.
        self.add_text("src/host/example.c", "int main(void) { return 0; }\n")
        self.git("commit", "-q", "-m", "source")
        self.drop_blob("src/host/example.c")
        result = self.run_guard("--history", "HEAD")
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        self.assertIn("could not read Git objects", result.stderr)

    def test_record_names_outside_the_generated_allow_list_are_refused(self) -> None:
        for number, name in enumerate(("wizard-of-wor-abababa.claim", "gorf-abababa.claim",
                                       "generated-abababa.claim", "Generated-x-abababa.claim",
                                       "generated-x-abababab.claim")):
            with self.subTest(name):
                repo = self.new_repo(f"name-{number}")
                self.evidence(name, "format=ballercade-claim-1\n", repo)
                self.assertFalse(self.accepts("--index", repo=repo))
                self.git("commit", "-q", "-m", "name", repo=repo)
                self.assertFalse(self.accepts("--history", "HEAD", repo=repo))

    def test_generated_and_shared_cart_record_names_are_accepted(self) -> None:
        for number, name in enumerate(("generated-x-abababa.claim", "graphics-cart-abababa.claim")):
            repo = self.new_repo(f"allowed-{number}")
            self.evidence(name, "format=ballercade-claim-1\n", repo)
            self.assertTrue(self.accepts("--index", repo=repo), name)

    def test_unlisted_extensions_and_spaced_region_tags_are_refused(self) -> None:
        for label, line in {
            "a26": "note=example.a26", "exe": "note=example.exe",
            "proto": "note=example-title (Proto)", "rev": "note=example-title (Rev A)",
            "multi": "note=example-title (Set 1, Alt)",
        }.items():
            with self.subTest(label):
                repo = self.new_repo(f"tag-{label}")
                self.evidence("generated-example-abababa.claim", line + "\n", repo)
                self.assertFalse(self.accepts("--index", repo=repo))
                self.git("commit", "-q", "-m", "leak", repo=repo)
                self.assertFalse(self.accepts("--history", "HEAD", repo=repo))

    def test_stray_file_in_the_evidence_directory_is_refused(self) -> None:
        self.evidence("notes.txt", "clean words\n")
        self.assertFalse(self.accepts("--index"))
        self.git("commit", "-q", "-m", "stray")
        self.assertFalse(self.accepts("--history", "HEAD"))

    def test_retail_style_record_name_is_refused(self) -> None:
        self.evidence("example-title (1983).bin.claim", "format=ballercade-claim-1\n")
        self.assertFalse(self.accepts("--index"))
        self.git("commit", "-q", "-m", "name")
        self.assertFalse(self.accepts("--history", "HEAD"))

    def test_deleted_record_is_still_refused_in_history(self) -> None:
        self.evidence("generated-example-abababa.claim", "program=example.bin\n")
        self.git("commit", "-q", "-m", "leak")
        self.git("rm", "-q", "docs/reference-evidence/generated-example-abababa.claim")
        self.git("commit", "-q", "-m", "remove")
        self.assertTrue(self.accepts("--index"))
        self.assertFalse(self.accepts("--history", "HEAD"))

    def test_path_outside_the_evidence_directory_is_accepted(self) -> None:
        path = self.repo / "docs/other.md"
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text("see /Users/example/file.bin (1999)\n")
        self.git("add", "docs/other.md")
        self.git("commit", "-q", "-m", "other")
        self.assertTrue(self.accepts("--index"))
        self.assertTrue(self.accepts("--history", "HEAD"))

    def test_unprovenanced_identity_literals_are_refused(self) -> None:
        cases = {
            "sha1-src": ("src/host/example.c", "a" * 40),
            "sha256-tests": ("tests/example.c", "b" * 64),
            "sha1-data": ("data/example.tsv", "c" * 40),
            "sha1-include": ("include/example.h", "a" * 40),
            "sha1-tools": ("tools/example.sh", "b" * 40),
            "sha1-docs": ("docs/example.md", "c" * 40),
            "uppercase": ("src/host/upper.c", "A" * 40),
        }
        for number, (label, (relative, literal)) in enumerate(cases.items()):
            with self.subTest(label):
                repo = self.new_repo(f"hex-leak-{number}")
                self.add_text(relative, f"note={literal}\n", repo)
                self.assertFalse(self.accepts("--index", repo=repo))
                self.git("commit", "-q", "-m", "leak", repo=repo)
                self.assertFalse(self.accepts("--history", "HEAD", repo=repo))

    def test_owner_derived_digest_without_a_provenance_row_is_refused(self) -> None:
        # A shipped source file carrying an owner-derived identity literal has no
        # provenance row, so the gate must refuse it at the index and in history.
        repo = self.new_repo("owner-derived")
        literal = "e" * 40
        self.add_text("src/host/owner-derived.c",
                      f'static const char *digest = "{literal}";\n', repo)
        self.assertFalse(self.accepts("--index", repo=repo))
        self.git("commit", "-q", "-m", "owner digest", repo=repo)
        self.assertFalse(self.accepts("--history", "HEAD", repo=repo))

    def test_identity_literal_in_a_binary_file_is_refused(self) -> None:
        # A tracked binary under the scanned paths can carry an ASCII 40-hex run.
        # git grep -I and a binary diff both skipped it, so the literal passed.
        repo = self.new_repo("binary-leak")
        blob = repo / "data" / "blob.bin"
        blob.parent.mkdir(parents=True, exist_ok=True)
        blob.write_bytes(b"\x00\x01" + ("cafe" * 10).encode() + b"\x00\xff")
        self.git("add", "-f", "data/blob.bin", repo=repo)
        self.git("commit", "-q", "-m", "binary", repo=repo)
        self.assertFalse(self.accepts("--index", repo=repo))
        self.assertFalse(self.accepts("--history", "HEAD", repo=repo))

    def test_allow_listed_identity_literals_are_accepted(self) -> None:
        paths = (
            "data/mame/astrocde.xml",
            "data/mame/PIN.txt",
            "data/controls/generated_fixtures.tsv",
            "src/content/control_table.inc",
            "tests/sha1_vectors.inc",
            "tests/libfuturo_web/expected.json",
            "docs/libfuturo-fit.md",
            "docs/libfuturo-qualification.md",
            "docs/libretro-harness.md",
            "docs/reference-oracle-spike.md",
            "docs/release-evidence-v1.5.md",
            "docs/release-evidence-v1.6.md",
            "docs/release-evidence-v1.7.md",
            "docs/release-evidence-v1.7.1.md",
            "docs/stock-home.md",
            "tools/reference/README.md",
            "tools/reference/references.tsv",
            "tools/reference/test-oracle-guards.sh",
            "tools/run-reference-compare.sh",
            "tools/test-libfuturo-provider.sh",
            "tools/verify-deck-candidate.py",
        )
        for number, relative in enumerate(paths):
            with self.subTest(relative):
                repo = self.new_repo(f"hex-allowed-{number}")
                self.add_text(relative, f"note={'d' * 40}\n", repo)
                self.assertTrue(self.accepts("--index", repo=repo))
                self.git("commit", "-q", "-m", "allowed", repo=repo)
                self.assertTrue(self.accepts("--history", "HEAD", repo=repo))

    def test_identity_literals_outside_scope_and_near_misses_are_accepted(self) -> None:
        cases = {
            "39": ("src/host/near.c", "f" * 39),
            "41": ("src/host/near.c", "a" * 41),
            "48": ("src/host/near.c", "b" * 48),
            "63": ("src/host/near.c", "c" * 63),
            "65": ("src/host/near.c", "d" * 65),
        }
        for number, (label, (relative, literal)) in enumerate(cases.items()):
            with self.subTest(label):
                repo = self.new_repo(f"hex-ok-{number}")
                self.add_text(relative, f"note={literal}\n", repo)
                self.assertTrue(self.accepts("--index", repo=repo))
                self.git("commit", "-q", "-m", "ok", repo=repo)
                self.assertTrue(self.accepts("--history", "HEAD", repo=repo))

    def test_identity_literal_added_then_removed_is_refused_in_history(self) -> None:
        self.add_text("src/host/example.c", f"note={'a' * 40}\n")
        self.git("commit", "-q", "-m", "leak")
        self.add_text("src/host/example.c", "note=clean\n")
        self.git("commit", "-q", "-m", "clean")
        self.assertTrue(self.accepts("--index"))
        self.assertFalse(self.accepts("--history", "HEAD"))

    def test_identity_literal_renamed_out_of_an_allow_listed_path_is_refused(self) -> None:
        # A 100% rename is detected as a rename with no added lines, so the
        # history scan used to miss a literal moved from an allow-listed path to
        # an unscanned one. --no-renames exposes it as a delete plus an add.
        self.add_text("data/mame/astrocde.xml", f"note={'a' * 40}\n")
        self.git("commit", "-q", "-m", "allow-listed literal")
        self.assertTrue(self.accepts("--history", "HEAD"))
        (self.repo / "src").mkdir()
        self.git("mv", "data/mame/astrocde.xml", "src/leak.txt")
        self.git("commit", "-q", "-m", "rename")
        self.assertFalse(self.accepts("--index"))
        self.assertFalse(self.accepts("--history", "HEAD"))

    def test_allow_listed_identity_literal_added_then_removed_is_accepted(self) -> None:
        self.add_text("src/content/control_table.inc", f"note={'a' * 40}\n")
        self.git("commit", "-q", "-m", "allowed")
        self.add_text("src/content/control_table.inc", "note=clean\n")
        self.git("commit", "-q", "-m", "clean")
        self.assertTrue(self.accepts("--index"))
        self.assertTrue(self.accepts("--history", "HEAD"))


class OwnerWebContainer(GitCase):
    """A packed container holds an owner's BIOS and cartridge."""

    def test_a_container_anywhere_in_the_checkout_is_ignored(self) -> None:
        (self.repo / ".gitignore").write_bytes((ROOT / ".gitignore").read_bytes())
        self.git("config", "core.excludesFile", os.devnull)
        for relative in ("game.bcpk", "docs/game.bcpk", ".local/game.bcpk"):
            path = self.repo / relative
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(b"BCPK synthetic")
        self.git("add", "-A")
        self.assertEqual(self.git("ls-files").split("\n"), [".gitignore", "README.md"])

    def test_the_documented_pack_command_writes_under_local(self) -> None:
        document = (ROOT / "docs/libfuturo-web.md").read_text(encoding="utf-8")
        commands = [line for line in document.splitlines()
                    if "tools/pack-web-content.py" in line and "--output" in line]
        self.assertTrue(commands, "the pack command is not documented")
        for command in commands:
            self.assertTrue(command.split("--output")[1].split()[0].startswith(".local/"),
                            command)


class WebManifestExemption(unittest.TestCase):
    """The guard skips tests/libfuturo_web/expected.json, so the reference test
    must refuse anything in it that no run compares."""

    MANIFEST = ROOT / "tests/libfuturo_web/expected.json"

    def load(self, text: str) -> dict:
        sys.dont_write_bytecode = True
        spec = importlib.util.spec_from_file_location(
            "web_reference", ROOT / "tests/test_web_reference.py")
        module = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(module)
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        module.MANIFEST = Path(temporary.name) / "expected.json"
        module.MANIFEST.write_text(text)
        return module.load_fixtures()

    def test_the_committed_manifest_is_accepted(self) -> None:
        self.assertTrue(self.load(self.MANIFEST.read_text()))

    def test_a_value_no_run_compares_is_refused(self) -> None:
        literal = "a" * 40
        cases = {
            "top key": lambda m, e: m.update(owner_note=literal),
            "fixture": lambda m, e: m["fixtures"].update(owner=e),
            "entry key": lambda m, e: e.update(owner_note=literal),
            "hash key": lambda m, e: e["video"].update(sha1=literal),
            "script": lambda m, e: e.update(input=literal),
            "text frames": lambda m, e: e.update(frames=literal),
            "number": lambda m, e: e.update(min_distinct_frames=int("1" * 40)),
            "list hash": lambda m, e: e["audio"].update(hash=[literal]),
        }
        for label, change in cases.items():
            with self.subTest(label):
                manifest = json.loads(self.MANIFEST.read_text())
                change(manifest, manifest["fixtures"]["tone"])
                with self.assertRaises(SystemExit):
                    self.load(json.dumps(manifest))

    def test_a_repeated_key_is_refused(self) -> None:
        # The parser keeps the last value, so an earlier one is never compared.
        text = self.MANIFEST.read_text().replace(
            '"sha256":', f'"sha256": "{"a" * 64}", "sha256":', 1)
        with self.assertRaises(SystemExit):
            self.load(text)


class BaseHistoryRange(GitCase):
    """--base scans merge-base(base, HEAD)..HEAD; --history scans all history."""

    def commit(self, message: str) -> None:
        self.git("commit", "-q", "-m", message)

    def test_reserved_path_before_the_merge_base_is_excluded(self) -> None:
        self.add(".local/input.bin")
        self.commit("leak before the branch")
        self.git("checkout", "-q", "-b", "feature")
        self.add("src/feature.c")
        self.commit("branch work")
        self.assertTrue(self.accepts("--base", "main"))
        self.assertFalse(self.accepts("--history", "HEAD"))

    def test_reserved_path_added_on_the_branch_is_caught(self) -> None:
        self.git("checkout", "-q", "-b", "feature")
        self.add(".local/input.bin")
        self.commit("leak on the branch")
        self.assertFalse(self.accepts("--base", "main"))

    def test_identity_literal_added_on_the_branch_is_caught(self) -> None:
        # src/ is inside the guard's scan scope; a root-level path would not be.
        self.git("checkout", "-q", "-b", "feature")
        self.add_text("src/host/example.c", "note=" + "a" * 40 + "\n")
        self.commit("identity literal on the branch")
        self.assertFalse(self.accepts("--base", "main"))

    def test_shallow_repository_is_refused(self) -> None:
        self.add("second.txt")
        self.commit("second")
        self.git("clone", "-q", "--depth", "1", self.repo.as_uri(), "shallow", repo=self.scratch)
        result = self.run_guard("--base", "main", repo=self.scratch / "shallow")
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        self.assertIn("requires a full checkout", result.stderr)

    def test_unrelated_history_is_refused(self) -> None:
        self.git("checkout", "-q", "--orphan", "unrelated")
        self.git("rm", "-q", "-rf", ".")
        self.add("src/other.c")
        self.commit("unrelated root")
        result = self.run_guard("--base", "main")
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        self.assertIn("merge base", result.stderr)

    def test_base_usage_errors_exit_two(self) -> None:
        # Misuse exits 2 across modes, including --index with a stray argument;
        # relying on `set -e` and `[` alone exited 1 with no usage message.
        for arguments in (("--base",), ("--base", "main", "HEAD"),
                          ("--index", "extra")):
            with self.subTest(arguments=arguments):
                result = self.run_guard(*arguments)
                self.assertEqual(result.returncode, 2, result.stdout + result.stderr)

    def test_unknown_base_is_a_usage_error(self) -> None:
        result = self.run_guard("--base", "0" * 40)
        self.assertEqual(result.returncode, 2, result.stdout + result.stderr)


def registry_row() -> tuple[str, str]:
    """The first registry data row, so no test pastes a 40-hex literal."""
    for line in REGISTRY.read_text(encoding="ascii").split("\n")[1:]:
        if line:
            name, commit = line.split("\t")[:2]
            return name, commit
    raise AssertionError("the reference registry has no data row")


def record_lines(sha: str = "ab" * 20, program: str = "generated-example",
                 claim_kind: str = "magic-corpus", scope: str = SCOPE) -> list[str]:
    name, commit = registry_row()
    return [
        "format=ballercade-claim-2",
        f"claim_kind={claim_kind}",
        f"source_sha={sha}",
        "source_state=clean",
        "candidate_kind=native-build",
        "candidate_sha256=" + "cd" * 32,
        "reference_name=" + name,
        "reference_commit=" + commit,
        f"program={program}",
        "program_sha256=" + "12" * 32,
        "frames=60",
        "alignment=frame",
        "result=equal",
        "scope=" + scope,
        "exclusions=" + EXCLUSIONS,
    ]


class ClaimRunner(GitCase):
    def claim(self, text: str, name: str | None = None, repo: Path | None = None,
              program: Path | None = None) -> subprocess.CompletedProcess:
        lines = text.split("\n")
        values = dict(line.split("=", 1) for line in lines if "=" in line)
        name = name or f"{values.get('program', 'x')}-{values.get('source_sha', '0000000')[:7]}.claim"
        directory = Path(tempfile.mkdtemp(dir=self.scratch))
        path = directory / name
        path.write_bytes(text.encode("utf-8"))
        command = [sys.executable, "-I", str(CLAIM)]
        if repo is not None:
            command += ["--repo", str(repo)]
        if program is not None:
            command += ["--program", str(program)]
        return subprocess.run(command + [str(path)], capture_output=True, text=True, env=self.environment)

    def assert_claim_refused(self, result: subprocess.CompletedProcess, fragment: str) -> None:
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        self.assertIn(fragment, result.stderr)


class ClaimRecordFormat(ClaimRunner):
    def refused(self, lines: list[str], fragment: str, name: str | None = None, tail: str = "\n") -> None:
        self.assert_claim_refused(self.claim("\n".join(lines) + tail, name), fragment)

    def test_valid_record_is_accepted_for_format_only(self) -> None:
        result = self.claim("\n".join(record_lines()) + "\n")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("format only", result.stdout)

    def test_marker_alignment_is_accepted(self) -> None:
        lines = record_lines()
        lines[11] = "alignment=marker:0x1a2b"
        self.assertEqual(self.claim("\n".join(lines) + "\n").returncode, 0)

    def test_no_argument_is_a_usage_error(self) -> None:
        result = subprocess.run([sys.executable, "-I", str(CLAIM)], capture_output=True, text=True)
        self.assertEqual(result.returncode, 2)

    def test_scope_with_one_word_changed(self) -> None:
        lines = record_lines()
        lines[13] = lines[13].replace("equal", "close")
        self.refused(lines, "scope")

    def test_hardware_wording(self) -> None:
        lines = record_lines()
        lines[13] = "scope=Hardware-Verified: all equal"
        self.refused(lines, "hardware-verified")
        lines = record_lines()
        lines[5] = "candidate_sha256=" + "cd" * 32
        lines[6] = "reference_name=hardware verified"
        self.refused(lines, "hardware-verified")

    def test_program_outside_the_generated_allow_list(self) -> None:
        for program in ("wizard-of-wor", "gorf", "generated", "generated-", "Generated-x"):
            with self.subTest(program):
                lines = record_lines(program=program)
                self.refused(lines, "program", name=f"{program}-abababa.claim")

    def test_generated_and_shared_cart_programs_are_accepted(self) -> None:
        for program in ("generated-x", "generated-graphics_cart-2"):
            with self.subTest(program):
                result = self.claim("\n".join(record_lines(program=program)) + "\n")
                self.assertEqual(result.returncode, 0, result.stderr)
        result = self.claim("\n".join(record_lines(
            program="graphics-cart", claim_kind="interrupt-comparison",
            scope=INTERRUPT_SCOPE)) + "\n")
        self.assertEqual(result.returncode, 0, result.stderr)

    def test_claim_kind_and_program_must_agree(self) -> None:
        cases = {
            "interrupt-generated": record_lines(program="generated-example",
                                                claim_kind="interrupt-comparison",
                                                scope=INTERRUPT_SCOPE),
            "magic-graphics": record_lines(program="graphics-cart"),
        }
        for label, lines in cases.items():
            with self.subTest(label):
                self.refused(lines, "must name")

    def test_exclusions_missing_audio(self) -> None:
        lines = record_lines()
        lines[14] = "exclusions=retail-interrupt-timing,hardware"
        self.refused(lines, "exclusions")

    def test_exclusions_reordered(self) -> None:
        lines = record_lines()
        lines[14] = "exclusions=hardware,audio,retail-interrupt-timing"
        self.refused(lines, "exclusions")

    def test_result_difference(self) -> None:
        lines = record_lines()
        lines[12] = "result=difference"
        self.refused(lines, "result")

    def test_dirty_source_state(self) -> None:
        lines = record_lines()
        lines[3] = "source_state=dirty"
        self.refused(lines, "source_state")

    def test_short_source_sha(self) -> None:
        self.refused(record_lines("ab" * 19 + "a"), "source_sha")

    def test_uppercase_source_sha(self) -> None:
        self.refused(record_lines("AB" * 20), "source_sha")

    def test_missing_key(self) -> None:
        lines = record_lines()
        del lines[4]
        self.refused(lines, "candidate_kind")

    def test_extra_key(self) -> None:
        self.refused([*record_lines(), "note=extra"], "note")

    def test_swapped_keys(self) -> None:
        lines = record_lines()
        lines[4], lines[5] = lines[5], lines[4]
        self.refused(lines, "candidate_kind")

    def test_trailing_blank_line(self) -> None:
        self.refused(record_lines(), "blank", tail="\n\n")

    def test_carriage_return(self) -> None:
        self.refused(record_lines(), "carriage return", tail="\r\n")

    def test_file_name_prefix_must_match_program(self) -> None:
        self.refused(record_lines(), "file name", name="other-program-abababa.claim")

    def test_file_name_source_prefix_must_match(self) -> None:
        self.refused(record_lines(), "file name", name="generated-example-1234567.claim")

    def test_non_ascii(self) -> None:
        lines = record_lines()
        lines[6] = "reference_name=caf\u00e9"
        self.refused(lines, "ASCII")

    def test_readme_states_the_validator_constants(self) -> None:
        sys.dont_write_bytecode = True
        spec = importlib.util.spec_from_file_location("check_claim", CLAIM)
        module = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(module)
        lines = README.read_text().split("\n")
        scopes = {"magic-corpus": SCOPE, "interrupt-comparison": INTERRUPT_SCOPE}
        self.assertEqual(module.SCOPES, scopes)
        scope_lines = [line for line in lines if line.startswith("scope=")]
        self.assertEqual(len(scope_lines), len(scopes))
        for kind, sentence in scopes.items():
            with self.subTest(kind):
                matching = [line for line in scope_lines if line == "scope=" + sentence]
                self.assertEqual(len(matching), 1)
        exclusions = [line for line in lines if line.startswith("exclusions=")]
        self.assertEqual(exclusions, ["exclusions=" + EXCLUSIONS])
        self.assertEqual(module.EXCLUSIONS, EXCLUSIONS)


class ClaimRecordCurrency(ClaimRunner):
    def machine_repo(self) -> tuple[Path, str]:
        repo = self.repo
        for relative in ("src/machine/machine.c", "include/ballercade.h"):
            self.add(relative, repo)
        self.git("commit", "-q", "-m", "machine")
        return repo, self.git("rev-parse", "HEAD")

    def record(self, sha: str) -> str:
        return "\n".join(record_lines(sha)) + "\n"

    def commit_file(self, relative: str, text: str) -> None:
        path = self.repo / relative
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text)
        self.git("add", "-f", relative)
        self.git("commit", "-q", "-m", f"change {relative}")

    def test_accepted_at_head(self) -> None:
        repo, sha = self.machine_repo()
        result = self.claim(self.record(sha), repo=repo)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn(sha[:7], result.stdout)

    def test_accepted_after_a_document_change(self) -> None:
        repo, sha = self.machine_repo()
        self.commit_file("docs/note.md", "document\n")
        self.assertEqual(self.claim(self.record(sha), repo=repo).returncode, 0)

    def test_refused_after_a_machine_change(self) -> None:
        repo, sha = self.machine_repo()
        self.commit_file("src/machine/machine.c", "changed\n")
        self.assert_claim_refused(self.claim(self.record(sha), repo=repo), "stale")

    def test_refused_after_a_new_include_file(self) -> None:
        repo, sha = self.machine_repo()
        self.commit_file("include/extra.h", "extra\n")
        self.assert_claim_refused(self.claim(self.record(sha), repo=repo), "stale")

    def test_refused_for_an_uncommitted_edit(self) -> None:
        repo, sha = self.machine_repo()
        (repo / "src/machine/machine.c").write_text("edited\n")
        self.assert_claim_refused(self.claim(self.record(sha), repo=repo), "stale")

    def test_refused_for_a_staged_edit(self) -> None:
        repo, sha = self.machine_repo()
        (repo / "src/machine/machine.c").write_text("edited\n")
        self.git("add", "src/machine/machine.c")
        self.assert_claim_refused(self.claim(self.record(sha), repo=repo), "stale")

    def test_refused_for_an_untracked_file(self) -> None:
        repo, sha = self.machine_repo()
        (repo / "src/machine/new.c").write_text("new\n")
        self.assert_claim_refused(self.claim(self.record(sha), repo=repo), "untracked")

    def test_refused_for_an_absent_commit(self) -> None:
        repo, _ = self.machine_repo()
        self.assert_claim_refused(self.claim(self.record("9" * 40), repo=repo), "not a commit")

    def test_refused_for_a_side_branch_commit(self) -> None:
        repo, _ = self.machine_repo()
        self.git("checkout", "-q", "-b", "side")
        self.commit_file("docs/side.md", "side\n")
        side = self.git("rev-parse", "HEAD")
        self.git("checkout", "-q", "main")
        self.commit_file("docs/main.md", "main\n")
        self.assert_claim_refused(self.claim(self.record(side), repo=repo), "not an ancestor")

    def test_accepted_again_after_a_revert(self) -> None:
        # Content, not history, decides: the revert restores identical machine sources.
        repo, sha = self.machine_repo()
        original = (repo / "src/machine/machine.c").read_text()
        self.commit_file("src/machine/machine.c", "changed\n")
        self.assert_claim_refused(self.claim(self.record(sha), repo=repo), "stale")
        self.commit_file("src/machine/machine.c", original)
        self.assertEqual(self.claim(self.record(sha), repo=repo).returncode, 0)


class PublicGateRefusals(ClaimRunner):
    """The public gate refuses an undeclared reference and a mismatched digest."""

    def test_undeclared_reference_is_refused(self) -> None:
        lines = [
            "reference_name=example-reference" if line.startswith("reference_name=") else line
            for line in record_lines()
        ]
        self.assert_claim_refused(self.claim("\n".join(lines) + "\n"), "reference_name")

    def test_mismatched_claim_digest_is_refused(self) -> None:
        program = self.scratch / "wrong-program"
        program.write_bytes(b"not the recorded program\n")
        self.assert_claim_refused(
            self.claim("\n".join(record_lines()) + "\n", program=program),
            "program_sha256",
        )


@lru_cache(maxsize=None)
def generated_fixtures() -> tuple[bytes, bytes, bytes]:
    """Build the three generated fixtures once for the verifier and workflow tests."""
    with tempfile.TemporaryDirectory() as temporary:
        generator = Path(temporary) / "generate"
        boot, cart = Path(temporary) / "boot.bin", Path(temporary) / "cart.bin"
        subprocess.run(
            [os.environ.get("CC", "cc"), "-std=c17", "-o", str(generator),
             str(ROOT / "tests/generate_fixture.c")], check=True,
        )
        subprocess.run([str(generator), str(boot), str(cart)], check=True)
        boot_bytes = boot.read_bytes()
        cart_bytes = cart.read_bytes()
        subprocess.run(
            [os.environ.get("CC", "cc"), "-std=c17", "-o", str(generator),
             str(ROOT / "tests/generate_graphics_cart.c")], check=True,
        )
        subprocess.run([str(generator), str(cart)], check=True)
        return boot_bytes, cart_bytes, cart.read_bytes()


class CandidateVerifier(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls.boot, cls.cart, cls.graphics = generated_fixtures()

    def setUp(self) -> None:
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.scratch = Path(temporary.name)

    def candidate(self, boot: bytes | None = None, cart: bytes | None = None,
                  *, version: int = 1, graphics: bytes | None = None) -> dict[str, bytes]:
        """A package whose manifest and checksums agree with the bytes it holds.
        The verifier does not parse the core, so synthetic bytes stand in."""
        documents = DOCUMENTS_V5 if version >= 5 else DOCUMENTS
        files = {name: (ROOT / name).read_bytes() for name in documents}
        if version >= 3:
            files["LICENSE"] = (ROOT / "LICENSE").read_bytes()
        if version >= 4:
            files[INFO] = (ROOT / INFO).read_bytes()
        files.update({CORE: b"synthetic core", BOOT: boot or self.boot, CART: cart or self.cart})
        fixture_paths = {"boot": BOOT, "cart": CART}
        graphics_path = "smoke/ballercade-graphics-cart.bin"
        modes = {"normal": CART, "boundaries": CART}
        if version >= 2:
            files[graphics_path] = self.graphics if graphics is None else graphics
            fixture_paths["graphics"] = graphics_path
            modes["graphics"] = graphics_path
        manifest = {
            "schema_version": version,
            "source_sha": "0" * 40,
            "target": {"os": "linux", "architecture": "x86_64"},
            "files": sorted([*files, "candidate-manifest.json", "SHA256SUMS"]),
            "fixture": {
                key: {"path": path, "size": 8192, "sha256": digest(files[path])}
                for key, path in fixture_paths.items()
            },
            "harness": [
                {"mode": mode, "status": "passed", "module": CORE, "boot": BOOT, "cart": path}
                for mode, path in modes.items()
            ],
            "core_sha256": digest(files[CORE]),
        }
        files["candidate-manifest.json"] = json.dumps(manifest).encode()
        self.update_checksums(files)
        return files

    @staticmethod
    def update_checksums(files: dict[str, bytes]) -> None:
        files["SHA256SUMS"] = "".join(
            f"{digest(files[name])}  {name}\n" for name in sorted(files.keys() - {"SHA256SUMS"})
        ).encode()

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
        for version in (1, 2, 3, 4, 5):
            for archive in (False, True):
                result = self.verify(self.candidate(version=version), archive)
                self.assertEqual(result.returncode, 0, result.stderr)
        workflow = (ROOT / ".github/workflows/deck-candidate.yml").read_text()
        self.assertIn(digest(self.boot), workflow)
        self.assertIn(digest(self.cart), workflow)
        self.assertIn(digest(self.graphics), workflow)

    def test_v3_requires_the_licence(self) -> None:
        files = self.candidate(version=3)
        del files["LICENSE"]
        self.update_checksums(files)
        self.assert_refused(self.verify(files), "inventory")

    def set_info(self, files: dict[str, bytes], text: str) -> None:
        files[INFO] = text.encode("utf-8")
        self.update_checksums(files)

    def test_v4_inventory_is_exactly_the_twelve_expected_paths(self) -> None:
        files = self.candidate(version=4)
        manifest = json.loads(files["candidate-manifest.json"])
        expected = [
            "LICENSE",
            "SHA256SUMS",
            "THIRD-PARTY-NOTICES.md",
            "candidate-manifest.json",
            "core/ballercade_libretro.info",
            "core/ballercade_libretro.so",
            "docs/libretro-harness.md",
            "docs/steam-deck-candidate.md",
            "docs/stock-home.md",
            "smoke/ballercade-cart.bin",
            "smoke/ballercade-graphics-cart.bin",
            "smoke/system/ballercade-boot.bin",
        ]
        self.assertEqual(manifest["files"], sorted(expected))
        self.assertEqual(len(manifest["files"]), 12)

    def test_v5_inventory_is_exactly_the_thirteen_expected_paths(self) -> None:
        files = self.candidate(version=5)
        manifest = json.loads(files["candidate-manifest.json"])
        expected = [
            "LICENSE",
            "SHA256SUMS",
            "THIRD-PARTY-NOTICES.md",
            "candidate-manifest.json",
            "core/ballercade_libretro.info",
            "core/ballercade_libretro.so",
            "docs/control-profiles.md",
            "docs/libretro-harness.md",
            "docs/steam-deck-candidate.md",
            "docs/stock-home.md",
            "smoke/ballercade-cart.bin",
            "smoke/ballercade-graphics-cart.bin",
            "smoke/system/ballercade-boot.bin",
        ]
        self.assertEqual(manifest["files"], sorted(expected))
        self.assertEqual(len(manifest["files"]), 13)

    def test_v5_requires_the_control_profiles_document(self) -> None:
        files = self.candidate(version=5)
        del files[CONTROL_PROFILES]
        self.update_checksums(files)
        self.assert_refused(self.verify(files), "inventory")
        self.assert_refused(self.verify(files, archive=True), "inventory")

    def test_v4_requires_the_core_info_descriptor(self) -> None:
        files = self.candidate(version=4)
        del files[INFO]
        self.update_checksums(files)
        self.assert_refused(self.verify(files), "inventory")
        self.assert_refused(self.verify(files, archive=True), "inventory")

    def test_v4_descriptor_must_declare_no_save_states(self) -> None:
        valid = (ROOT / INFO).read_text(encoding="utf-8")
        cases = {
            "absent": "".join(
                line for line in valid.splitlines(keepends=True) if not line.startswith("save_state")
            ),
            "true": valid.replace('save_state = "false"', 'save_state = "true"'),
            "nonzero": valid.replace('save_state = "false"', 'save_state = "1"'),
        }
        for label, text in cases.items():
            with self.subTest(label):
                files = self.candidate(version=4)
                self.set_info(files, text)
                self.assert_refused(self.verify(files), "save_state")

    def test_v4_descriptor_rejects_malformed_and_duplicate_lines(self) -> None:
        valid = (ROOT / INFO).read_text(encoding="utf-8")
        cases = {
            "malformed": (valid + "not a descriptor line\n", "malformed"),
            "duplicate": (valid + 'display_name = "Again"\n', "duplicate"),
        }
        for label, (text, reason) in cases.items():
            with self.subTest(label):
                files = self.candidate(version=4)
                self.set_info(files, text)
                self.assert_refused(self.verify(files), reason)

    def test_v1_v3_still_verify_without_the_descriptor(self) -> None:
        for version in (1, 2, 3):
            files = self.candidate(version=version)
            self.assertNotIn(INFO, files)
            result = self.verify(files)
            self.assertEqual(result.returncode, 0, result.stderr)

    def test_v2_requires_graphics_result_in_order(self) -> None:
        for change in ("missing", "reordered", "wrong-cart"):
            files = self.candidate(version=2)
            manifest = json.loads(files["candidate-manifest.json"])
            if change == "missing":
                manifest["harness"].pop()
            elif change == "reordered":
                manifest["harness"].reverse()
            else:
                manifest["harness"][2]["cart"] = CART
            files["candidate-manifest.json"] = json.dumps(manifest).encode()
            self.update_checksums(files)
            with self.subTest(change=change):
                self.assert_refused(self.verify(files, archive=True), "harness")

    def test_graphics_cart_identity_and_inventory_are_versioned(self) -> None:
        path = "smoke/ballercade-graphics-cart.bin"
        self.assert_refused(self.verify(self.candidate(version=2, graphics=bytes(8192))), "fixture")
        for version in (1, 2, 3):
            files = self.candidate(version=version)
            if version == 1:
                files[path] = self.graphics
            else:
                del files[path]
            self.update_checksums(files)
            self.assert_refused(self.verify(files), "inventory")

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


class WorkflowHygiene(unittest.TestCase):
    """The candidate workflows keep one fixture-hash source and measured timeouts."""

    @staticmethod
    def job_block(text: str, name: str) -> str:
        match = re.search(rf"^  {re.escape(name)}:\n(.*?)(?=^  [A-Za-z0-9_-]+:\n|\Z)", text, re.M | re.S)
        if match is None:
            raise AssertionError(f"workflow job is missing: {name}")
        return match.group(1)

    def timeout(self, text: str, name: str) -> int:
        match = re.search(r"^    timeout-minutes: ([0-9]+)$", self.job_block(text, name), re.M)
        if match is None:
            raise AssertionError(f"job has no timeout: {name}")
        return int(match.group(1))

    def test_deck_candidate_has_one_fixture_hash_source(self) -> None:
        workflow = (ROOT / ".github/workflows/deck-candidate.yml").read_text(encoding="utf-8")
        self.assertNotIn("sha256sum --check -", workflow)
        for label, data in zip(("boot", "cart", "graphics"), generated_fixtures(), strict=True):
            with self.subTest(fixture=label):
                self.assertEqual(workflow.count(digest(data)), 1)
        self.assertIn("candidate-manifest.json", workflow)

    def test_job_timeouts_are_tightened_to_measured_limits(self) -> None:
        deck = (ROOT / ".github/workflows/deck-candidate.yml").read_text(encoding="utf-8")
        release = (ROOT / ".github/workflows/release.yml").read_text(encoding="utf-8")
        platforms = (ROOT / ".github/workflows/platform-checks.yml").read_text(encoding="utf-8")
        self.assertEqual(self.timeout(deck, "candidate"), 10)
        self.assertIn("uses: ./.github/workflows/public-history.yml", release)
        # 40 minutes, not 10: two post-publish retries (attestation and
        # immutability) are each bounded at 30 attempts x 20 s, and the
        # always() receipt still has to run after both of them.
        self.assertEqual(self.timeout(release, "publish"), 40)
        self.assertEqual(self.timeout(platforms, "macos"), 10)
        self.assertEqual(self.timeout(platforms, "windows"), 10)
        self.assertEqual(self.timeout(platforms, "changed"), 5)
        self.assertEqual(self.timeout(platforms, "passed"), 5)

    def test_release_publish_requires_the_tested_digests(self) -> None:
        # The tested digests come from the tracked record, and the tag push is
        # the approval step; no hand-typed dispatch input can substitute them.
        release = (ROOT / ".github/workflows/release.yml").read_text(encoding="utf-8")
        for marker in (
            "push:", 'tags: ["v*"]',
            "field candidate_archive_sha256", "field candidate_core_sha256",
            '--archive-sha "$archive_sha"', '--core-sha "$core_sha"',
            "actions/artifacts/$artifact_id/zip",
        ):
            with self.subTest(marker=marker):
                self.assertIn(marker, release)

    def test_release_publish_job_timeout_allows_the_artifact_download(self) -> None:
        release = (ROOT / ".github/workflows/release.yml").read_text(encoding="utf-8")
        self.assertGreaterEqual(self.timeout(release, "publish"), 10)


class TrackedLocalMap(unittest.TestCase):
    """D6: the owner-local control map is asserted absent from the public tree."""

    def test_no_control_map_is_tracked(self) -> None:
        tracked = subprocess.run(
            ["git", "ls-files", "-z"], cwd=ROOT, check=True, capture_output=True,
        ).stdout.decode("utf-8", "surrogateescape").split("\0")
        offenders = [name for name in tracked if name.endswith("ballercade-controls.txt")]
        self.assertFalse(offenders, offenders)


if __name__ == "__main__":
    unittest.main()
