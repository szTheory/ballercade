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
status: published
candidate_source_sha: cd6d756ba669d96e6b9b84a4966f2838b103ba68
candidate_archive_sha256: 004d232ae45206cd2f5492c1ef894899708d9c0412410ceb2eff33a7cf1a83e7
candidate_core_sha256: 63aab1d1ea6be258022d2c9a937d6808c24105db6af7c8af2c2768af682b6328
candidate_run_id: 50578965438
candidate_artifact_id: 17346871163
steamos_version: 3.9.8
retroarch_version: 1.22.2 Flatpak
es_de_version: 3.5.0 r52
route: ES-DE Bally Astrocade -> Ballercade Smoke
smoke_pair_result: passed - both carts load and unload; tone and Right dot observed on the pad; quit via View+Menu
per_title_outcome: none qualified; every cart uses the safe default
override_result: reason=map observed; map removed
hotkey_collision: none - physical Xbox A produced no RetroArch action; View+Menu returned to ES-DE; Start/L3 routing is scripted-verified only; the guest response to Xbox A was not separately observed
accepted_by: maintainer
accepted_at: 2026-12-19
release_tag: v1.5
release_run_id: 50579571981
public_archive_sha256: 004d232ae45206cd2f5492c1ef894899708d9c0412410ceb2eff33a7cf1a83e7
public_core_sha256: 63aab1d1ea6be258022d2c9a937d6808c24105db6af7c8af2c2768af682b6328
public_download_verified: verified 2026-12-20
~~~

## Deck QA detail

- Hosted ZIP and core verified against the candidate digests.
- Bundled smoke carts: 180-frame offscreen load/unload passed in RetroArch
  Flatpak 1.22.2. This is a scripted harness result, not a pad observation.
- ES-DE loaded and unloaded the staged candidate through Bally Astrocade ->
  Ballercade Smoke.
- On the pad, as reported by the owner: a tone was audible, pressing Right
  added a dot, and View + Menu returned to ES-DE.
- Physical Xbox A produced no RetroArch action. RetroPad A is the physical B
  button under RetroArch's standard Xbox layout, and the core does not remap
  the frontend. The guest response to Xbox A and the standalone Start/L3 bank
  routing were not separately observed on the pad; those behaviors rest on the
  scripted tests only.
- Isolated override reported `reason=map`; the map was removed afterwards.
- Post-publication host verification (2026-12-20): the published v1.5 ZIP and
  its member checksums were verified. The public core, info, smoke carts and
  boot fixture are byte-identical to the owner-tested candidate. The public
  package passed a 180-frame RetroArch Flatpak smoke and unloaded cleanly, and
  the ES-DE Ballercade Smoke entry now selects the public build. The physical
  observations above carry forward at their recorded scope; no repeat owner
  smoke was needed.
- Carried forward on 2026-12-20 to candidate `cd6d756b`. Its core and every
  smoke cart are byte-identical to the accepted `114fff5` candidate (the core
  SHA-256 is unchanged). The archive digest differs only in
  `docs/steam-deck-candidate.md` (the release-path section), `SHA256SUMS`, and
  the manifest, which records the source SHA and the candidate run identity
  fields. The host observations above apply to the same running bytes.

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
