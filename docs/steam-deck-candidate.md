# Steam Deck candidate: owner test

This guide is for the Linux x86_64 Actions candidate from the Deck candidate
workflow. It is an experimental CI artifact, not a release. The Ubuntu build
and staged-byte harness checks do not establish SteamOS compatibility or
RetroArch/ES-DE behavior. The package contains Ballercade-generated smoke
fixtures plus the third-party notices for its pinned build inputs. Those
notices do not make a project-wide rights or license claim.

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

## Prepare a private local launch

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
mkdir -p "$root/core" "$root/system" "$root/save" "$root/logs"
cp /path/to/candidate/core/ballercade_libretro.so "$root/core/"
cp /path/to/installed/retroarch.cfg "$root/retroarch.cfg"
cat > "$root/candidate.cfg" <<EOF
system_directory = "$root/system"
savefile_directory = "$root/save"
savestate_directory = "$root/save"
config_save_on_exit = "false"
history_list_enable = "false"
EOF
~~~

Place the bundled generated firmware in the candidate system directory with
the filename expected by the core, then add the smoke cartridge to the ROM
folder used by ES-DE:

~~~sh
cp /path/to/candidate/smoke/system/ballercade-boot.bin \
  "$root/system/ballercade-boot.bin"
rom_root="$HOME/ROMs"
mkdir -p "$rom_root/ballercadecandidate"
cp /path/to/candidate/smoke/ballercade-cart.bin \
  "$rom_root/ballercadecandidate/ballercade-cart.bin"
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
"$root/launch.sh" "$rom_root/ballercadecandidate/ballercade-cart.bin"
~~~

The generated picture is grayscale. The loop responds to the RetroPad's Right
and A controls with different visible witness blocks; holding both selects
the brightest block. The fixture also configures a Tone A square-wave output.
These are synthetic control-path checks, not a hardware color or analog-audio
measurement.

For a separate owner-content attempt, select only a pair you are authorized to
use. The current frontend adapter accepts exactly 8,192 uncompressed bytes for
each firmware and cartridge image. The firmware must be installed locally as
`ballercade-boot.bin`; use a `.bin` cartridge. Check the source files before
copying:

~~~sh
wc -c -- /path/to/authorized/firmware.bin /path/to/authorized/cart.bin
sha256sum -- /path/to/authorized/firmware.bin /path/to/authorized/cart.bin
~~~

Both sizes must be 8192. A size or profile mismatch is a stop: do not pad,
truncate, rename compressed content to make it look raw, or search for
third-party firmware or games. Keep these local identities, files and raw logs
private. Install the pair into the same candidate system and ROM locations;
use that same cart path for direct RetroArch and ES-DE.

~~~sh
cp /path/to/authorized/firmware.bin "$root/system/ballercade-boot.bin"
cp /path/to/authorized/cart.bin "$rom_root/ballercadecandidate/owner-scenario.bin"
"$root/launch.sh" "$rom_root/ballercadecandidate/owner-scenario.bin"
~~~

The stock BIOS menus accept Astrocade keypad digits. For choices 1, 2 and 3,
use RetroPad X, Y and B, respectively. These are logical RetroPad names. The
physical buttons follow your RetroArch controller bindings. You can also use
keyboard digits 0–9 on the number row or numeric pad. Enable RetroArch Game
Focus if a frontend hotkey consumes a digit. The same mapping applies when
ES-DE launches this core. [RetroArch input and controls](https://docs.libretro.com/guides/input-and-controls/)

This early guest profile has low-resolution video, the player-one D-pad
and RetroPad A for the trigger, and deterministic mono S16 audio projected
to stereo. Broader retail compatibility, rotary control, analog audio levels
and hardware equivalence remain unqualified. Save-state
exports are unsupported.

## Add the same route to ES-DE

ES-DE reads a complementary `custom_systems/es_systems.xml` under its
application home, normally `~/ES-DE/custom_systems/es_systems.xml`. Check the
ES-DE launch options for `--home` and for a portable installation marker; use
the active home for that running package. Its install/resource directory is
not the custom configuration directory. The official ES-DE reference explains
the active home, complementary custom file, `%ROMPATH%`, and `%ROM%` rules.

Create the folder named by your ES-DE `ROMDirectory` setting, then add one
system entry to the existing custom file. Preserve its existing XML and other
system entries. If the file does not exist, create a normal `systemList` with
this one entry. Do not add `loadExclusive` and do not edit the bundled
`es_systems.xml`.

~~~xml
<system>
  <name>ballercadecandidate</name>
  <fullname>Ballercade Candidate</fullname>
  <path>%ROMPATH%/ballercadecandidate</path>
  <extension>.bin .BIN</extension>
  <command>"/absolute/path/to/ballercade-candidate/launch.sh" %ROM%</command>
  <platform>arcade</platform>
  <theme>arcade</theme>
</system>
~~~

Replace the wrapper path with its absolute local path. ES-DE escapes the
selected content path when it expands `%ROM%`; leave that token unquoted.
The wrapper uses the resulting argument as-is for both routes. If the ES-DE
process cannot read the wrapper, core, config,
firmware or cart, diagnose that package's access boundary locally; do not
replace a shared core or weaken sandbox permissions globally. The wrapper's
Flatpak branch adds only temporary access to its candidate directory and the
selected ROM directory for that launch.

In ES-DE, select `Ballercade Candidate` and run the smoke cart with the
bundled smoke firmware. If you already ran the direct owner test, first copy
the bundled firmware back to `$root/system/ballercade-boot.bin`. Then copy the
authorized firmware into that location again and select the same owner cart
used in direct RetroArch. Quit and relaunch the owner cart through ES-DE
once. Record whether failure occurred before the core loaded, before the
first frame, at the first control/audio response or during sustained play.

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

## Roll back

Quit RetroArch and ES-DE. Remove only the `ballercadecandidate` system element
from your custom systems file (or remove that file only if it contains no
other custom systems), then delete the candidate's private wrapper, config
copy, override, downloaded staging directory and candidate-only firmware/cart
copies. Keep any original owner files wherever they were stored. Leave
RetroArch's installed cores, default config and other ES-DE systems untouched.

References: [RetroArch CLI](https://docs.libretro.com/guides/cli-intro/),
[ES-DE advanced configuration](https://docs.es-de.org/install/),
[Libretro synthetic harness](libretro-harness.md), and
[stock home profile](stock-home.md).
