# Control profiles

This document is the public contract for Ballercade's Libretro control policy:
the shipped preset, how a preset is selected, the owner-local override map, and
what the project can honestly claim about title coverage.

## Scope and coverage

The only shipped preset is `default`, which is byte-identical to the alpha.4
banked layout. The qualified-title list is **empty**. No per-title preset ships
in this release because no playtest or rights-cleared fixture verifies a
per-title binding yet. Every cartridge, including a table row that names
`default`, resolves to the same safe layout.

Two pads play under the active preset. Player two reaches guest ports 1–3 with
its own port-1 descriptors, while the keypad is shared and the knobs stay on
player one's pad. An unsupported controller device is refused visibly once per
actual device change and then continues on neutral input; it is never silently
neutral.

Title coverage has two parts:

- **PRESET-05 is vacuous while the qualified list is empty.** It constrains the
  preset of each *qualified* title to reach keypad digits without a bank
  modifier. No title is qualified, so no preset is required to satisfy it. The
  `default` preset's Start/L3/R3 bank modifiers are compatibility behavior and
  are not presented as PRESET-05 compliance.
- **PRESET-06 and PRESET-07 are substantively satisfied by `default`.** The
  L/R/L2/R2 shoulder bindings reach the rotary knob in every preset
  (PRESET-06), and no shipped per-title preset requires Start, Select, L3 or R3,
  so the safe default's existing modifiers stay as they are (PRESET-07). The
  Libretro harness's bank and knob matrices prove both.

### Exercised carts

Six identities are exercised against the `default` preset:

| Cart | Source | Resolution |
| --- | --- | --- |
| `generated-cart-v1` | `data/controls/generated_fixtures.tsv` | table row, reason `identity` |
| `generated-cart-2k` | `data/controls/generated_fixtures.tsv` | table row, reason `identity` |
| `generated-cart-4k` | `data/controls/generated_fixtures.tsv` | table row, reason `identity` |
| `generated-cart-4k-prefix-8k` | `data/controls/generated_fixtures.tsv` | table row, reason `identity` |
| Owner-exercised cart (not named) | owner-local media | no table row, reason `fallback` |
| Second owner-exercised cart (not named) | owner-local media | no table row, reason `fallback` |

The two owner-exercised carts are not named and their digests are never
recorded here. They fall back to `default` by the identity rule: a cart with no
shipped table row and no local map entry resolves to the safe layout.

## Shipped preset: `default`

The `default` preset is the alpha.4 layout expressed as data. The host adapter
polls these RetroPad buttons and applies them through the shared evaluator.

| RetroPad control | Astrocade function |
| --- | --- |
| D-pad up / down / left / right | Player-one direction switches |
| A | Player-one trigger |
| X / Y / B | Keypad 1 / 2 / 3 aliases |
| L / R | Player-one knob down / up |
| L2 / R2 | Player-two knob down / up |
| Start or L3 | Numbers bank modifier |
| R3 | Functions bank modifier |

While a bank modifier is held, movement and the trigger are suppressed and the
D-pad and face buttons reach the calculator keys. Numbers wins when Start/L3 and
R3 are held together. Releasing the modifier restores ordinary play without
latching a key. Select is never polled; a handheld frontend reserves it for
hotkeys. Keyboard digits 0–9 on the number row and numeric pad stay direct and
unchanged in every preset.

### Player two

A second RetroPad on port 1 plays under the same active preset. Its D-pad
directions and trigger drive guest ports 1, 2 and 3, so player one's port 0 is
never touched by player two. The keypad is shared: player two's X, Y and B
aliases and its bank modifiers OR into the same 24-bit keypad field. The
rotary knobs stay on player one's pad: L, R, L2 and R2 are the only knob
controls, so a second pad cannot double-step the shared dial. Port 1 carries
its own descriptors (`Player 2 Move Up`, `Move Down`, `Move Left`, `Move Right`
and `Player 2 Trigger`).

## Selection precedence

Selection happens once per successful load. The first matching step wins:

1. **Core option** — a value naming a shipped preset id resolves with reason
   `option`.
2. **Local map** — a map entry whose `<40-hex>` digest equals the cart's
   identity resolves with reason `map`.
3. **Shipped table** — a generated table row for the identity resolves with
   reason `identity`.
4. **Default** — the safe layout resolves with reason `fallback`. An option
   value that names no shipped preset and reaches this step reports
   `option-unknown` instead of pretending it was `auto`.

The resolved preset and reason appear once per load in the single identity
`RETRO_LOG_INFO` line, for example `preset=default reason=identity`. An unknown
cart logs its size, preset and reason and never a digest. No frame re-registers
the option or re-resolves the preset.

## Core option

| Property | Value |
| --- | --- |
| Key | `ballercade_control_preset` |
| Values | `auto`, `default` |
| Default | `auto` |

`auto` uses the cartridge identity and the precedence above. `default` forces
the safe layout. The option is registered once at load through the pinned
Libretro core-options V2 path, with V1 and V0 fallbacks, and the list never
changes at runtime.

The key is a stable, user-facing contract: RetroArch stores a per-content `.opt`
override keyed by it, so renaming the key later breaks existing user
configuration. The core never writes `.opt`, remap or configuration files; the
frontend owns them.

## Local override map

The map is an owner convenience, not a second source of truth for shipped
titles. It is opt-in by presence and read once at load from the frontend system
directory as `ballercade-controls.txt`.

### Grammar

```text
# comment line
sha1 <40-hex> <preset-id>
```

- Each data line has exactly three whitespace-separated fields: the literal
  `sha1`, a 40-character lowercase hex digest, and a shipped preset id.
- Lines whose first non-space character is `#` are comments. Blank lines are
  ignored. CRLF line endings are tolerated.
- A line longer than 256 bytes is rejected, including an over-long comment or
  blank line. The map is bounded to 64 KiB and 256 entries.
- A duplicate digest is allowed; the last matching line wins.
- An unknown preset id skips that line. Unknown lines are counted, not fatal.

### Bounds and failure behavior

The map is bounded and non-fatal on every error. Each condition logs exactly one
bounded `RETRO_LOG_WARN` line that never names a path or a digest, then falls
back to the shipped table.

| Condition | Behavior |
| --- | --- |
| Map absent | One warning; shipped table and default |
| Map unreadable | One warning; shipped table and default |
| Map over 64 KiB | One warning; parse the prefix up to the last complete line |
| Map over 256 entries | One warning; keep the first 256 valid entries |
| Malformed or unknown-id line | One warning; skip the offending lines |

An unsupported controller device is not a map failure. It produces one visible
`Ballercade: unsupported controller device` message and one error log on the
first run after an actual device change (or refuses the load if the device is
already unsupported), then continues on neutral input so the session is not
frozen. A repeated identical device set does not re-arm the refusal.

## Provenance and privacy

The shipped table is generated from the pinned CC0 MAME software list and
Ballercade's own generated fixtures. Those entries and their provenance are
public. Commercial identities belong only in the owner-local map, which
`.gitignore` excludes and which CI asserts is untracked. The code, the option
key and the map format are public; private entries are not.

## See also

- [Libretro synthetic harness](libretro-harness.md)
- [Steam Deck candidate](steam-deck-candidate.md)
