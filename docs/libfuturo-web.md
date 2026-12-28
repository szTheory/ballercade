# Web module for LibFuturo

Ballercade builds as a LibFuturo web module, `libfuturo-astrocade.mjs` and
`libfuturo-astrocade.wasm`, from public pins. It is experimental. No player
registers it yet and no Ballercade release contains it. The
[native LibFuturo provider](libfuturo-qualification.md) is a separate route with
its own profiles and container.

The module is LibFuturo's unmodified browser bridge linked with Ballercade's
adapter, `src/host/libfuturo_web.c`, which implements the public `lf_*`
functions. The LibFuturo release, its commit and the Emscripten image are pinned
in `cmake/WebModulePins.cmake`.

## Identifiers

These can still change before the module is first registered.

| Item | Value |
| --- | --- |
| Profile | `ballercade-astrocade-home-web-v1` |
| Configuration | `ballercade-home-default` |
| Core | `ballercade` |
| Module | `libfuturo-astrocade` |
| Version | `1.8.0-dev` |
| Build ID | `web-ballercade-1.8.0-dev-v1` |
| API, ABI and behaviour revision | 1 |
| Content container | `BCPK`, version 1 |

The picture is 160x102 RGB24 with square pixels, at 14318181/238420 frames per
second (about 60.05 Hz). Audio is 48 kHz mono signed 16-bit, 799 or 800 samples
per frame. One advance runs one frame and samples input when it starts.

## Input

One 32-bit mask carries player one's controls and the console keypad.

| Bits | Control |
| --- | --- |
| 0 to 4 | Up, down, left, right, trigger |
| 5 | Turn the knob down |
| 6 | Turn the knob up |
| 7 | Reserved. An advance with this bit set is refused |
| 8 to 31 | The 24 keypad keys |

The keypad digits 0 to 9 are at these bits:

| Digit | 0 | 1 | 2 | 3 | 4 | 5 | 6 | 7 | 8 | 9 |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| Bit | 25 | 30 | 24 | 18 | 29 | 23 | 17 | 28 | 22 | 16 |

For the legends of all 24 keys, see the keypad table in the
[stock home profile](stock-home.md). A web bit is the table's bit plus 8. Games
start from a keypad digit and the player has no on-screen keypad, so a player
needs a key map for them.

The knob rests at 128 and runs from 0 to 255. Each frame with a knob bit held
moves it by 2. Down applies before up and each stops at its end, so holding both
differs from holding neither only near the bottom stop: a knob at 0 or 1 goes
to 2. Loading content returns the knob to 128. There is no second player.

## Content

The module takes one buffer holding a BIOS image and a cartridge image.

| Offset | Bytes | Content |
| --- | --- | --- |
| 0 | 4 | `BCPK` |
| 4 | 4 | Version, 1 (little-endian) |
| 8 | 4 | BIOS length, 8192 (little-endian) |
| 12 | 4 | Cartridge length, 2048, 4096 or 8192 (little-endian) |
| 16 | | BIOS bytes, then cartridge bytes |

Pack one from your own files:

```sh
python3 -I tools/pack-web-content.py --firmware BIOS --cart CART --output .local/game.bcpk
```

A container holds your BIOS and cartridge. Keep it in `.local/`, which Git
ignores, or outside the checkout.

A load is refused with these `lf_status` values:

| Content | Status |
| --- | --- |
| More than 16400 bytes | `LF_LIMIT_EXCEEDED` (3) |
| Shorter than 16 bytes, or without the `BCPK` magic | `LF_INVALID_ARGUMENT` (1) |
| A version other than 1 | `LF_UNSUPPORTED` (2) |
| A BIOS or cartridge length not listed above | `LF_UNSUPPORTED` (2) |
| A total size other than 16 plus both lengths | `LF_INVALID_ARGUMENT` (1) |

## Build and check

The build needs a running Docker daemon, Git, curl, tar, a C compiler, Python 3
and network access to GitHub and Docker Hub for the pinned inputs. The check
needs Node; CI uses the Node that its runner provides. No firmware or game
files are read, and neither command installs packages.

```sh
sh tools/build-web-module.sh build/web
node tools/check-web-module.mjs build/web
```

The output folder holds the two module files, `core.json`, `build-info.txt`,
five generated fixtures in `fixtures/` and the licence notices in `licenses/`.
Keep `licenses/` with the module. `source/` and `build/` are working folders.

The build replaces entries in the output folder, so it accepts only an empty
folder or one an earlier build marked with `.web-module-output`. Inside this
checkout the folder must be under `build/`, and it cannot be inside
`LIBFUTURO_SOURCE`.

The check compares the module with `core.json`, offers it malformed containers,
reports the mean and worst milliseconds per frame for each fixture, and runs
`fp run` three times per fixture against the hashes in
`tests/libfuturo_web/expected.json`. Those hashes come from the native machine.
Timings are reported and have no threshold. The `web-module` CI job runs both
commands and adds `--require-pinned`, which refuses a `LIBFUTURO_SOURCE`
build.

To build against a local LibFuturo checkout, so its current bridge can be tried:

```sh
LIBFUTURO_SOURCE=path/to/libfuturo sh tools/build-web-module.sh build/web-local
node tools/check-web-module.mjs build/web-local
```

The checkout is only read, and its tracked files are used as they are on disk.
`build-info.txt` records its revision and `libfuturo_pinned=no`: such a build
is not the pinned one.

## Run it with fp run

`fp run` comes with the fetched LibFuturo source and needs no registration:

```sh
node build/web/source/libfuturo/scripts/fp run \
  --module build/web/libfuturo-astrocade.mjs \
  --content build/web/fixtures/tone.bcpk \
  --frames 120 --input tests/libfuturo_web/tone.input \
  --repeat 3 --audio-rate 48000
```

An input script has one frame or frame range and a mask on each line, such as
`20-39 0x08`.

## Limits

- You supply the BIOS and the cartridge. Neither is included.
- The BIOS is checked for its size only.
- Through the module, a refused load leaves no game loaded: the bridge unloads
  the running game before it validates the new content. Load again. The
  adapter's own `lf_load` keeps the session.
- There is no battery save and there are no snapshots.
- `lf_capture_snapshot` on loaded content returns `LF_BUFFER_TOO_SMALL` for a
  capacity of 0 and `LF_UNSUPPORTED` for any other. The pinned header gives a
  short capacity the first status, and with no snapshot extent only 0 is short.
  The native provider returns `LF_UNSUPPORTED` for both. The bridge asks for the
  snapshot size first, which is unsupported, so it does not reach this call.
- Player registration, browsers, Electron, Steam Deck and behaviour with a real
  BIOS are untested.
