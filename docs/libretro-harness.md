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
  -R '^ballercade_libretro(_boundaries|_graphics)?$'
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

| Role | Size | SHA-256 |
| --- | ---: | --- |
| Firmware (`ballercade-boot.bin`) | 8,192 bytes | `2f17e00fc083be6ac9988ed8f574d6b10e88724475d619b36e9e7cd580a61c56` |
| Cartridge (`ballercade-cart.bin`) | 8,192 bytes | `aae7b80e51a78cd887f9fc901d88516bcaa2459f8ebe9dcd8e7ffb2385725c79` |

For each test, the harness creates a private temporary system directory and
writes the generated firmware there as `ballercade-boot.bin`. It passes the
generated cartridge through `retro_game_info.data` and `.size` with a null
`.path`, as allowed when `need_fullpath` is false. It removes the temporary
firmware and directory when the test exits.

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
- Each load requires a non-null raw cart of exactly 4 KiB or 8 KiB, a readable
  firmware file of exactly 8 KiB, a system directory, and successful
  `RETRO_PIXEL_FORMAT_XRGB8888` negotiation. Refused loads leave an existing
  machine active and emit no video or audio callback.
- The reported active image is 160 × 102 pixels. Native RGB24 pixels are
  converted to native-endian packed XRGB8888 values (`0x00RRGGBB`) with a
  640-byte pitch. The reported frame rate is derived from the stock profile's
  rational raster timing: `(14,318,181 / 8) / (59,605 / 2)` frames per second.
- Input is polled once per loaded `retro_run`. The RetroPad D-pad maps to the
  four player-one direction switches, and RetroPad A maps to the trigger.
  RetroPad X, Y and B
  press Astrocade keypad 1, 2 and 3, respectively. Both sets of keyboard
  digits (number row and numeric pad) press keypad 0–9. In RetroArch, use Game
  Focus if a frontend hotkey consumes a digit. An unavailable or unsupported
  controller device is neutral. [Libretro input guide](https://docs.libretro.com/guides/input-and-controls/)
- Native mono S16 samples at 48 kHz are duplicated to left and right. The core
  uses the stereo batch callback when registered and otherwise sends each pair
  through the scalar callback.
- `retro_reset`, `retro_unload_game`, and `retro_deinit` cover reset and normal
  lifecycle cleanup. Save-state exports report size zero and reject requests;
  special loads return false; cheats are no-ops; memory exports return null
  and size zero. The region export reports NTSC.
- A refused load says why, through a frontend message and an error log line.
  The text names the expected firmware file but no directory.

`ballercade_libretro` exercises normal frame callbacks and renders the keypad
columns and controller switches from guest I/O. It checks both sets of
keyboard digits, the three RetroPad keypad shortcuts, the four directions,
the trigger, remapping labels, simultaneous input, release and disabled input.
The separate
`ballercade_libretro_boundaries` case checks malformed and absent content,
firmware sizes 8,191 / 8,192 / 8,193 bytes, unavailable system-directory and
pixel-format support, callback quiescence after unload, reset/reload replay,
unsupported input neutrality, and scalar audio delivery. Both compare callback
video and audio with the same generated pair on the native API.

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
