"""Exercise release closeout without network access or live mutations."""

from contextlib import redirect_stdout
import hashlib
import importlib.util
import io
import json
from pathlib import Path
import unittest
from unittest.mock import patch
import zipfile

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location("closeout", ROOT / "tools/check-milestone-close.py")
closeout = importlib.util.module_from_spec(spec)
spec.loader.exec_module(closeout)


class Closeout(unittest.TestCase):
    def setUp(self):
        self.tag = "v1.7"
        self.commit = "a" * 40
        self.main = "b" * 40
        self.ancestor = self.commit
        self.source = "c" * 40
        self.core = "d" * 64
        buffer = io.BytesIO()
        with zipfile.ZipFile(buffer, "w") as package:
            package.writestr("candidate-manifest.json", json.dumps({"source_sha": self.source}))
        self.archive = buffer.getvalue()
        self.digest = hashlib.sha256(self.archive).hexdigest()
        self.accepted = {
            "status": "accepted", "candidate_source_sha": self.source,
            "candidate_archive_sha256": self.digest, "candidate_core_sha256": self.core,
            "release_tag": "pending", "release_run_id": "pending",
            "public_archive_sha256": "pending", "public_core_sha256": "pending",
            "public_download_verified": "pending",
        }
        self.published = dict(self.accepted, status="published", release_run_id="123",
                              release_tag=self.tag, public_archive_sha256=self.digest,
                              public_core_sha256=self.core, public_download_verified="verified today")
        self.job = dict(id=123, head_sha=self.commit, head_branch=self.tag,
                        path=".github/workflows/release.yml", event="push",
                        status="completed", conclusion="success")
        self.release = dict(tagName=self.tag, isDraft=False, isImmutable=True,
                            assets=[dict(name=f"ballercade-{self.tag}-linux-x86_64.zip",
                                         state="uploaded", digest=f"sha256:{self.digest}")])
        self.attestations = []
        self.output = io.StringIO()
        self.real_verify = closeout.candidate.verify
        for target, name, replacement in (
            (closeout, "run", self.command),
            (closeout.record, "read_record", lambda path: self.published),
            (closeout.candidate, "verify", self.verify_archive),
        ):
            mock = patch.object(target, name, replacement)
            mock.start()
            self.addCleanup(mock.stop)

    def verify_archive(self, archive, expected, core):
        # The live legacy check covers the real package verifier.
        if hashlib.sha256(archive.read_bytes()).hexdigest() != expected:
            raise ValueError("downloaded archive mismatch")
        self.assertEqual(core, self.core)

    def command(self, *args):
        if args[:2] == ("git", "ls-remote"):
            return f"{self.main} refs/heads/main\n{self.commit} refs/tags/{self.tag}"
        if args[:2] == ("git", "rev-parse"):
            return self.commit
        if args[:2] == ("git", "merge-base"):
            return self.ancestor
        if args[:2] == ("git", "show"):
            fields = "\n".join(f"{key}: {value}" for key, value in self.accepted.items())
            return f"~~~text\n{fields}\n~~~"
        if args[2] == str(ROOT / "tools/check-release-inputs.py"):
            return ""
        if args[:2] == ("gh", "api"):
            return json.dumps(self.job)
        if args[:3] == ("gh", "release", "view"):
            return json.dumps(self.release)
        if args[:3] == ("gh", "release", "download"):
            Path(args[-1]).write_bytes(self.archive)
            return ""
        if args[:3] in (("gh", "release", "verify"), ("gh", "release", "verify-asset")):
            self.attestations.append(args[2])
            return ""
        self.fail(f"unexpected command {args}")

    def check(self, profile="full"):
        with redirect_stdout(self.output):
            closeout.close(self.tag, profile)

    def test_full_requires_both_attestations(self):
        self.check()
        self.assertEqual(self.attestations, ["verify", "verify-asset"])

    def test_legacy_reports_not_applicable(self):
        self.tag = "v1.6"
        self.published["release_tag"] = self.job["head_branch"] = self.tag
        self.release.update(tagName=self.tag, isImmutable=False)
        self.release["assets"][0]["name"] = f"ballercade-{self.tag}-linux-x86_64.zip"
        self.check("legacy")
        self.assertIn("Attestation: not applicable", self.output.getvalue())
        self.assertEqual(self.attestations, [])

    def test_one_byte_tamper(self):
        self.archive = bytes([self.archive[0] ^ 1]) + self.archive[1:]
        with patch.object(closeout.candidate, "verify", self.real_verify), \
                self.assertRaisesRegex(ValueError, "archive SHA-256 mismatch"):
            self.check()

    def test_tamper_and_rehash(self):
        self.archive += b"tampered"
        digest = hashlib.sha256(self.archive).hexdigest()
        self.published.update(candidate_archive_sha256=digest, public_archive_sha256=digest)
        self.release["assets"][0]["digest"] = f"sha256:{digest}"
        with self.assertRaisesRegex(ValueError, "tagged acceptance"):
            self.check()

    def test_altered_record(self):
        self.published["public_core_sha256"] = "e" * 64
        with self.assertRaisesRegex(ValueError, "core digest mismatch"):
            self.check()

    def test_extra_asset(self):
        self.release["assets"].append({"name": "extra.zip"})
        with self.assertRaisesRegex(ValueError, "asset set"):
            self.check()

    def test_tag_not_on_main(self):
        self.ancestor = self.main
        with self.assertRaisesRegex(ValueError, "not on main"):
            self.check()

    def test_wrong_or_red_tag_run(self):
        for key, value in (("conclusion", "failure"), ("head_sha", self.main),
                           ("head_branch", "main"), ("path", "other.yml")):
            with self.subTest(key=key), patch.dict(self.job, {key: value}):
                with self.assertRaisesRegex(ValueError, "recorded release run"):
                    self.check()

    def test_full_cannot_downgrade(self):
        with self.assertRaisesRegex(ValueError, "wrong profile"):
            self.check("legacy")
        self.release["isImmutable"] = False
        with self.assertRaisesRegex(ValueError, "immutability"):
            self.check()

    def test_attestation_retry_only_for_propagation(self):
        with patch.object(closeout, "run", side_effect=[ValueError("no attestations"), ""]), \
                patch.object(closeout.time, "sleep") as sleep:
            closeout.verify_attestation("verify", self.tag)
            sleep.assert_called_once_with(20)
        with patch.object(closeout, "run", side_effect=ValueError("invalid signature")) as run:
            with self.assertRaisesRegex(ValueError, "invalid signature"):
                closeout.verify_attestation("verify", self.tag)
            run.assert_called_once()


if __name__ == "__main__":
    unittest.main()
