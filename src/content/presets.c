#include "content.h"

#include <string.h>

/* The default preset is the alpha.4 banked layout expressed as data: no
   function pointers and no parser, just tables and one evaluator. */

enum {
    PRESET_INPUT_PORTS = 4,  /* ballercade_input.ports and .rotary entries */
    PRESET_KEYPAD_BITS = 24  /* Astrocade keypad bits 0..23 */
};

static const ballercade_binding default_bindings[] = {
    /* Unbanked play: the D-pad and A reach the four directions and trigger. */
    {BALLERCADE_PAD_UP, BALLERCADE_BINDING_DIRECT, 0u, BALLERCADE_PLAYER_UP, 0u, 0, "Move Up"},
    {BALLERCADE_PAD_DOWN, BALLERCADE_BINDING_DIRECT, 0u, BALLERCADE_PLAYER_DOWN, 0u, 0, "Move Down"},
    {BALLERCADE_PAD_LEFT, BALLERCADE_BINDING_DIRECT, 0u, BALLERCADE_PLAYER_LEFT, 0u, 0, "Move Left"},
    {BALLERCADE_PAD_RIGHT, BALLERCADE_BINDING_DIRECT, 0u, BALLERCADE_PLAYER_RIGHT, 0u, 0, "Move Right"},
    {BALLERCADE_PAD_A, BALLERCADE_BINDING_DIRECT, 0u, BALLERCADE_PLAYER_TRIGGER, 0u, 0, "Trigger"},
    /* Unbanked keypad aliases: X=1, Y=2, B=3. */
    {BALLERCADE_PAD_X, BALLERCADE_BINDING_KEYPAD_ALIAS, 0u, 0u, 22u, 0, "Keypad 1"},
    {BALLERCADE_PAD_Y, BALLERCADE_BINDING_KEYPAD_ALIAS, 0u, 0u, 16u, 0, "Keypad 2"},
    {BALLERCADE_PAD_B, BALLERCADE_BINDING_KEYPAD_ALIAS, 0u, 0u, 10u, 0, "Keypad 3"},
    /* Rotary applies in both banked and unbanked frames. */
    {BALLERCADE_PAD_L, BALLERCADE_BINDING_ROTARY, 0u, 0u, 0u, -BALLERCADE_KNOB_STEP, "Knob Down"},
    {BALLERCADE_PAD_R, BALLERCADE_BINDING_ROTARY, 0u, 0u, 0u, BALLERCADE_KNOB_STEP, "Knob Up"},
    {BALLERCADE_PAD_L2, BALLERCADE_BINDING_ROTARY, 1u, 0u, 0u, -BALLERCADE_KNOB_STEP, "Player 2 Knob Down"},
    {BALLERCADE_PAD_R2, BALLERCADE_BINDING_ROTARY, 1u, 0u, 0u, BALLERCADE_KNOB_STEP, "Player 2 Knob Up"}
};

static const ballercade_bank_entry default_numbers_directions[] = {
    {(uint8_t)(BALLERCADE_DIRECTION_UP | BALLERCADE_DIRECTION_LEFT), 22u},
    {(uint8_t)(BALLERCADE_DIRECTION_UP | BALLERCADE_DIRECTION_RIGHT), 10u},
    {(uint8_t)(BALLERCADE_DIRECTION_DOWN | BALLERCADE_DIRECTION_LEFT), 20u},
    {(uint8_t)(BALLERCADE_DIRECTION_DOWN | BALLERCADE_DIRECTION_RIGHT), 8u},
    {(uint8_t)BALLERCADE_DIRECTION_UP, 16u},
    {(uint8_t)BALLERCADE_DIRECTION_DOWN, 14u},
    {(uint8_t)BALLERCADE_DIRECTION_LEFT, 21u},
    {(uint8_t)BALLERCADE_DIRECTION_RIGHT, 9u}
};

static const ballercade_bank_entry default_numbers_faces[] = {
    {(uint8_t)(UINT32_C(1) << BALLERCADE_PAD_A), 15u},
    {(uint8_t)(UINT32_C(1) << BALLERCADE_PAD_B), 17u},
    {(uint8_t)(UINT32_C(1) << BALLERCADE_PAD_X), 11u},
    {(uint8_t)(UINT32_C(1) << BALLERCADE_PAD_Y), 5u}
};

static const ballercade_bank_entry default_functions_directions[] = {
    {(uint8_t)(BALLERCADE_DIRECTION_UP | BALLERCADE_DIRECTION_LEFT), 0u},
    {(uint8_t)(BALLERCADE_DIRECTION_UP | BALLERCADE_DIRECTION_RIGHT), 2u},
    {(uint8_t)(BALLERCADE_DIRECTION_DOWN | BALLERCADE_DIRECTION_LEFT), 23u},
    {(uint8_t)(BALLERCADE_DIRECTION_DOWN | BALLERCADE_DIRECTION_RIGHT), 13u},
    {(uint8_t)BALLERCADE_DIRECTION_UP, 1u},
    {(uint8_t)BALLERCADE_DIRECTION_DOWN, 19u},
    {(uint8_t)BALLERCADE_DIRECTION_LEFT, 3u},
    {(uint8_t)BALLERCADE_DIRECTION_RIGHT, 18u}
};

static const ballercade_bank_entry default_functions_faces[] = {
    {(uint8_t)(UINT32_C(1) << BALLERCADE_PAD_A), 4u},
    {(uint8_t)(UINT32_C(1) << BALLERCADE_PAD_B), 7u},
    {(uint8_t)(UINT32_C(1) << BALLERCADE_PAD_X), 12u},
    {(uint8_t)(UINT32_C(1) << BALLERCADE_PAD_Y), 6u}
};

static const ballercade_preset default_preset = {
    BALLERCADE_PRESET_VERSION,
    BALLERCADE_PRESET_DEFAULT_ID,
    default_bindings,
    sizeof(default_bindings) / sizeof(default_bindings[0]),
    default_numbers_directions,
    sizeof(default_numbers_directions) / sizeof(default_numbers_directions[0]),
    default_numbers_faces,
    sizeof(default_numbers_faces) / sizeof(default_numbers_faces[0]),
    default_functions_directions,
    sizeof(default_functions_directions) / sizeof(default_functions_directions[0]),
    default_functions_faces,
    sizeof(default_functions_faces) / sizeof(default_functions_faces[0]),
    (UINT32_C(1) << BALLERCADE_PAD_START) | (UINT32_C(1) << BALLERCADE_PAD_L3),
    UINT32_C(1) << BALLERCADE_PAD_R3
};

const ballercade_preset *ballercade_preset_default(void) {
    return &default_preset;
}

const ballercade_preset *ballercade_preset_find(const char *id) {
    if (id == NULL || id[0] == '\0') return NULL;
    if (strcmp(id, BALLERCADE_PRESET_DEFAULT_ID) == 0) return &default_preset;
    return NULL;
}

static uint8_t clamp_rotary(int value) {
    if (value < 0) return 0u;
    if (value > 255) return 255u;
    return (uint8_t)value;
}

static bool pad_held(uint32_t held_buttons, ballercade_pad pad) {
    if ((unsigned)pad >= (unsigned)BALLERCADE_PAD_COUNT) return false;
    return (held_buttons & (UINT32_C(1) << (unsigned)pad)) != 0u;
}

static bool direction_entry_valid(const ballercade_bank_entry *entry) {
    const uint8_t directions = (uint8_t)(BALLERCADE_DIRECTION_UP |
                                         BALLERCADE_DIRECTION_DOWN |
                                         BALLERCADE_DIRECTION_LEFT |
                                         BALLERCADE_DIRECTION_RIGHT);
    return entry->keypad_bit < PRESET_KEYPAD_BITS &&
           entry->direction_mask != 0u &&
           (entry->direction_mask & (uint8_t)~directions) == 0u;
}

static bool face_entry_valid(const ballercade_bank_entry *entry) {
    return entry->keypad_bit < PRESET_KEYPAD_BITS && entry->direction_mask != 0u;
}

void ballercade_preset_apply_for_port(const ballercade_preset *preset,
                                      uint32_t held_buttons, unsigned port,
                                      ballercade_input *input) {
    if (preset == NULL || input == NULL) return;
    if (port >= PRESET_INPUT_PORTS) return;

    /* Rotary first: it applies in both banked and unbanked frames. Only player
       one owns the shared dials, so a second pad cannot double-step them. */
    if (port == 0u) {
        for (size_t i = 0; i < preset->binding_count; i++) {
            const ballercade_binding *binding = &preset->bindings[i];
            if (binding->kind != BALLERCADE_BINDING_ROTARY) continue;
            if (!pad_held(held_buttons, binding->pad)) continue;
            if (binding->index >= PRESET_INPUT_PORTS) continue;
            int value = (int)input->rotary[binding->index] + (int)binding->rotary_delta;
            input->rotary[binding->index] = clamp_rotary(value);
        }
    }

    bool numbers = (held_buttons & preset->numbers_modifiers) != 0u;
    bool functions = (held_buttons & preset->functions_modifiers) != 0u;
    if (numbers || functions) {
        const ballercade_bank_entry *directions =
            numbers ? preset->numbers_directions : preset->functions_directions;
        size_t direction_count =
            numbers ? preset->numbers_direction_count : preset->functions_direction_count;
        const ballercade_bank_entry *faces =
            numbers ? preset->numbers_faces : preset->functions_faces;
        size_t face_count =
            numbers ? preset->numbers_face_count : preset->functions_face_count;
        uint32_t directions_held =
            held_buttons & (BALLERCADE_DIRECTION_UP | BALLERCADE_DIRECTION_DOWN |
                            BALLERCADE_DIRECTION_LEFT | BALLERCADE_DIRECTION_RIGHT);
        for (size_t i = 0; i < direction_count; i++) {
            if (directions[i].keypad_bit >= PRESET_KEYPAD_BITS) continue;
            if (directions_held == (uint32_t)directions[i].direction_mask)
                input->keypad |= UINT32_C(1) << directions[i].keypad_bit;
        }
        for (size_t i = 0; i < face_count; i++) {
            if (faces[i].keypad_bit >= PRESET_KEYPAD_BITS) continue;
            if ((held_buttons & (uint32_t)faces[i].direction_mask) != 0u)
                input->keypad |= UINT32_C(1) << faces[i].keypad_bit;
        }
        return;
    }

    for (size_t i = 0; i < preset->binding_count; i++) {
        const ballercade_binding *binding = &preset->bindings[i];
        if (!pad_held(held_buttons, binding->pad)) continue;
        if (binding->kind == BALLERCADE_BINDING_DIRECT) {
            if (binding->index >= PRESET_INPUT_PORTS) continue;
            /* Player one keeps the binding's own port; player two's pad drives
               the requested guest port. */
            unsigned destination = port == 0u ? (unsigned)binding->index : port;
            input->ports[destination] =
                (uint8_t)(input->ports[destination] | binding->guest_bits);
        } else if (binding->kind == BALLERCADE_BINDING_KEYPAD_ALIAS) {
            if (binding->keypad_bit >= PRESET_KEYPAD_BITS) continue;
            input->keypad |= UINT32_C(1) << binding->keypad_bit;
        }
    }
}

void ballercade_preset_apply(const ballercade_preset *preset,
                             uint32_t held_buttons,
                             ballercade_input *input) {
    ballercade_preset_apply_for_port(preset, held_buttons, 0u, input);
}

bool ballercade_preset_validate(const ballercade_preset *preset) {
    if (preset == NULL) return false;
    if (preset->version != BALLERCADE_PRESET_VERSION) return false;
    if (preset->id == NULL || preset->id[0] == '\0') return false;
    if (preset->bindings == NULL && preset->binding_count != 0u) return false;
    if (preset->numbers_directions == NULL && preset->numbers_direction_count != 0u)
        return false;
    if (preset->numbers_faces == NULL && preset->numbers_face_count != 0u) return false;
    if (preset->functions_directions == NULL && preset->functions_direction_count != 0u)
        return false;
    if (preset->functions_faces == NULL && preset->functions_face_count != 0u) return false;
    if (preset->binding_count == 0u) return false;

    /* Bound every field the evaluator uses as an index, a shift count or a
       held-button bit so a malformed preset cannot reach out-of-bounds state. */
    const uint32_t pad_mask = (UINT32_C(1) << BALLERCADE_PAD_COUNT) - 1u;
    if ((preset->numbers_modifiers & ~pad_mask) != 0u) return false;
    if ((preset->functions_modifiers & ~pad_mask) != 0u) return false;
    for (size_t i = 0; i < preset->binding_count; i++) {
        const ballercade_binding *binding = &preset->bindings[i];
        if ((unsigned)binding->pad >= (unsigned)BALLERCADE_PAD_COUNT) return false;
        switch (binding->kind) {
            case BALLERCADE_BINDING_DIRECT:
            case BALLERCADE_BINDING_ROTARY:
                if (binding->index >= PRESET_INPUT_PORTS) return false;
                break;
            case BALLERCADE_BINDING_KEYPAD_ALIAS:
                if (binding->keypad_bit >= PRESET_KEYPAD_BITS) return false;
                break;
            default:
                return false;
        }
    }
    for (size_t i = 0; i < preset->numbers_direction_count; i++)
        if (!direction_entry_valid(&preset->numbers_directions[i])) return false;
    for (size_t i = 0; i < preset->numbers_face_count; i++)
        if (!face_entry_valid(&preset->numbers_faces[i])) return false;
    for (size_t i = 0; i < preset->functions_direction_count; i++)
        if (!direction_entry_valid(&preset->functions_directions[i])) return false;
    for (size_t i = 0; i < preset->functions_face_count; i++)
        if (!face_entry_valid(&preset->functions_faces[i])) return false;

    uint8_t covered = 0u;
    for (size_t i = 0; i < preset->binding_count; i++) {
        const ballercade_binding *binding = &preset->bindings[i];
        if (binding->kind != BALLERCADE_BINDING_DIRECT) continue;
        if (binding->index != 0u) continue;
        covered = (uint8_t)(covered | binding->guest_bits);
    }
    const uint8_t required =
        (uint8_t)(BALLERCADE_PLAYER_UP | BALLERCADE_PLAYER_DOWN |
                  BALLERCADE_PLAYER_LEFT | BALLERCADE_PLAYER_RIGHT |
                  BALLERCADE_PLAYER_TRIGGER);
    return (covered & required) == required;
}
