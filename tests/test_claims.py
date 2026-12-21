#!/usr/bin/env python3
"""The claim validator must verify reference identity and supplied artifacts.

Run: python3 -I tests/test_claims.py
"""

import hashlib
import importlib.util
import os
import re
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
CLAIM = ROOT / "tools/reference/check-claim.py"
WRITER = ROOT / "tools/reference/write-claim.py"
GENERATOR = ROOT / "tools/reference/generate-magic-corpus.py"
REGISTRY = ROOT / "tools/reference/references.tsv"
EVIDENCE = ROOT / "docs/reference-evidence"
README = EVIDENCE / "README.md"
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
HEADER = "name\tcommit\tdelivers\tlimits"

DOCS = ROOT / "docs"
WHOOSH = DOCS / "reference-whoosh-explanation.md"
PRIVATE_PATH = re.compile(r"\.(?:local|planning|gsd)(?![a-z0-9])", re.I)
HEX40 = re.compile(r"(?<![0-9a-fA-F])[0-9a-fA-F]{40}(?![0-9a-fA-F])")
HEX64 = re.compile(r"(?<![0-9a-fA-F])[0-9a-fA-F]{64}(?![0-9a-fA-F])")
# Agreement language a whoosh passage must negate: a positive claim of a match.
WHOOSH_AGREEMENT = re.compile(
    r"\b(?:match(?:es|ed|ing)?|agree(?:s|d|ment)?|identical|equal(?:s|ed|ly)?|"
    r"same|sample-exact|bit-exact)\b",
    re.I,
)
WHOOSH_NEGATION = re.compile(
    r"(?:n't|\b(?:no|not|never|none|nothing|unclaimed|without|cannot)\b)", re.I
)


def clause_prefix(text: str, start: int) -> str:
    """Text from the nearest clause boundary to the match.

    A negation only excuses the clause it sits in, so "does not match; the
    whoosh agrees" still flags the second clause. A soft line wrap is not a
    clause boundary.
    """
    window = text[max(0, start - 120):start]
    boundary = max(window.rfind(sep) for sep in (";", ".", ":"))
    return window[boundary + 1:] if boundary != -1 else window


def whoosh_agreement_offences(text: str) -> list[str]:
    """Passages that pair the whoosh with agreement language and do not negate it."""
    offences = []
    for block in re.split(r"\n\s*\n", text):
        if "whoosh" not in block.lower():
            continue
        for match in WHOOSH_AGREEMENT.finditer(block):
            if WHOOSH_NEGATION.search(clause_prefix(block, match.start())):
                continue
            line = block.count("\n", 0, match.start()) + 1
            snippet = block.splitlines()[line - 1]
            offences.append(f"line {line}: {snippet.strip()!r}")
            break
    return offences


def registry_rows() -> list[tuple[str, str, str, str]]:
    lines = REGISTRY.read_text(encoding="ascii").split("\n")
    return [tuple(line.split("\t")) for line in lines[1:] if line]


def sha256(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def row(name: str, commit: str, delivers: str = "delivers", limits: str = "limits") -> str:
    return "\t".join((name, commit, delivers, limits))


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

    def validator_with(self, registry_text: str) -> Path:
        """A validator copy beside a synthetic registry, since REGISTRY is __file__-relative."""
        directory = Path(tempfile.mkdtemp(dir=self.scratch))
        validator = directory / "check-claim.py"
        validator.write_bytes(CLAIM.read_bytes())
        (directory / "references.tsv").write_text(registry_text, encoding="ascii")
        return validator


class Registry(ClaimCase):
    def test_first_and_second_rows_are_the_pins(self) -> None:
        rows = registry_rows()
        self.assertEqual(len(rows), 2)
        self.assertEqual(rows[0][0], "mame-bb68346")
        self.assertEqual(rows[1][0], "mame-148ff81")
        for name, commit, delivers, limits in rows:
            self.assertRegex(commit, r"^[0-9a-f]{40}$")
            self.assertTrue(delivers)
            self.assertTrue(limits)

    def test_undeclared_name_is_refused(self) -> None:
        self.assert_refused(
            self.claim(self.lines("cd" * 32, "12" * 32, reference_name="example-reference")),
            "reference_name",
        )

    def test_mismatched_row_commit_is_refused(self) -> None:
        self.assert_refused(
            self.claim(self.lines("cd" * 32, "12" * 32, reference_commit="0" * 40)),
            "reference_commit",
        )

    def synthetic(self, registry_text: str, *, reference_name: str = "mame-x",
                  reference_commit: str = "a" * 40) -> subprocess.CompletedProcess:
        validator = self.validator_with(registry_text)
        return self.claim(
            self.lines("cd" * 32, "12" * 32, reference_name=reference_name,
                       reference_commit=reference_commit),
            validator=validator,
        )

    def test_duplicate_row_is_refused(self) -> None:
        registry = "\n".join((
            HEADER,
            row("mame-x", "a" * 40),
            row("mame-x", "b" * 40),
        )) + "\n"
        self.assert_refused(self.synthetic(registry), "repeats the name")

    def test_malformed_column_count_is_refused(self) -> None:
        registry = HEADER + "\n" + "mame-x\t" + "a" * 40 + "\tdelivers\n"
        self.assert_refused(self.synthetic(registry), "four tab-separated columns")

    def test_non_hex_commit_is_refused(self) -> None:
        registry = HEADER + "\n" + row("mame-x", "g" * 40) + "\n"
        self.assert_refused(self.synthetic(registry), "commit is not 40 lowercase hex")

    def test_missing_header_is_refused(self) -> None:
        registry = row("mame-x", "a" * 40) + "\n"
        self.assert_refused(self.synthetic(registry), "header")


class Format(ClaimCase):
    def record(self, **kwargs) -> list[str]:
        return self.lines("cd" * 32, "12" * 32, **kwargs)

    def test_magic_corpus_is_accepted(self) -> None:
        result = self.claim(self.record())
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn("valid:", result.stdout)

    def test_interrupt_comparison_is_accepted(self) -> None:
        result = self.claim(self.record(claim_kind="interrupt-comparison",
                                       scope=INTERRUPT_SCOPE, program="graphics-cart"))
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_interrupt_comparison_naming_a_generated_program_is_refused(self) -> None:
        self.assert_refused(
            self.claim(self.record(claim_kind="interrupt-comparison",
                                   scope=INTERRUPT_SCOPE, program="generated-example")),
            "graphics-cart",
        )

    def test_magic_corpus_naming_the_graphics_cart_is_refused(self) -> None:
        self.assert_refused(
            self.claim(self.record(program="graphics-cart")),
            "generated program",
        )

    def test_missing_claim_kind_is_refused(self) -> None:
        lines = self.record()
        del lines[1]
        self.assert_refused(self.claim(lines), "claim_kind")

    def test_unknown_claim_kind_is_refused(self) -> None:
        lines = self.record()
        lines[1] = "claim_kind=other"
        self.assert_refused(self.claim(lines), "claim_kind")

    def test_claim_kind_out_of_order_is_refused(self) -> None:
        lines = self.record()
        lines[1], lines[2] = lines[2], lines[1]
        self.assert_refused(self.claim(lines), "claim_kind")

    def test_magic_scope_with_interrupt_sentence_is_refused(self) -> None:
        self.assert_refused(self.claim(self.record(scope=INTERRUPT_SCOPE)), "scope")

    def test_interrupt_scope_with_magic_sentence_is_refused(self) -> None:
        self.assert_refused(
            self.claim(self.record(claim_kind="interrupt-comparison", scope=SCOPE)),
            "scope",
        )

    def test_magic_sentence_is_preserved_verbatim(self) -> None:
        sys.dont_write_bytecode = True
        spec = importlib.util.spec_from_file_location("check_claim", CLAIM)
        module = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(module)
        self.assertEqual(module.SCOPE, SCOPE)
        self.assertEqual(module.SCOPES["magic-corpus"], SCOPE)
        self.assertEqual(module.EXCLUSIONS, EXCLUSIONS)
        scope_lines = [line for line in README.read_text().split("\n") if line.startswith("scope=")]
        self.assertEqual(scope_lines.count("scope=" + SCOPE), 1)

    def test_interrupt_sentence_names_the_counter_and_claims_no_hardware(self) -> None:
        self.assertEqual(SCOPE, (
            "Reference-verified only: screen RAM, palette and port 0x08 value equal the "
            "pinned reference at the compared points of the named generated program."
        ))
        self.assertIn("0x4003", INTERRUPT_SCOPE)
        lowered = INTERRUPT_SCOPE.lower()
        self.assertNotIn("hardware-verified", lowered)
        self.assertNotIn("hardware verified", lowered)


class Digests(ClaimCase):
    def setUp(self) -> None:
        super().setUp()
        self.candidate = self.scratch / "candidate"
        self.candidate.write_bytes(b"candidate\n")
        self.program = self.scratch / "program"
        self.program.write_bytes(b"program\n")
        self.candidate_sha = sha256(self.candidate.read_bytes())
        self.program_sha = sha256(self.program.read_bytes())

    def record(self, **kwargs) -> list[str]:
        return self.lines(self.candidate_sha, self.program_sha, **kwargs)

    def artifacts(self) -> Path:
        directory = self.scratch / "artifacts"
        directory.mkdir()
        (directory / "candidate").write_bytes(self.candidate.read_bytes())
        (directory / "program").write_bytes(self.program.read_bytes())
        return directory

    def test_candidate_alone_is_accepted(self) -> None:
        result = self.claim(self.record(), candidate=self.candidate)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_program_alone_is_accepted(self) -> None:
        result = self.claim(self.record(), program=self.program)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_both_together_are_accepted(self) -> None:
        result = self.claim(self.record(), candidate=self.candidate, program=self.program)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_artifacts_directory_with_both_names_is_accepted(self) -> None:
        result = self.claim(self.record(), artifacts=self.artifacts())
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_artifacts_directory_missing_program_is_refused(self) -> None:
        directory = self.artifacts()
        (directory / "program").unlink()
        self.assert_refused(self.claim(self.record(), artifacts=directory), "program_sha256")

    def test_artifacts_directory_missing_candidate_is_refused(self) -> None:
        directory = self.artifacts()
        (directory / "candidate").unlink()
        self.assert_refused(self.claim(self.record(), artifacts=directory), "candidate_sha256")

    def test_artifacts_combined_with_candidate_is_refused(self) -> None:
        self.assert_refused(
            self.claim(self.record(), artifacts=self.artifacts(), candidate=self.candidate),
            "--artifacts",
        )


class MutationChecks(ClaimCase):
    """Each claim guard is falsifiable: one wrong value is refused, the match accepted.

    The inputs are distinct from the Registry and Digests cases above: the wrong
    reference uses the second registry row, the wrong registry entry uses a
    synthetic two-row registry, and the wrong digest supplies a program whose
    bytes do not hash to the record. A positive control proves the matching
    record and artifact are accepted, so a failure is attributable to the
    mutation rather than the harness.
    """

    def test_wrong_reference_commit_is_killed(self) -> None:
        name = registry_rows()[1][0]
        self.assert_refused(
            self.claim(self.lines("cd" * 32, "12" * 32, reference_name=name,
                                  reference_commit="f" * 40)),
            "reference_commit",
        )

    def test_wrong_registry_entry_is_killed(self) -> None:
        registry = "\n".join((
            HEADER,
            row("mame-x", "a" * 40),
            row("mame-y", "b" * 40),
        )) + "\n"
        validator = self.validator_with(registry)
        self.assert_refused(
            self.claim(self.lines("cd" * 32, "12" * 32, reference_name="mame-x",
                                  reference_commit="b" * 40), validator=validator),
            "reference_commit",
        )

    def test_wrong_claim_digest_is_killed(self) -> None:
        program = self.scratch / "wrong-program"
        program.write_bytes(b"not the recorded program\n")
        self.assert_refused(
            self.claim(self.lines("cd" * 32, "12" * 32), program=program),
            "program_sha256",
        )

    def test_matching_record_and_artifact_are_accepted(self) -> None:
        program = self.scratch / "matching-program"
        program.write_bytes(b"the recorded program\n")
        result = self.claim(
            self.lines("cd" * 32, sha256(program.read_bytes())), program=program,
        )
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)


class Writer(ClaimCase):
    """The writer hashes real artifacts and writes only a record the validator accepts."""

    def setUp(self) -> None:
        super().setUp()
        self.candidate = self.scratch / "candidate"
        self.candidate.write_bytes(b"candidate\n")
        self.program = self.scratch / "program"
        self.program.write_bytes(b"program\n")
        self.out = self.scratch / "out"
        self.source_sha = "ab" * 20
        self.name = f"generated-example-{self.source_sha[:7]}.claim"

    def write(self, *extra: str) -> subprocess.CompletedProcess:
        command = [
            sys.executable, "-I", str(WRITER),
            "--kind", "magic-corpus",
            "--source-sha", self.source_sha,
            "--candidate-kind", "native-build",
            "--candidate", str(self.candidate),
            "--program", str(self.program),
            "--reference", registry_rows()[0][0],
            "--program-name", "generated-example",
            "--frames", "60",
            "--alignment", "frame",
            "--out", str(self.out),
            *extra,
        ]
        return subprocess.run(command, cwd=str(ROOT), capture_output=True, text=True,
                              env=self.environment)

    def test_writer_record_is_accepted_by_the_validator(self) -> None:
        result = self.write()
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        record = self.out / self.name
        self.assertTrue(record.is_file(), result.stdout + result.stderr)
        validated = subprocess.run(
            [sys.executable, "-I", str(CLAIM), "--candidate", str(self.candidate),
             "--program", str(self.program), str(record)],
            cwd=str(ROOT), capture_output=True, text=True, env=self.environment,
        )
        self.assertEqual(validated.returncode, 0, validated.stdout + validated.stderr)
        self.assertIn("valid:", validated.stdout)

    def test_writer_refuses_an_existing_target_without_force(self) -> None:
        self.assertEqual(self.write().returncode, 0)
        record = self.out / self.name
        original = record.read_bytes()
        result = self.write()
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        self.assertIn("--force", result.stderr)
        self.assertEqual(record.read_bytes(), original)

    def test_validation_failure_leaves_no_file_behind(self) -> None:
        result = self.write("--alignment", "not-an-alignment")
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        self.assertFalse((self.out / self.name).exists())

    def test_writer_refuses_a_path_like_program_name(self) -> None:
        # The program name becomes a path component; a separator, "..", or an
        # absolute path must be refused before any file is staged or written.
        for program_name in ("../../../../tmp/bc_pwn", "/tmp/bc_abs",
                             "generated/example", "..", "."):
            with self.subTest(program_name=program_name):
                result = self.write("--program-name", program_name)
                self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
                self.assertIn("--program-name", result.stderr)
                self.assertFalse((self.out / self.name).exists())

    def test_writer_refuses_a_source_sha_that_is_not_40_hex(self) -> None:
        for source_sha in ("ab/ab", "AB" * 20, "ab" * 19 + "a", "ab" * 21):
            with self.subTest(source_sha=source_sha):
                result = self.write("--source-sha", source_sha)
                self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
                self.assertIn("--source-sha", result.stderr)
                self.assertFalse((self.out / self.name).exists())

    def test_written_digests_match_the_supplied_artifacts(self) -> None:
        self.assertEqual(self.write().returncode, 0)
        values = dict(
            line.split("=", 1)
            for line in (self.out / self.name).read_text(encoding="ascii").splitlines()
        )
        self.assertEqual(values["candidate_sha256"], sha256(self.candidate.read_bytes()))
        self.assertEqual(values["program_sha256"], sha256(self.program.read_bytes()))


class CommittedRecordDigests(unittest.TestCase):
    """The public gate regenerates each committed program and checks its digest.

    The Magic corpus and the graphics cart are deterministic, so the gate
    supplies them as --program. candidate_sha256 names a local build that is
    not shipped: it is verified when an artifact is supplied, never against a
    committed record alone.
    """

    def setUp(self) -> None:
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.scratch = Path(temporary.name)

    def record(self, pattern: str) -> Path:
        matches = sorted(EVIDENCE.glob(pattern))
        self.assertEqual(
            len(matches), 1, f"expected exactly one {pattern} in docs/reference-evidence"
        )
        return matches[0]

    def validate(self, record: Path, program: Path) -> subprocess.CompletedProcess:
        return subprocess.run(
            [sys.executable, "-I", str(CLAIM), "--program", str(program), str(record)],
            cwd=str(ROOT), capture_output=True, text=True,
        )

    def mutated(self, source: Path, name: str) -> Path:
        data = bytearray(source.read_bytes())
        data[0] ^= 0xFF
        target = self.scratch / name
        target.write_bytes(bytes(data))
        return target

    def regenerate_magic(self) -> Path:
        output = Path(tempfile.mkdtemp(dir=self.scratch))
        result = subprocess.run(
            [sys.executable, "-I", str(GENERATOR), str(output)],
            cwd=str(ROOT), capture_output=True, text=True,
        )
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        return output / "magic-04.bin"

    def graphics_cart(self) -> Path:
        value = os.environ.get("BALLERCADE_GRAPHICS_CART")
        required = bool(os.environ.get("BALLERCADE_REQUIRE_GRAPHICS_CART"))
        if not value:
            if required:
                self.fail(
                    "BALLERCADE_REQUIRE_GRAPHICS_CART is set but "
                    "BALLERCADE_GRAPHICS_CART is missing or not a file"
                )
            self.skipTest("BALLERCADE_GRAPHICS_CART is set by the ballercade_claims CTest entry")
        cart = Path(value)
        if not cart.is_file():
            self.fail("BALLERCADE_GRAPHICS_CART is missing or not a file")
        return cart

    def test_exactly_one_record_per_program_and_no_stale_record(self) -> None:
        self.record("generated-magic-04-*.claim")
        self.record("graphics-cart-*.claim")
        self.assertFalse(
            (EVIDENCE / "generated-magic-04-2439e80.claim").exists(),
            "the stale Magic record must be deleted, not left beside its replacement",
        )

    def test_every_committed_record_has_a_digest_gate(self) -> None:
        # Fail closed: a record this suite cannot regenerate must not pass the
        # public gate with only a well-shaped digest. Add a regeneration mapping
        # (and its digest test) for a new program, or remove the record.
        verified = {
            self.record("generated-magic-04-*.claim").name,
            self.record("graphics-cart-*.claim").name,
        }
        committed = {path.name for path in EVIDENCE.glob("*.claim")}
        self.assertEqual(
            committed - verified, set(),
            "a committed claim has no digest gate",
        )

    def test_magic_record_digest_matches_the_regenerated_program(self) -> None:
        result = self.validate(self.record("generated-magic-04-*.claim"), self.regenerate_magic())
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn("valid:", result.stdout)

    def test_mutated_magic_program_is_refused(self) -> None:
        program = self.mutated(self.regenerate_magic(), "magic-04-mutated.bin")
        self.assert_refused(self.validate(self.record("generated-magic-04-*.claim"), program))

    def test_graphics_record_digest_matches_the_built_cart(self) -> None:
        cart = self.graphics_cart()
        result = self.validate(self.record("graphics-cart-*.claim"), cart)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn("valid:", result.stdout)

    def test_mutated_graphics_cart_is_refused(self) -> None:
        cart = self.mutated(self.graphics_cart(), "graphics-cart-mutated.bin")
        self.assert_refused(self.validate(self.record("graphics-cart-*.claim"), cart))

    def test_readme_states_the_candidate_split(self) -> None:
        text = " ".join(README.read_text(encoding="utf-8").split())
        self.assertIn("a local build that is not shipped", text)
        self.assertIn("whenever a candidate artifact is supplied", text)
        self.assertIn("A committed record cannot re-verify that digest without the artifact.", text)

    def assert_refused(self, result: subprocess.CompletedProcess) -> None:
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        self.assertIn("program_sha256", result.stderr)


class WhooshExplanation(unittest.TestCase):
    """The whoosh note explains the divergence and never claims a match."""

    def setUp(self) -> None:
        self.text = WHOOSH.read_text(encoding="utf-8")

    def test_note_names_the_cause_the_falsifier_and_the_onset_separation(self) -> None:
        for token in (
            "Music Maker startup whoosh comparison",
            "2026-12-18",
            "700-1500 Hz",
            "boxcar",
            "resampling",
            "noise-only",
            "0.9 to 1.1",
            "disprov",
            "onset",
            "one frame",
        ):
            with self.subTest(token=token):
                self.assertIn(token, self.text)

    def test_note_has_an_unclaimed_section(self) -> None:
        self.assertRegex(self.text, r"(?m)^## Unclaimed$")
        section = self.text[self.text.index("## Unclaimed"):].lower()
        for scope in ("audio", "retail interrupt timing", "hardware"):
            with self.subTest(scope=scope):
                self.assertIn(scope, section)

    def test_note_carries_no_private_path_or_identity_literal(self) -> None:
        self.assertEqual(PRIVATE_PATH.findall(self.text), [])
        self.assertEqual(HEX40.findall(self.text), [])
        self.assertEqual(HEX64.findall(self.text), [])

    def test_note_does_not_assert_agreement(self) -> None:
        self.assertEqual(whoosh_agreement_offences(self.text), [])

    def test_project_docs_never_assert_a_whoosh_match(self) -> None:
        offences = []
        for path in sorted(DOCS.rglob("*.md")):
            offences.extend(
                f"{path.relative_to(ROOT)}: {offence}"
                for offence in whoosh_agreement_offences(path.read_text(encoding="utf-8"))
            )
        self.assertEqual(offences, [])

    def test_scan_catches_a_positive_agreement_assertion(self) -> None:
        for phrase in (
            "The candidate whoosh matches the reference.",
            "The whoosh is identical to the reference.",
            "Agreement between the candidate and the reference whoosh is established.",
            "The whoosh equals the reference.",
            "The whoosh is a sample-exact copy.",
        ):
            with self.subTest(phrase=phrase):
                self.assertTrue(whoosh_agreement_offences(phrase), phrase)

    def test_scan_allows_a_negated_agreement_assertion(self) -> None:
        for phrase in (
            "The whoosh does not match the reference.",
            "This note never claims the whoosh is identical.",
            "No agreement between the candidate and the reference whoosh is asserted.",
            "Unclaimed: the whoosh is not sample-exact.",
        ):
            with self.subTest(phrase=phrase):
                self.assertEqual(whoosh_agreement_offences(phrase), [])


if __name__ == "__main__":
    unittest.main()
