# Experimental LibFuturo provider qualification

This document describes Ballercade's experimental
`ballercade-astrocade-home-v1` and `ballercade-astrocade-home-v2` providers built
into the pinned LibFuturo v0.4.0 source tree. The qualification uses generated
firmware and cartridge fixtures. It does not qualify owner content, an installed
frontend, a stable SDK distribution, or a release artifact. The normal Linux
job provides an experimental SDK download for the lifetime of its CI artifact.

## Reproduce the checks

Requirements are CMake 3.25 or newer, a C17 compiler, Git, an archiver, a make
tool for the selected CMake generator, and network access to the exact public
source pins and the hash-checked `z80.h` download. The sanitizer command requires
Clang or GCC with ASan and UBSan support.

```sh
sh tools/test-libfuturo-provider.sh
sh tools/test-libfuturo-provider.sh --sanitizers
```

The default command configures and tests the provider from source, installs a
normal Release SDK under a unique path containing a space, moves that complete
prefix, removes the producer build and provider overlay, then builds and runs a
new LF-only consumer against the moved package. Both commands run the whole
provider CTest set: the source consumer, the v1-sized caller, the v2 consumer,
the cadence boundary test and the bounded long session. The consumer uses the same
`tests/libfuturo_provider_consumer.c` scenario and generated fixtures as the
source route. Both builds also include `tests/graphics_cart.h`, which the script
copies beside the consumer source. The consumer checks the shared graphics
cart's transformed pixels, collision result and interrupt counter through the
provider. The script compares the source and moved reports byte-for-byte.
The sanitizer command qualifies both routes with ASan and UBSan using an
instrumented SDK in the test scratch directory.

The separate Phase 1 control remains available through the existing public
gates:

```sh
sh tools/test-public.sh
sh tools/test-public.sh --sanitizers
```

Those commands build the unpatched LibFuturo source control and Ballercade's
reference projection with `BALLERCADE_LIBFUTURO_PROVIDER=OFF`. The provider and
fit options are both off by default and cannot be enabled together. No upstream
suite is invoked; the gates build only the selected Ballercade targets and
focused CTests.

The hosted Linux `Public history` workflow runs all four commands. The provider
gate appends its exact identities, archive and report hashes, and relative
install manifest to the GitHub job summary. The final summary entry names the
checked GitHub revision and workflow run. A clean public checkout is required
for hosted evidence. Download the `libfuturo-qualification` Actions artifact
to inspect the receipt and the compressed report shared by both routes. Its
digest in the receipt covers the decompressed report. For local retention, set
`BALLERCADE_PROVIDER_EVIDENCE_DIR` to a new directory before running the normal
gate.

## Verify and use the Linux x86_64 SDK

Choose a successful `Public history` run for the revision you want. The
provider job runs on Ubuntu 24.04 x86_64. Its summary records the checked
revision, runner image, toolchain and SDK archive SHA-256. Download the SDK
and qualification evidence from that same run into fresh directories.

```sh
gh run download "$run" -n libfuturo-sdk-linux-x86_64 -D sdk-download
gh run download "$run" -n libfuturo-qualification -D evidence
```

Get `tools/verify-libfuturo-sdk.py` from the checked revision. It runs
independently of the source tree with Python 3 and GNU binutils (`ar` and
`readelf`). Set `expected` to the archive SHA-256 from the provider job
summary. Keep the adjacent `.sha256` file with the archive.

```sh
python3 -I tools/verify-libfuturo-sdk.py verify sdk-download/libfuturo-sdk.tar.gz \
  --identity evidence/sdk-identity.json --expected-sha256 "$expected" \
  --destination "verified SDK"
```

The verifier checks the compressed bytes, archive paths and types, file
inventory, hashes, notices, identity and object architecture before publishing
the destination. A failure identifies the rejected check. For an occupied
destination, choose a fresh path. For a mismatch, check the run and revision
before using the SDK. The sidecar detects accidental corruption. Trust in the
producer comes from your choice of workflow run and revision.

The destination contains `prefix/` with the complete qualified install and
`metadata/` with the file checksums, provenance and instructions. Point
`libfuturo_DIR` at the extracted package configuration in a fresh CMake build.

```sh
cmake -S . -B build -Dlibfuturo_DIR="$PWD/verified SDK/prefix/lib/cmake/libfuturo"
cmake --build build
```

In your CMake project, request `find_package(libfuturo 0.4.1 EXACT CONFIG REQUIRED)`
and link your target to `libfuturo::libfuturo`. This static SDK includes
Nesturbator. The checked runner and toolchain define the tested environment.

To export locally on Linux x86_64, use a clean checkout and two new directories
outside the source tree. The normal qualification command exports the tested
prefix after the moved consumer succeeds.

```sh
out=$(mktemp -d)
BALLERCADE_PROVIDER_SDK_DIR="$out/sdk" \
BALLERCADE_PROVIDER_EVIDENCE_DIR="$out/evidence" \
  sh tools/test-libfuturo-provider.sh
```

## Pins, build identity, and installed package

The source build verifies the public origin and full commit before it applies
the provider patch to a disposable SDK checkout:

| Input | Identity |
| --- | --- |
| LibFuturo | `https://github.com/szTheory/libfuturo.git`, `3fa087b6faada31427d9fd0e1e80ccf378391a80` (tag `v0.4.0`) |
| Nesturbator | `https://github.com/szTheory/nesturbator.git`, `2338608ab184f040620a30d17756f5e06a42d4e3` |
| chips `z80.h` | `https://github.com/floooh/chips`, commit `7ef8776f637a6424ac615da64de6b968b06de791`, SHA-256 `6ca70ffd91b1bdbaf00f7a41e7092b326145fd1c95dcdd7bb01183370de734f3` |
| Built LibFuturo archive | SHA-256 `76df09646888f3839717c1de738ba09e55657252e718feabe191ddd1fe0972bb` in the recorded Darwin arm64 Release run; the qualification receipt records the exact per-run value |
| Built Nesturbator archive | SHA-256 `594f89995d2f2077c977cfddb966f5648d27c791a071e1bcdc2a41c3696058ed` in the same run |
| v1 behavior identity | `ballercade-astrocade-home-v1`, API/behavior revision `1/5`; the receipt records the same revision and the SDK build ID |

The following paragraph records history. On 2026-12-17 the LibFuturo history
was rewritten and the earlier pin, `784e6295`, left every branch and tag. Tag
`v0.1.0` then named `5b290d6c`, which differs from that earlier pin only by
removed planning files. The current pin is v0.4.0 at `3fa087b6`; `5b290d6c` is
not used by any current build.

The provider patch and the copied adapter, cadence header, machine, private
machine header, public header, and Z80 header are hashed inputs to the run. The
overlay check requires those exact input bytes, the expected SDK revision and
origin, and no other tracked or untracked changes. The patch is applied only inside the
task-owned build tree; no upstream source or repository is modified.

The test configures the normal SDK with `CMAKE_INSTALL_LIBDIR=lib` and
`CMAKE_INSTALL_DATADIR=share`. Its explicit package directory is
`<moved-prefix>/lib/cmake/libfuturo`. CMake runs:

```cmake
find_package(libfuturo 0.4.1 EXACT CONFIG REQUIRED NO_DEFAULT_PATH
  PATHS "${LF_PACKAGE_CONFIG_DIR}")
```

User and system package registries and inherited package, root, sysroot, and
toolchain hints are disabled for the consumer. The test first configures against
a nonexistent candidate and requires CMake's diagnostic to name the missing
`libfuturoConfig.cmake`. It then configures from the moved path with a fresh
cache. Both `libfuturo::libfuturo` and the colocated
`nesturbator::nesturbator` must be imported static libraries. The selected
archive configurations and exported include directories must resolve to real
paths beneath the moved prefix. Installed CMake files and the verbose consumer
build must not refer to the original install, producer build, or Ballercade
checkout.

The upstream install includes its LibFuturo and Nesturbator licenses and
notices. The staged provider also installs
`share/licenses/ballercade/THIRD-PARTY-NOTICES.md`, which covers the Z80 header
compiled into the archive. The sorted relative-path manifest hashes every
installed file before and after the move. Matching manifests prove the staged
package bytes survived relocation; the two archive hashes identify the exact
LibFuturo and Nesturbator archives used by the moved consumer.

On Darwin, CMake's generated install script runs `ranlib` on the installed
LibFuturo archive. When that changes archive index bytes, the gate requires the
source and installed archives to have the same ordered object member list, no
duplicate member names, and identical bytes for every object member. Archive
symbol-table members (`__.SYMDEF*` on Darwin, `/` on GNU) are ignored, because
`ranlib` may rewrite the index even when every object is identical. The
installed archive still must remain unchanged across the move. On other
platforms the source and installed LibFuturo archive files must compare
byte-for-byte.

The receipt records the full Ballercade Git revision and clean/dirty state,
LibFuturo and Nesturbator commits, provider patch and source-input hashes, Z80
hash, generated fixture hashes, compiler, CMake, generator, platform and
configuration, runtime profile identity, API and behavior revisions,
`LF_BUILD_ID`, archive hashes, canonical report hash, and relative install
manifest. It contains no local source path or owner data. The build ID comes
from the SDK built for that run; use the receipt for the checked revision
rather than copying an ID from another build.

### Package identity and manifest

The installed package is `libfuturo` version `0.4.1`, not the stock `0.4.0` of
the pinned source and not upstream's real `0.5.0` tag. The version has one
source of truth, `cmake/BallercadeProviderVersion.cmake`, which the provider
build, the install-time overlay and the qualification script all read. The
version is an install-time overlay: the pinned SDK writes a `0.4.0`
`libfuturoConfigVersion.cmake`, and the Ballercade install rule runs after the
upstream install and replaces that file with a Ballercade-generated
`libfuturoConfigVersion.cmake` advertising `0.4.1` with `ExactVersion`
compatibility. On CMake 4.4.3, `ExactVersion` generates the SamePatchVersion
template (verified: both templates are byte-identical), so
`PACKAGE_VERSION_COMPATIBLE` is true for a request equal through the patch
component and `PACKAGE_VERSION_EXACT` is set only for an exact string match.
The consumer passes `EXACT`, so an exact `0.4.0` request is still refused. The
SDK source, the provider patch and every build-fingerprint input are untouched,
so `LF_BUILD_ID` and the v1 source report stay byte-identical.

Two identity files ship beside the package metadata:

| Path | Purpose |
| --- | --- |
| `share/libfuturo/ballercade-provider.marker` | Two sorted lines: `package_version=0.4.1` and `provider=ballercade` |
| `share/libfuturo/provider-manifest.txt` | Sorted provenance record described below |

A consumer asks for the package by name and exact version:

```cmake
find_package(libfuturo 0.4.1 EXACT CONFIG REQUIRED NO_DEFAULT_PATH
  PATHS "${LF_PACKAGE_CONFIG_DIR}")
```

An exact `0.4.0` request against the same prefix is refused. That refusal is
what distinguishes this package from a stock LibFuturo `0.4.0` install, and the
qualification script proves it with its own absent build directory.

The manifest is key-value text with one `key=value` per line in sorted order.
Every value is a commit id, a digest, a relative installed path or a constant;
no producer, build, staging or checkout path may appear. The eleven keys are:

| Key | Value |
| --- | --- |
| `archive_sha256` | SHA-256 of the installed `lib/liblibfuturo.a`, re-hashed at install time after `ranlib` |
| `behavior_revision_v1` | `5`, the v1 profile's behavior revision |
| `behavior_revision_v2` | `6`, the v2 profile's behavior revision |
| `libfuturo_commit` | `3fa087b6faada31427d9fd0e1e80ccf378391a80`, the pinned SDK commit |
| `nesturbator_commit` | `2338608ab184f040620a30d17756f5e06a42d4e3`, the pinned Nesturbator commit |
| `notices` | Comma-separated, sorted installed notice paths (the prefix-root `LICENSE` plus the five datadir license and notice files) |
| `package_version` | `0.4.1` |
| `patch_sha256` | SHA-256 of `cmake/LibfuturoBallercadeProvider.patch` |
| `profile_ids` | `ballercade-astrocade-home-v1,ballercade-astrocade-home-v2` |
| `provider` | `ballercade` |
| `z80_sha256` | SHA-256 of the vendored chips `z80.h` |

The manifest is written by an install-time script, so `archive_sha256` covers
the archive that actually landed in the prefix rather than the build-tree copy.
An absolute `CMAKE_INSTALL_LIBDIR` or `CMAKE_INSTALL_DATADIR` is honored: the
install prefix is joined only when the value is relative, so the `0.4.0`
ConfigVersion file is still replaced and the manifest writer still finds the
archive and its own directory. The qualification script cross-checks every
identity key against an independent pin or digest and requires every
comma-separated notice path to exist. It also runs the notices check in the
other direction: every installed file whose basename contains `LICENSE`,
`NOTICE` or `COPYING` (case-insensitive) or starts with `THIRD-PARTY` /
`THIRD_PARTY` must be named in the manifest, so a newly installed notice from
an optional upstream component cannot ship unlisted.

Two provenance gates protect the installed bytes. `nm` reads the staged
archive, strips archive member headers and the platform underscore, and fails
when any defined `ballercade_*` symbol repeats or when the symbol set is empty,
so the check cannot pass vacuously. At the current pin the archive defines 12
unique `ballercade_*` symbols and no duplicates. A second gate scans every file
under the moved prefix for the staged prefix, the producer build directory and
the Ballercade checkout path, and fails when the scan finds no files. The
standalone audit repeats that scan over the installed files, including the
exported CMake files, headers and the archive. In sanitizer mode both scans
skip binary archives, because ASan/UBSan metadata embeds source paths; the
archive digest and symbol gates still cover them, and every text file is
scanned in both modes. The package carries only commits, digests, relative
paths and constants.

### Relocated package proof

The consumer proof builds against a relocated prefix, never the source tree.
The script installs the SDK into a fresh path, moves the complete prefix to a
different path that contains a space, and requires the original staged path to
be gone. It then configures a new consumer build directory whose path also
contains a space, and requires that the build directory and its `CMakeCache.txt`
do not exist before the configure. Package registries, inherited
package/root/environment hints and the install prefix are disabled, so the
configure can resolve the package only from the explicit
`<moved-prefix>/lib/cmake/libfuturo` path.

After the configure, the script reads `libfuturo_DIR` from the consumer cache
and requires it to resolve under the moved prefix. Both sides are canonicalized
(`pwd -P` in the shell, `file(REAL_PATH)` in the audit) before containment is
checked, so CMake path normalization and a symlinked `TMPDIR` (for example
`/var` -> `/private/var`) cannot false-fail. It also reads the target report's
`package_version` and `package_config_dir` and requires `0.4.1` and a path under
the moved prefix. The consumer project registers two CTests: the relocated v1
scenario and `ballercade_libfuturo_installed_package`. The package audit
re-reads the marker, the sorted eleven-key manifest, the `0.4.1` version file,
every notice path, the installed archive digest and every installed file at
test time. The moved consumer runs the same v1 scenario as the source route,
and the script requires the same format, pin, profile, configuration, API and
behavior revision and a positive canonical trace length in both reports before
comparing them
byte-for-byte.

The receipt records the package identity, the marker and manifest relative
paths, the manifest digest and key inventory, the unique `ballercade_*` symbol
count with zero duplicates, the number of installed text files scanned out of
the total (naming any skipped as binary sanitizer metadata) with zero
producer-path matches, and the source/moved report equality. Every value is a
commit, digest, relative path, count or boolean; no absolute local path appears.

### v1 report disposition (PACK-05)

The v1 qualification report stays byte-identical across this phase. The package
version, marker and manifest are install-time metadata: they are written after
the upstream install and never edit the SDK source, the provider patch or any
input that feeds the build fingerprint. The report's `source_commit` and
`build_id` lines are therefore the same as the Phase 19 qualification, and the
moved consumer's report equals the source report byte-for-byte.

If a future change does touch a fingerprint input, the resulting report delta
must be recorded here, naming the affected identity lines, before the provider
gate is accepted.

### Report delta at the v0.4.0 pin

Re-pinning the SDK changes exactly two lines of the source report:
`source_commit` names the new commit and `build_id` comes from the new SDK
build. The frame bytes, statuses, canonical trace and the profile's
`behavior_revision` line do not change. A comparison across two pins must
therefore exclude those two identity lines; a source-versus-moved comparison
within one pin stays byte-identical.

## Qualified profile contract

The source and moved consumers query the real SDK and report this experimental
v1 profile:

| Field | Value |
| --- | --- |
| Profile / effective configuration | `ballercade-astrocade-home-v1` / `ballercade-home-default` |
| Core | `ballercade` |
| API / behavior revision | `1` / `5` |
| Input mask and sample point | Bits 0–1, sampled at the start of a positive advance |
| Work | One complete frame per positive call; at most eight frames per loaded session; zero overshoot |
| Time | `LF_TIME_FRAME`, `14318181/238420` frames per second; generic core ticks are invalid and zero |
| Video | RGB24, 160 × 102, minimum stride 480 bytes |
| Audio | Native interleaved mono S16 at 48,000/1 Hz; at most 800 scalar samples per call |
| Media | Persistent media extent 0 bytes; maximum load envelope 16,404 bytes |

### v2 profile contract

The `ballercade-astrocade-home-v2` profile is additive. It keeps the v1 AV
shape and the legacy input bits, and adds the v2 contract:

| Field | Value |
| --- | --- |
| Profile / effective configuration | `ballercade-astrocade-home-v2` / `ballercade-home-default` |
| Core | `ballercade` |
| API / behavior revision | `2` / `6` |
| Input | Legacy bits 0–1 plus three generic devices: digital mask (4 words × 5 bits), absolute rotary (4 channels × 255, neutral 128), keypad bitmap (1 word × 24 bits) |
| Work | One complete frame per positive call; cumulative session up to `UINT32_MAX` frames; zero overshoot |
| Time | `LF_TIME_FRAME`, `14318181/238420` frames per second; `lf_get_time_info` declares `LF_TIME_GUEST_TICK` core ticks with id `z80-tstate` at `14318181/8` per second |
| Video | RGB24, 160 × 102, minimum stride 480 bytes |
| Audio | Native interleaved mono S16 at 48,000/1 Hz; at most 800 scalar samples per call |
| Media | Typed slots `firmware` {8,192} and `cart` {2,048, 4,096, 8,192}; the legacy BCF1 envelope is also accepted; persistent media extent 0 bytes |

Each successful v2 frame reports `core_ticks_valid=1` and
`cumulative_core_ticks` from the machine's own T-state counter. The adapter
still preflights the caller's audio capacity with the frame formula; it never
reports a tick computed in the host from that formula.

Behavior revision 5 averages the sound level over each audio sample instead of
taking one instant, so tones above the output range no longer alias loudly.
Revision 4 added Tones B and C, noise and master modulation following
the pinned MAME sound model. [Sound rules](stock-home.md#sound-and-audio-projection)
It also renders hue codes 1 to 31 in color, where earlier revisions showed gray.
Revision 3 added the pinned MAME rotate behavior to the home profile.
Revision 2 introduced shift with carry, flop, their ordering with expansion
and blending, and collision flags computed from the transformed byte.
Revision 1 is the provider at the `v1.1` tag. The API revision remains 1.
[Reference graphics comparison](reference-magic-differential.md)

Input bit 0 maps to the native Right switch and bit 1 maps to Trigger on port 0.
Other button bits are invalid. The adapter samples the pending buttons at the
start of each positive advance. Zero work does not latch input. The four rotary
values use the machine's neutral midpoint of 128; keypad and other port input
are not exposed through this profile.

Each successful positive call completes exactly one raster frame. The first
frame takes 29,803 Z80 T-states and later frame intervals alternate between
29,802 and 29,803. Since the
SDK has no generic Z80 tick unit and those frame intervals differ, the profile
reports completed frames as work and leaves generic core-tick fields invalid.
The video extent is `(height - 1) * stride + 480`; only 480 pixel bytes per row
are written, so any caller-provided row padding remains untouched. Audio
production follows the machine's rational 48 kHz sample accumulator and varies
with the frame's T-state interval.

### BCF1 load envelope and borrowed data

`lf_load` accepts exactly one borrowed content span of 16,404 bytes. It is an
adapter envelope, not a separate persistent-media API:

| Offset | Bytes | Meaning |
| ---: | ---: | --- |
| 0 | `BCF1` | Envelope magic |
| 4 | `FW00` | Firmware descriptor |
| 8 | little-endian `8192` | Firmware length |
| 12 | `CA00` | Cartridge descriptor |
| 16 | little-endian `8192` | Cartridge length |
| 20 | 8,192 bytes | Generated firmware payload |
| 8,212 | 8,192 bytes | Generated cartridge payload |

There are no gaps or trailing bytes. The adapter validates the total size,
magic, descriptor order, and both lengths before loading. The machine copies
both payloads before `lf_load` returns, so the caller may release or change the
borrowed source bytes after a successful return. The consumer explicitly
changes its input buffer after loading and verifies that execution still uses
the copied content.

The SDK call contract still requires valid structs, readable input spans, and
writable output spans that remain valid for the duration of each call. Supply
separate, nonoverlapping video and audio output regions with the declared
capacities; arbitrary buffer aliasing is not detected. Serialize calls that
touch the same instance. The provider reports concurrent use unsupported.
Distinct instances have independent machine and session state.

### Status and refusal behavior

| Condition | Result |
| --- | --- |
| Unknown profile or unknown capability value | `LF_INVALID_ARGUMENT`; capability output is cleared |
| Known profile with an unknown configuration | `LF_UNSUPPORTED`; profile output is cleared |
| Known but unsupported capability | `LF_UNSUPPORTED`, `supported=0` |
| Unsupported input bit, malformed BCF1, wrong content extent, or invalid stride | `LF_INVALID_ARGUMENT` |
| Per-call work above one, work beyond the eight-frame session limit, or overflowing video extent | `LF_LIMIT_EXCEEDED` |
| Missing or undersized positive-call output span | `LF_BUFFER_TOO_SMALL` |
| Valid zero-work request, including before load or after the eight-frame limit | `LF_OK`, no output write or progress |
| Media copy/import and snapshot size/capture/restore on a valid handle | `LF_UNSUPPORTED`; snapshot size is cleared to zero |

The three v2 queries share one refusal matrix:

| Condition | Result |
| --- | --- |
| `lf_get_input_devices` / `lf_get_media_slots` with a NULL `required` | `LF_INVALID_ARGUMENT`; no writes |
| Unknown profile | `LF_INVALID_ARGUMENT`; `*required=0` for the two topology queries |
| Known profile with an unknown configuration | `LF_UNSUPPORTED`; `*required=0` for the two topology queries |
| v1 profile on a v2-only query | `LF_UNSUPPORTED`; `*required=0` for the two topology queries |
| Nonzero capacity with a NULL output array | `LF_INVALID_ARGUMENT`; no writes |
| `capacity == 0` count query | `LF_OK`; `*required` is the element count |
| Capacity below the count | `LF_BUFFER_TOO_SMALL`; `*required` is set and no element is written |
| Element `struct_size` below the minimum | `LF_INVALID_ARGUMENT`; no element is written |
| `lf_get_time_info` with a NULL or undersized output | `LF_INVALID_ARGUMENT`; no writes |
| `lf_get_time_info` on v1 | `LF_UNSUPPORTED`; no writes |

The typed v2 load path is separate from the envelope path:

| Condition | Result |
| --- | --- |
| Mixed single span and slots | `LF_INVALID_ARGUMENT` |
| Duplicate, unknown, NULL or zero-size slot | `LF_INVALID_ARGUMENT` |
| Firmware other than 8,192 bytes, or a cart outside {2,048, 4,096, 8,192} | `LF_UNSUPPORTED` |
| Missing required `firmware` or `cart` slot | `LF_INVALID_ARGUMENT` |
| Valid pair | `LF_OK`; the machine copies both spans before returning |

The adapter checks work limits before loaded state and output buffers. For a
positive call it then checks load state, minimum and overflow-safe stride,
video extent, and output pointers/capacities before advancing the machine.
Refused loads preserve a previous valid session. Refused advances preserve
frame progress, caller output bytes and the previous tick validity. The tests
cover malformed and trailing-byte envelopes, unsupported input, one-short video
and audio spans, `SIZE_MAX` stride, the ninth frame, the query refusals above,
and valid calls after refusals.

### v2 scenario coverage

The `ballercade_libfuturo_v2_consumer` CTest case exercises the LIBF-09 matrix:
keypad, rotary and digital-mask devices decoded from the RGB24 frame, typed
firmware/cart spans at 2, 4 and 8 KiB, the 2 KiB and 8 KiB first frames matching
each other, separate spans matching the BCF1 load of the same pair, and the
device, typed-slot and query boundary refusals with their postconditions. The
`ballercade_libfuturo_long_session` CTest case runs 3,603 v2 frames with exact
cumulative ticks and then proves the v1 ninth-frame refusal leaves outputs and
progress unchanged. The installed moved-prefix consumer still runs the v1 report
route; the long session is a source-route test only.

## Remaining fit limits

The proof uses a narrow compiled-in overlay because the pinned v0.4.0 source
does not expose an upstream provider registration API. Reproduce the unpatched
control with `sh tools/test-public.sh`; its expected result is that the
Ballercade profile is absent. The provider route therefore proves this pinned
Ballercade build and package layout only. It does not establish an upstream
extension contract, stable binary compatibility, or a redistributable release.

The v1 profile keeps the original limits: one content span and a flat digital
button mask, only Right and Trigger, no typed media slots, no absolute rotary or
keypad state, no generic Z80 T-states, and the eight-frame cumulative cap. Its
BCF1 envelope still carries exactly the generated 8 KiB firmware/cart pair.

The v2 profile adds generic device input (digital mask, absolute rotary and
keypad bitmap), typed `firmware` and `cart` slots accepting 2, 4 and 8 KiB
carts, exact guest ticks through `lf_get_time_info`, and a cumulative session
bound of `UINT32_MAX` frames while per-call work stays one frame. It keeps the
v1 AV shape and still accepts the BCF1 envelope and v1-sized callers.

Persistent media, snapshots, hardware video and concurrent use remain
explicitly unsupported for both profiles; the capability query must not be read
as support for those operations. Upstream adoption of the v2 contract is
deferred, and the proof still depends on the narrow compiled-in overlay.

The [v2 contract proposal](libfuturo-contract-v2-proposal.md) is the design of
record for that additive contract: generic input devices, typed media slots and
a guest-tick unit, with an explicit promise that v1 callers stay accepted. It
closes the typed-media, controller-topology and guest-tick gaps and leaves this
v1 qualification as the compatibility baseline.
Until then, keep this package proof separate from the owner-content route: the
synthetic fixture is rights-cleared test material, while RetroArch/Libretro
playback and the versioned ES-DE Deck launch remain separate acceptance work.
The public Libretro synthetic harness and its independent output checks remain
documented in [the Libretro harness guide](libretro-harness.md); the native
machine boundaries remain in [the stock home profile](stock-home.md).

## Owner-local SHA-1 byte-equality check

The public control table publishes a SHA-1 for each rights-cleared identity, but
that value is only meaningful if the MAME-published digest equals the hash of
the exact bytes Ballercade accepts. An owner with one authorized cartridge can
confirm that equality locally without publishing any content:

```sh
python3 -I -c 'import hashlib,sys; print(hashlib.sha1(open(sys.argv[1],"rb").read()).hexdigest())' <authorized-cart>
```

Compare the printed value with the MAME-published row for that cart's public
shortname. Record only the public shortname (or `one authorized cart`) and
`equal` or `not equal`; never record a filename, a path or a digest inventory.

| Public shortname | Result | Date |
|------------------|--------|------|
| `wizard` | equal | 2026-12-19 |
