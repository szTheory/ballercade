# Ballercade v1.6 release evidence

This is the tracked acceptance and publication record for the v1.6 accuracy and
release-hardening prerelease. It holds only public values: the candidate source
SHA, the candidate archive and core digests, host versions, the per-title
outcome, the override and hotkey results, and the publication identifiers. Raw
logs, owner cartridge names, owner digests and local paths stay local and are
never recorded here.

The Deck acceptance procedure is in `docs/steam-deck-candidate.md`. This record
is not part of the candidate package; the package inventory stays at schema v5.

## Owner evidence

The owner session is identified by `WIZ-2026-12-20`, dated 2026-12-20. The
identifier and the date are public. The raw playtest log, the owner cartridge
and any owner media stay local and are never recorded here or committed.

### Carried forward

The exact candidate named by `candidate_source_sha` and `candidate_core_sha256`
in the record was staged in a private Flatpak profile on SteamOS 3.9.8 with
RetroArch 1.22.2 Flatpak and ES-DE 3.5.0 r52. Both authored smoke carts ran 180
frames and unloaded cleanly. The Wizard cartridge identity equals the public
MAME-published Wizard row. Direct callbacks showed one unsupported-device
refusal with no second message on the next call, a successful load after
restoring the supported device, private map selection, and a reload after the
map was removed. The owner then played The Incredible Wizard with no gameplay
issues, saw no tested button trigger a RetroArch function instead of gameplay,
and quit back to ES-DE; launch readback confirmed the exact candidate and the
safe `default` preset.

### Pending before acceptance

An interactive relaunch on the candidate: the queued relaunch was not confirmed
in the logs. Acceptance is not granted; the record stays `pending-acceptance`.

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

## Status meanings

- `pending-acceptance`: no host run is recorded yet. Every acceptance and
  publication field stays pending.
- `accepted`: the Deck acceptance is recorded on the exact candidate named by
  `candidate_source_sha`. The release tag may be a descendant that carries this
  record, provided no package input changed in between. The publication fields
  stay pending until the release runs.
- `published`: the release workflow published the tracked notes, and the public
  download matches the candidate archive and core digests.

## What the record never holds

- No absolute or home path, and no reserved private directory.
- No owner cartridge name, owner cartridge digest or raw log.
- No identity literal outside the named candidate source SHA and the four
  archive and core digest fields.
