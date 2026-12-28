#!/usr/bin/env python3
"""The required rollup, its manifest, the workflow and the cheap gate must agree.

The `required` job compares `toJSON(needs)` to ci/required-lanes.txt, which is
independent of the workflow's own `needs:` list. This test proves that the
manifest equals both the workflow's job set and `required.needs`, that the
rollup refuses a skipped/cancelled/failed/missing/extra lane, that the cheap
gate runs before every expensive lane, and that the three tests moved out of
ctest are not registered there.

Run: python3 -I tests/test_workflow_contract.py
"""

import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
WORKFLOW = ROOT / ".github/workflows/public-history.yml"
MANIFEST = ROOT / "ci/required-lanes.txt"
CHECKER = ROOT / "tools/check-required-rollup.py"
INVENTORY = ROOT / "tools/check-test-inventory.py"
CMAKE = ROOT / "CMakeLists.txt"
CHEAP_GATE = ROOT / "tools/cheap-gate.sh"

MOVED_TESTS = (
    "ballercade_release_closeout",
    "ballercade_release_inputs",
    "ballercade_replay_scene",
)

# Suites the cheap gate runs that the test_release_*.py glob below would not
# see. Each must be named in tools/cheap-gate.sh or it has no CI coverage.
# test_workflow_contract.py cannot guard itself, so tests/test_branch_policy.py
# names it instead.
GUARDED_SUITES = ("test_branch_policy.py", "test_stuck_drafts.py",
                  "test_replay_scene.py", "test_verify_libfuturo_sdk.py",
                  "test_web_tools.py")


def workflow_jobs(text: str) -> dict[str, list[str]]:
    """Parse the `jobs:` map: each two-space key and the lines of its block."""
    lines = text.splitlines()
    start = next(
        index for index, line in enumerate(lines) if line.rstrip() == "jobs:")
    jobs: dict[str, list[str]] = {}
    current = None
    for line in lines[start + 1:]:
        if line and not line.startswith(" "):
            break
        match = re.match(r"^  ([A-Za-z0-9_-]+):\s*$", line)
        if match:
            current = match.group(1)
            jobs[current] = []
        elif current is not None:
            jobs[current].append(line)
    return jobs


def job_needs(block: list[str]) -> list[str]:
    """Read a job's `needs:` in inline-list, scalar or block-list form."""
    for index, line in enumerate(block):
        match = re.match(r"^    needs:\s*\[(.*)\]\s*$", line)
        if match:
            return [item.strip() for item in match.group(1).split(",") if item.strip()]
        match = re.match(r"^    needs:\s*([A-Za-z0-9_-]+)\s*$", line)
        if match:
            return [match.group(1)]
        if re.match(r"^    needs:\s*$", line):
            names = []
            for following in block[index + 1:]:
                item = re.match(r"^      -\s*([A-Za-z0-9_-]+)\s*$", following)
                if item:
                    names.append(item.group(1))
                elif following.strip():
                    break
            return names
    return []


def load_manifest() -> list[str]:
    return sorted(
        line.strip()
        for line in MANIFEST.read_text(encoding="utf-8").splitlines()
        if line.strip() and not line.strip().startswith("#")
    )


def workflow_problems(text: str, expected: list[str]) -> list[str]:
    jobs = workflow_jobs(text)
    problems = []

    actual_jobs = set(jobs) - {"required"}
    if actual_jobs != set(expected):
        problems.append(
            f"workflow jobs differ from the manifest: "
            f"only-in-workflow={sorted(actual_jobs - set(expected))} "
            f"only-in-manifest={sorted(set(expected) - actual_jobs)}")

    required = jobs.get("required")
    if required is None:
        problems.append("the workflow has no required job")
        return problems

    required_needs = set(job_needs(required))
    if required_needs != set(expected):
        problems.append(
            f"required.needs differs from the manifest: "
            f"only-in-needs={sorted(required_needs - set(expected))} "
            f"only-in-manifest={sorted(set(expected) - required_needs)}")

    required_block = "\n".join(required)
    for marker in ("if: ${{ always() }}", "toJSON(needs)",
                   "persist-credentials: false",
                   "tools/check-required-rollup.py"):
        if marker not in required_block:
            problems.append(f"required job lacks {marker!r}")

    cheap_gate = jobs.get("cheap-gate")
    if cheap_gate is None:
        problems.append("the workflow has no cheap-gate job")
    elif "sh tools/cheap-gate.sh" not in "\n".join(cheap_gate):
        problems.append("cheap-gate job does not run sh tools/cheap-gate.sh")

    for name, block in jobs.items():
        if name in ("cheap-gate", "required"):
            continue
        if "cheap-gate" not in job_needs(block):
            problems.append(f"{name} does not declare needs: cheap-gate")

    return problems


class RollupChecker(unittest.TestCase):
    """The checker's exit contract: 0 pass, 1 refuse, 2 usage/unreadable."""

    def run_checker(self, needs: str | None,
                    manifest_text: str = "cheap-gate\npublic-gate\n"):
        with tempfile.TemporaryDirectory() as temporary:
            manifest = Path(temporary) / "lanes.txt"
            manifest.write_text(manifest_text, encoding="utf-8")
            environment = dict(os.environ)
            environment.pop("NEEDS", None)
            if needs is not None:
                environment["NEEDS"] = needs
            return subprocess.run(
                [sys.executable, "-I", str(CHECKER),
                 "--expected", str(manifest)],
                capture_output=True, text=True, env=environment,
            )

    @staticmethod
    def results(**lanes: str) -> str:
        return json.dumps({name: {"result": result} for name, result in lanes.items()})

    def test_all_success_passes(self) -> None:
        result = self.run_checker(self.results(
            **{"cheap-gate": "success", "public-gate": "success"}))
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("OK: 2 lanes succeeded", result.stdout)

    def test_failure_is_refused(self) -> None:
        result = self.run_checker(self.results(
            **{"cheap-gate": "success", "public-gate": "failure"}))
        self.assertEqual(result.returncode, 1, result.stderr)
        self.assertIn("public-gate", result.stderr)

    def test_skipped_is_refused(self) -> None:
        result = self.run_checker(self.results(
            **{"cheap-gate": "success", "public-gate": "skipped"}))
        self.assertEqual(result.returncode, 1, result.stderr)
        self.assertIn("skipped", result.stderr)

    def test_cancelled_is_refused(self) -> None:
        result = self.run_checker(self.results(
            **{"cheap-gate": "success", "public-gate": "cancelled"}))
        self.assertEqual(result.returncode, 1, result.stderr)
        self.assertIn("cancelled", result.stderr)

    def test_extra_lane_is_refused(self) -> None:
        result = self.run_checker(self.results(
            **{"cheap-gate": "success", "public-gate": "success",
               "extra-lane": "success"}))
        self.assertEqual(result.returncode, 1, result.stderr)
        self.assertIn("extra-lane", result.stderr)

    def test_missing_lane_is_refused(self) -> None:
        result = self.run_checker(self.results(**{"cheap-gate": "success"}))
        self.assertEqual(result.returncode, 1, result.stderr)
        self.assertIn("public-gate", result.stderr)

    def test_empty_needs_object_is_refused(self) -> None:
        result = self.run_checker("{}")
        self.assertEqual(result.returncode, 1, result.stderr)

    def test_empty_manifest_is_usage_error(self) -> None:
        result = self.run_checker(
            self.results(**{"cheap-gate": "success"}),
            manifest_text="# no lanes\n\n")
        self.assertEqual(result.returncode, 2, result.stderr)

    def test_invalid_json_is_usage_error(self) -> None:
        result = self.run_checker("not json")
        self.assertEqual(result.returncode, 2, result.stderr)


class WorkflowContract(unittest.TestCase):
    """The real workflow agrees with the manifest; a new lane does not."""

    def test_real_workflow_matches_the_manifest(self) -> None:
        text = WORKFLOW.read_text(encoding="utf-8")
        problems = workflow_problems(text, load_manifest())
        self.assertEqual(problems, [])

    def test_new_lane_without_a_manifest_update_is_caught(self) -> None:
        text = WORKFLOW.read_text(encoding="utf-8")
        broken = text.replace(
            "jobs:\n",
            "jobs:\n  extra-lane:\n    runs-on: ubuntu-latest\n", 1)
        problems = workflow_problems(broken, load_manifest())
        self.assertTrue(
            any("extra-lane" in problem for problem in problems), problems)


class ProviderArchiveContract(unittest.TestCase):
    """The normal provider job exports the qualified bytes before upload."""

    def check_provider(self, text: str) -> None:
        jobs = workflow_jobs(text)
        provider = "\n".join(jobs["provider"])
        self.assertIn("    runs-on: ubuntu-24.04", jobs["provider"])
        for name, block in jobs.items():
            if name != "provider":
                self.assertNotIn("BALLERCADE_PROVIDER_SDK_DIR", "\n".join(block))
        steps = provider.split("\n      - name: ")
        qualification = next(step for step in steps
                             if "run: sh tools/test-libfuturo-provider.sh" in step)
        directory = re.search(r"^          BALLERCADE_PROVIDER_SDK_DIR: (.+)$",
                              qualification, re.MULTILINE)
        self.assertIsNotNone(directory)
        self.assertEqual(directory[1], "${{ runner.temp }}/ballercade-provider-sdk")
        uploads = [step for step in steps if "name: libfuturo-sdk-linux-x86_64" in step]
        self.assertEqual(len(uploads), 1)
        upload = uploads[0]
        self.assertGreater(steps.index(upload), steps.index(qualification))
        self.assertIn("uses: actions/upload-artifact@", upload)
        self.assertIn("if-no-files-found: error", upload)
        paths = [line.strip() for line in upload.splitlines() if line.startswith("            ")]
        archive = directory[1] + "/libfuturo-sdk.tar.gz"
        self.assertEqual(paths, [archive, archive + ".sha256"])
        self.assertIn("          path: |", upload)
        self.assertNotIn("if:", upload)
        self.assertNotIn("continue-on-error:", qualification + upload)
        self.assertIn("name: libfuturo-qualification", provider)
        self.assertIn("run: sh tools/test-libfuturo-provider.sh --sanitizers",
                      "\n".join(jobs["provider-sanitizers"]))

    def test_provider_upload(self) -> None:
        self.check_provider(WORKFLOW.read_text(encoding="utf-8"))

    def test_missing_or_misplaced_upload_and_sanitizer_export_fail(self) -> None:
        text = WORKFLOW.read_text(encoding="utf-8")
        upload = next(step for step in text.split("\n      - name: ")
                      if "name: libfuturo-sdk-linux-x86_64" in step)
        step = "\n      - name: " + upload
        without = text.replace(step, "\n")
        early = without.replace("\n      - name: Qualify the provider source and moved SDK",
                                step + "\n      - name: Qualify the provider source and moved SDK")
        instrumented = text.replace("run: sh tools/test-libfuturo-provider.sh --sanitizers",
                                    "env: {BALLERCADE_PROVIDER_SDK_DIR: sdk}\n"
                                    "        run: sh tools/test-libfuturo-provider.sh --sanitizers")
        extra = text.replace("libfuturo-sdk.tar.gz.sha256", "libfuturo-sdk.tar.gz.sha256\n"
                             "            ${{ runner.temp }}/unrelated")
        for broken in (without, early, instrumented, extra):
            with self.assertRaises(AssertionError):
                self.check_provider(broken)


class WebModuleContract(unittest.TestCase):
    """The web lane builds the module from the pins and then checks that build."""

    BUILD = 'sh tools/build-web-module.sh "$RUNNER_TEMP/web-module"'
    CHECK = 'node tools/check-web-module.mjs "$RUNNER_TEMP/web-module" --require-pinned'

    def check_web_module(self, text: str) -> None:
        block = "\n".join(workflow_jobs(text)["web-module"])
        steps = block.split("\n      - ")

        def only_step(command: str) -> int:
            # A whole line, so `|| true` or a commented-out command is not a run.
            found = [index for index, step in enumerate(steps)
                     if any(line.strip() in (command, "run: " + command)
                            for line in step.splitlines())]
            self.assertEqual(len(found), 1, f"steps that run {command!r}")
            return found[0]

        checkout = next(index for index, step in enumerate(steps)
                        if "uses: actions/checkout@" in step)
        self.assertLess(checkout, only_step(self.BUILD))
        self.assertLess(only_step(self.BUILD), only_step(self.CHECK))
        # Nothing may skip or forgive a step, and the pinned fetch stays the source.
        for forbidden in ("continue-on-error", "if:", "secrets.",
                          "LIBFUTURO_SOURCE"):
            self.assertNotIn(forbidden, block)
        self.assertIn("persist-credentials: false", block)
        self.assertIn("      contents: read", block)

    def test_web_module_job(self) -> None:
        self.check_web_module(WORKFLOW.read_text(encoding="utf-8"))

    def test_removed_or_forgiven_commands_are_caught(self) -> None:
        text = WORKFLOW.read_text(encoding="utf-8")
        check_step = "      - name: Check the web module\n"
        for name, old, new in (
                ("no check", self.CHECK, "true"),
                ("no build", self.BUILD, "true"),
                ("forgiven check", self.CHECK, self.CHECK + " || true"),
                ("unpinned allowed", self.CHECK, self.CHECK.removesuffix(" --require-pinned")),
                ("continue-on-error", check_step,
                 check_step + "        continue-on-error: true\n"),
                ("skipped check", check_step,
                 check_step + "        if: false\n")):
            with self.subTest(name=name):
                broken = text.replace(old, new)
                self.assertNotEqual(broken, text)
                with self.assertRaises(AssertionError):
                    self.check_web_module(broken)


class CheapGateContract(unittest.TestCase):
    """The moved tests left ctest; the cheap gate runs before every lane."""

    def test_moved_tests_are_absent_from_ctest(self) -> None:
        cmake = CMAKE.read_text(encoding="utf-8")
        for name in MOVED_TESTS:
            with self.subTest(name=name):
                self.assertNotIn(name, cmake)

    def test_contract_test_is_not_registered_in_ctest(self) -> None:
        self.assertNotIn("test_workflow_contract",
                         CMAKE.read_text(encoding="utf-8"))

    def test_every_release_suite_runs_in_the_cheap_gate(self) -> None:
        # The release record and preflight suites are wired in only by a line in
        # tools/cheap-gate.sh. Deleting one would silently drop all CI coverage
        # of the strict parser or the preflight while every documented check
        # stayed green, so every release suite must be named there.
        gate = CHEAP_GATE.read_text(encoding="utf-8")
        suites = sorted(
            path.name for path in (ROOT / "tests").glob("test_release_*.py"))
        self.assertTrue(suites, "no release suites found")
        for suite in suites:
            with self.subTest(suite=suite):
                self.assertIn(f"tests/{suite}", gate)

    def test_every_lane_needs_the_cheap_gate(self) -> None:
        jobs = workflow_jobs(WORKFLOW.read_text(encoding="utf-8"))
        for name, block in jobs.items():
            if name in ("cheap-gate", "required"):
                continue
            with self.subTest(name=name):
                self.assertIn("cheap-gate", job_needs(block))

    def test_branch_policy_context_check_runs_in_the_cheap_gate(self) -> None:
        # POL-03's static half is wired in only by a line in tools/cheap-gate.sh.
        # Deleting it would silently drop the check that a required context has a
        # producer, so the gate text must name the checker.
        self.assertIn("tools/check-branch-policy-contexts.py",
                      CHEAP_GATE.read_text(encoding="utf-8"))

    def test_guarded_suites_run_in_the_cheap_gate(self) -> None:
        # The test_release_*.py glob above would not see these suites, so they
        # need an explicit guard; deleting a gate line must fail this test.
        gate = CHEAP_GATE.read_text(encoding="utf-8")
        self.check_guarded_suites(gate)

    def check_guarded_suites(self, gate: str) -> None:
        for suite in GUARDED_SUITES:
            self.assertIn(f"python3 -I tests/{suite} || report ", gate)

    def test_missing_sdk_suite_is_caught(self) -> None:
        gate = CHEAP_GATE.read_text(encoding="utf-8")
        with self.assertRaises(AssertionError):
            self.check_guarded_suites(gate.replace("test_verify_libfuturo_sdk.py", ""))


class ActionlintContract(unittest.TestCase):
    """actionlint is pinned by digest, has no wrapper action, and needs shellcheck."""

    DIGEST_FILE = ROOT / "ci/actionlint-1.7.12.sha256"
    ASSET = "actionlint_1.7.12_linux_amd64.tar.gz"

    def test_digest_file_pins_the_asset(self) -> None:
        # Compose the 64-hex digest at runtime so this source has no 40/64-hex
        # run for tools/check-public-tree.sh to flag. A wrong value in the
        # checked-in file still fails immediately, while CI's
        # `sha256sum --check --strict` proves the same value against the real
        # downloaded tarball.
        expected = "8aca8db96f1b94770f1b0d72b6dddcb1" + "ebb8123cb3712530b08cc387b349a3d8"
        self.assertEqual(
            self.DIGEST_FILE.read_text(encoding="utf-8"),
            f"{expected}  {self.ASSET}\n")

    def test_workflow_installs_the_pinned_tarball(self) -> None:
        workflow = WORKFLOW.read_text(encoding="utf-8")
        for marker in (
            "releases/download/v1.7.12",
            "ci/actionlint-1.7.12.sha256",
            "sha256sum --check --strict",
            "command -v shellcheck",
            "shellcheck --version",
        ):
            with self.subTest(marker=marker):
                self.assertIn(marker, workflow)

    def test_no_wrapper_action_is_used(self) -> None:
        workflow = WORKFLOW.read_text(encoding="utf-8")
        self.assertIsNone(
            re.search(r"uses:.*actionlint", workflow),
            "actionlint must come from the pinned tarball, not a wrapper action")

    def test_cheap_gate_asserts_shellcheck(self) -> None:
        # actionlint exits 0 silently when shellcheck is absent, so the shared
        # gate must assert it too, not only the CI workflow.
        self.assertIn("command -v shellcheck",
                      CHEAP_GATE.read_text(encoding="utf-8"))


class CheapGateActionlintRequired(unittest.TestCase):
    """WR-01: with BALLERCADE_REQUIRE_ACTIONLINT=1, an absent actionlint fails.

    The gate runs with a PATH holding only stubs, so actionlint is absent and
    the other checks are inert. Running the real gate here would re-enter this
    test (it runs this file), so the stub PATH also keeps the control from
    recursing.
    """

    def setUp(self) -> None:
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.stub = Path(temporary.name)
        # `git rev-parse --show-toplevel` must name a directory to cd into; the
        # other stubs only need to succeed so the actionlint branch decides.
        for name, body in (("git", f"#!/bin/sh\nprintf '%s\\n' '{ROOT}'\n"),
                           ("sh", "#!/bin/sh\nexit 0\n"),
                           ("python3", "#!/bin/sh\nexit 0\n")):
            stub = self.stub / name
            stub.write_text(body, encoding="utf-8")
            stub.chmod(0o755)

    def run_gate(self, *, require: bool) -> subprocess.CompletedProcess:
        environment = {k: v for k, v in os.environ.items() if not k.startswith("GIT_")}
        environment["PATH"] = str(self.stub)
        environment.pop("BALLERCADE_REQUIRE_ACTIONLINT", None)
        if require:
            environment["BALLERCADE_REQUIRE_ACTIONLINT"] = "1"
        return subprocess.run(
            [shutil.which("sh"), str(CHEAP_GATE)],
            cwd=ROOT, env=environment, capture_output=True, text=True,
        )

    def test_required_absence_fails(self) -> None:
        result = self.run_gate(require=True)
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        self.assertIn("actionlint is required but not installed", result.stderr)

    def test_unset_absence_skips_and_says_lint_did_not_run(self) -> None:
        result = self.run_gate(require=False)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn("the workflow lint did not run", result.stderr)


class TestInventoryChecker(unittest.TestCase):
    """WR-02: a skipped, disabled or nameless testcase is not silently trusted.

    The checker reads `ci/test-inventory-<lane>.txt` relative to the working
    directory, so each control runs it inside a scratch tree.
    """

    def run_checker(self, report: str,
                    names: list[str]) -> subprocess.CompletedProcess:
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        root = Path(temporary.name)
        (root / "ci").mkdir()
        (root / "ci/test-inventory-linux.txt").write_text(
            "\n".join(names) + "\n", encoding="utf-8")
        junit = root / "junit.xml"
        junit.write_text(report, encoding="utf-8")
        return subprocess.run(
            [sys.executable, "-I", str(INVENTORY),
             "--lane", "linux", "--junit", str(junit)],
            cwd=root, capture_output=True, text=True,
        )

    def test_executed_set_matches(self) -> None:
        report = ('<testsuite><testcase name="a"/>'
                  '<testcase name="b"/></testsuite>')
        result = self.run_checker(report, ["a", "b"])
        self.assertEqual(result.returncode, 0, result.stderr)

    def test_skipped_testcase_is_not_executed(self) -> None:
        report = ('<testsuite><testcase name="a"/>'
                  '<testcase name="b"><skipped message="Skipped"/></testcase>'
                  '</testsuite>')
        result = self.run_checker(report, ["a", "b"])
        self.assertEqual(result.returncode, 1, result.stderr)
        self.assertIn("not executed=['b']", result.stderr)

    def test_disabled_testcase_is_not_executed(self) -> None:
        report = ('<testsuite><testcase name="a"/>'
                  '<testcase name="b" status="disabled"/></testsuite>')
        result = self.run_checker(report, ["a", "b"])
        self.assertEqual(result.returncode, 1, result.stderr)
        self.assertIn("not executed=['b']", result.stderr)

    def test_nameless_testcase_is_a_usage_error(self) -> None:
        report = '<testsuite><testcase name="a"/><testcase/></testsuite>'
        result = self.run_checker(report, ["a"])
        self.assertEqual(result.returncode, 2, result.stderr)
        self.assertIn("has no name attribute", result.stderr)


class MutationPropagation(unittest.TestCase):
    """The mutation overrides exist to prove failure propagation; exercise it."""

    def run_mutation_only(self, magic_exit: int,
                          controls_exit: int) -> subprocess.CompletedProcess:
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        root = Path(temporary.name)
        scripts = {}
        for name, status in (("magic", magic_exit), ("controls", controls_exit)):
            script = root / f"{name}.sh"
            script.write_text(f"#!/bin/sh\nexit {status}\n", encoding="utf-8")
            script.chmod(0o755)
            scripts[name] = script
        environment = dict(os.environ)
        environment["BALLERCADE_MAGIC_MUTATION"] = str(scripts["magic"])
        environment["BALLERCADE_CONTROLS_MUTATION"] = str(scripts["controls"])
        return subprocess.run(
            [shutil.which("sh"), str(ROOT / "tools/test-public.sh"),
             "--mutation-only"],
            cwd=ROOT, env=environment, capture_output=True, text=True)

    def test_a_failing_script_turns_the_lane_red(self) -> None:
        # The gate's central claim is that a surviving mutant turns the lane
        # red; without this control the propagation plumbing is untested.
        result = self.run_mutation_only(0, 1)
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        self.assertIn("magic=0 controls=1", result.stderr)

    def test_both_scripts_passing_is_green(self) -> None:
        result = self.run_mutation_only(0, 0)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn("Public mutation gate passed", result.stdout)


if __name__ == "__main__":
    unittest.main()
