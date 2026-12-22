#!/usr/bin/env python3
"""Every required context in ci/branch-policy.ruleset.json must have a producer.

A required status check is matched to a workflow job by string. If the context
in the checked-in ruleset drifts from the workflow's job id or `name:` value, a
pull request shows the check as "Expected — Waiting for status to be reported"
and can never merge: nothing fails, everything stalls. This checker compares the
ruleset against the workflows that actually trigger on `pull_request`, so the
missing producer is red in the cheap gate without a token and before any live
write.

It also asserts the checked-in half of POL-02 and POL-01: merge commits are the
only allowed method, the review count is zero (a required approval would turn
every merge into a full bypass), the ruleset restates deletion and
non-fast-forward protection, and the only bypass actor is the maintainer's User
account restricted to `pull_request`.

Run: python3 -I tools/check-branch-policy-contexts.py

Exit 0: every required context has a pull_request producer and the policy matches.
Exit 1: refuse (a missing context, a forbidden merge method, a nonzero review
        count, a missing coverage rule, or an unexpected bypass actor).
Exit 2: usage or unreadable input (unreadable or malformed ruleset JSON).
"""

import argparse
import json
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
POLICY = ROOT / "ci/branch-policy.ruleset.json"
WORKFLOWS = ROOT / ".github/workflows"

ACTIONS_APP_ID = 15368
EXPECTED_BYPASS = [
    {"actor_id": 28652, "actor_type": "User", "bypass_mode": "pull_request"}
]


def fail(message: str, code: int = 1) -> "NoReturn":
    print(message, file=sys.stderr)
    raise SystemExit(code)


def jobs_of(text: str) -> dict[str, list[str]]:
    """Parse the `jobs:` map: each two-space key and the lines of its block."""
    lines = text.splitlines()
    try:
        start = next(
            index for index, line in enumerate(lines) if line.rstrip() == "jobs:")
    except StopIteration:
        return {}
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


def contexts(text: str):
    """Each job's display context: its four-space `name:` value, else its id."""
    for job_id, block in jobs_of(text).items():
        name = None
        for line in block:
            match = re.match(r"^    name:\s*(.+?)\s*$", line)
            if match:
                name = match.group(1).strip().strip("'\"")
                break
        yield name or job_id


def pull_request_contexts() -> set[str]:
    """Every job context produced by a workflow that triggers on pull_request."""
    produced: set[str] = set()
    for path in sorted(WORKFLOWS.glob("*.yml")):
        try:
            text = path.read_text(encoding="utf-8")
        except OSError as error:
            fail(f"cannot read {path}: {error}", 2)
        if re.search(r"^  pull_request:", text, re.MULTILINE):
            produced.update(contexts(text))
    return produced


def required_contexts(policy: dict) -> list[str]:
    for rule in policy.get("rules") or []:
        if rule.get("type") == "required_status_checks":
            parameters = rule.get("parameters") or {}
            return [
                check.get("context")
                for check in parameters.get("required_status_checks") or []
            ]
    return []


def policy_problems(policy: dict) -> list[str]:
    problems: list[str] = []
    # Without these, a pull request that flips enforcement to `evaluate` (or
    # retargets the ruleset at tags) would stop enforcing main while every
    # merge-method, review-count and context check still passed.
    if policy.get("target") != "branch":
        problems.append(
            f"target is {policy.get('target')!r}, expected 'branch'")
    if policy.get("enforcement") != "active":
        problems.append(
            f"enforcement is {policy.get('enforcement')!r}, expected 'active'")
    include = ((policy.get("conditions") or {}).get("ref_name") or {}).get(
        "include")
    if include != ["~DEFAULT_BRANCH"]:
        problems.append(
            f"conditions.ref_name.include is {include!r}, "
            "expected ['~DEFAULT_BRANCH']")
    rules = policy.get("rules") or []
    types = [rule.get("type") for rule in rules]

    pull = next((rule for rule in rules if rule.get("type") == "pull_request"), None)
    parameters = (pull or {}).get("parameters") or {}
    if parameters.get("allowed_merge_methods") != ["merge"]:
        problems.append(
            "pull_request allowed_merge_methods is "
            f"{parameters.get('allowed_merge_methods')!r}, expected ['merge']")
    if parameters.get("required_approving_review_count") != 0:
        problems.append(
            "pull_request required_approving_review_count is "
            f"{parameters.get('required_approving_review_count')!r}, expected 0")

    for rule_name in ("deletion", "non_fast_forward"):
        if rule_name not in types:
            problems.append(f"the ruleset lacks the {rule_name} rule")

    bypass = policy.get("bypass_actors") or []
    if bypass != EXPECTED_BYPASS:
        problems.append(
            f"bypass_actors is {bypass!r}, expected only User 28652 with "
            "bypass_mode pull_request")

    checks_rule = next(
        (rule for rule in rules if rule.get("type") == "required_status_checks"),
        None)
    checks = ((checks_rule or {}).get("parameters") or {}).get(
        "required_status_checks") or []
    if not checks:
        problems.append("the ruleset has no required_status_checks contexts")
    for check in checks:
        if check.get("integration_id") != ACTIONS_APP_ID:
            problems.append(
                f"context {check.get('context')!r} has integration_id "
                f"{check.get('integration_id')!r}, expected the Actions app "
                f"{ACTIONS_APP_ID}")

    required = [check.get("context") for check in checks]
    produced = pull_request_contexts()
    missing = [context for context in required if context not in produced]
    if missing:
        problems.append(
            "required context(s) no pull_request workflow produces: "
            + ", ".join(missing))
    return problems


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.parse_args()

    try:
        policy = json.loads(POLICY.read_text(encoding="utf-8"))
    except OSError as error:
        fail(f"cannot read {POLICY.relative_to(ROOT)}: {error}", 2)
    except json.JSONDecodeError as error:
        fail(f"cannot parse {POLICY.relative_to(ROOT)}: {error}", 2)
    if not isinstance(policy, dict):
        fail("the ruleset body is not a JSON object", 2)

    problems = policy_problems(policy)
    if problems:
        fail("REFUSE: " + "; ".join(problems))
    print(f"OK: {len(required_contexts(policy))} required contexts have "
          "pull_request producers")
    return 0


if __name__ == "__main__":
    sys.exit(main())
