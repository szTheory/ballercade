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

### Relaunch

The owner relaunched The Incredible Wizard on the same candidate and quit again.
Every session item is observed, so the candidate is accepted.

## Record

~~~text
status: published
candidate_source_sha: 6c9859f6bdeb8e9b8e2a83b948e08145381d9c24
candidate_archive_sha256: e6d40a17930fce11d6263ba25c84c15998f5eadbb1c27e3a78fc83e292fe8203
candidate_core_sha256: 0db7c72fa033e740646800f178f798486c460868836f38fc8c7e68f6bbf47970
candidate_run_id: 50706631277
candidate_artifact_id: 17398533181
steamos_version: 3.9.8
retroarch_version: 1.22.2 Flatpak
es_de_version: 3.5.0 r52
route: Private Flatpak profile -> The Incredible Wizard
smoke_pair_result: passed - both authored smoke carts ran 180 frames and unloaded cleanly
per_title_outcome: The Incredible Wizard qualified on default; every other cartridge uses the safe default
override_result: reason=map observed; map removed
hotkey_collision: none - no tested button triggered a RetroArch function instead of gameplay
accepted_by: maintainer
accepted_at: 2026-12-20
release_tag: v1.6
release_run_id: 50712134171
public_archive_sha256: e6d40a17930fce11d6263ba25c84c15998f5eadbb1c27e3a78fc83e292fe8203
public_core_sha256: 0db7c72fa033e740646800f178f798486c460868836f38fc8c7e68f6bbf47970
public_download_verified: verified 2026-12-20
~~~

## Post-publication host check

After publication, the public core was confirmed identical to the Deck-qualified
Wizard binary. Both authored smoke carts completed the Deck probes on that
stage, and the normal Incredible Wizard entry now launches the verified v1.6
stage. The physical Wizard observations recorded above therefore apply to the
same core bytes that the public download carries.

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
