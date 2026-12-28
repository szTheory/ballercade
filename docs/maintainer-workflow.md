# Maintainer workflow

## Planning and public Git

The source repo ignores `.planning/`, `.local/` and `.gsd/`. Keep planning in a
separate checkout at `.planning/`. Project maintainers obtain its private
repository URL privately and can clone it into that directory in a fresh source
checkout. OpenGSD can read and write there with `commit_docs: false`. Save it
independently at useful checkpoints. Its seed includes a local save helper.
Review planning before backing it up. Keep credentials, ROMs, firmware, logs,
inventory and machine-specific records in `.local/` or outside both histories.

Install the public Git guards with `git config --local core.hooksPath .githooks`
from the source checkout. The commit guard checks the index. The push guard
checks the complete history of outgoing refs. The GitHub job checks history
without cloning the planning repo. These checks cover reserved paths including
a forced planning gitlink. Review content and staged diffs for sensitive data
in other locations, and keep local inputs out of release staging. CI can detect
a leak after a push, so run the local guards before sending refs. Avoid sweeping
ignored directories with `git clean -xdf`.

Full development and release checks should run from a public-only checkout
with synthetic or rights-cleared inputs. An owner-local gameplay run is a
separate manual check and can yield a minimized public regression without
publishing the original content or log.

## CI and release cadence

Run the public history check on pull requests and pushes to main. Add the
portable build and synthetic fixture gate with the first machine slice. Keep
that gate runnable from a clean public checkout.

Pull requests run on Linux only. macOS and Windows must pass before a release,
and run weekly when main has changed. Publish only through the Release workflow:
push the tag and the workflow is the single approval. It runs `preflight`, then
`gates` and `platforms`, then `publish`, which reconciles a draft left by an
earlier run, proves the bytes before publishing, and verifies the live release
afterwards. Publishing the draft by hand skips the platform checks. An existing
tag can also be published by dispatching the workflow against that tag itself:
`gh workflow run release.yml --ref <tag> -f tag=<tag>`. A dispatch from `main`
is refused by `preflight` before any gate runs.

Before cutting a tag, run the local preflight:

    python3 -I tools/release-preflight.py --mode local --tag <tag>

It refuses a missing record or notes file, a status other than `accepted`, a
candidate that is not an ancestor of the intended commit, a changed package
input, a live branch policy that drifted from the checked-in ruleset, an
already-published release and an existing origin tag. A candidate that is not an
ancestor is refused with the cause named: a single-parent tag names the squash or
rebase merge that rewrote it.

Immutable releases are enabled on this repository. `GITHUB_TOKEN` cannot change
the setting, so the workflow only observes it: after publish it asserts
`gh release view <tag> --json isImmutable` reports `true`. A bad immutable
publication needs a new version, not a re-tag, because deleting the release
tombstones the tag name and it cannot be reused.

The workflow writes a publication receipt to its job summary. `LIVE-VERIFIED`
means the release is live and every post-publish proof passed: the public bytes
matched the record digests, the attestation verified, and `isImmutable` reported
`true`. Copy those values and set `status: published` only for `LIVE-VERIFIED`.
`LIVE-UNVERIFIED` means the release is live and its bytes matched, but the
attestation had not propagated yet; that is reported and left green. A digest or
byte mismatch, a failed immutability assertion, or a proof that never ran is
`LIVE-UNPROVEN` and is red: do not copy those values or record the release as
published. `NOT-PUBLISHED` means the run did not publish and left the mutable
draft in place. See [verify a release](verify-release.md) for the operator
commands.

Publish an experimental prerelease as soon as the first installable artifact
passes its documented acceptance checks. Publish subsequent versions at
natural delivery points, such as a verified player-visible fix or a newly
qualified host route. Use CI artifacts for intermediate builds. Build release
bytes once, run the appropriate host checks on those bytes, and include the
checksum, provenance, license notices, supported scope and rollback steps.

### The cheap gate

The `cheap-gate` job runs the cheap checks before every expensive lane: the LF
check, the public-tree index check, the required-context check, actionlint, and
the release closeout, release record, release preflight, release input,
replay-scene, branch-policy, stuck-draft, web-module-tool and
workflow-contract tests. The
required-context check proves that a workflow running on `pull_request` produces
each required context, so a renamed job cannot leave a pull request waiting
forever. A failure there skips the builds, so a broken tree costs seconds
instead of minutes. Run `sh tools/cheap-gate.sh` locally to get the same checks.

A draft release older than 24 hours is reported by the `stuck-drafts` job in the
`Platforms` workflow, which runs on the existing Monday schedule. It is
schedule-only, so a pull request does not exercise it; the cheap gate runs the
same logic as `tests/test_stuck_drafts.py`.

actionlint is forward hygiene only. It lints the workflow YAML and the `run:`
shell from the current tree, but it does not catch the v1.6 CRLF class and is
not evidence that the gate is secure. Treat a green lint as one cheap check,
not a security guarantee.

## Branch policy

`main` accepts changes only through a pull request with both required checks
green. Land every change this way:

    git switch -c <topic>
    git commit -m "<message>"
    git push -u origin <topic>
    gh pr create --base main --title "<title>" --body "<body>"
    gh pr merge --merge --delete-branch

Wait for both required contexts before merging. The first is `required`: it is
the job id of the rollup in `public-history.yml`, and that job has no `name:`.
The second is `Build and verify Linux x86_64 candidate`, the `name:` of the
candidate job in `deck-candidate.yml`. Rename neither one without changing
`ci/branch-policy.ruleset.json` and `ci/required-lanes.txt` in the same commit.

A merge commit is the only allowed merge method. `gh pr merge --merge` creates a
merge commit whose second parent is the accepted candidate, so the candidate
stays an ancestor of the tag. A squash or a rebase rewrites that commit, so the
candidate can never be an ancestor and the pre-tag preflight refuses the tag.
The repository settings and the ruleset's `allowed_merge_methods` both refuse
those methods, and `tools/check-release-inputs.py` names the cause if one slips
through.

The pre-tag preflight also checks the live policy. It runs
`tools/apply-branch-policy.sh --check`, which compares the repository merge
settings, the ruleset and the legacy protection against
`ci/branch-policy.ruleset.json` and exits non-zero on any drift.

Apply or check the policy from a checkout with a repo admin token:

    tools/apply-branch-policy.sh
    tools/apply-branch-policy.sh --check

`GITHUB_TOKEN` has no administration permission, so never use it for either
command. A 403 is a refusal, not a skip.

Apply is idempotent and ordered. It patches the merge settings, creates or
updates the ruleset, reads it back and verifies every rule plus
`current_user_can_bypass`, and only then deletes the legacy classic protection.
Before that delete it saves the rollback state under `.local/branch-policy/` and
prints the rollback commands.

Apply saves a ready-to-run rollback under
`.local/branch-policy/rollback-<stamp>.sh`; run it with `sh` to undo the change.
It restores classic protection first, then the recorded merge settings, then
deletes the ruleset. That order is deliberate: the ruleset is stricter, so the
two can overlap, and a failed restore never leaves `main` unprotected. The
delete tolerates a 404, so a partial failure can be re-run.

If you must run the steps by hand, copy them from the generated script rather
than hardcoding values: the merge settings must be the booleans the tool
recorded, not the defaults. The saved `classic-protection-<stamp>.json` is the
PUT request body, not the raw GET response; replay it with `-X PUT`, never with
the GET output. Re-enable required signatures only when the saved state recorded
them as on.

