# LibFuturo v0.4.0 fit report

This report records two different routes. The first calls the pinned
LibFuturo library as built by its source project. The second is a Ballercade
reference projection that maps the same public contract types onto the native
machine. The projection is test code; it does not register a provider in
LibFuturo and is not provider or installed-host qualification.

The current pinned base is LibFuturo tag `v0.4.0`, commit
`3fa087b6faada31427d9fd0e1e80ccf378391a80`, public origin
`https://github.com/szTheory/libfuturo.git`. The local observation table below
was recorded at the earlier v0.1.0 pin and is retained as history; the v0.4.0
re-pin and its receipt land with the provider route.

## Reproduce the source control and reference projection

Requirements: CMake 3.25 or newer, a C17 compiler, Git, and network access to
the exact public source pins and the existing pinned `z80.h` download. The
full public gate scripts also require Python 3 for the isolated mutation
check.

```sh
fit_build=$(mktemp -d "${TMPDIR:-/tmp}/ballercade-fit.XXXXXX")
cmake -S . -B "$fit_build" -DBALLERCADE_LIBFUTURO_FIT=ON
cmake --build "$fit_build" --target ballercade_libfuturo_gate
ctest --test-dir "$fit_build" --output-on-failure --stop-on-failure \
  --no-tests=error -R '^ballercade_libfuturo_(fit|boundaries)$'
rm -rf "$fit_build"
```

`BALLERCADE_LIBFUTURO_FIT` is off by default. The fit build fetches clean source
inside the selected build directory, verifies the public origin, full commit,
and clean worktree before adding LibFuturo, then lets LibFuturo's own CMake
configuration fetch and verify its pinned Nesturbator dependency. Optional
Muhtari and GabbaBoy providers, the experimental Nesturbator package, and the
web route are disabled. LibFuturo's own tests are not registered in the
Ballercade CTest suite. Only the explicitly requested Ballercade targets are
built; the two fit tests carry the `ballercade` label.

The local source test at the v0.1.0 pin (history) used the following exact
inputs:

| Item | Observed identity |
| --- | --- |
| LibFuturo | tag `v0.1.0`, commit `5b290d6c5a6df08a27b491e7e94346aad6a6250a`, public origin `https://github.com/szTheory/libfuturo.git` |
| Transitive core | Nesturbator `v0.1.12`, commit `2338608ab184f040620a30d17756f5e06a42d4e3`, public origin `https://github.com/szTheory/nesturbator.git` |
| LibFuturo source build ID | `sha256:fa832e649b0bf74cfe6ff3a97ba9fba81d631ac13c9911dbd480aab88cb07c18` |
| Generated boot fixture | 8,192 bytes; SHA-256 `2f17e00fc083be6ac9988ed8f574d6b10e88724475d619b36e9e7cd580a61c56` |
| Generated cart fixture | 8,192 bytes; SHA-256 `aae7b80e51a78cd887f9fc901d88516bcaa2459f8ebe9dcd8e7ffb2385725c79` |
| Build environment | Darwin 25.6.0 arm64, AppleClang 21.0.1, CMake 4.4.3, Ninja 1.13.2 |
| Result | Actual SDK control and Ballercade reference fit passed; see `ballercade_libfuturo_fit` and `ballercade_libfuturo_boundaries`. |

The fixture files are generated in the build directory by Ballercade's own
fixture generator. They are synthetic test material, not historical firmware
or game data.

## Actual pinned SDK control

`tests/test_libfuturo_fit.c` links the real `libfuturo::libfuturo` target and
calls its public `lf_*` functions. At the selected build identity, the SDK
reports the built-in `synthetic-v1` profile with configuration
`synthetic-default`, API and behavior revision 1, 2×2 Gray8 video, mono native
S16 at 8,000/1 Hz, synthetic-step work units, a four-unit call maximum, an
eight-unit cumulative limit, and zero overshoot. It reports logical input,
bounded execution, software video, and audio as supported for that profile.

The test creates an actual SDK instance, loads its documented four-byte
`LFT1` content, sets the two supported button bits, and advances four units. It
checks the exact 2×2 Gray8 bytes `04 10 03 14`, the eight scalar audio values
from `64,-64` through `256,-256`, and the reported work and format fields. The
actual API lookups for `ballercade-astrocade-home-v1` return
`LF_INVALID_ARGUMENT`; capability lookup clears `supported` to zero, and
creation returns no instance. For the known `synthetic-v1` profile,
`synthetic-default` passed as an explicit configuration returns
`LF_UNSUPPORTED`. This distinguishes an absent profile from a rejected
configuration of an existing profile.

These results establish the behavior of the pinned source build only. The
proposed Ballercade identifier is not present in that source build.

## Ballercade reference projection

`tests/libfuturo_projection.c` exports only `ballercade_fit_*` symbols and
uses the pinned header's `lf_*` contract types. It calls the native Ballercade
interface directly. It is not an implementation of the SDK's profile
registry, provider discovery, or dynamic provider loading.

The test builds a 16,404-byte synthetic envelope from the generated fixture
files. Its 20-byte header is `BCF1`, `FW00`, little-endian firmware length,
`CA00`, and little-endian cart length. Both lengths are exactly 8,192. The
payloads are the generated firmware followed immediately by the generated
cart; there is no gap or trailing byte. The projection validates the total
extent, fixed magic, descriptor tags, descriptor order, and both lengths
before calling `ballercade_load` with separate firmware and cart spans. The
test compares both payload spans to the independently read generator outputs.

The local reference profile proposes:

| Contract field | Projection value |
| --- | --- |
| Profile / configuration | `ballercade-astrocade-home-v1` / `ballercade-home-default` |
| Input sample point | Start of each advance; bit 0 is Right and bit 1 is Trigger |
| Work | One completed frame per positive call; maximum one per call and eight cumulative per instance; zero overshoot |
| Time | `LF_TIME_FRAME`; exact steady rate `14318181/238420` frames per second |
| Core ticks | `core_ticks_valid=0`, cumulative ticks zero; the SDK has no portable Z80 tick unit |
| Video | RGB24, 160×102, minimum stride 480 bytes; extent is `(height - 1) * stride + 480` |
| Audio | Interleaved mono S16 at 48,000/1 Hz; at most 800 scalar values per call |

For a positive call the reference advances the native machine only through its
next completed raster frame. The first frame uses 29,803 Z80 T-states; later
frame intervals alternate between 29,802 and 29,803. This phase-dependent count is why the projection
reports completed frames and leaves generic core ticks invalid. The test
compares the projected RGB24 image and all produced S16 bytes to a separate
native instance driven with the same generated pair and Right/Trigger input.

The projection checks work and input before outputs. A zero-work call succeeds
without buffers and does not advance. It then rejects a per-call request above
one, an unloaded instance, work beyond the cumulative eight-frame limit,
unsupported input bits, invalid or overflowing stride, short video/audio
capacity, and malformed envelope spans. Invalid envelopes are refused before
the native load call. A successful call with valid adjacent, aligned output
regions verifies the padded video rows, exact extent, audio bytes, and intact
guards. After rejected envelope loads, the next frame still matches the
separate native instance.

## Contract gaps and upstream proposals

Each proposal below is tied to the named CTest case. The first source build
does not provide any Ballercade profile. The direct provider and installed-consumer
route that followed are in the [qualification record](libfuturo-qualification.md).

The [v2 contract proposal](libfuturo-contract-v2-proposal.md) is the additive
upstream design that addresses the typed-media, guest-tick and
controller-topology gaps in this table. It keeps the single-span load path for
existing profiles and promises that v1 callers stay accepted.

| Gap and evidence | Proposed upstream contract |
| --- | --- |
| **Profile discovery / registration.** `ballercade_libfuturo_fit` calls real `lf_get_profile`, `lf_get_capability`, and `lf_create` with the proposed ID. The pinned source returns `LF_INVALID_ARGUMENT`, zero support, and no instance. | Document or expose a provider-registration path for a stable profile ID. Register `ballercade-astrocade-home-v1` only with a complete profile contract. An absent ID should remain distinguishable from a known profile with an unsupported configuration. |
| **Firmware and cart identity.** `ballercade_libfuturo_boundaries` proves the projection's BCF1 descriptor order and checks that each generated payload occupies the corresponding exact slot. The actual `lf_load_request` has one content span, so the envelope is an adapter-owned serialization layer. | Add typed media slots with stable slot identifiers, declared order, extent, and content identity. Let a host submit firmware and cart as separate borrowed spans, with the provider copying them before returning success. Preserve the single-span API for profiles that need only one item. |
| **Frame time versus Z80 T-states.** The fit test reports frame units and leaves `core_ticks_valid` zero. The current time-unit enum has synthetic steps, frames, and NES half-master ticks, but no generic Z80 T-state unit. | Add a documented generic guest tick or provider-defined time-unit contract, including a stable unit identifier and exact rate where meaningful. Keep frame work and cumulative core ticks in separately valid fields. The proposed Ballercade provider should identify T-states explicitly rather than relabel them as frames. |
| **Controller topology.** `ballercade_libfuturo_fit` demonstrates only Right and Trigger as two digital bits. `lf_input.buttons` is one flat 32-bit mask; it cannot describe four ports, four absolute rotary values, or a keypad bitmap. | Describe input topology in profile metadata and accept per-port digital masks, absolute rotary values, and keypad state as distinct fields. State the sampling point and supported bits for each device. Preserve the current compact bitmask for simple two-button providers. |
| **AV format and exact capabilities.** The real synthetic control reports Gray8 2×2 and 8 kHz mono S16. The projection proposes RGB24 160×102 and 48 kHz mono S16. The source build's broad software-video/audio capability bits do not promise those formats or sizes. | Make pixel format, dimensions, stride, audio encoding, sample rate, and channel layout discoverable profile fields. Capability queries should answer for the selected profile/configuration and the declared formats should match successful run results. |

The boundary test also records the pinned SDK's actual status ordering. A null
or absent profile is `LF_INVALID_ARGUMENT`; a known profile with an unsupported
configuration or known-but-unsupported capability returns `LF_UNSUPPORTED`
with cleared support; an unknown capability enum is `LF_INVALID_ARGUMENT`.
The projection has its own `ballercade_fit_status`: null records and malformed
envelopes are `BALLERCADE_FIT_INVALID_ARGUMENT`, an unknown projection profile
is `BALLERCADE_FIT_UNSUPPORTED_PROFILE`, short output is
`BALLERCADE_FIT_INSUFFICIENT_CAPACITY`, and exceeded work is
`BALLERCADE_FIT_WORK_LIMIT`. It accepts zero work before checking loaded state
or output spans, but still rejects an unsupported input bit first.

## Evidence limits

The source control proves the exact pinned static SDK build and its built-in
synthetic profile. The reference projection proves that Ballercade's own
native interface can be mapped through the proposed frame, digital input,
RGB24, and S16 contract for generated content. It does not prove SDK provider
registration, production firmware/cart compatibility, a relocated install,
frontend behavior, or a real libfuturo provider. No owner firmware, game bytes,
or raw play logs enter the public build.
