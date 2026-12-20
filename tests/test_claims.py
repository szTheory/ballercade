#!/usr/bin/env python3
"""The claim validator must verify reference identity and supplied artifacts.

Run: python3 -I tests/test_claims.py
"""

import hashlib
import os
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
CLAIM = ROOT / "tools/reference/check-claim.py"
REGISTRY = ROOT / "tools/reference/references.tsv"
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


def registry_rows() -> list[tuple[str, str, str, str]]:
    lines = REGISTRY.read_text(encoding="ascii").split("\n")
    return [tuple(line.split("\t")) for line in lines[1:] if line]


def sha256(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


class ClaimCase(unittest.TestCase):
    def setUp(self) -> None:
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.scratch = Path(temporary.name)
        self.environment = {k: v for k, v in os.environ.items() if not k.startswith("GIT_")}

    def lines(self, candidate_sha: str, program_sha: str, *, claim_kind: str = "magic-corpus",
              reference_name: str | None = None, reference_commit: str | None = None,
              scope: str | None = None, sha: str = "ab" * 20,
              program: str = "generated-example") -> list[str]:
        name, commit = registry_rows()[0][:2]
        return [
            "format=ballercade-claim-2",
            f"claim_kind={claim_kind}",
            f"source_sha={sha}",
            "source_state=clean",
            "candidate_kind=native-build",
            f"candidate_sha256={candidate_sha}",
            "reference_name=" + (name if reference_name is None else reference_name),
            "reference_commit=" + (commit if reference_commit is None else reference_commit),
            f"program={program}",
            f"program_sha256={program_sha}",
            "frames=60",
            "alignment=frame",
            "result=equal",
            "scope=" + (SCOPE if scope is None else scope),
            "exclusions=" + EXCLUSIONS,
        ]

    def claim(self, lines: list[str], *, name: str | None = None, candidate: Path | None = None,
              program: Path | None = None, artifacts: Path | None = None,
              repo: Path | None = None, validator: Path | None = None,
              tail: str = "\n") -> subprocess.CompletedProcess:
        text = "\n".join(lines) + tail
        values = dict(line.split("=", 1) for line in lines if "=" in line)
        name = name or f"{values.get('program', 'x')}-{values.get('source_sha', '0000000')[:7]}.claim"
        directory = Path(tempfile.mkdtemp(dir=self.scratch))
        path = directory / name
        path.write_bytes(text.encode("utf-8"))
        command = [sys.executable, "-I", str(validator or CLAIM)]
        if repo is not None:
            command += ["--repo", str(repo)]
        if candidate is not None:
            command += ["--candidate", str(candidate)]
        if program is not None:
            command += ["--program", str(program)]
        if artifacts is not None:
            command += ["--artifacts", str(artifacts)]
        return subprocess.run(command + [str(path)], capture_output=True, text=True,
                              env=self.environment)

    def assert_refused(self, result: subprocess.CompletedProcess, fragment: str) -> None:
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        self.assertIn(fragment, result.stderr)


class EndToEnd(ClaimCase):
    def artifacts(self) -> tuple[Path, Path, str, str]:
        candidate = self.scratch / "candidate-bytes"
        program = self.scratch / "program-bytes"
        candidate.write_bytes(b"candidate\n")
        program.write_bytes(b"program\n")
        return candidate, program, sha256(candidate.read_bytes()), sha256(program.read_bytes())

    def test_matching_artifacts_are_accepted(self) -> None:
        candidate, program, candidate_sha, program_sha = self.artifacts()
        result = self.claim(self.lines(candidate_sha, program_sha),
                            candidate=candidate, program=program)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn("valid:", result.stdout)

    def test_mutated_candidate_is_refused(self) -> None:
        candidate, program, candidate_sha, program_sha = self.artifacts()
        candidate.write_bytes(candidate.read_bytes() + b"x")
        self.assert_refused(
            self.claim(self.lines(candidate_sha, program_sha),
                       candidate=candidate, program=program),
            "candidate_sha256",
        )

    def test_mutated_program_is_refused(self) -> None:
        candidate, program, candidate_sha, program_sha = self.artifacts()
        program.write_bytes(program.read_bytes() + b"x")
        self.assert_refused(
            self.claim(self.lines(candidate_sha, program_sha),
                       candidate=candidate, program=program),
            "program_sha256",
        )

    def test_undeclared_reference_name_is_refused(self) -> None:
        candidate, program, candidate_sha, program_sha = self.artifacts()
        self.assert_refused(
            self.claim(self.lines(candidate_sha, program_sha,
                                  reference_name="example-reference")),
            "reference_name",
        )

    def test_mismatched_reference_commit_is_refused(self) -> None:
        candidate, program, candidate_sha, program_sha = self.artifacts()
        self.assert_refused(
            self.claim(self.lines(candidate_sha, program_sha,
                                  reference_commit="0" * 40)),
            "reference_commit",
        )

    def test_missing_artifacts_file_is_refused(self) -> None:
        candidate, program, candidate_sha, program_sha = self.artifacts()
        directory = self.scratch / "artifacts"
        directory.mkdir()
        (directory / "candidate").write_bytes(candidate.read_bytes())
        self.assert_refused(
            self.claim(self.lines(candidate_sha, program_sha), artifacts=directory),
            "program_sha256",
        )


if __name__ == "__main__":
    unittest.main()
