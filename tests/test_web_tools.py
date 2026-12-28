#!/usr/bin/env python3
"""The web module's build and pack tools must not destroy or leave behind files.

The build script runs from a scratch copy of the checkout, with Docker, curl and
the fetch of LibFuturo replaced by stubs, so no case can touch the real tree or
the network. Run with: python3 -I tests/test_web_tools.py (needs git and sh).
"""

import hashlib
import json
import os
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
BUILD_SCRIPT = "tools/build-web-module.sh"
CHECKER = ROOT / "tools/check-web-module.mjs"
PACKER = ROOT / "tools/pack-web-content.py"
MARKER = ".web-module-output"

STUBS = {
    # `docker info` succeeds and `docker run` fails after some output.
    "docker": '#!/bin/sh\n[ "$1" = run ] || exit 0\n'
              "printf partial\necho 'stub: docker run' >&2\nexit 1\n",
    # Fails unless a case supplies the header the script asks for.
    "curl": '#!/bin/sh\n[ -n "${STUB_Z80:-}" ] || exit 1\n'
            'while [ "$#" -gt 1 ]; do\n'
            '    [ "$1" != --output ] || exec cp "$STUB_Z80" "$2"\n'
            '    shift\ndone\nexit 1\n',
    "git": '#!/bin/sh\nfor argument in "$@"; do\n'
           '    [ "$argument" != fetch ] || exit 1\n'
           'done\nexec "$REAL_GIT" "$@"\n',
}


class ScratchCheckout(unittest.TestCase):
    def setUp(self) -> None:
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.scratch = Path(temporary.name).resolve()
        self.environment = {
            name: value for name, value in os.environ.items()
            if not name.startswith("GIT_") and name != "LIBFUTURO_SOURCE"}
        self.environment.update(
            GIT_CONFIG_GLOBAL=os.devnull, GIT_CONFIG_NOSYSTEM="1",
            GIT_AUTHOR_NAME="Test", GIT_AUTHOR_EMAIL="test@example.invalid",
            GIT_COMMITTER_NAME="Test", GIT_COMMITTER_EMAIL="test@example.invalid",
            REAL_GIT=shutil.which("git"),
            PATH=f"{self.scratch / 'stubs'}{os.pathsep}{os.environ['PATH']}")
        for name, body in STUBS.items():
            stub = self.write(f"stubs/{name}", body)
            stub.chmod(0o755)

        self.checkout = self.scratch / "work/checkout"
        for relative in (BUILD_SCRIPT, "cmake/WebModulePins.cmake",
                         "src/host/libfuturo_web.c", "CMakeLists.txt"):
            self.write(f"work/checkout/{relative}",
                       (ROOT / relative).read_text(encoding="utf-8"))
        self.write("work/checkout/tests/fixtures/keep", "tracked\n")
        self.write("work/checkout/build/_deps/keep", "cached\n")

        for relative in ("build", "fixtures", "licenses"):
            self.write(f"elsewhere/{relative}/keep", "owner work\n")

        self.libfuturo = self.scratch / "libfuturo"
        for relative in ("LICENSE", "include/libfuturo/libfuturo.h",
                         "examples/browser-player/bridge.c",
                         "examples/browser-player/palette.h",
                         "examples/browser-player/NOTICE-palette.md",
                         "scripts/fp", "tests/fixtures/keep"):
            self.write(f"libfuturo/{relative}", "stand-in\n")
        self.commit(self.libfuturo)

    def write(self, relative: str, text: str) -> Path:
        path = self.scratch / relative
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8")
        return path

    def commit(self, repository: Path) -> None:
        for arguments in (("init", "-q"), ("add", "-A"),
                          ("commit", "-q", "-m", "scratch")):
            subprocess.run(["git", "-C", str(repository), *arguments],
                           env=self.environment, check=True, capture_output=True)

    def build(self, *arguments: str, source: Path | None = None) -> subprocess.CompletedProcess:
        environment = dict(self.environment)
        if source is not None:
            environment["LIBFUTURO_SOURCE"] = str(source)
        return subprocess.run(
            ["sh", str(self.checkout / BUILD_SCRIPT), *arguments],
            cwd=self.checkout, env=environment, capture_output=True, text=True,
            timeout=60)

    def tree(self) -> dict[str, str | None]:
        """Every file and directory outside Git's own, to prove nothing changed."""
        found = {}
        for path in sorted(self.scratch.rglob("*")):
            if ".git" in path.parts:
                continue
            relative = path.relative_to(self.scratch).as_posix()
            if path.is_symlink():
                found[relative] = os.readlink(path)
            else:
                found[relative] = path.read_text() if path.is_file() else None
        return found


class OutputDirectory(ScratchCheckout):
    def assert_refused(self, reason: str, *arguments: str,
                       source: Path | None = None) -> None:
        before = self.tree()
        result = self.build(*arguments, source=source)
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        self.assertIn(reason, result.stderr)
        self.assertEqual(self.tree(), before)

    def test_directories_in_the_checkout_outside_build_are_refused(self) -> None:
        for output in ("tests", "tests/new", "src"):
            with self.subTest(output):
                self.assert_refused("must be under build/", output)

    def test_the_checkout_and_its_parents_are_refused(self) -> None:
        for output in (".", "..", "../.."):
            with self.subTest(output):
                self.assert_refused("source tree or contain it", output)

    def test_an_unmarked_directory_with_content_is_refused(self) -> None:
        for output in (str(self.scratch / "elsewhere"), "build/_deps"):
            with self.subTest(output):
                self.assert_refused("not empty", output)

    def test_a_symbolic_link_out_of_build_is_refused(self) -> None:
        (self.checkout / "build/link").symlink_to("../tests")
        self.assert_refused("must be under build/", "build/link")

    def test_parent_steps_through_a_missing_directory_are_refused(self) -> None:
        self.assert_refused("below a missing directory", "build/missing/../../tests")

    def test_another_spelling_of_the_checkout_is_refused(self) -> None:
        spelled = self.checkout.parent / "CHECKOUT"
        if not spelled.is_dir():
            self.skipTest("this file system is case-sensitive")
        self.assert_refused("must be under build/", str(spelled / "tests"))

    def test_the_libfuturo_checkout_is_never_written(self) -> None:
        for output in (self.libfuturo, self.libfuturo / "tests", self.libfuturo / "new"):
            with self.subTest(output.name):
                self.assert_refused("inside LIBFUTURO_SOURCE", str(output),
                                    source=self.libfuturo)

    def test_new_empty_and_marked_directories_are_used(self) -> None:
        empty = self.scratch / "empty"
        empty.mkdir()
        for output, path in (("build/web", self.checkout / "build/web"),
                             (str(empty), empty),
                             (str(self.scratch / "fresh/web"), self.scratch / "fresh/web")):
            with self.subTest(output):
                # The stubbed fetch stops the run just after the checks.
                first = self.build(output)
                self.assertNotIn("output directory", first.stderr)
                self.assertTrue((path / MARKER).is_file(), first.stderr)
                stale = path / "fixtures/stale"
                stale.parent.mkdir()
                stale.write_text("stale\n")
                again = self.build(output)
                self.assertNotIn("output directory", again.stderr)
                self.assertFalse(stale.exists())


class BuildArchives(ScratchCheckout):
    """Tar headers carry the local user's name, so a failed run drops them too."""

    def setUp(self) -> None:
        super().setUp()
        header = self.write("stubs/z80.h", "stand-in\n")
        pin = hashlib.sha256(header.read_bytes()).hexdigest()
        self.write("work/checkout/CMakeLists.txt",
                   f'set(BALLERCADE_Z80_SHA256 "{pin}")\n'
                   '  "-DURL=https://raw.githubusercontent.com/floooh/chips/x/chips/z80.h"\n')
        self.environment["STUB_Z80"] = str(header)
        for relative in ("include/keep", "src/machine/keep"):
            self.write(f"work/checkout/{relative}", "stand-in\n")
        self.commit(self.checkout)

    def assert_no_archive_after(self, failure: str) -> None:
        result = self.build(source=self.libfuturo)
        self.assertNotEqual(result.returncode, 0, result.stdout)
        self.assertIn(failure, result.stderr)
        work = self.checkout / "build/web/build"
        self.assertEqual(sorted(path.name for path in work.iterdir()), [])

    def test_a_failed_container_build_leaves_no_archive(self) -> None:
        self.assert_no_archive_after("stub: docker run")

    def test_a_failed_libfuturo_copy_leaves_no_archive(self) -> None:
        # A tracked file that is missing on disk fails the copy part way.
        (self.libfuturo / "scripts/fp").unlink()
        self.assert_no_archive_after("scripts/fp")


class Packer(unittest.TestCase):
    def test_an_input_is_never_overwritten(self) -> None:
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        scratch = Path(temporary.name)
        firmware, cart = scratch / "bios.bin", scratch / "cart.bin"
        firmware.write_bytes(bytes(8192))
        cart.write_bytes(bytes(2048))
        link = scratch / "link.bin"
        link.symlink_to(cart)

        def pack(output: Path) -> subprocess.CompletedProcess:
            return subprocess.run(
                [sys.executable, "-I", str(PACKER), "--firmware", str(firmware),
                 "--cart", str(cart), "--output", str(output)],
                capture_output=True, text=True, timeout=30)

        for output in (firmware, cart, link):
            with self.subTest(output.name):
                result = pack(output)
                self.assertEqual(result.returncode, 1, result.stderr)
                self.assertIn("must not be the firmware or the cartridge", result.stderr)
                self.assertEqual((firmware.stat().st_size, cart.stat().st_size), (8192, 2048))
        # Any other existing file is still replaced.
        container = scratch / "game.bcpk"
        container.write_bytes(b"old")
        self.assertEqual(pack(container).returncode, 0)
        self.assertEqual(container.stat().st_size, 16 + 8192 + 2048)


@unittest.skipUnless(shutil.which("node"), "Node is not installed")
class PinnedBuild(unittest.TestCase):
    """CI passes --require-pinned, so a local LibFuturo build cannot pass there."""

    def test_an_unpinned_build_is_refused(self) -> None:
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        out = Path(temporary.name)
        manifest = json.loads((ROOT / "tests/libfuturo_web/expected.json").read_text())
        files = ["libfuturo-astrocade.mjs", "libfuturo-astrocade.wasm", "core.json",
                 *(f"fixtures/{name}.bcpk" for name in manifest["fixtures"]),
                 *(f"licenses/{name}" for name in (
                     "ballercade/LICENSE", "ballercade/THIRD-PARTY-NOTICES.md",
                     "libfuturo/LICENSE", "libfuturo/NOTICE-palette.md",
                     "emscripten/LICENSE", "emscripten/AUTHORS", "musl/COPYRIGHT",
                     "compiler-rt/LICENSE.TXT", "compiler-rt/CREDITS.TXT"))]
        for relative in files:
            (out / relative).parent.mkdir(parents=True, exist_ok=True)
            (out / relative).write_text("{}")
        (out / "build-info.txt").write_text(
            "libfuturo_revision=local\nlibfuturo_pinned=no\nemsdk_image=image\n")
        result = subprocess.run(
            ["node", str(CHECKER), str(out), "--require-pinned"],
            capture_output=True, text=True, timeout=60)
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        self.assertIn("not the pinned build", result.stderr)


if __name__ == "__main__":
    unittest.main()
