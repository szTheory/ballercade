# Ballercade v1.6 (accuracy evidence and release hardening) — release notes draft

This is the tracked release body. The release workflow publishes this file as
the release body after the host acceptance is recorded.

## Qualified titles

**The Incredible Wizard** is the first qualified title on the safe `default`
preset, verified by `observer:wizard_qualified_on_default`. It starts with three
X presses, and X is keypad 1 unbanked on `default`, so the headless observer
proves the same keypad bits the pad sends. No other title is qualified in this
release.

## Safe default

Every other cartridge resolves to the same safe `default` preset unless an
owner-local override names another preset. `default` is byte-identical to the
alpha.4 banked layout: the D-pad and A drive player one, X/Y/B alias keypad
1/2/3, the shoulders turn the knobs, and Start/L3/R3 reach the number and
function banks. No per-title preset ships. A cartridge with no shipped table row
and no local map entry logs `preset=default reason=fallback` and never a digest.

## Tested candidate

The release is built once and checked on the exact bytes. The tracked
acceptance and publication record is `docs/release-evidence-v1.6.md`. The Deck
acceptance procedure is [the Steam Deck candidate guide](steam-deck-candidate.md).
One owner session accepts one candidate: Wizard on the safe `default`, exactly
one control refusal across a refused load plus a run, the override observed as
`reason=map`, and a quit and relaunch of the same game.

## What is not claimed

- This release does not claim universal game support. Most titles are unverified
  and use the safe default.
- It does not claim complete compatibility or complete control coverage.
- It does not claim hardware accuracy, a whoosh match, or any accuracy result
  beyond the recorded scope and exclusions.
- No owner cartridge name, digest, path or playtest log is published.
