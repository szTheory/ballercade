# Ballercade v1.7 release evidence

The acceptance procedure is in `docs/steam-deck-candidate.md`. This public
record identifies the candidate, its qualification and the published archive.

## Acceptance by core identity

On 2026-12-24 the downloaded candidate passed the package verifier. Its
manifest identifies the merged source and its archive digest matches the
GitHub artifact. A direct byte comparison of both verified archives showed
that all 325,344 bytes of the Libretro core match the accepted v1.6 core.
Only the checksum list, candidate manifest and Steam Deck guide differ.

The host versions and play results below come from the [v1.6 owner session](release-evidence-v1.6.md)
on 2026-12-20. The v1.7 acceptance uses that session through byte identity.
The publication fields are pending until the live release is verified.

## Record

~~~text
status: accepted
candidate_source_sha: af310bc35c4c255c1d7dc4e2961cc22788b63ea8
candidate_archive_sha256: 23105bbada9bc7e5b80c5e6fa8e40c845517fc3b53215245c8dfc46d18fc228d
candidate_core_sha256: 0db7c72fa033e740646800f178f798486c460868836f38fc8c7e68f6bbf47970
candidate_run_id: 51673156509
candidate_artifact_id: 17803837412
steamos_version: 3.9.8
retroarch_version: 1.22.2 Flatpak
es_de_version: 3.5.0 r52
route: Private Flatpak profile -> The Incredible Wizard
smoke_pair_result: passed - both authored smoke carts ran 180 frames and unloaded cleanly
per_title_outcome: The Incredible Wizard qualified on default; every other cartridge uses the safe default
override_result: reason=map observed; map removed
hotkey_collision: none - no tested button triggered a RetroArch function instead of gameplay
accepted_by: maintainer acceptance carried forward from v1.6 by core byte identity
accepted_at: 2026-12-24
release_tag: pending
release_run_id: pending
public_archive_sha256: pending
public_core_sha256: pending
public_download_verified: pending
~~~
