# Verify a release

A verified release has two independent proofs. The archive digest proves the
published bytes are the ones the release record names, and `isImmutable` proves
the release cannot change after publication. The release attestation is created
at publication, so verification is detection: there is nothing to verify until
the release is live.

## Verify a v1.7-or-later release

From a current checkout with the release tag and published record, run

    python3 -I tools/check-milestone-close.py --profile full --tag v1.7.1

The checker verifies the tag on main, the recorded release run, the accepted
candidate, the sole uploaded asset and the downloaded archive and core. It
requires immutability and both attestations. For individual checks, run

    gh release verify <tag> -R szTheory/ballercade
    gh release verify-asset <tag> <file> -R szTheory/ballercade
    gh release view <tag> --json isImmutable

`gh release verify` checks the release's GitHub-signed attestation and prints
the attested asset digests. `gh release verify-asset` checks that the local
`<file>` is one of the attested subjects. The `isImmutable` read must report
`true`; immutability is enabled on this repository and applies to v1.7 and
later.

## Verify a v1.6-or-earlier release

For v1.6, run

    python3 -I tools/check-milestone-close.py --profile legacy --tag v1.6

The legacy check reports attestation as not applicable and checks the tag,
run, asset and digests. To verify only the archive digest, run

    shasum -a 256 ballercade-v1.6-linux-x86_64.zip

Immutability was enabled after those releases were created, so it does not apply
to them and `isImmutable` reports `false`. Verify the downloaded file's digest
against the `public_archive_sha256` field in the matching
`docs/release-evidence-<tag>.md` record instead. The archive bytes and the
record are the proof.

## When verification fails

A digest or byte mismatch is a real defect: the published bytes are not the
recorded ones, and the release must be investigated before anyone relies on it.

The workflow's publication receipt names the case. `LIVE-VERIFIED` means the
public bytes matched and every post-publish proof passed. `LIVE-UNVERIFIED` is
the propagation delay below: the bytes matched and only the attestation was
late, so the run is left green. `LIVE-UNPROVEN` means the release is live but at
least one proof did not pass, such as a digest or byte mismatch or a failed
immutability assertion; the run is red, and the release must not be recorded as
published. `NOT-PUBLISHED` means the run did not publish and left the mutable
draft in place.

A `no attestations` result after a long wait is a propagation delay, not
tampering. Report it and do not re-cut the release. The release attestation has
no published availability guarantee, and the workflow already retries before it
reports `LIVE-UNVERIFIED`.

A bad immutable publication needs a new version. Deleting the release and its
tag is possible, but the tag name is tombstoned and cannot be reused, so a
corrected release takes a new version number rather than the same tag.
