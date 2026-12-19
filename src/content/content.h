#ifndef BALLERCADE_CONTENT_H
#define BALLERCADE_CONTENT_H

/* Pure host-side content module: cart identity and the generated control
   table. Includes the public contract only; no IO, no allocation, no
   libretro/libfuturo symbols. */

#include "ballercade.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define BALLERCADE_SHA1_BYTES 20
#define BALLERCADE_SHA1_HEX_CHARS 40

typedef struct ballercade_cart_identity {
    uint32_t size;
    uint8_t sha1[BALLERCADE_SHA1_BYTES];
} ballercade_cart_identity;

typedef struct ballercade_control_row {
    uint32_t size;
    const char *sha1_hex;
    const char *shortname;
    const char *description;
    const char *preset_id;
    const char *cloneof;
    const char *provenance;
} ballercade_control_row;

void ballercade_sha1(const uint8_t *data, size_t size,
                     uint8_t digest[BALLERCADE_SHA1_BYTES]);
bool ballercade_identity_compute(ballercade_span cart,
                                 ballercade_cart_identity *out);
void ballercade_identity_hex(const ballercade_cart_identity *identity,
                             char hex[BALLERCADE_SHA1_HEX_CHARS + 1]);
bool ballercade_identity_equal(const ballercade_cart_identity *left,
                               const ballercade_cart_identity *right);
const ballercade_control_row *ballercade_control_lookup(
    const ballercade_cart_identity *identity);
const ballercade_control_row *ballercade_control_find_shortname(
    const char *shortname);
size_t ballercade_control_row_count(void);
const ballercade_control_row *ballercade_control_row_at(size_t index);

/* Neutral RetroPad buttons. The values are also the bit positions used by the
   preset evaluator's held-button mask, so they are stable data, not host ABI. */
typedef enum ballercade_pad {
    BALLERCADE_PAD_UP = 0,
    BALLERCADE_PAD_DOWN,
    BALLERCADE_PAD_LEFT,
    BALLERCADE_PAD_RIGHT,
    BALLERCADE_PAD_A,
    BALLERCADE_PAD_B,
    BALLERCADE_PAD_X,
    BALLERCADE_PAD_Y,
    BALLERCADE_PAD_L,
    BALLERCADE_PAD_R,
    BALLERCADE_PAD_L2,
    BALLERCADE_PAD_R2,
    BALLERCADE_PAD_START,
    BALLERCADE_PAD_L3,
    BALLERCADE_PAD_R3,
    BALLERCADE_PAD_COUNT
} ballercade_pad;

#define BALLERCADE_DIRECTION_UP (1u << 0)
#define BALLERCADE_DIRECTION_DOWN (1u << 1)
#define BALLERCADE_DIRECTION_LEFT (1u << 2)
#define BALLERCADE_DIRECTION_RIGHT (1u << 3)

#define BALLERCADE_PRESET_VERSION 1u
#define BALLERCADE_PRESET_DEFAULT_ID "default"
#define BALLERCADE_CONTROL_OPTION_KEY "ballercade_control_preset"
#define BALLERCADE_CONTROL_OPTION_AUTO "auto"
#define BALLERCADE_KNOB_STEP 2
#define BALLERCADE_KNOB_REST 128

typedef enum ballercade_binding_kind {
    BALLERCADE_BINDING_DIRECT = 0,
    BALLERCADE_BINDING_KEYPAD_ALIAS,
    BALLERCADE_BINDING_ROTARY
} ballercade_binding_kind;

typedef struct ballercade_binding {
    ballercade_pad pad;
    ballercade_binding_kind kind;
    uint8_t index;       /* Port for a direct binding, rotary index for a rotary one. */
    uint8_t guest_bits;  /* Player-switch bits written to the port. */
    uint8_t keypad_bit;  /* Keypad bit for an alias or bank entry. */
    int8_t rotary_delta; /* Per-frame rotary step. */
} ballercade_binding;

/* A held-button mask over the low pad bits: the four directions for a bank
   direction, or a single face-button bit for a bank face. */
typedef struct ballercade_bank_entry {
    uint8_t direction_mask;
    uint8_t keypad_bit;
} ballercade_bank_entry;

typedef struct ballercade_preset {
    uint16_t version;
    const char *id;
    const ballercade_binding *bindings;
    size_t binding_count;
    const ballercade_bank_entry *numbers_directions;
    size_t numbers_direction_count;
    const ballercade_bank_entry *numbers_faces;
    size_t numbers_face_count;
    const ballercade_bank_entry *functions_directions;
    size_t functions_direction_count;
    const ballercade_bank_entry *functions_faces;
    size_t functions_face_count;
    uint32_t numbers_modifiers;
    uint32_t functions_modifiers;
} ballercade_preset;

const ballercade_preset *ballercade_preset_default(void);
/* The shipped preset with this exact id, or NULL for NULL, empty or unknown
   ids. Phase 18 ships only "default", so this is one exact compare. */
const ballercade_preset *ballercade_preset_find(const char *id);
void ballercade_preset_apply(const ballercade_preset *preset,
                             uint32_t held_buttons,
                             ballercade_input *input);
/* Applies the held pad to one guest port. Rotary bindings apply only for port
   0; a direct binding writes guest port 0 for port 0 and the requested guest
   port for ports 1..3. Ports of 4 or more are a no-op. */
void ballercade_preset_apply_for_port(const ballercade_preset *preset,
                                      uint32_t held_buttons, unsigned port,
                                      ballercade_input *input);
bool ballercade_preset_validate(const ballercade_preset *preset);

/* Local override map. The file is owner-authored, opt-in by presence and read
   once at load. Entries point into the parsed text, so that buffer must
   outlive them. */
#define BALLERCADE_CONTROL_MAP_FILENAME "ballercade-controls.txt"
#define BALLERCADE_CONTROL_MAP_BYTES 65536u
#define BALLERCADE_CONTROL_MAP_LINES 256u
#define BALLERCADE_CONTROL_MAP_LINE_BYTES 256u

typedef struct ballercade_control_map_entry {
    const char *sha1_hex;
    const char *preset_id;
} ballercade_control_map_entry;

typedef enum ballercade_preset_reason {
    BALLERCADE_PRESET_REASON_OPTION = 0,
    BALLERCADE_PRESET_REASON_OPTION_UNKNOWN,
    BALLERCADE_PRESET_REASON_MAP,
    BALLERCADE_PRESET_REASON_IDENTITY,
    BALLERCADE_PRESET_REASON_FALLBACK
} ballercade_preset_reason;

/* Tokenizes `sha1 <40-lower-hex> <preset-id>` lines in place. The buffer must
   have one writable byte at `length` and must outlive the entries. Returns the
   number of entries stored (at most `capacity`); `rejected_lines` reports
   malformed lines plus valid lines dropped after capacity. A NULL `text` is a
   no-op; a NULL `entries` stores nothing, as if `capacity` were zero. */
size_t ballercade_control_map_parse(char *text, size_t length,
                                    ballercade_control_map_entry *entries,
                                    size_t capacity, size_t *rejected_lines);

/* Resolves option over map over shipped table over default. Never returns NULL
   on a successful call; the reason out-parameter may be NULL. */
const ballercade_preset *ballercade_preset_resolve(
    const ballercade_cart_identity *identity, const char *option_value,
    const ballercade_control_map_entry *entries, size_t entry_count,
    ballercade_preset_reason *reason);

const char *ballercade_preset_reason_name(ballercade_preset_reason reason);

#endif
