#!/usr/bin/env python3
"""The branch policy must be checked, applied idempotently and rolled back.

The apply/check tool talks to GitHub, so every control runs it against a stub
`gh` that answers from fixture files selected by environment variables and
records each API call. A temp git repo is the working tree; the checked-in
ruleset is copied into it so the tool reads the policy the test planted. No
ambient `gh` can decide a control.

The saved classic-protection body is proven PUT-shaped (booleans, no url, no
required_signatures) and paired with a syntax-checked rollback, and the legacy
protection is deleted only after the ruleset and protection GETs. Two preflight
controls run the real tools/release-preflight.py: a 403 must cross it as exit 1,
and an absent `sh` must be the documented skip.

Run: python3 -I tests/test_branch_policy.py (needs git)
"""

import json
import os
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
TOOL = ROOT / "tools/apply-branch-policy.sh"
PREFLIGHT = ROOT / "tools/release-preflight.py"
POLICY = ROOT / "ci/branch-policy.ruleset.json"
CONTEXT_CHECKER = ROOT / "tools/check-branch-policy-contexts.py"
CHECK_INPUTS = ROOT / "tools/check-release-inputs.py"
RECORD_MODULE = ROOT / "tools/release_record.py"
INPUTS = ROOT / "tools/release-package-inputs.txt"
WORKFLOWS = ROOT / ".github/workflows"

BOOLEANS = (
    "enforce_admins",
    "required_linear_history",
    "allow_force_pushes",
    "allow_deletions",
    "block_creations",
    "required_conversation_resolution",
    "lock_branch",
    "allow_fork_syncing",
)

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


def realistic_protection(**overrides) -> dict:
    """The live GET protection shape GitHub returns, with {url, enabled}."""
    body = {
        "url": "https://api.github.com/repos/szTheory/ballercade/branches/main/protection",
        "required_status_checks": {
            "url": "https://api.github.com/repos/szTheory/ballercade/branches/main/protection/required_status_checks",
            "strict": False,
            "contexts": ["required", "Build and verify Linux x86_64 candidate"],
            "contexts_url": "https://api.github.com/.../contexts",
            "checks": [
                {"context": "required", "app_id": 15368},
                {"context": "Build and verify Linux x86_64 candidate", "app_id": 15368},
            ],
        },
        "required_pull_request_reviews": {
            "url": "https://api.github.com/.../required_pull_request_reviews",
            "dismiss_stale_reviews": False,
            "require_code_owner_reviews": False,
            "required_approving_review_count": 1,
            "require_last_push_approval": False,
            "bypass_pull_request_allowances": {"users": [], "teams": [], "apps": []},
        },
        "required_signatures": {"url": "https://api.github.com/.../required_signatures",
                                "enabled": False},
        "enforce_admins": {"url": "https://api.github.com/.../enforce_admins",
                           "enabled": False},
        "required_linear_history": {"enabled": False},
        "allow_force_pushes": {"enabled": False},
        "allow_deletions": {"enabled": False},
        "block_creations": {"enabled": False},
        "required_conversation_resolution": {"enabled": False},
        "lock_branch": {"enabled": False},
        "allow_fork_syncing": {"enabled": False},
    }
    body.update(overrides)
    return body


class PolicyCase(unittest.TestCase):
    """A temp repo, a controlled PATH and a stub `gh` that records calls."""

    def setUp(self) -> None:
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.repo = self.root / "repo"
        self.repo.mkdir()
        self.bin = self.root / "bin"
        self.bin.mkdir()
        self.fixtures = self.root / "fixtures"
        self.fixtures.mkdir()
        self.calls = self.root / "calls.log"
        self.environment = {k: v for k, v in os.environ.items()
                            if not k.startswith("GIT_")}
        self.environment.update(
            GIT_CONFIG_GLOBAL="/dev/null", GIT_CONFIG_NOSYSTEM="1",
            GIT_AUTHOR_NAME="Test", GIT_AUTHOR_EMAIL="test@example.invalid",
            GIT_COMMITTER_NAME="Test", GIT_COMMITTER_EMAIL="test@example.invalid",
        )
        self.git("init", "-q", "-b", "main")
        self.write("ci/branch-policy.ruleset.json", POLICY.read_text(encoding="utf-8"))
        self.write("README.md", "public\n")
        self.git("add", "-A")
        self.git("commit", "-q", "-m", "base")

        self.fixture("settings.json", {
            "allow_merge_commit": True,
            "allow_squash_merge": False,
            "allow_rebase_merge": False,
        })
        self.fixture("rulesets.json", [{"id": 4242, "name": "main-pr-only"}])
        self.fixture("ruleset.json", self.live_ruleset())
        self.fixture("patch.json", {})
        self.fixture("delete.json", {})
        self.modes = {
            "STUB_SETTINGS": "ok:settings.json",
            "STUB_RULESETS": "ok:rulesets.json",
            "STUB_RULESET": "ok:ruleset.json",
            "STUB_RULESET_WRITE": "ok:ruleset.json",
            "STUB_PROTECTION": "404",
            "STUB_DELETE": "404",
            "STUB_PATCH": "ok:patch.json",
        }
        self.add_gh_stub()
        self.environment["PATH"] = (
            str(self.bin) + os.pathsep + os.environ.get("PATH", ""))

    def git(self, *arguments: str) -> str:
        return subprocess.run(
            ["git", *arguments], cwd=self.repo, env=self.environment,
            check=True, capture_output=True, text=True).stdout.strip()

    def write(self, relative: str, text: str) -> None:
        path = self.repo / relative
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8")

    def fixture(self, name: str, data) -> str:
        (self.fixtures / name).write_text(json.dumps(data), encoding="utf-8")
        return f"ok:{name}"

    def live_ruleset(self) -> dict:
        live = json.loads(POLICY.read_text(encoding="utf-8"))
        live["id"] = 4242
        live["current_user_can_bypass"] = "pull_requests_only"
        return live

    def add_gh_stub(self) -> None:
        stub = self.bin / "gh"
        stub.write_text(
            "#!/bin/sh\n"
            'case "$*" in\n'
            "  'repo view'*) printf '%s\\n' 'szTheory/ballercade'; exit 0 ;;\n"
            "  *'-X PATCH'*) printf '%s\\n' \"$*\" >> \"$STUB_CALLS\"; mode=$STUB_PATCH ;;\n"
            "  *'-X PUT'*) printf '%s\\n' \"$*\" >> \"$STUB_CALLS\"; mode=$STUB_RULESET_WRITE ;;\n"
            "  *'-X POST'*) printf '%s\\n' \"$*\" >> \"$STUB_CALLS\"; mode=$STUB_RULESET_WRITE ;;\n"
            "  *'-X DELETE'*) printf '%s\\n' \"$*\" >> \"$STUB_CALLS\"; mode=$STUB_DELETE ;;\n"
            "  *'/rulesets/'*) printf '%s\\n' \"$*\" >> \"$STUB_CALLS\"; mode=$STUB_RULESET ;;\n"
            "  *'/rulesets'*) printf '%s\\n' \"$*\" >> \"$STUB_CALLS\"; mode=$STUB_RULESETS ;;\n"
            "  *'branches/main/protection'*) printf '%s\\n' \"$*\" >> \"$STUB_CALLS\"; mode=$STUB_PROTECTION ;;\n"
            "  *'api repos/'*) printf '%s\\n' \"$*\" >> \"$STUB_CALLS\"; mode=$STUB_SETTINGS ;;\n"
            "  *) echo \"unexpected gh arguments: $*\" >&2; exit 2 ;;\n"
            "esac\n"
            "case \"$mode\" in\n"
            "  ok:*) cat \"$STUB_DIR/${mode#ok:}\"; exit 0 ;;\n"
            "  404) echo 'gh: Not Found (HTTP 404)' >&2; exit 1 ;;\n"
            "  403) echo 'gh: Forbidden (HTTP 403)' >&2; exit 1 ;;\n"
            "  bad-json) printf 'not json'; exit 0 ;;\n"
            "  *) echo \"unknown stub mode: $mode\" >&2; exit 2 ;;\n"
            "esac\n",
            encoding="utf-8")
        stub.chmod(0o755)

    def run_tool(self, *arguments: str) -> subprocess.CompletedProcess:
        environment = dict(self.environment)
        environment.update(self.modes)
        environment["STUB_DIR"] = str(self.fixtures)
        environment["STUB_CALLS"] = str(self.calls)
        return subprocess.run(
            [shutil.which("sh"), str(TOOL), *arguments],
            cwd=self.repo, env=environment, capture_output=True, text=True)

    def calls_text(self) -> str:
        return self.calls.read_text(encoding="utf-8") if self.calls.exists() else ""

    def clear_calls(self) -> None:
        if self.calls.exists():
            self.calls.unlink()


class ContextChecker(unittest.TestCase):
    """A required context with no pull_request producer is red, without a token."""

    def run_checker(self, mutate=None) -> subprocess.CompletedProcess:
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        root = Path(temporary.name)
        (root / "tools").mkdir()
        (root / "ci").mkdir()
        (root / ".github/workflows").mkdir(parents=True)
        (root / "tools/check-branch-policy-contexts.py").write_text(
            CONTEXT_CHECKER.read_text(encoding="utf-8"), encoding="utf-8")
        for path in WORKFLOWS.glob("*.yml"):
            shutil.copy(path, root / ".github/workflows" / path.name)
        policy = json.loads(POLICY.read_text(encoding="utf-8"))
        if mutate is not None:
            mutate(policy)
        (root / "ci/branch-policy.ruleset.json").write_text(
            json.dumps(policy), encoding="utf-8")
        return subprocess.run(
            [sys.executable, "-I",
             str(root / "tools/check-branch-policy-contexts.py")],
            capture_output=True, text=True)

    def test_planted_missing_context_is_refused(self) -> None:
        def mutate(policy: dict) -> None:
            for rule in policy["rules"]:
                if rule["type"] == "required_status_checks":
                    rule["parameters"]["required_status_checks"].append(
                        {"context": "ghost-check", "integration_id": 15368})

        result = self.run_checker(mutate)
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        self.assertIn("ghost-check", result.stderr)

    def test_evaluate_enforcement_is_refused(self) -> None:
        # `evaluate` reports checks without blocking a merge, so every other
        # policy assertion can pass while main is unprotected.
        def mutate(policy: dict) -> None:
            policy["enforcement"] = "evaluate"

        result = self.run_checker(mutate)
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        self.assertIn("enforcement", result.stderr)

    def test_tag_target_is_refused(self) -> None:
        def mutate(policy: dict) -> None:
            policy["target"] = "tag"

        result = self.run_checker(mutate)
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        self.assertIn("target", result.stderr)

    def test_wrong_default_branch_condition_is_refused(self) -> None:
        def mutate(policy: dict) -> None:
            policy["conditions"]["ref_name"]["include"] = ["refs/heads/main"]

        result = self.run_checker(mutate)
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        self.assertIn("~DEFAULT_BRANCH", result.stderr)


class CheckMode(PolicyCase):
    def test_clean_check_passes(self) -> None:
        result = self.run_tool("--check")
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn("OK: main branch policy matches", result.stdout)

    def test_ruleset_drift_is_refused(self) -> None:
        live = self.live_ruleset()
        for rule in live["rules"]:
            if rule["type"] == "pull_request":
                rule["parameters"]["allowed_merge_methods"] = ["merge", "squash"]
        self.fixture("ruleset.json", live)
        result = self.run_tool("--check")
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        self.assertIn("allowed_merge_methods", result.stderr)

    def test_bypass_drift_is_refused(self) -> None:
        live = self.live_ruleset()
        live["current_user_can_bypass"] = "always"
        self.fixture("ruleset.json", live)
        result = self.run_tool("--check")
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        self.assertIn("current_user_can_bypass", result.stderr)

    def test_merge_settings_drift_is_refused(self) -> None:
        self.fixture("settings.json", {
            "allow_merge_commit": True,
            "allow_squash_merge": True,
            "allow_rebase_merge": False,
        })
        result = self.run_tool("--check")
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        self.assertIn("allow_squash_merge", result.stderr)

    def test_present_legacy_protection_is_refused(self) -> None:
        self.modes["STUB_PROTECTION"] = self.fixture(
            "protection.json", realistic_protection())
        result = self.run_tool("--check")
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        self.assertIn("legacy classic protection is still present", result.stderr)

    def test_forbidden_is_a_refusal(self) -> None:
        self.modes["STUB_SETTINGS"] = "403"
        result = self.run_tool("--check")
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        self.assertIn("needs a repo admin token", result.stderr)

    def test_malformed_policy_is_a_usage_error(self) -> None:
        self.write("ci/branch-policy.ruleset.json", "not json")
        result = self.run_tool("--check")
        self.assertEqual(result.returncode, 2, result.stdout + result.stderr)

    def test_missing_ruleset_is_refused(self) -> None:
        self.fixture("rulesets.json", [])
        result = self.run_tool("--check")
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        self.assertIn("main-pr-only: absent", result.stderr)


class ApplyMode(PolicyCase):
    def test_missing_merge_setting_is_a_usage_error(self) -> None:
        # An absent setting used to render as `-F allow_squash_merge=none`,
        # which the API rejects for a boolean field.
        self.fixture("settings.json", {"allow_merge_commit": True,
                                       "allow_rebase_merge": False})
        result = self.run_tool()
        self.assertEqual(result.returncode, 2, result.stdout + result.stderr)
        self.assertIn("not a boolean", result.stderr)

    def test_second_apply_issues_no_post(self) -> None:
        self.fixture("rulesets.json", [])
        first = self.run_tool()
        self.assertEqual(first.returncode, 0, first.stdout + first.stderr)
        self.assertIn("-X POST", self.calls_text())

        self.clear_calls()
        self.fixture("rulesets.json", [{"id": 4242, "name": "main-pr-only"}])
        second = self.run_tool()
        self.assertEqual(second.returncode, 0, second.stdout + second.stderr)
        self.assertNotIn("-X POST", self.calls_text())
        self.assertIn("-X PUT", self.calls_text())

    def test_saved_body_is_put_shaped_and_rollback_verified(self) -> None:
        self.modes["STUB_PROTECTION"] = self.fixture(
            "protection.json", realistic_protection())
        self.modes["STUB_DELETE"] = self.fixture("delete.json", {})
        result = self.run_tool()
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn("rollback: verified", result.stdout)

        saved = next((self.repo / ".local/branch-policy").glob(
            "classic-protection-*.json"))
        body = json.loads(saved.read_text(encoding="utf-8"))
        expected = set(BOOLEANS) | {"required_status_checks",
                                    "required_pull_request_reviews"}
        self.assertEqual(set(body), expected)
        for key in BOOLEANS:
            self.assertIsInstance(body[key], bool, key)
        checks = body["required_status_checks"]
        self.assertEqual(set(checks), {"strict", "contexts", "checks"})
        self.assertIsInstance(checks["strict"], bool)
        self.assertIsInstance(checks["contexts"], list)
        self.assertIsInstance(checks["checks"], list)
        serialized = saved.read_text(encoding="utf-8")
        self.assertNotIn('"url"', serialized)
        self.assertNotIn("required_signatures", serialized)

        rollback = next((self.repo / ".local/branch-policy").glob("rollback-*.sh"))
        text = rollback.read_text(encoding="utf-8")
        self.assertIn("rulesets/4242", text)
        self.assertIn("-X DELETE", text)
        self.assertIn("branches/main/protection", text)
        self.assertIn("--input", text)
        # Protection is restored before the ruleset is deleted, so a failed
        # restore never leaves main unprotected, and the delete tolerates an
        # already-removed ruleset so the rollback is re-runnable.
        self.assertLess(text.index("-X PUT"), text.index("-X DELETE"))
        self.assertIn('*"HTTP 404"*)', text)

    def test_unknown_protection_field_refuses_without_delete(self) -> None:
        self.modes["STUB_PROTECTION"] = self.fixture(
            "protection.json", realistic_protection(surprise=True))
        result = self.run_tool()
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        self.assertIn("unknown protection field", result.stderr)
        self.assertNotIn("-X DELETE", self.calls_text())

    def test_restriction_entries_are_saved_as_put_strings(self) -> None:
        # The GET returns restriction entries as objects ({login}, {slug}); the
        # classic-protection PUT takes arrays of strings. A saved body that keeps
        # the objects is rejected by the API, so the projection must flatten it.
        body = realistic_protection()
        body["restrictions"] = {
            "users": [{"login": "octocat"}],
            "teams": [{"slug": "core-team"}],
            "apps": [{"slug": "ci-app"}],
        }
        body["required_pull_request_reviews"]["dismissal_restrictions"] = {
            "users": [{"login": "octocat"}],
            "teams": [{"slug": "core-team"}],
            "apps": [{"slug": "ci-app"}],
        }
        self.modes["STUB_PROTECTION"] = self.fixture("protection.json", body)
        self.modes["STUB_DELETE"] = self.fixture("delete.json", {})
        result = self.run_tool()
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        saved = next((self.repo / ".local/branch-policy").glob(
            "classic-protection-*.json"))
        saved_body = json.loads(saved.read_text(encoding="utf-8"))
        expected = {"users": ["octocat"], "teams": ["core-team"],
                    "apps": ["ci-app"]}
        self.assertEqual(saved_body["restrictions"], expected)
        self.assertEqual(
            saved_body["required_pull_request_reviews"]["dismissal_restrictions"],
            expected)

    def test_signatures_enabled_adds_the_rollback_post(self) -> None:
        body = realistic_protection()
        body["required_signatures"]["enabled"] = True
        self.modes["STUB_PROTECTION"] = self.fixture("protection.json", body)
        self.modes["STUB_DELETE"] = self.fixture("delete.json", {})
        result = self.run_tool()
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        rollback = next((self.repo / ".local/branch-policy").glob("rollback-*.sh"))
        text = rollback.read_text(encoding="utf-8")
        self.assertIn("-X POST", text)
        self.assertIn("required_signatures", text)

    def test_generated_rollback_is_re_runnable(self) -> None:
        # The rollback restores protection first, then deletes the ruleset. A
        # second run sees the ruleset already gone (404) and must still pass.
        self.modes["STUB_PROTECTION"] = self.fixture(
            "protection.json", realistic_protection())
        self.modes["STUB_DELETE"] = self.fixture("delete.json", {})
        result = self.run_tool()
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        rollback = next((self.repo / ".local/branch-policy").glob("rollback-*.sh"))
        self.modes["STUB_DELETE"] = "404"
        environment = dict(self.environment)
        environment.update(self.modes)
        environment["STUB_DIR"] = str(self.fixtures)
        environment["STUB_CALLS"] = str(self.calls)
        for attempt in range(2):
            executed = subprocess.run(
                [shutil.which("sh"), str(rollback)],
                cwd=self.repo, env=environment, capture_output=True, text=True)
            self.assertEqual(executed.returncode, 0,
                             f"attempt {attempt}: {executed.stdout}{executed.stderr}")

    def test_legacy_delete_follows_the_verified_gets(self) -> None:
        self.modes["STUB_PROTECTION"] = self.fixture(
            "protection.json", realistic_protection())
        self.modes["STUB_DELETE"] = self.fixture("delete.json", {})
        result = self.run_tool()
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        lines = [line for line in self.calls_text().splitlines() if line]
        ruleset_get = next(index for index, line in enumerate(lines)
                           if "/rulesets/" in line and "-X" not in line)
        protection_get = next(index for index, line in enumerate(lines)
                              if "branches/main/protection" in line
                              and "-X DELETE" not in line)
        delete = next(index for index, line in enumerate(lines)
                      if "-X DELETE" in line and "protection" in line)
        self.assertLess(ruleset_get, delete)
        self.assertLess(protection_get, delete)


class PreflightPolicy(PolicyCase):
    """The real preflight must refuse a 403 and skip only a genuinely absent sh."""

    def setUp(self) -> None:
        super().setUp()
        self.write("docs/release-notes-v1.5.md", "notes\n")
        self.write("tools/release-package-inputs.txt",
                   INPUTS.read_text(encoding="utf-8"))
        self.write("tools/check-release-inputs.py",
                   CHECK_INPUTS.read_text(encoding="utf-8"))
        self.write("tools/release_record.py",
                   RECORD_MODULE.read_text(encoding="utf-8"))
        self.write("tools/apply-branch-policy.sh",
                   TOOL.read_text(encoding="utf-8"))
        self.write("docs/release-evidence-v1.5.md",
                   BASE_RECORD.format(status="pending", candidate="0" * 40,
                                      archive="b" * 64, core="c" * 64,
                                      run="1234567890", artifact="424242",
                                      release_tag="pending"))
        self.git("add", "-A")
        self.git("commit", "-q", "-m", "candidate")
        self.candidate = self.git("rev-parse", "HEAD")
        self.write("docs/release-evidence-v1.5.md",
                   BASE_RECORD.format(status="accepted",
                                      candidate=self.candidate,
                                      archive="b" * 64, core="c" * 64,
                                      run="1234567890", artifact="424242",
                                      release_tag="pending"))
        self.git("add", "-A")
        self.git("commit", "-q", "-m", "acceptance record")

    def link(self, name: str) -> None:
        path = shutil.which(name)
        self.assertIsNotNone(path, f"{name} must be on PATH for this suite")
        (self.bin / name).symlink_to(path)

    def add_forbidden_gh(self) -> None:
        stub = self.bin / "gh"
        stub.write_text(
            "#!/bin/sh\n"
            'case "$*" in\n'
            "  'repo view'*) printf '%s\\n' 'szTheory/ballercade'; exit 0 ;;\n"
            "  *'api'*) echo 'gh: Forbidden (HTTP 403)' >&2; exit 1 ;;\n"
            "  *) exit 2 ;;\n"
            "esac\n",
            encoding="utf-8")
        stub.chmod(0o755)

    def run_preflight(self) -> subprocess.CompletedProcess:
        environment = dict(self.environment)
        return subprocess.run(
            [sys.executable, "-I", str(PREFLIGHT), "--mode", "local",
             "--tag", "v1.5", "--repo", str(self.repo)],
            cwd=self.repo, env=environment, capture_output=True, text=True)

    def test_forbidden_policy_token_crosses_the_preflight(self) -> None:
        for name in ("git", "sh", "python3", "mktemp", "grep", "cat", "date",
                     "rm", "mkdir"):
            self.link(name)
        self.add_forbidden_gh()
        self.environment["PATH"] = str(self.bin)
        result = self.run_preflight()
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        self.assertIn("needs a repo admin token", result.stderr)

    def test_absent_sh_is_the_documented_skip(self) -> None:
        self.link("git")
        # No gh either: the apply check is skipped for the absent sh, and the
        # preflight's own gh read is the documented absence, not a refusal.
        (self.bin / "gh").unlink()
        self.environment["PATH"] = str(self.bin)
        result = self.run_preflight()
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn("skipped: sh not available", result.stderr)
        self.assertIn("OK: v1.5 is ready to tag", result.stdout)

    def test_gh_absent_skips_the_policy_check(self) -> None:
        # `sh` is present, so before the fix the preflight ran the apply tool,
        # which refuses without gh; the documented gh-absent skip was dead.
        self.link("git")
        self.link("sh")
        (self.bin / "gh").unlink()
        self.environment["PATH"] = str(self.bin)
        result = self.run_preflight()
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn("skipped: gh not available", result.stderr)
        self.assertIn("OK: v1.5 is ready to tag", result.stdout)


class ToolPermissions(unittest.TestCase):
    """The docs invoke the tool directly, so the file must be executable."""

    def test_apply_tool_is_executable(self) -> None:
        self.assertTrue(os.access(TOOL, os.X_OK),
                        "tools/apply-branch-policy.sh must be mode 100755")


class CheapGateGuards(unittest.TestCase):
    """test_workflow_contract.py cannot guard itself, so this suite does."""

    def test_workflow_contract_suite_is_named_in_the_cheap_gate(self) -> None:
        # Deleting its gate line would remove the suite that guards every other
        # guarded suite, so a different always-running suite must name it.
        gate = (ROOT / "tools/cheap-gate.sh").read_text(encoding="utf-8")
        self.assertIn("tests/test_workflow_contract.py", gate)


if __name__ == "__main__":
    unittest.main()
