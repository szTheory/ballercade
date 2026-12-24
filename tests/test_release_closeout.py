#!/usr/bin/env python3
"""The release closeout gate: tracked notes, evidence record, release workflow
and public-tree allow-list.

The gate keeps each release claim defensible: the release body is the tracked
notes file, the evidence record holds only public candidate and publication
values, and the exact candidate digests carry through to the public download.
The release it checks is tag-driven, so the same gate serves every v* release.

Run: python3 -I tests/test_release_closeout.py
"""

import importlib.util
import os
import re
import shutil
import subprocess
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
PROFILES = ROOT / "docs/control-profiles.md"
GENERATED_BEGIN = "<!-- BEGIN GENERATED CONTROL TABLE"
GENERATED_END = "<!-- END GENERATED CONTROL TABLE"


def _version(tag: str) -> tuple[int, ...]:
    """A tag's numeric version tuple, so v1.10 sorts above v1.9."""
    match = re.fullmatch(r"v([0-9]+(?:\.[0-9]+)*)", tag)
    if match is None:
        raise AssertionError(f"release tag is not vN, vN.N or vN.N.N: {tag!r}")
    return tuple(int(part) for part in match.group(1).split("."))


def resolve_release_tag() -> str:
    """Resolve the release the gate checks: environment, then notes.

    The release workflow always sets BALLERCADE_RELEASE_TAG; a pull-request run
    does not, so the newest tracked notes file is the fallback there. There is
    never a hardcoded version: an unresolved tag is an error, not a silent v1.5.
    """
    tag = os.environ.get("BALLERCADE_RELEASE_TAG", "").strip()
    if tag:
        return tag
    try:
        listed = subprocess.run(
            ["git", "ls-files", "-z", "--", "docs/release-notes-v*.md"],
            cwd=ROOT, capture_output=True, text=True, check=True,
        ).stdout
    except (OSError, subprocess.CalledProcessError):
        listed = ""
    tags = []
    for name in listed.split("\0"):
        match = re.fullmatch(r"docs/release-notes-(v[0-9]+(?:\.[0-9]+)*)\.md", name)
        if match is not None:
            tags.append((_version(match.group(1)), match.group(1)))
    if tags:
        return max(tags)[1]
    raise RuntimeError(
        "cannot resolve the release tag: set BALLERCADE_RELEASE_TAG or add a "
        "tracked docs/release-notes-v*.md file")


RELEASE_TAG = resolve_release_tag()
NOTES = ROOT / f"docs/release-notes-{RELEASE_TAG}.md"
EVIDENCE = ROOT / f"docs/release-evidence-{RELEASE_TAG}.md"
WORKFLOW = ROOT / ".github/workflows/release.yml"
GUARD = ROOT / "tools/check-public-tree.sh"
BOUNDARY = ROOT / "tests/test_public_boundary.py"


def generated_qualified_titles() -> list[str]:
    """The first cell of every data row in the generated qualified-titles block.

    The block carries a provenance line, a prose line, a header row and a
    separator row before its data rows, so only the remaining first cells are
    titles. An empty block (the v1.5 tree) yields no titles.
    """
    text = PROFILES.read_text(encoding="utf-8")
    begin = text.find(GENERATED_BEGIN)
    end = text.find(GENERATED_END, begin + 1) if begin != -1 else -1
    if begin == -1 or end == -1:
        raise AssertionError("docs/control-profiles.md has no generated control table")
    titles = []
    for line in text[begin:end].splitlines():
        line = line.strip()
        if not line.startswith("|"):
            continue
        first = line.strip("|").split("|")[0].strip()
        if first == "Title" or re.fullmatch(r"-+", first):
            continue
        titles.append(first)
    return titles

FIELD_KEYS = (
    "status",
    "candidate_source_sha",
    "candidate_archive_sha256",
    "candidate_core_sha256",
    "candidate_run_id",
    "candidate_artifact_id",
    "steamos_version",
    "retroarch_version",
    "es_de_version",
    "route",
    "smoke_pair_result",
    "per_title_outcome",
    "override_result",
    "hotkey_collision",
    "accepted_by",
    "accepted_at",
    "release_tag",
    "release_run_id",
    "public_archive_sha256",
    "public_core_sha256",
    "public_download_verified",
)
ACCEPTANCE_KEYS = FIELD_KEYS[1:16]
PUBLICATION_KEYS = FIELD_KEYS[16:]
HEX40_KEYS = ("candidate_source_sha",)
HEX64_KEYS = (
    "candidate_archive_sha256",
    "candidate_core_sha256",
    "public_archive_sha256",
    "public_core_sha256",
)
PENDING = "pending"

# Identity literals are built at runtime in the tests below, never written as a
# literal here: tools/check-public-tree.sh scans tests/ for unprovenanced runs.
HEX40 = re.compile(r"(?<![0-9a-fA-F])[0-9a-fA-F]{40}(?![0-9a-fA-F])")
HEX64 = re.compile(r"(?<![0-9a-fA-F])[0-9a-fA-F]{64}(?![0-9a-fA-F])")
FIELD_LINE = re.compile(r"^([a-z][a-z0-9_]*): (.*)$")

# The one tag-shape guard, repeated in preflight, publish, the stop step and the
# receipt. It is a value-anchored bash regex: `grep -E` matches any line, so a
# newline in a free-form dispatch value would pass and forge a summary line.
TAG_SHAPE_GUARD = r"if ! [[ $TAG =~ ^v[0-9]+(\.[0-9]+)*$ ]]; then"

PRIVACY = (
    ("absolute local path", re.compile(
        r"""(^|[\s=:"'`(])(/[^\s/]|[A-Za-z]:[\\/])""")),
    ("home path", re.compile(r"""(^|[\s=:"'`(])~[\\/]""")),
    ("parent path", re.compile(r"""(^|[\s=:"'`(])\.\./""")),
    ("reserved private directory", re.compile(r"\.(local|planning|gsd)(?![a-z0-9])", re.I)),
    ("ROM-style extension", re.compile(
        r"\.(bin|rom|zip|7z|rar|gz|tgz|tar|img|dat|a78|a52|a26|a80|nes|sfc|smc|gb"
        r"|gba|gen|sms|iso|exe|cart|crt|snap|png|jpg|log|lua|py|sh)(?![a-z0-9])",
        re.I)),
    ("parenthesized year or region tag", re.compile(
        r"\([0-9]{4}\)|\((usa|europe|japan|world|proto[^)]*|rev[^)]*|[^)]*,[^)]*)\)",
        re.I)),
)

# Affirmative universal-support shapes. A fixed phrase list let "supports every
# game" and "fully compatible with all games" through, so match the shape:
# a universal quantifier, then a title noun, then a support verb (or the verb
# before the quantifier, as in "supports all games").
_UNIVERSAL = r"(?:all|every|any|each|universal(?:ly)?)"
_TITLE = r"(?:games?|titles?|cartridges?|carts?|software|programs?)"
_SUPPORT = r"(?:support(?:s|ed)?|compatible|compatibility|work(?:s|ing)?|play(?:s|able)?|run(?:s)?)"
OVERCLAIMS = (
    re.compile(
        rf"\b{_UNIVERSAL}\b[^.\n]{{0,40}}\b{_TITLE}\b[^.\n]{{0,40}}\b{_SUPPORT}\b",
        re.I),
    re.compile(
        rf"\b{_SUPPORT}\b[^.\n]{{0,40}}\b{_UNIVERSAL}\b[^.\n]{{0,40}}\b{_TITLE}\b",
        re.I),
    re.compile(r"\b(?:fully|completely|complete|100%)\s+compatib(?:le|ility)\b", re.I),
    re.compile(r"\bfull(?:y)?\s+compatib(?:le|ility)\b", re.I),
)
# A disclaimer such as "does not claim universal game support" is the opposite
# of an overclaim, so a match preceded by a negation is not a hit.
_NEGATION = re.compile(r"\b(?:not|no|never|none|nothing|n't)\b", re.I)


def _clause_prefix(text: str, start: int) -> str:
    """Text from the nearest clause boundary to the match.

    A negation only excuses the clause it sits in: "states are not supported;
    all games run" must still flag the second clause.
    """
    window = text[max(0, start - 120):start]
    boundary = max(window.rfind(sep) for sep in (";", ".", ":", "\n"))
    return window[boundary + 1:] if boundary != -1 else window


def overclaim_hits(text: str) -> list[str]:
    hits = []
    for pattern in OVERCLAIMS:
        for match in pattern.finditer(text):
            if _NEGATION.search(_clause_prefix(text, match.start())):
                continue
            hits.append(match.group(0))
    return hits


def _load_record_module():
    """Load the shared strict parser by path; -I keeps no sibling importable."""
    path = ROOT / "tools/release_record.py"
    spec = importlib.util.spec_from_file_location("release_record", path)
    if spec is None or spec.loader is None:
        raise AssertionError(f"cannot load {path}")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


release_record = _load_record_module()


def record_fields(text: str) -> dict[str, str]:
    """Parse the single ~~~text field block through the shared strict parser."""
    try:
        return release_record.parse_record(text)
    except release_record.RecordError as error:
        raise AssertionError(str(error))


def privacy_errors(text: str) -> list[str]:
    """Refuse paths, private directories, ROM-style names and retail tags."""
    errors = []
    for number, line in enumerate(text.splitlines(), 1):
        for label, pattern in PRIVACY:
            if pattern.search(line):
                errors.append(f"line {number}: {label}: {line.strip()!r}")
    return errors


def hex_errors(text: str) -> list[str]:
    """Allow a 40-hex run only in candidate_source_sha and a 64-hex run only in
    the four candidate/public archive and core digest fields."""
    errors = []
    for number, line in enumerate(text.splitlines(), 1):
        match = FIELD_LINE.match(line)
        key = match.group(1) if match else None
        value = match.group(2) if match else None
        if key in HEX64_KEYS:
            if value != PENDING and HEX64.fullmatch(value) is None:
                errors.append(f"line {number}: {key} must be pending or a 64-hex digest")
            continue
        if key in HEX40_KEYS:
            if value != PENDING and HEX40.fullmatch(value) is None:
                errors.append(f"line {number}: {key} must be pending or a 40-hex source SHA")
            continue
        if HEX40.search(line) or HEX64.search(line):
            errors.append(f"line {number}: unapproved 40/64-hex identity literal")
    return errors


def transition_errors(fields: dict[str, str]) -> list[str]:
    """Enforce pending-acceptance -> accepted -> published, field by field."""
    status = fields.get("status")
    if status not in ("pending-acceptance", "accepted", "published"):
        return [f"unknown status: {status!r}"]
    errors = []
    acceptance = {key: fields.get(key, "") for key in ACCEPTANCE_KEYS}
    publication = {key: fields.get(key, "") for key in PUBLICATION_KEYS}
    if status == "pending-acceptance":
        for key, value in {**acceptance, **publication}.items():
            if value != PENDING:
                errors.append(f"{key} must be pending before acceptance")
        return errors
    for key, value in acceptance.items():
        if value == PENDING:
            errors.append(f"{key} is required for status {status}")
    if status == "accepted":
        for key, value in publication.items():
            if value != PENDING:
                errors.append(f"{key} must stay pending until publication")
        return errors
    for key, value in publication.items():
        if value == PENDING:
            errors.append(f"{key} is required for status published")
    if fields.get("public_archive_sha256") != fields.get("candidate_archive_sha256"):
        errors.append("public archive digest differs from the candidate archive digest")
    if fields.get("public_core_sha256") != fields.get("candidate_core_sha256"):
        errors.append("public core digest differs from the candidate core digest")
    return errors


def publication_semantics_errors(
        fields: dict[str, str], expected_tag: str) -> list[str]:
    """A published record must name its own tag and carry numeric run ids.

    ``transition_errors`` checks that the publication fields are present and
    that the public digests equal the candidate digests. This checks that their
    values mean what a published record claims: the tag being released, a
    verified download, and numeric run and artifact ids. It runs on every pull
    request, so a hand-edited v1.6 record that names another tag or a failed
    download fails here, not only on the release path.
    """
    if fields.get("status") != "published":
        return []
    errors = []
    if fields.get("release_tag") != expected_tag:
        errors.append(
            f"release_tag is {fields.get('release_tag')!r}, not the gate's tag "
            f"{expected_tag!r}")
    if re.match(r"^verified\b", fields.get("public_download_verified", "")) is None:
        errors.append(
            "public_download_verified must start with 'verified' for a published "
            f"record, not {fields.get('public_download_verified')!r}")
    for key in ("candidate_run_id", "candidate_artifact_id", "release_run_id"):
        value = fields.get(key, "")
        if value != PENDING and not value.isdigit():
            errors.append(
                f"{key} must be a numeric id for a published record, not {value!r}")
    return errors


class ReleaseNotes(unittest.TestCase):
    def setUp(self) -> None:
        self.text = NOTES.read_text(encoding="utf-8")

    def section(self, heading: str) -> str:
        match = re.search(
            rf"^## {re.escape(heading)}\n(.*?)(?=^## |\Z)", self.text, re.M | re.S)
        self.assertIsNotNone(match, f"missing release-notes section: {heading}")
        return match.group(1)

    def test_qualified_titles_match_the_generated_table(self) -> None:
        # The notes must name exactly the titles the generated control table
        # qualifies; an empty block still requires the word "none".
        section = self.section("Qualified titles")
        titles = generated_qualified_titles()
        if titles:
            for title in titles:
                self.assertIn(title, section)
        else:
            self.assertRegex(section, r"(?i)\bnone\b")

    def test_safe_default_names_default_and_a_universal(self) -> None:
        # Both the v1.5 "every cartridge" and the v1.6 "every other cartridge"
        # statements say the same thing: one safe layout for the rest.
        section = self.section("Safe default")
        self.assertIn("default", section)
        self.assertRegex(section, r"(?i)\b(?:every|each|all)\b")

    def test_what_is_not_claimed_is_present(self) -> None:
        self.section("What is not claimed")

    def test_no_universal_support_overclaim(self) -> None:
        self.assertEqual(overclaim_hits(self.text), [])

    def test_overclaim_matcher_catches_paraphrases(self) -> None:
        for phrase in ("supports all games", "supports every game",
                       "all titles work", "works with every cartridge",
                       "is fully compatible", "provides full compatibility",
                       "universal game support", "any cart runs"):
            with self.subTest(phrase=phrase):
                self.assertTrue(overclaim_hits(phrase), phrase)

    def test_overclaim_matcher_does_not_let_a_negation_leak_across_clauses(self) -> None:
        for phrase in ("Save states are not supported; all games run correctly.",
                       "It does not claim accuracy. Every title works.",
                       "No save states: all games are supported."):
            with self.subTest(phrase=phrase):
                self.assertTrue(overclaim_hits(phrase), phrase)

    def test_overclaim_matcher_allows_a_disclaimer(self) -> None:
        for phrase in ("does not claim universal game support",
                       "no claim of complete compatibility",
                       "it is not fully compatible with all games"):
            with self.subTest(phrase=phrase):
                self.assertEqual(overclaim_hits(phrase), [])

    def test_notes_have_no_private_data_or_unapproved_hex(self) -> None:
        self.assertEqual(privacy_errors(self.text), [])
        self.assertEqual(hex_errors(self.text), [])


class EvidenceRecord(unittest.TestCase):
    def setUp(self) -> None:
        self.text = EVIDENCE.read_text(encoding="utf-8")
        self.fields = record_fields(self.text)

    def test_record_has_exactly_the_expected_fields(self) -> None:
        self.assertEqual(sorted(self.fields), sorted(FIELD_KEYS))

    def test_record_state_is_valid(self) -> None:
        # The record advances pending-acceptance -> accepted -> published; each
        # state has its own required fields, so validate the state it is in
        # rather than pinning one. The transition matrix itself is covered by
        # EvidenceTransitions below, and the publication semantics by
        # publication_semantics_errors.
        self.assertIn(
            self.fields["status"], ("pending-acceptance", "accepted", "published"))
        self.assertEqual(transition_errors(self.fields), [])
        self.assertEqual(
            publication_semantics_errors(self.fields, RELEASE_TAG), [])

    def test_record_has_no_private_data_or_unapproved_hex(self) -> None:
        self.assertEqual(privacy_errors(self.text), [])
        self.assertEqual(hex_errors(self.text), [])

    def test_record_points_to_the_deck_guide(self) -> None:
        self.assertIn("docs/steam-deck-candidate.md", self.text)


class EvidenceTransitions(unittest.TestCase):
    """A record that advances without its evidence must fail the gate."""

    def record(self, **overrides: str) -> dict[str, str]:
        values = {key: PENDING for key in FIELD_KEYS}
        values["status"] = "pending-acceptance"
        values.update(overrides)
        return values

    def accepted(self, **overrides: str) -> dict[str, str]:
        values = self.record(
            status="accepted",
            candidate_source_sha="a" * 40,
            candidate_archive_sha256="b" * 64,
            candidate_core_sha256="c" * 64,
            candidate_run_id="1234567890",
            candidate_artifact_id="0987654321",
            steamos_version="SteamOS 3.6.0",
            retroarch_version="1.19.1 (Flathub)",
            es_de_version="3.1.0 (Flathub)",
            route="direct RetroArch",
            smoke_pair_result="passed",
            per_title_outcome="none qualified",
            override_result="reason=map",
            hotkey_collision="none",
            accepted_by="maintainer",
            accepted_at="2026-12-19",
        )
        values.update(overrides)
        return values

    def published(self, **overrides: str) -> dict[str, str]:
        values = self.accepted(
            status="published",
            release_tag="v1.6",
            release_run_id="1234567890",
            public_archive_sha256="b" * 64,
            public_core_sha256="c" * 64,
            public_download_verified="verified",
        )
        values.update(overrides)
        return values

    def test_pending_rejects_a_filled_acceptance_field(self) -> None:
        self.assertNotEqual(
            transition_errors(self.record(steamos_version="SteamOS 3.6.0")), [])

    def test_accepted_rejects_a_missing_acceptance_field(self) -> None:
        self.assertNotEqual(
            transition_errors(self.accepted(override_result=PENDING)), [])

    def test_accepted_keeps_publication_pending(self) -> None:
        self.assertNotEqual(
            transition_errors(self.accepted(release_tag="v1.5.0")), [])
        self.assertEqual(transition_errors(self.accepted()), [])

    def test_published_requires_matching_public_digests(self) -> None:
        self.assertEqual(transition_errors(self.published()), [])
        self.assertNotEqual(
            transition_errors(self.published(public_archive_sha256="d" * 64)), [])
        self.assertNotEqual(
            transition_errors(self.published(public_core_sha256="e" * 64)), [])

    def test_published_publication_semantics_are_valid(self) -> None:
        self.assertEqual(publication_semantics_errors(self.published(), "v1.6"), [])

    def test_published_rejects_a_foreign_release_tag(self) -> None:
        # tools/check-release-inputs.py catches this on the release path; the
        # pull-request gate must catch it too.
        self.assertNotEqual(
            publication_semantics_errors(self.published(release_tag="v9.9"), "v1.6"), [])

    def test_published_rejects_a_failed_public_download(self) -> None:
        self.assertNotEqual(
            publication_semantics_errors(
                self.published(public_download_verified="failed"), "v1.6"), [])

    def test_published_rejects_a_non_numeric_id(self) -> None:
        for key in ("release_run_id", "candidate_run_id", "candidate_artifact_id"):
            with self.subTest(key=key):
                self.assertNotEqual(
                    publication_semantics_errors(
                        self.published(**{key: "banana"}), "v1.6"), [])

    def test_accepted_record_is_not_checked_for_publication_semantics(self) -> None:
        # Before publication every publication field is pending, so the
        # semantic check only applies once a record claims to be published.
        self.assertEqual(publication_semantics_errors(self.accepted(), "v1.6"), [])

    def test_published_rejects_a_pending_publication_field(self) -> None:
        self.assertNotEqual(
            transition_errors(self.accepted(
                status="published",
                release_tag="v1.5.0",
                release_run_id="1234567890",
                public_archive_sha256="b" * 64,
                public_core_sha256="c" * 64,
            )), [])

    def test_unknown_status_is_refused(self) -> None:
        self.assertNotEqual(
            transition_errors(self.record(status="released")), [])


class TagSelection(unittest.TestCase):
    def test_gate_follows_the_release_tag(self) -> None:
        # A tag with no notes/record must fail rather than silently checking
        # the pinned v1.5 files.
        env = dict(os.environ, BALLERCADE_RELEASE_TAG="v9.9")
        # -k selects a data test, so the child never re-runs this one.
        result = subprocess.run(
            [sys.executable, "-I", str(Path(__file__).resolve()),
             "-k", "test_notes_have_no_private_data"],
            env=env, capture_output=True, text=True)
        self.assertNotEqual(result.returncode, 0, result.stdout)
        self.assertIn("v9.9", result.stdout + result.stderr)


class ReleaseWorkflow(unittest.TestCase):
    def setUp(self) -> None:
        self.text = WORKFLOW.read_text(encoding="utf-8")

    def test_publishes_the_tracked_notes_file(self) -> None:
        self.assertIn('notes="docs/release-notes-$TAG.md"', self.text)
        # The step that sets the body at publish time uses the literal path; the
        # attach step creates the draft from the same tracked notes. Pin both, so
        # deleting the publish step's --notes-file cannot leave a stale body.
        publish = self.text[self.text.index("Publish the draft"):
                            self.text.index("Detect the live release")]
        self.assertIn('--notes-file "docs/release-notes-$TAG.md"', publish)
        self.assertIn('--notes-file "$notes"', self.text)

    def test_requires_a_non_empty_notes_file_before_publishing(self) -> None:
        self.assertIn('notes="docs/release-notes-$TAG.md"', self.text)
        self.assertIn('test -s "$notes"', self.text)

    def test_still_requires_the_tested_digests(self) -> None:
        # The tested digests come from the tracked record, never from a
        # hand-typed dispatch input.
        for marker in (
            '--field candidate_archive_sha256',
            '--field candidate_core_sha256',
            '--archive-sha "$archive_sha"',
            '--core-sha "$core_sha"',
        ):
            with self.subTest(marker=marker):
                self.assertIn(marker, self.text)

    def test_publishes_from_a_tag_push(self) -> None:
        self.assertRegex(self.text, r"on:\s*\n\s*push:\s*\n\s*tags: \[\"v\*\"\]")

    def test_runs_the_same_gates_as_a_pull_request(self) -> None:
        self.assertIn("uses: ./.github/workflows/public-history.yml", self.text)

    def test_downloads_the_immutable_candidate_artifact(self) -> None:
        self.assertIn("actions/artifacts/$artifact_id/zip", self.text)
        self.assertIn('echo "$archive_sha  $package" | sha256sum --check --strict', self.text)

    def test_requires_an_accepted_record_for_the_published_source(self) -> None:
        # A pending or mismatched record must not reach publication: the record
        # names the source the acceptance was taken on, and that source is the
        # one the release tag and package must match.
        self.assertIn('record="docs/release-evidence-$TAG.md"', self.text)
        self.assertIn('--field status', self.text)
        self.assertIn('test "$status" = accepted', self.text)
        self.assertIn('test "$built" = "$candidate"', self.text)

    def test_requires_the_tag_to_descend_from_the_accepted_candidate(self) -> None:
        # The record commit changes the archive's embedded source SHA, so the
        # tag descends from the candidate and proves the package inputs unchanged.
        self.assertIn("tools/check-release-inputs.py", self.text)
        self.assertIn('--tag-ref "$GITHUB_SHA"', self.text)
        self.assertIn('--candidate-sha "$candidate"', self.text)

    def test_requires_the_tag_commit_on_main(self) -> None:
        # The tag is annotated, so its commit must be dereferenced before the
        # ancestry check; the tag-on-main step precedes the draft proof.
        self.assertIn("merge-base --is-ancestor", self.text)
        self.assertIn('"$TAG^{commit}"', self.text)
        self.assertLess(
            self.text.index("Require the tag commit on main"),
            self.text.index("Assert the draft asset set and bytes"))

    def test_asserts_the_exact_draft_asset_set(self) -> None:
        # The draft must be exactly the tested package: one asset, still a
        # draft, and downloaded bytes that hash to the record digest. Pin the
        # exact comparisons, not only the jq filter, so removing `= true` or
        # `= "$package"` fails here.
        self.assertIn("[.assets[].name] | sort | join", self.text)
        self.assertIn('--json isDraft --jq .isDraft)" = true', self.text)
        self.assertIn("""join(" ")')" = "$package""", self.text)
        self.assertIn(
            'echo "$archive_sha  $RUNNER_TEMP/draft/$package" | sha256sum --check --strict',
            self.text)

    def test_rejects_a_substituted_archive_before_and_after_publication(self) -> None:
        # The tested digests are enforced on the artifact, the draft asset and
        # again on the public download; a substituted archive fails any check.
        # Pin the three invocation lines by their RUNNER_TEMP paths, not by a
        # count of the filename, so a comment cannot satisfy this.
        self.assertIn('git show "$candidate:tools/verify-deck-candidate.py"', self.text)
        for path in ('"$package"', '"$RUNNER_TEMP/draft/$package"',
                     '"$RUNNER_TEMP/public/$package"'):
            with self.subTest(path=path):
                self.assertIn(
                    f'python3 -I "$RUNNER_TEMP/verify-deck-candidate.py" {path}',
                    self.text)
        self.assertIn(
            'echo "$archive_sha  $RUNNER_TEMP/public/$package" | sha256sum --check --strict',
            self.text)
        self.assertIn("Assert the draft asset set and bytes", self.text)
        self.assertIn("Detect the live release", self.text)
        self.assertLess(
            self.text.index("Assert the draft asset set and bytes"),
            self.text.index("Publish the draft"))
        self.assertLess(
            self.text.index("Publish the draft"),
            self.text.index("Detect the live release"))
        self.assertIn("Report a pre-publish stop", self.text)

    def test_rollback_only_reverts_this_runs_publication(self) -> None:
        # A failed gate on a re-run must never re-draft a live release: the
        # pre-publish stop covers failure and cancellation only, and the exact
        # re-draft invocation is gone.
        self.assertIn("id: publish", self.text)
        self.assertIn(
            "if: ${{ (failure() || cancelled()) && steps.publish.outcome != 'success' }}",
            self.text)
        self.assertIn("Report a pre-publish stop", self.text)
        self.assertNotIn(
            'gh release edit "$TAG" --repo "$GITHUB_REPOSITORY" --draft=true',
            self.text)

    def test_record_fields_are_read_from_the_field_block(self) -> None:
        # The closeout gate parses only the ~~~text block; the workflow must
        # read the same block through the one strict parser, not the first
        # matching line anywhere and not a second sed reader.
        self.assertIn("tools/release_record.py", self.text)
        self.assertIn('--record "$record"', self.text)
        self.assertNotIn("sed -n '/^~~~text$/,/^~~~$/p'", self.text)

    def test_runs_the_accepted_candidates_verifier(self) -> None:
        self.assertIn('git show "$candidate:tools/verify-deck-candidate.py"', self.text)

    def test_release_reuses_the_pull_request_gate_workflow(self) -> None:
        self.assertIn("uses: ./.github/workflows/public-history.yml", self.text)
        self.assertFalse((ROOT / ".github/workflows/ci.yml").exists())

    def test_publish_job_is_serialized_per_tag(self) -> None:
        self.assertRegex(
            self.text,
            r"concurrency:\s*\n\s*group: release-\$\{\{ github\.event\.inputs\.tag \|\| github\.ref_name \}\}")

    def test_publish_grants_attestation_read(self) -> None:
        # gh release verify / verify-asset need the attestations scope.
        self.assertIn("attestations: read", self.text)

    def test_post_publish_detection_is_bounded(self) -> None:
        # Only the no-attestations text is retried, the wait is bounded, and a
        # propagation timeout warns and records attestation=unverified instead
        # of failing a correct release.
        live = self.text[self.text.index("Detect the live release"):
                         self.text.index("Assert the published release is immutable")]
        self.assertIn('*"no attestations"*', live)
        self.assertIn("sleep 20", live)
        self.assertIn("gh release verify", live)
        self.assertIn("::warning::", live)
        self.assertIn('echo "attestation=unverified" >> "$GITHUB_OUTPUT"', live)
        # Both attestation loops share the 30-attempt bound; removing either
        # bound would make that loop unbounded and kill the job at its timeout.
        self.assertEqual(live.count('[ "$attempt" -ge 30 ]'), 2)
        # The immutability retry is a third bounded loop with the same hazard:
        # drop its bound and it spins until the job timeout force-cancels the
        # job, which would stop the always() receipt from ever running.
        immutable = self.text[self.text.index("Assert the published release is immutable"):
                              self.text.index("Report a pre-publish stop")]
        self.assertEqual(immutable.count('[ "$attempt" -ge 30 ]'), 1)

    def test_stop_reports_live_unproven_for_a_published_release(self) -> None:
        # A release that is already live but unproven must not be reported as
        # NOT-PUBLISHED: the stop state feeds publication_state, and collapsing
        # the two would make a live release look like a run that never published.
        stop = self.text[self.text.index("Report a pre-publish stop"):
                         self.text.index("Write the publication receipt")]
        self.assertIn('echo "state=LIVE-UNPROVEN" >> "$GITHUB_OUTPUT"', stop)

    def test_receipt_reports_the_publication_state(self) -> None:
        for marker in (
            "always()",
            "steps.live.outputs.attestation",
            "steps.immutable.outcome",
            "steps.stop.outputs.state",
            "LIVE-VERIFIED",
            "LIVE-UNVERIFIED",
            "LIVE-UNPROVEN",
            "NOT-PUBLISHED",
            "immutable=",
            "attestation=",
        ):
            with self.subTest(marker=marker):
                self.assertIn(marker, self.text)
        # The receipt is the sole writer of the publication state.
        self.assertEqual(self.text.count("publication="), 1)

    def test_receipt_distinguishes_unproven_from_unverified(self) -> None:
        # Run the receipt's own decision function against each post-publish
        # outcome, so LIVE-VERIFIED cannot be reached without every proof.
        block = self.text[self.text.index("Write the publication receipt"):]
        match = re.search(
            r"(?ms)^[ \t]*publication_state\(\) \{\n.*?^[ \t]*\}\s*$", block)
        self.assertIsNotNone(match, "the receipt has no publication_state function")
        function = match.group(0)
        bash = shutil.which("bash")
        self.assertIsNotNone(bash, "bash is required for this control")

        def state(**environment: str) -> str:
            values = {
                "PUBLISH_OUTCOME": "",
                "LIVE_OUTCOME": "",
                "IMMUTABLE_OUTCOME": "",
                "ATTESTATION": "",
                "STOP_STATE": "",
            }
            values.update(environment)
            result = subprocess.run(
                [bash, "-c", f"set -eu\n{function}\npublication_state\n"],
                env=dict(os.environ, **values), capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stderr)
            return result.stdout.strip()

        cases = {
            # all-pass: published and every post-publish proof passed.
            "verified": (
                dict(PUBLISH_OUTCOME="success", LIVE_OUTCOME="success",
                     IMMUTABLE_OUTCOME="success", ATTESTATION="verified"),
                "LIVE-VERIFIED"),
            # digest/byte mismatch: the live step failed, so never VERIFIED.
            "mismatch": (
                dict(PUBLISH_OUTCOME="success", LIVE_OUTCOME="failure",
                     IMMUTABLE_OUTCOME="success"),
                "LIVE-UNPROVEN"),
            # immutability failure: publish succeeded but a proof did not.
            "immutable-failure": (
                dict(PUBLISH_OUTCOME="success", LIVE_OUTCOME="success",
                     IMMUTABLE_OUTCOME="failure", ATTESTATION="verified"),
                "LIVE-UNPROVEN"),
            # propagation lag: the only benign "left green" case.
            "propagation-lag": (
                dict(PUBLISH_OUTCOME="success", LIVE_OUTCOME="success",
                     IMMUTABLE_OUTCOME="success", ATTESTATION="unverified"),
                "LIVE-UNVERIFIED"),
            # a failed run that left a mutable draft did not publish.
            "not-published": (
                dict(PUBLISH_OUTCOME="failure", LIVE_OUTCOME="skipped",
                     IMMUTABLE_OUTCOME="skipped", STOP_STATE="NOT-PUBLISHED"),
                "NOT-PUBLISHED"),
            # published by an earlier run, not proven by this one.
            "live-unproven": (
                dict(PUBLISH_OUTCOME="failure", STOP_STATE="LIVE-UNPROVEN"),
                "LIVE-UNPROVEN"),
        }
        for label, (environment, expected) in cases.items():
            with self.subTest(label=label):
                self.assertEqual(state(**environment), expected)

    def test_pre_publish_stop_reports_not_published(self) -> None:
        block = self.text[self.text.index("Report a pre-publish stop"):
                           self.text.index("Write the publication receipt")]
        # The tag shape is validated before any tag-derived path or gh argument,
        # and the release read is captured so a 404 cannot abort the step.
        shape = TAG_SHAPE_GUARD
        self.assertLess(block.index(shape), block.index("gh release view"))
        self.assertIn('if draft="$(gh release view', block)
        self.assertIn('state=NOT-PUBLISHED" >> "$GITHUB_OUTPUT"', block)
        self.assertNotIn("publication=", block)

    def test_receipt_validates_the_tag_before_any_path(self) -> None:
        block = self.text[self.text.index("Write the publication receipt"):]
        # A bad tag never reaches a tag-derived path, a gh argument or the
        # summary, and every fact defaults to an honest unknown first. The
        # receipt makes no gh call at all: it reports the immutability the
        # dedicated step proved, so there is no API read to reach with a bad tag.
        self.assertLess(
            block.index("not a release tag: $TAG"),
            block.index('record="docs/release-evidence-$TAG.md"'))
        self.assertNotIn("gh release view", block)
        for marker in (
            "release_tag_value=invalid",
            "state=NOT-PUBLISHED",
            "immutable=unknown",
            "attestation=unverified",
        ):
            with self.subTest(marker=marker):
                self.assertLess(block.index(marker), block.index('if [ "$tag_ok" = 1 ]'))
        # A skipped checkout must not abort the summary block.
        self.assertIn("--field candidate_archive_sha256 || printf 'unknown'", block)
        self.assertIn("--field candidate_core_sha256 || printf 'unknown'", block)
        self.assertEqual(self.text.count("publication="), 1)


def _load_workflow_contract():
    """Load the hand-rolled jobs parser by path; -I keeps no sibling importable."""
    path = ROOT / "tests/test_workflow_contract.py"
    spec = importlib.util.spec_from_file_location("test_workflow_contract", path)
    if spec is None or spec.loader is None:
        raise AssertionError(f"cannot load {path}")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


class ReleaseJobGraph(unittest.TestCase):
    """The preflight job gates every lane, and publish repeats only the
    external-state checks after its checkout."""

    SHAPE = TAG_SHAPE_GUARD

    def setUp(self) -> None:
        self.text = WORKFLOW.read_text(encoding="utf-8")
        contract = _load_workflow_contract()
        self.jobs = contract.workflow_jobs(self.text)
        self.needs = contract.job_needs
        self.publish = "\n".join(self.jobs["publish"])
        self.preflight = "\n".join(self.jobs["preflight"])

    def test_preflight_job_exists(self) -> None:
        self.assertIn("preflight", self.jobs)

    def test_gates_and_platforms_need_preflight(self) -> None:
        self.assertEqual(self.needs(self.jobs["gates"]), ["preflight"])
        self.assertEqual(self.needs(self.jobs["platforms"]), ["preflight"])

    def test_release_platform_checks_exclude_schedule_write_permissions(self) -> None:
        # GitHub validates nested permissions before evaluating job conditions.
        contract = _load_workflow_contract()
        scheduled = (WORKFLOW.parent / "platforms.yml").read_text(encoding="utf-8")
        called = (WORKFLOW.parent / "platform-checks.yml").read_text(encoding="utf-8")
        for caller in (self.jobs["platforms"], contract.workflow_jobs(scheduled)["checks"]):
            self.assertIn("    uses: ./.github/workflows/platform-checks.yml", caller)
            self.assertIn("      actions: read", caller)
            self.assertIn("      contents: read", caller)
        self.assertIn("  workflow_call:", called)
        self.assertNotRegex(called, r":\s*write\b|write-all|stuck-drafts")
        self.assertNotIn("workflow_call:", scheduled)
        jobs = contract.workflow_jobs(scheduled)
        self.assertIn("    if: github.event_name == 'schedule'", jobs["stuck-drafts"])
        self.assertIn("      contents: write", jobs["stuck-drafts"])
        self.assertEqual(set(self.needs(jobs["passed"])), {"checks", "stuck-drafts"})
        self.assertIn('          test "$CHECKS" = success', jobs["passed"])
        self.assertIn('            test "$DRAFTS" = success', jobs["passed"])

    def test_publish_needs_all_three(self) -> None:
        self.assertEqual(
            set(self.needs(self.jobs["publish"])),
            {"preflight", "gates", "platforms"})

    def test_ci_mode_runs_once_in_preflight_and_once_in_publish(self) -> None:
        self.assertEqual(self.publish.count("--mode ci"), 1)
        self.assertEqual(self.text.count("--mode ci"), 2)

    def test_tag_shape_precedes_the_checkout_and_the_ci_mode_call(self) -> None:
        self.assertIn(self.SHAPE, self.publish)
        self.assertLess(self.publish.index(self.SHAPE),
                        self.publish.index("actions/checkout"))
        self.assertLess(self.publish.index(self.SHAPE),
                        self.publish.index("--mode ci"))

    def test_tag_shape_precedes_the_ci_mode_call_in_preflight(self) -> None:
        self.assertIn(self.SHAPE, self.preflight)
        self.assertLess(self.preflight.index(self.SHAPE),
                        self.preflight.index("--mode ci"))

    def test_publish_repeat_runs_after_the_checkout(self) -> None:
        self.assertIn("Repeat the external-state checks", self.publish)
        self.assertLess(self.publish.index("actions/checkout"),
                        self.publish.index("Repeat the external-state checks"))

    def test_preflight_checkout_is_pinned_and_bounded(self) -> None:
        self.assertIn("persist-credentials: false", self.preflight)
        self.assertIn("timeout-minutes: 5", self.preflight)

    def test_every_tag_guard_is_value_anchored(self) -> None:
        # All four consumers (preflight, publish, stop, receipt) use the same
        # anchored bash regex; none keeps the line-matching grep form.
        self.assertEqual(self.text.count(TAG_SHAPE_GUARD), 4)
        self.assertNotIn("grep -Eq '^v[0-9]+(\\.[0-9]+)*$'", self.text)

    def test_tag_guard_rejects_a_newline(self) -> None:
        # A free-form dispatch value cannot forge a summary line: the anchored
        # regex matches the whole value, so the embedded newline fails it.
        match = re.search(r"\[\[ \$TAG =~ (\S+) \]\]", self.text)
        self.assertIsNotNone(match)
        regex = match.group(1)
        bash = shutil.which("bash")
        self.assertIsNotNone(bash, "bash is required for this control")

        def guarded(tag: str) -> int:
            script = (
                f"TAG={tag}\n"
                f"if ! [[ $TAG =~ {regex} ]]; then exit 1; fi\n"
                "exit 0\n")
            return subprocess.run(
                [bash, "-c", script], capture_output=True, text=True).returncode

        self.assertEqual(guarded("v1.5"), 0)
        self.assertEqual(guarded("$'v1.5\\npublication=LIVE-VERIFIED'"), 1)

    def test_preflight_refuses_a_run_that_is_not_from_the_tag(self) -> None:
        # A dispatch from main runs preflight, so the ref check must fail there
        # before the checkout rather than after every gate.
        self.assertIn('test "$GITHUB_REF" = "refs/tags/$TAG"', self.preflight)
        self.assertLess(
            self.preflight.index('test "$GITHUB_REF" = "refs/tags/$TAG"'),
            self.preflight.index("actions/checkout"))


class ProviderManifestTemplate(unittest.TestCase):
    def test_absolute_install_dirs_honor_destdir(self) -> None:
        # The install(CODE) rule includes DESTDIR for absolute dirs; the
        # manifest writer must agree or a staged install aborts.
        template = (ROOT / "cmake/BallercadeProviderManifest.cmake.in").read_text(
            encoding="utf-8")
        self.assertIn('set(_ballercade_libdir "$ENV{DESTDIR}@BALLERCADE_PROVIDER_LIBDIR@")',
                      template)
        self.assertIn('"$ENV{DESTDIR}@BALLERCADE_PROVIDER_DATADIR@/libfuturo"',
                      template)


class PublicTreeAllowList(unittest.TestCase):
    def record(self) -> str:
        # Derive the path from the resolved record, so a v1.6 run checks the
        # v1.6 entry and a historical v1.5 run still checks the v1.5 entry.
        return EVIDENCE.relative_to(ROOT).as_posix()

    def test_guard_allow_lists_the_evidence_record(self) -> None:
        lines = GUARD.read_text(encoding="utf-8").splitlines()
        allow = next(line for line in lines if line.startswith("hex_allowed_list="))
        self.assertIn(f" {self.record()} ", allow)

    def test_boundary_test_allow_lists_the_evidence_record(self) -> None:
        self.assertIn(self.record(), BOUNDARY.read_text(encoding="utf-8"))


if __name__ == "__main__":
    unittest.main()
