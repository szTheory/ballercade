# Ballercade v1.5 release evidence

This is the tracked acceptance and publication record for the v1.5 controls
prerelease. It holds only public values: the candidate source SHA, the candidate
archive and core digests, host versions, the per-title outcome, the override and
hotkey results, and the publication identifiers. Raw logs, owner cartridge
names, owner digests and local paths stay local and are never recorded here.

The Deck acceptance procedure is in `docs/steam-deck-candidate.md`. This record
is not part of the candidate package; the package inventory stays at schema v5.

## Record

~~~text
status: pending-acceptance
candidate_source_sha: pending
candidate_archive_sha256: pending
candidate_core_sha256: pending
candidate_run_id: pending
candidate_artifact_id: pending
steamos_version: pending
retroarch_version: pending
es_de_version: pending
route: pending
smoke_pair_result: pending
per_title_outcome: pending
override_result: pending
hotkey_collision: pending
accepted_by: pending
accepted_at: pending
release_tag: pending
release_run_id: pending
public_archive_sha256: pending
public_core_sha256: pending
public_download_verified: pending
~~~

## Pre-acceptance QA

Recorded on the exact candidate from Deck candidate run 50552657254; acceptance and publication remain pending.

- Hosted ZIP and core verified against the candidate digests.
- Bundled smoke carts: 180-frame offscreen load/unload passed in RetroArch Flatpak 1.22.2.
- Isolated override: the core reported `reason=map`; the map was removed afterwards.
- SteamOS 3.9.8; ES-DE 3.5.0 r52.
- Only the Ballercade Smoke route points to the staged candidate.
- Physical controls and quit are still pending, so acceptance is not recorded.

## Status meanings

- `pending-acceptance`: no host run is recorded yet. Every acceptance and
  publication field stays pending.
- `accepted`: the Deck acceptance is recorded on the exact candidate. The
  publication fields stay pending.
- `published`: the release workflow published the tracked notes, and the public
  download matches the candidate archive and core digests.

## What the record never holds

- No absolute or home path, and no reserved private directory.
- No owner cartridge name, owner cartridge digest or raw log.
- No identity literal outside the named candidate source SHA and the four
  archive and core digest fields.
