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
input, an already-published release and an existing origin tag.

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
check, the public-tree index check, actionlint, and the release closeout,
release record, release preflight, release input, replay-scene and
workflow-contract tests. A failure there skips the builds, so a broken tree
costs seconds instead of minutes. Run `sh tools/cheap-gate.sh` locally to get the
same checks.

actionlint is forward hygiene only. It lints the workflow YAML and the `run:`
shell from the current tree, but it does not catch the v1.6 CRLF class and is
not evidence that the gate is secure. Treat a green lint as one cheap check,
not a security guarantee.

