# Libretro synthetic harness

The public Libretro gate dynamically loads the same module a frontend would
load. It uses only Ballercade-generated firmware and cartridge bytes; it does
not bundle or read historical ROMs, commercial games, or owner-local files.

## Build and run

Enable the Libretro module and its harness explicitly. The option is off by
default and is supported on macOS and Linux.

```sh
build_dir=$(mktemp -d /tmp/ballercade-libretro.XXXXXX)
trap 'rm -rf "$build_dir"' EXIT
cmake -S . -B "$build_dir" -DBALLERCADE_LIBRETRO=ON
cmake --build "$build_dir" --target ballercade_libretro_gate
ctest --test-dir "$build_dir" --output-on-failure \
  -R '^ballercade_libretro(_boundaries|_graphics|_options|_players)?$'
```

The CMake module target is `ballercade_libretro`; it produces
`ballercade_libretro.so` in the build tree. CTest passes that exact target file
to `ballercade_libretro_tests`, which opens it with the platform dynamic loader
and resolves its ABI exports. The harness links the native machine as an
independent output baseline; it does not link the Libretro module.

The pinned API header is fetched into the build tree from libretro-common
commit `ae22debd425c33fe355ac2e51d9a140d7e8b3fa6`. Its required SHA-256 is
`469b0fbe2919ca9f5372b48a94ff8af51f70ee00c364798ec70670ecf6b7f9da`. CMake
checks the digest during configuration and on every build. The header's
upstream MIT notice remains at its top in the acquired build-tree copy.

## Synthetic fixture identity

The harness uses the original generated pair from `tests/generate_fixture.c`:

| Role | Size | SHA-256 | SHA-1 |
| --- | ---: | --- | --- |
| Firmware (`ballercade-boot.bin`) | 8,192 bytes | `2f17e00fc083be6ac9988ed8f574d6b10e88724475d619b36e9e7cd580a61c56` | — |
| Cartridge (`ballercade-cart.bin`) | 8,192 bytes | `aae7b80e51a78cd887f9fc901d88516bcaa2459f8ebe9dcd8e7ffb2385725c79` | `0dddd11c52c20a7e35962884368c622762d50498` |

For each test, the harness creates a private temporary system directory and
writes the generated firmware there as `ballercade-boot.bin`. It passes the
generated cartridge through `retro_game_info.data` and `.size` with a null
`.path`, as allowed when `need_fullpath` is false. It removes the temporary
firmware and directory when the test exits.

The adapter computes the cart identity once per successful load and logs it
once at `RETRO_LOG_INFO`: the cart size, the 40-hex SHA-1, the resolved preset
id and the resolution reason, for example `preset=default reason=identity`. An
unknown cart logs only the size, `preset=default` and `reason=fallback`, never a
digest. The reason values are `option`, `option-unknown`, `map`, `identity` and
`fallback`, matching the option-over-map-over-table-over-default precedence in
[control profiles](control-profiles.md). Frames, resets and unloads never
recompute the identity or re-resolve the preset, and a filename or path never
selects a row.

A local frontend uses the same roles: put the selected 8 KiB firmware in its
system directory under `ballercade-boot.bin`, then load cartridge content
through the frontend's normal in-memory Libretro content path. The test harness
documents only the synthetic route; it does not qualify historical content.

## Exercised ABI subset

- The module reports Libretro API/ABI major version `1`. This integer is the
  compatible API level, not a semver release number.
- The core advertises `need_fullpath=false`, reads exactly 8 KiB of firmware
  from `RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY`, and passes the borrowed cart
  span directly to `ballercade_load`. Only this host adapter opens the firmware
  file; the native machine stays path-agnostic.
- Each load requires a non-null raw cart of exactly 2 KiB, 4 KiB or 8 KiB, a
  readable firmware file of exactly 8 KiB, a system directory, and successful
  `RETRO_PIXEL_FORMAT_XRGB8888` negotiation. Refused loads leave an existing
  machine active and emit no video or audio callback.
- The core registers `ballercade_control_preset` once at load through
  `RETRO_ENVIRONMENT_SET_CORE_OPTIONS_V2` (67) after querying
  `RETRO_ENVIRONMENT_GET_CORE_OPTIONS_VERSION` (52), falling back to
  `SET_CORE_OPTIONS_INTL` (54) and then `SET_VARIABLES` (16). It reads
  `GET_VARIABLE` (15) once. The value list is `auto` and `default` with default
  `auto`. The core never writes `.opt`, remap or configuration files.
- The optional local map `ballercade-controls.txt` is read once from the same
  system directory, bounded to 64 KiB, 256 entries and 256 bytes per line, and
  is non-fatal: an absent, unreadable, truncated or malformed map logs one
  bounded `RETRO_LOG_WARN` and falls back to the shipped table.
- The reported active image is 160 × 102 pixels. Native RGB24 pixels are
  converted to native-endian packed XRGB8888 values (`0x00RRGGBB`) with a
  640-byte pitch. The reported frame rate is derived from the stock profile's
  rational raster timing: `(14,318,181 / 8) / (59,605 / 2)` frames per second.
- Input is polled once per loaded `retro_run` and applied through the active
  preset, which is resolved once at load from the core option, local map,
  shipped table or `default`. Under the shipped `default` preset, with no bank
  modifier held, the RetroPad D-pad maps to the four player-one direction
  switches, RetroPad A maps to the trigger, and RetroPad X, Y and B press
  Astrocade keypad 1, 2 and 3.
  Hold Start or L3 to select the numbers bank; hold R3 to select the functions
  bank. If both are held, numbers wins. While either bank is held, movement and
  the trigger are suppressed, and releasing the modifier restores them without
  latching a key. Select is never used. Both sets of keyboard digits (number row
  and numeric pad) press keypad 0–9 independently of the bank. In RetroArch, use
  Game Focus if a frontend hotkey consumes a digit. An unsupported controller
  device is refused visibly instead of silently accepted: the core shows one
  `Ballercade: unsupported controller device` message and logs one error on the
  first run after the change, then continues the frame on neutral input so the
  session is not frozen. A repeated identical device set does not re-arm the
  refusal. A load requested while port 0 is neither Joypad nor Keyboard is
  refused with the same message. [Libretro input guide](https://docs.libretro.com/guides/input-and-controls/)
- Player two on port 1 plays under the same active preset. Its D-pad
  directions and trigger reach guest ports 1, 2 and 3 and leave player one's
  port 0 alone. Its X, Y and B aliases and its bank modifiers OR into the
  shared keypad. The knobs stay on player one's L, R, L2 and R2, so a second
  pad cannot move the dials. Port 1 carries the descriptors `Player 2 Move Up`,
  `Player 2 Move Down`, `Player 2 Move Left`, `Player 2 Move Right` and
  `Player 2 Trigger`.
- Native mono S16 samples at 48 kHz are duplicated to left and right. The core
  uses the stereo batch callback when registered and otherwise sends each pair
  through the scalar callback.
- `retro_reset`, `retro_unload_game`, and `retro_deinit` cover reset and normal
  lifecycle cleanup. Save-state exports report size zero and reject requests;
  special loads return false; cheats are no-ops; memory exports return null
  and size zero. The region export reports NTSC.
- A refused load says why, through a frontend message and an error log line.
  The text names the expected firmware file but no directory.

### Keypad bank layout

The RetroArch descriptors name the three modifiers `Numbers Keypad (Start)`,
`Numbers Keypad (L3 Fallback)` and `Functions Keypad (R3)`. Each bank places
twelve keys on the same D-pad and face-button positions:

| Position | Numbers bank (Start or L3) | Functions bank (R3) |
| --- | --- | --- |
| D-pad up-left | 1 | % |
| D-pad up | 2 | ÷ |
| D-pad up-right | 3 | × |
| D-pad left | 4 | − |
| A (center) | 5 | + |
| D-pad right | 6 | C |
| D-pad down-left | 7 | CE |
| D-pad down | 8 | MR |
| D-pad down-right | 9 | MS |
| B | 0 | CH |
| X | . | ↑ |
| Y | = | ↓ |

A diagonal requires exactly its two directions, and holding three or more
directions, or an opposite pair, emits no keypad direction.

`ballercade_libretro` exercises normal frame callbacks and renders the keypad
columns and controller switches from guest I/O. It checks both keypad banks,
both sets of keyboard digits, the three RetroPad keypad shortcuts, the four
directions, the trigger, remapping labels, simultaneous input, release and
disabled input. The separate
`ballercade_libretro_boundaries` case checks malformed and absent content,
firmware sizes 8,191 / 8,192 / 8,193 bytes, unavailable system-directory and
pixel-format support, callback quiescence after unload, reset/reload replay,
the unsupported-device refusal with neutral continuation, and scalar audio
delivery. The
`ballercade_libretro_options` case checks the V2, V1 and V0 registration paths;
the `auto`/`default` value list and `auto` default; the `option`,
`option-unknown`, `map`, `identity` and `fallback` reasons; one INFO line and
one success message per load, none repeated by a frame; and the absent, CRLF,
comment-only, malformed, unknown-id, duplicate, truncated and over-256-line map
conditions with their warning counts. The `ballercade_libretro_players` case
drives ports 0 and 1 together, reads guest ports 0–3 from the witness program,
and checks the port-1 descriptors, the shared keypad, the keyboard-digit
invariant, the one-shot unsupported-device refusal and the absence of input
queries after unload. All cases compare callback video and audio with the same
generated pair on the native API.

The `ballercade_libretro_graphics` case uses a generated cartridge. The
cartridge, its named addresses and the literal per-frame expectations live in
`tests/graphics_cart.h`, which includes nothing from the public API header.
`tests/generate_graphics_cart.c` builds it into a file for the native runner and
for later reference comparison. The expected bytes were derived by hand from the
documented transforms and are never regenerated from candidate output. The
cartridge takes a scanline interrupt each frame,
draws with expansion, shift, flop and XOR, and reads port `0x08`. For three
frames the case checks the Libretro pixels and peak sample against literal
values and compares both routes.
