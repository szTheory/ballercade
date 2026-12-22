# Steam Deck candidate: owner test

This guide is for the Linux x86_64 Actions candidate from the Deck candidate
workflow. It is an experimental CI artifact, not a release. The Ubuntu build
and staged-byte harness checks do not establish SteamOS compatibility or
RetroArch/ES-DE behavior. The package contains Ballercade-generated smoke
fixtures, the project's Apache 2.0 license, the third-party notices for its
pinned build inputs and `core/ballercade_libretro.info`, a RetroArch core info
descriptor that declares `save_state = "false"`.

## Control preset

The core registers one RetroArch core option, `ballercade_control_preset`, with
the values `auto` and `default` and the default `auto`. `auto` uses the
cartridge identity; `default` forces the alpha.4-safe layout. The Incredible
Wizard is the first qualified title on the safe `default` preset, verified by
`observer:wizard_qualified_on_default`; every other cartridge resolves to the
same safe `default`. No per-title preset is shipped: the single `default` layout
serves every cartridge, and a qualified title's shipped table row names it. An
owner can place an optional `ballercade-controls.txt` override map in the
frontend system directory; it is opt-in and non-fatal on any error. See
[control profiles](control-profiles.md) for the full preset table, precedence,
map grammar and bounds. The core never writes `.opt`, remap or configuration
files.

## Get and verify one candidate

Download the ZIP from the successful Deck candidate run for the source SHA you
intend to test. Keep the run URL, artifact ID, run attempt, archive digest and
inner core digest together. Do not use an artifact from a different run or
attempt.

Before extracting or launching, compare the downloaded archive to the
service-generated SHA-256 in the Actions job summary:

~~~sh
archive_sha256='PASTE_THE_JOB_SUMMARY_ARCHIVE_SHA256'
printf '%s  %s\n' "$archive_sha256" candidate.zip | sha256sum --check -
~~~

After that succeeds, extract into a new local candidate directory. Check every
packaged file and compare the inner core to the core SHA-256 in the same job
summary. Archive identity and core identity are separate values.

~~~sh
unzip -q candidate.zip -d candidate
cd candidate
sha256sum --check SHA256SUMS
printf '%s  %s\n' \
  'PASTE_THE_JOB_SUMMARY_CORE_SHA256' \
  'core/ballercade_libretro.so' | sha256sum --check -
~~~

The stage verifier can also validate a ZIP without extracting or running its
contents. Use it from a checkout of the exact source commit:

~~~sh
python3 tools/verify-deck-candidate.py candidate.zip \
  --archive-sha 'PASTE_THE_JOB_SUMMARY_ARCHIVE_SHA256' \
  --core-sha 'PASTE_THE_JOB_SUMMARY_CORE_SHA256'
~~~

Manifest v5 adds the control profiles document to the package inventory.
The version history is: v1 is the original inventory, v2 adds the graphics
cartridge and its harness result, v3 adds the project licence, v4 adds the
core info descriptor, and v5 adds the control profiles document. The verifier
accepts v1 through v5.

## Run a bounded RetroArch replay

On Linux x86_64, run the verifier and installed RetroArch together from the
checkout. The candidate record is a local JSON file with `archive_sha256`
and `core_sha256` from the Actions job and a `local_zip` path. Use
`--archive` when the ZIP lives at a different path.

~~~sh
python3 tools/replay-deck-candidate.py /path/to/private/candidate.json \
  --firmware /path/to/authorized/firmware.bin \
  --cart /path/to/authorized/cart.bin
~~~

Omit both media options for the bundled smoke pair. Use `--flatpak` for
the installed RetroArch Flatpak or `--retroarch PATH` for another native
binary. The replay points RetroArch's configuration, remap, core option and
screenshot paths into its own profile. The Flatpak route has not been checked
on a Flatpak install. For a headless Linux session, start RetroArch in a virtual display.
The command defaults to two cold 180-frame launches. Each attempt stores
its own config, saves, states, playlists, log and last-frame screenshot
under a private `retroarch-replays` directory in the checkout. The automated replay disables frontend
audio. An attempt fails unless the log shows that RetroArch loaded the core
and the content, using the message wording of RetroArch 1.14.0. The run also
fails when the attempts' last frames differ. Check the screenshot for
recognizable content; a loaded game can still draw a blank frame.

## Prepare a private interactive launch

Use a directory you control on the Deck, outside the project checkout if you
have one. The examples below use `~/Games/ballercade-candidate`; replace that
with your chosen absolute path. Keep local firmware, cartridges and raw logs
there or elsewhere under your control, never in the public repository.

Create a candidate-only RetroArch configuration copy and override. Start
RetroArch once if needed to create its config, then copy the config used by the
installed package. Native Linux commonly uses
`~/.config/retroarch/retroarch.cfg`; Flatpak commonly uses
`~/.var/app/org.libretro.RetroArch/config/retroarch/retroarch.cfg`. Confirm the
actual path in RetroArch's Directory settings for your package. Do not edit the
original config or install the candidate into RetroArch's shared core folder.

~~~sh
root="$HOME/Games/ballercade-candidate"
mkdir -p "$root/core" "$root/system" "$root/save" "$root/logs" "$root/playlists" \
  "$root/config" "$root/remaps" "$root/screenshots"
cp /path/to/candidate/core/ballercade_libretro.so "$root/core/"
cp /path/to/installed/retroarch.cfg "$root/retroarch.cfg"
cat > "$root/candidate.cfg" <<EOF
system_directory = "$root/system"
savefile_directory = "$root/save"
savestate_directory = "$root/save"
playlist_directory = "$root/playlists"
log_dir = "$root/logs"
rgui_config_directory = "$root/config"
input_remapping_directory = "$root/remaps"
core_options_path = "$root/config/core-options.cfg"
screenshot_directory = "$root/screenshots"
auto_overrides_enable = "false"
auto_remaps_enable = "false"
config_save_on_exit = "false"
history_list_enable = "false"
EOF
~~~

Place the bundled generated firmware in the private system directory with
the filename expected by the core. Keep the smoke cartridge beside the
private profile, outside the scanned ROM tree.

The package also contains `core/ballercade_libretro.info`, a RetroArch core
info descriptor that declares `save_state = "false"`. It is shipped for
frontends that read core metadata; a direct `-L` launch does not require it.
If your frontend uses an info directory, copy the descriptor there.

~~~sh
cp /path/to/candidate/smoke/system/ballercade-boot.bin \
  "$root/system/ballercade-boot.bin"
cp /path/to/candidate/smoke/ballercade-cart.bin "$root/ballercade-cart.bin"
~~~

Create one wrapper that takes one content path, selects the candidate core by
its explicit absolute path and applies the copied config plus candidate-only
settings. Set `mode` to `native` or `flatpak` for the RetroArch package you
installed. For a Flatpak launch, the wrapper grants filesystem access only to
the candidate directory and the selected content's parent directory for that
one invocation; it does not add a persistent or global sandbox override.

~~~sh
cat > "$root/launch.sh" <<'EOF'
#!/usr/bin/env bash
set -euo pipefail
root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
content="${1:?usage: launch.sh CONTENT.bin}"
[[ -r "$content" ]] || { echo "content is not readable" >&2; exit 2; }
core="$root/core/ballercade_libretro.so"
base_config="$root/retroarch.cfg"
candidate_config="$root/candidate.cfg"
mode="native" # Change to flatpak for org.libretro.RetroArch.
exec >"$root/logs/retroarch-$$.log" 2>&1
case "$mode" in
  native)
    exec retroarch --verbose --config "$base_config" --appendconfig "$candidate_config" \
      -L "$core" "$content"
    ;;
  flatpak)
    content_dir="$(dirname -- "$content")"
    exec flatpak run --filesystem="$root" --filesystem="$content_dir" \
      org.libretro.RetroArch --verbose --config "$base_config" \
      --appendconfig "$candidate_config" -L "$core" "$content"
    ;;
  *)
    echo "mode must be native or flatpak" >&2
    exit 2
    ;;
esac
EOF
chmod 700 "$root/launch.sh"
~~~

Use your installed package's actual RetroArch command if it differs from
`retroarch` or the Flatpak application ID shown above. The official CLI forms
use `-L CORE CONTENT`; `--config` and `--appendconfig` keep this route's base
copy and candidate override separate from the normal config.

## Smoke route, then authorized local content

Run the bundled generated pair first:

~~~sh
"$root/launch.sh" "$root/ballercade-cart.bin"
~~~

The generated picture is grayscale. The loop responds to the RetroPad's Right
and A controls with different visible witness blocks; holding both selects
the brightest block. The fixture also configures a Tone A square-wave output.
These are synthetic control-path checks, not a hardware color or analog-audio
measurement.

For a separate owner-content attempt, select only a pair you are authorized to
use. The frontend adapter accepts exactly 8,192 bytes of firmware and a
raw cartridge of exactly 2,048, 4,096 or 8,192 bytes. Install the firmware
locally as `ballercade-boot.bin` and use a `.bin` cartridge. Check the source
files before copying:

~~~sh
wc -c -- /path/to/authorized/firmware.bin /path/to/authorized/cart.bin
sha256sum -- /path/to/authorized/firmware.bin /path/to/authorized/cart.bin
~~~

An unsupported size or profile is a stop: do not pad,
truncate, rename compressed content to make it look raw, or search for
third-party firmware or games. Keep these local identities, files and raw logs
private. Install the firmware into the private candidate system directory. Use the
same existing cart path for direct RetroArch and ES-DE.

~~~sh
cp /path/to/authorized/firmware.bin "$root/system/ballercade-boot.bin"
"$root/launch.sh" "/path/to/existing/authorized/cart.bin"
~~~

The stock BIOS menus accept Astrocade keypad keys. With no bank modifier held,
RetroPad X, Y and B press keypad 1, 2 and 3. These are logical RetroPad names,
and the physical buttons follow your RetroArch controller bindings. Hold Start
or L3 for the numbers bank and R3 for the functions bank; if both are held, the
numbers bank wins. Movement and the trigger are suppressed while a bank is held.
Your launcher may take Start for its own hotkeys, so L3 is the documented
numbers-bank fallback and R3 remains the functions bank. The RetroArch
descriptors are `Numbers Keypad (Start)`, `Numbers Keypad (L3 Fallback)` and
`Functions Keypad (R3)`. You can also use keyboard digits 0–9 on the number row
or numeric pad. Enable RetroArch Game Focus if a frontend hotkey consumes a
digit. The same mapping applies when ES-DE launches this core.
[RetroArch input and controls](https://docs.libretro.com/guides/input-and-controls/)

A second RetroPad on port 1 plays under the same active preset. Its D-pad and
trigger reach guest ports 1–3, its keypad aliases and banks share the keypad,
and the knobs stay on player one's L, R, L2 and R2. The port-1 descriptors are
`Player 2 Move Up`, `Player 2 Move Down`, `Player 2 Move Left`,
`Player 2 Move Right` and `Player 2 Trigger`.

The active preset is shown once at load in the core log and in a brief
`Ballercade: control preset` message. Change it in RetroArch's core options;
`auto` is the default and always selectable, and `default` is the safe
fallback. If the frontend offers an unsupported controller device, the core
shows a visible refusal instead of silently accepting neutral input. If the
launcher reports an unsupported device, set port 0's controller device to
Joypad or Keyboard in RetroArch's input settings.

This early guest profile has low-resolution video, the player-one D-pad
and RetroPad A for the trigger, and deterministic mono S16 audio projected
to stereo. Hold L or R to turn the knob down or up, and L2 or R2 for player two's knob.
Broader retail compatibility, analog audio levels
and hardware equivalence remain unqualified. Save-state
exports are unsupported.

## Qualified-title owner session

This is the acceptance procedure for an owner session. Run it on the exact
candidate bytes and record the result in `docs/release-evidence-<tag>.md`.

1. Start The Incredible Wizard from the stock home screen with three X presses,
   reach its setup screen, and play from the pad.
2. Exercise exactly one control refusal across a refused load followed by a
   `retro_run`, so one actual device change speaks once.
3. Observe the local override resolve as `reason=map`, then remove it.
4. Quit and relaunch the same game once.
5. Compare the tested cart's SHA-1 to the public MAME-published Wizard row and
   report equality or a discrepancy. A discrepancy is recorded and the row is
   not claimed.
6. Record the accepting owner label and the acceptance date in the record's
   `accepted_by` and `accepted_at` fields.

## Use the existing Bally Astrocade entry in ES-DE

Keep the existing Bally Astrocade system and game entry. When a Deck run
is needed, add a labeled candidate launch command to that system's custom
definition and select it only for the existing game through its alternative
emulator setting. Keep the stable command available for rollback. Back up
the active custom systems and game metadata before changing them. Store the
pinned package, wrapper and generated smoke cart outside the scanned ROM tree.

Use the wrapper's absolute path followed by ES-DE's `%ROM%` token. ES-DE
quotes the selected cart path when expanding the token. Check the resolved
command and core checksum before asking for a physical run. Use the same
owner cart and firmware as in direct RetroArch, then quit and relaunch the
same game once.

## Record the owner result locally

Keep a short report and any raw logs in your chosen local path. Include:

~~~text
Candidate source SHA / run URL / artifact ID:
Candidate core SHA-256:
SteamOS version:
RetroArch package source and version:
ES-DE package source and version:
Scenario label (do not include private file paths):
Route: direct RetroArch | ES-DE
Core/content load:
First frame:
First Right response:
Other D-pad directions exercised in the owner scenario:
First A response:
First audio:
Sustained elapsed play:
Quit/relaunch result:
First stop point or failure:
~~~

CI identity is not Deck acceptance. The host results and any release
publication remain pending until both installed routes have been reported and
reviewed separately.

The tracked acceptance and publication record for this release is
`docs/release-evidence-<tag>.md` in the repository. It is not part of the
candidate package. Raw logs and owner content stay local; the record holds only
the public candidate digests, host versions and outcomes.

## Release path

The candidate archive embeds the commit it was built from, so committing the
acceptance record necessarily changes the archive. The release therefore tags a
descendant of the accepted candidate rather than the candidate itself:

1. Build the candidate from the final code commit. `tools/prepare-deck-candidate.sh
   --run <run-id>` downloads that run's immutable artifact, proves its digest and
   source commit, and prints the record fields.
2. Run the Deck acceptance on those exact bytes and record `status: accepted`
   with that commit as `candidate_source_sha`.
3. Commit the record and merge the candidate pull request with a **merge
   commit** (not squash or rebase, which would drop the candidate from the
   tag's ancestry), then tag the merge commit. Pushing the tag is the approval.
4. `release.yml` runs a `preflight` job before any gate: it refuses an expired
   or replaced candidate artifact, an artifact from another run or head, and a
   tag that is already published. Every gate then runs on the tagged commit,
   and the `publish` job reconciles a draft left by an earlier run, proves the
   tag descends from `candidate_source_sha`, refuses any change to a package
   input (`tools/release-package-inputs.txt`), re-downloads the accepted
   artifact, matches the package manifest's `source_sha` to the record, proves
   the draft asset bytes before publishing, and afterwards detects the live
   release and reports `LIVE-VERIFIED`, `LIVE-UNVERIFIED` or `LIVE-UNPROVEN`. A
   digest or byte mismatch, or a failed immutability assertion, is red; an
   attestation that has not propagated yet is reported and left green.

`python3 -I tools/release-preflight.py --mode local --tag <tag>` runs the same
pre-tag preflight locally and names anything that needs requalification. The
package-input check is `python3 -I tools/check-release-inputs.py --record docs/release-evidence-<tag>.md --tag-ref <tag>`.
The workflow writes the publication receipt (tag, run, public digests and
`publication=LIVE-VERIFIED|LIVE-UNVERIFIED|LIVE-UNPROVEN|NOT-PUBLISHED`) to its
job summary. Copy those values into the record and set `status: published` only
when the receipt reports `LIVE-VERIFIED`; `LIVE-UNPROVEN` is red, so never record
it as published.

## Roll back

Quit the game, then restore its previous per-game emulator selection and
candidate command from the backup. Keep the original media and default
RetroArch configuration in place. If you copied `ballercade_libretro.info`
into a frontend info directory, remove that copy and keep the original
frontend files.

References: [RetroArch CLI](https://docs.libretro.com/guides/cli-intro/),
[ES-DE advanced configuration](https://docs.es-de.org/install/),
[Libretro synthetic harness](libretro-harness.md),
[control profiles](control-profiles.md), and
[stock home profile](stock-home.md).
