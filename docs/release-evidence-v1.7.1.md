# Ballercade v1.7.1 release evidence

The acceptance procedure is in `docs/steam-deck-candidate.md`. This public
record identifies the candidate, its qualification and the published archive.

## Acceptance by core identity

On 2026-12-24 the downloaded candidate passed the package verifier. Its
manifest identifies the merged source and its archive digest matches the
GitHub artifact. A direct byte comparison of both verified archives showed
that all 325,344 bytes of the Libretro core match the accepted v1.6 core.
Only the checksum list, candidate manifest and Steam Deck guide differ.

The host versions and play results below come from the [v1.6 owner session](release-evidence-v1.6.md)
on 2026-12-20. The v1.7.1 acceptance uses that session through byte identity.
The publication fields record the verified public download.

## Record

~~~text
status: published
candidate_source_sha: a3023a122dcfea36358fbe2eba352f043186f311
candidate_archive_sha256: e45aa46840e492d48fcfd1fe2ab276c434b9d2cfca43e5fefd046d317d2aa0a6
candidate_core_sha256: 0db7c72fa033e740646800f178f798486c460868836f38fc8c7e68f6bbf47970
candidate_run_id: 51676849402
candidate_artifact_id: 17805267696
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
release_tag: v1.7.1
release_run_id: 51677609925
public_archive_sha256: e45aa46840e492d48fcfd1fe2ab276c434b9d2cfca43e5fefd046d317d2aa0a6
public_core_sha256: 0db7c72fa033e740646800f178f798486c460868836f38fc8c7e68f6bbf47970
public_download_verified: verified 2026-12-24
~~~

## Publication

The [release workflow](https://github.com/szTheory/ballercade/actions/runs/51677609925)
passed on its second attempt. The first attempt stopped before publication
when a runner could not fetch the pinned Z80 header. The retry passed the
failed checks and verified the draft before publishing.

GitHub reported the release as immutable. Both release and asset attestation
checks passed. The downloaded ZIP matched the accepted candidate byte for
byte, and the package verifier confirmed the core digest.
