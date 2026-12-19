# Ballercade v1.5 (controls prerelease) — release notes draft

This is the tracked release body. The release workflow publishes this file as
the release body after the host acceptance is recorded.

## Qualified titles

**None.** No per-title control preset is qualified in this release. A title is
qualified only when a playtest or a rights-cleared fixture verifies its binding,
and no such verification exists yet. The per-title table in
[control profiles](control-profiles.md) is generated from the same inputs as the
shipped table and is empty.

## Safe default

Every cartridge resolves to the shipped `default` preset unless an owner-local
override names another preset. `default` is byte-identical to the alpha.4 banked
layout: the D-pad and A drive player one, X/Y/B alias keypad 1/2/3, the
shoulders turn the knobs, and Start/L3/R3 reach the number and function banks.
A cartridge with no shipped table row and no local map entry logs
`preset=default reason=fallback` and never a digest.

## Tested candidate

The release is built once and checked on the exact bytes. The tracked
acceptance and publication record is `docs/release-evidence-v1.5.md`. Evidence
records live in [reference evidence](reference-evidence/README.md), and the Deck
acceptance receipt is described in [the Steam Deck candidate
guide](steam-deck-candidate.md). The public controls gate kills the five control
mutants and proves the unknown-cart fallback before a candidate is accepted.

## What is not claimed

- This release does not claim universal game support. Most titles are unverified
  and run on the safe default.
- It does not claim complete compatibility or complete control coverage.
- It does not claim hardware accuracy. Reference evidence is
  reference-verified, with audio, retail interrupt timing and hardware excluded.
- No owner cartridge name, digest, path or playtest log is published.
