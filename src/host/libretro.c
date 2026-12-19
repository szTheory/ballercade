#include "ballercade.h"
#include "content.h"
#include "libretro.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    SYSTEM_PATH_CAPACITY = 4096,
    KNOB_REST = 128,
    KNOB_STEP = 2, /* Per frame held: end to end in about two seconds. */
    MAX_AUDIO_SAMPLES =
        (BALLERCADE_MAX_ADVANCE_TSTATES * UINT64_C(384000)) /
            BALLERCADE_CPU_CLOCK_NUMERATOR + 1u
};

typedef struct libretro_state {
    retro_environment_t environment;
    retro_video_refresh_t video_refresh;
    retro_audio_sample_t audio_sample;
    retro_audio_sample_batch_t audio_sample_batch;
    retro_input_poll_t input_poll;
    retro_input_state_t input_state;
    ballercade_machine *machine;
    unsigned controller_device;
    /* Resolved once per successful load; never recomputed on run or reset. */
    ballercade_cart_identity identity;
    bool identity_valid;
    /* Players one and two's dials. They stay where the player left them. */
    uint8_t knobs[2];
    bool initialized;
    uint8_t rgb24[BALLERCADE_VIDEO_BYTES];
    uint32_t xrgb8888[BALLERCADE_VIDEO_WIDTH * BALLERCADE_VIDEO_HEIGHT];
    int16_t mono_s16[MAX_AUDIO_SAMPLES];
    int16_t stereo_s16[MAX_AUDIO_SAMPLES * 2u];
} libretro_state;

static libretro_state core = {
    .controller_device = RETRO_DEVICE_JOYPAD
};

/* Column-major bits for the Astrocade's four columns of six keys. */
static const uint8_t keypad_digit_bit[] = {17, 22, 16, 10, 21, 15, 9, 20, 14, 8};

enum {
    DIRECTION_UP = 1u << 0,
    DIRECTION_DOWN = 1u << 1,
    DIRECTION_LEFT = 1u << 2,
    DIRECTION_RIGHT = 1u << 3,
    KEYPAD_NONE = 0xffu
};

typedef struct bank_face_key {
    unsigned button;
    uint8_t keypad_bit;
} bank_face_key;

static unsigned held_directions(void) {
    static const unsigned buttons[] = {
        RETRO_DEVICE_ID_JOYPAD_UP, RETRO_DEVICE_ID_JOYPAD_DOWN,
        RETRO_DEVICE_ID_JOYPAD_LEFT, RETRO_DEVICE_ID_JOYPAD_RIGHT
    };
    unsigned held = 0u;
    for (size_t i = 0; i < sizeof(buttons) / sizeof(buttons[0]); i++) {
        if (core.input_state(0u, RETRO_DEVICE_JOYPAD, 0u, buttons[i]) != 0)
            held |= 1u << buttons[i];
    }
    return held;
}

/* The numbers bank puts the 3x3 calculator digits on the D-pad with A at
   the centre; B, X and Y carry 0, the decimal point and equals. Diagonals
   match exactly, so a third direction cancels the key instead of picking
   one. */
static uint8_t numbers_direction_keypad(unsigned held) {
    unsigned directions = 0u;
    if ((held & (1u << RETRO_DEVICE_ID_JOYPAD_UP)) != 0u) directions |= DIRECTION_UP;
    if ((held & (1u << RETRO_DEVICE_ID_JOYPAD_DOWN)) != 0u) directions |= DIRECTION_DOWN;
    if ((held & (1u << RETRO_DEVICE_ID_JOYPAD_LEFT)) != 0u) directions |= DIRECTION_LEFT;
    if ((held & (1u << RETRO_DEVICE_ID_JOYPAD_RIGHT)) != 0u) directions |= DIRECTION_RIGHT;
    switch (directions) {
        case DIRECTION_UP | DIRECTION_LEFT: return 22u;
        case DIRECTION_UP | DIRECTION_RIGHT: return 10u;
        case DIRECTION_DOWN | DIRECTION_LEFT: return 20u;
        case DIRECTION_DOWN | DIRECTION_RIGHT: return 8u;
        case DIRECTION_UP: return 16u;
        case DIRECTION_DOWN: return 14u;
        case DIRECTION_LEFT: return 21u;
        case DIRECTION_RIGHT: return 9u;
        default: return KEYPAD_NONE;
    }
}

/* The functions bank reuses the same 3x3 grid for the calculator operators,
   with A on plus; B, X and Y carry CH, the up arrow and the down arrow. */
static uint8_t functions_direction_keypad(unsigned held) {
    unsigned directions = 0u;
    if ((held & (1u << RETRO_DEVICE_ID_JOYPAD_UP)) != 0u) directions |= DIRECTION_UP;
    if ((held & (1u << RETRO_DEVICE_ID_JOYPAD_DOWN)) != 0u) directions |= DIRECTION_DOWN;
    if ((held & (1u << RETRO_DEVICE_ID_JOYPAD_LEFT)) != 0u) directions |= DIRECTION_LEFT;
    if ((held & (1u << RETRO_DEVICE_ID_JOYPAD_RIGHT)) != 0u) directions |= DIRECTION_RIGHT;
    switch (directions) {
        case DIRECTION_UP | DIRECTION_LEFT: return 0u;
        case DIRECTION_UP | DIRECTION_RIGHT: return 2u;
        case DIRECTION_DOWN | DIRECTION_LEFT: return 23u;
        case DIRECTION_DOWN | DIRECTION_RIGHT: return 13u;
        case DIRECTION_UP: return 1u;
        case DIRECTION_DOWN: return 19u;
        case DIRECTION_LEFT: return 3u;
        case DIRECTION_RIGHT: return 18u;
        default: return KEYPAD_NONE;
    }
}

static const bank_face_key numbers_face_keys[] = {
    {RETRO_DEVICE_ID_JOYPAD_A, 15u},
    {RETRO_DEVICE_ID_JOYPAD_B, 17u},
    {RETRO_DEVICE_ID_JOYPAD_X, 11u},
    {RETRO_DEVICE_ID_JOYPAD_Y, 5u}
};

static const bank_face_key functions_face_keys[] = {
    {RETRO_DEVICE_ID_JOYPAD_A, 4u},
    {RETRO_DEVICE_ID_JOYPAD_B, 7u},
    {RETRO_DEVICE_ID_JOYPAD_X, 12u},
    {RETRO_DEVICE_ID_JOYPAD_Y, 6u}
};

static const unsigned bank_modifiers[] = {
    RETRO_DEVICE_ID_JOYPAD_START, RETRO_DEVICE_ID_JOYPAD_L3,
    RETRO_DEVICE_ID_JOYPAD_R3
};

static const unsigned numbers_bank_modifier =
    (1u << RETRO_DEVICE_ID_JOYPAD_START) | (1u << RETRO_DEVICE_ID_JOYPAD_L3);

static const unsigned keypad_menu_button[] = {
    RETRO_DEVICE_ID_JOYPAD_X, RETRO_DEVICE_ID_JOYPAD_Y, RETRO_DEVICE_ID_JOYPAD_B
};

static const struct {
    unsigned button;
    uint8_t guest_switch;
} controller_switches[] = {
    {RETRO_DEVICE_ID_JOYPAD_UP, BALLERCADE_PLAYER_UP},
    {RETRO_DEVICE_ID_JOYPAD_DOWN, BALLERCADE_PLAYER_DOWN},
    {RETRO_DEVICE_ID_JOYPAD_LEFT, BALLERCADE_PLAYER_LEFT},
    {RETRO_DEVICE_ID_JOYPAD_RIGHT, BALLERCADE_PLAYER_RIGHT},
    {RETRO_DEVICE_ID_JOYPAD_A, BALLERCADE_PLAYER_TRIGGER}
};

static struct retro_input_descriptor input_descriptors[] = {
    {0u, RETRO_DEVICE_JOYPAD, 0u, RETRO_DEVICE_ID_JOYPAD_UP, "Move Up"},
    {0u, RETRO_DEVICE_JOYPAD, 0u, RETRO_DEVICE_ID_JOYPAD_DOWN, "Move Down"},
    {0u, RETRO_DEVICE_JOYPAD, 0u, RETRO_DEVICE_ID_JOYPAD_LEFT, "Move Left"},
    {0u, RETRO_DEVICE_JOYPAD, 0u, RETRO_DEVICE_ID_JOYPAD_RIGHT, "Move Right"},
    {0u, RETRO_DEVICE_JOYPAD, 0u, RETRO_DEVICE_ID_JOYPAD_A, "Trigger"},
    {0u, RETRO_DEVICE_JOYPAD, 0u, RETRO_DEVICE_ID_JOYPAD_X, "Keypad 1"},
    {0u, RETRO_DEVICE_JOYPAD, 0u, RETRO_DEVICE_ID_JOYPAD_Y, "Keypad 2"},
    {0u, RETRO_DEVICE_JOYPAD, 0u, RETRO_DEVICE_ID_JOYPAD_B, "Keypad 3"},
    {0u, RETRO_DEVICE_JOYPAD, 0u, RETRO_DEVICE_ID_JOYPAD_L, "Knob Down"},
    {0u, RETRO_DEVICE_JOYPAD, 0u, RETRO_DEVICE_ID_JOYPAD_R, "Knob Up"},
    {0u, RETRO_DEVICE_JOYPAD, 0u, RETRO_DEVICE_ID_JOYPAD_L2, "Player 2 Knob Down"},
    {0u, RETRO_DEVICE_JOYPAD, 0u, RETRO_DEVICE_ID_JOYPAD_R2, "Player 2 Knob Up"},
    {0u, RETRO_DEVICE_JOYPAD, 0u, RETRO_DEVICE_ID_JOYPAD_START, "Numbers Keypad (Start)"},
    {0u, RETRO_DEVICE_JOYPAD, 0u, RETRO_DEVICE_ID_JOYPAD_L3, "Numbers Keypad (L3 Fallback)"},
    {0u, RETRO_DEVICE_JOYPAD, 0u, RETRO_DEVICE_ID_JOYPAD_R3, "Functions Keypad (R3)"},
    {0u, 0u, 0u, 0u, NULL}
};

static void turn_knob(uint8_t *knob, unsigned down, unsigned up) {
    int value = *knob;
    if (core.input_state(0u, RETRO_DEVICE_JOYPAD, 0u, down) != 0) value -= KNOB_STEP;
    if (core.input_state(0u, RETRO_DEVICE_JOYPAD, 0u, up) != 0) value += KNOB_STEP;
    *knob = (uint8_t)(value < 0 ? 0 : value > 255 ? 255 : value);
}

static bool select_xrgb8888(void) {
    if (core.environment == NULL) return false;
    enum retro_pixel_format format = RETRO_PIXEL_FORMAT_XRGB8888;
    return core.environment(RETRO_ENVIRONMENT_SET_PIXEL_FORMAT, &format);
}

/* A frontend shows only "failed to load", so tell the player why. */
static bool refuse_load(const char *reason) {
    if (core.environment == NULL) return false;
    char text[160];
    (void)snprintf(text, sizeof(text), "Ballercade: %s", reason);
    struct retro_log_callback logging = {0};
    if (core.environment(RETRO_ENVIRONMENT_GET_LOG_INTERFACE, &logging) && logging.log != NULL)
        logging.log(RETRO_LOG_ERROR, "%s\n", text);
    struct retro_message message = {text, 300u};
    (void)core.environment(RETRO_ENVIRONMENT_SET_MESSAGE, &message);
    return false;
}

/* Identity is logged exactly once per load. A resolved row names the size, the
   40-hex identity and its preset id; an unknown cart names only the size, so
   no digest is invented for owner content. */
static void log_identity(const ballercade_cart_identity *identity, bool valid) {
    if (core.environment == NULL) return;
    struct retro_log_callback logging = {0};
    if (!core.environment(RETRO_ENVIRONMENT_GET_LOG_INTERFACE, &logging) ||
        logging.log == NULL) return;
    if (!valid) {
        logging.log(RETRO_LOG_INFO, "Ballercade: cartridge %u bytes identity=unavailable\n",
                    (unsigned)identity->size);
        return;
    }
    const ballercade_control_row *row = ballercade_control_lookup(identity);
    if (row == NULL) {
        logging.log(RETRO_LOG_INFO, "Ballercade: cartridge %u bytes preset=unknown\n",
                    (unsigned)identity->size);
        return;
    }
    char hex[BALLERCADE_SHA1_HEX_CHARS + 1];
    ballercade_identity_hex(identity, hex);
    logging.log(RETRO_LOG_INFO, "Ballercade: cartridge %u bytes sha1=%s preset=%s\n",
                (unsigned)identity->size, hex, row->preset_id);
}

/* Returns why the firmware could not be read, or NULL when it was. */
static const char *read_firmware(const char *system_directory,
                                 uint8_t firmware[BALLERCADE_FIRMWARE_BYTES]) {
    static const char missing[] = "ballercade-boot.bin not found in the system directory";
    static const char filename[] = "ballercade-boot.bin";
    char path[SYSTEM_PATH_CAPACITY];

    size_t directory_length = strlen(system_directory);
    size_t separator = system_directory[directory_length - 1u] == '/' ? 0u : 1u;
    size_t filename_length = sizeof(filename) - 1u;
    if (directory_length > sizeof(path) ||
        separator > sizeof(path) - directory_length ||
        filename_length >= sizeof(path) - directory_length - separator) return missing;

    memcpy(path, system_directory, directory_length);
    size_t offset = directory_length;
    if (separator != 0u) path[offset++] = '/';
    memcpy(path + offset, filename, filename_length + 1u);

    FILE *file = fopen(path, "rb");
    if (file == NULL) return missing;
    uint8_t bounded[BALLERCADE_FIRMWARE_BYTES + 1u];
    size_t length = fread(bounded, 1u, sizeof(bounded), file);
    bool readable = ferror(file) == 0;
    if (fclose(file) != 0) readable = false;
    if (!readable) return "ballercade-boot.bin could not be read";
    if (length != BALLERCADE_FIRMWARE_BYTES)
        return "ballercade-boot.bin must be exactly 8192 bytes";
    memcpy(firmware, bounded, BALLERCADE_FIRMWARE_BYTES);
    return NULL;
}

static uint32_t pack_xrgb8888(uint8_t red, uint8_t green, uint8_t blue) {
    return ((uint32_t)red << 16u) | ((uint32_t)green << 8u) | (uint32_t)blue;
}

static bool advance_to_frame(const ballercade_input *input, size_t *audio_samples) {
    ballercade_advance_request request = {
        .tstates = BALLERCADE_MAX_ADVANCE_TSTATES,
        .input = input,
        .rgb24 = core.rgb24,
        .rgb24_capacity = sizeof(core.rgb24),
        .mono_s16 = core.mono_s16,
        .mono_s16_capacity = MAX_AUDIO_SAMPLES,
        .trace = NULL,
        .trace_capacity = 0u
    };
    ballercade_advance_result result = ballercade_advance(core.machine, &request);
    if (result.status != BALLERCADE_OK || !result.frame_complete ||
        result.audio_samples > MAX_AUDIO_SAMPLES) return false;

    size_t pixels = (size_t)BALLERCADE_VIDEO_WIDTH * BALLERCADE_VIDEO_HEIGHT;
    for (size_t i = 0u; i < pixels; i++) {
        size_t offset = i * 3u;
        core.xrgb8888[i] = pack_xrgb8888(core.rgb24[offset], core.rgb24[offset + 1u],
                                        core.rgb24[offset + 2u]);
    }
    for (size_t i = 0u; i < result.audio_samples; i++) {
        core.stereo_s16[i * 2u] = core.mono_s16[i];
        core.stereo_s16[i * 2u + 1u] = core.mono_s16[i];
    }
    *audio_samples = result.audio_samples;
    return true;
}

RETRO_API void retro_set_environment(retro_environment_t callback) {
    core.environment = callback;
}

RETRO_API void retro_set_video_refresh(retro_video_refresh_t callback) {
    core.video_refresh = callback;
}

RETRO_API void retro_set_audio_sample(retro_audio_sample_t callback) {
    core.audio_sample = callback;
}

RETRO_API void retro_set_audio_sample_batch(retro_audio_sample_batch_t callback) {
    core.audio_sample_batch = callback;
}

RETRO_API void retro_set_input_poll(retro_input_poll_t callback) {
    core.input_poll = callback;
}

RETRO_API void retro_set_input_state(retro_input_state_t callback) {
    core.input_state = callback;
}

RETRO_API void retro_init(void) {
    core.initialized = true;
}

RETRO_API void retro_deinit(void) {
    if (core.machine != NULL) {
        ballercade_destroy(core.machine);
        core.machine = NULL;
    }
    core.environment = NULL;
    core.video_refresh = NULL;
    core.audio_sample = NULL;
    core.audio_sample_batch = NULL;
    core.input_poll = NULL;
    core.input_state = NULL;
    core.controller_device = RETRO_DEVICE_JOYPAD;
    core.identity_valid = false;
    memset(&core.identity, 0, sizeof(core.identity));
    core.initialized = false;
}

RETRO_API unsigned retro_api_version(void) {
    return RETRO_API_VERSION;
}

RETRO_API void retro_get_system_info(struct retro_system_info *info) {
    if (info == NULL) return;
    info->library_name = "Ballercade";
    info->library_version = "0.1.0";
    info->valid_extensions = "bin";
    info->need_fullpath = false;
    info->block_extract = false;
}

RETRO_API void retro_get_system_av_info(struct retro_system_av_info *info) {
    if (info == NULL) return;
    info->geometry.base_width = BALLERCADE_VIDEO_WIDTH;
    info->geometry.base_height = BALLERCADE_VIDEO_HEIGHT;
    info->geometry.max_width = BALLERCADE_VIDEO_WIDTH;
    info->geometry.max_height = BALLERCADE_VIDEO_HEIGHT;
    info->geometry.aspect_ratio = (float)BALLERCADE_VIDEO_WIDTH / (float)BALLERCADE_VIDEO_HEIGHT;
    info->timing.fps = ((double)BALLERCADE_CPU_CLOCK_NUMERATOR * 2.0) /
                       ((double)BALLERCADE_CPU_CLOCK_DENOMINATOR * 59605.0);
    info->timing.sample_rate = BALLERCADE_AUDIO_RATE;
}

RETRO_API void retro_set_controller_port_device(unsigned port, unsigned device) {
    if (port == 0u) core.controller_device = device;
}

RETRO_API void retro_reset(void) {
    if (core.machine != NULL) (void)ballercade_reset(core.machine);
}

RETRO_API void retro_run(void) {
    if (core.machine == NULL) return;
    if (core.input_poll != NULL) core.input_poll();

    ballercade_input input = {{0u, 0u, 0u, 0u}, {128u, 128u, 128u, 128u}, 0u};
    if (core.controller_device == RETRO_DEVICE_JOYPAD && core.input_state != NULL) {
        unsigned modifiers = 0u;
        for (size_t i = 0; i < sizeof(bank_modifiers) / sizeof(bank_modifiers[0]); i++) {
            if (core.input_state(0u, RETRO_DEVICE_JOYPAD, 0u, bank_modifiers[i]) != 0)
                modifiers |= 1u << bank_modifiers[i];
        }
        if ((modifiers & numbers_bank_modifier) != 0u ||
            (modifiers & (1u << RETRO_DEVICE_ID_JOYPAD_R3)) != 0u) {
            /* Numbers wins when both banks are held. The bank is resolved
               from this frame alone, so nothing latches across frames. */
            bool numbers_bank = (modifiers & numbers_bank_modifier) != 0u;
            unsigned held = held_directions();
            uint8_t direction = numbers_bank ? numbers_direction_keypad(held)
                                             : functions_direction_keypad(held);
            if (direction != KEYPAD_NONE) input.keypad |= UINT32_C(1) << direction;
            const bank_face_key *faces = numbers_bank ? numbers_face_keys : functions_face_keys;
            size_t face_count = numbers_bank
                ? sizeof(numbers_face_keys) / sizeof(numbers_face_keys[0])
                : sizeof(functions_face_keys) / sizeof(functions_face_keys[0]);
            for (size_t i = 0; i < face_count; i++) {
                if (core.input_state(0u, RETRO_DEVICE_JOYPAD, 0u, faces[i].button) != 0)
                    input.keypad |= UINT32_C(1) << faces[i].keypad_bit;
            }
        } else {
            for (size_t i = 0; i < sizeof(controller_switches) / sizeof(controller_switches[0]); i++) {
                if (core.input_state(0u, RETRO_DEVICE_JOYPAD, 0u, controller_switches[i].button) == 1)
                    input.ports[0] |= controller_switches[i].guest_switch;
            }
            for (unsigned i = 0; i < sizeof(keypad_menu_button) / sizeof(keypad_menu_button[0]); i++) {
                if (core.input_state(0u, RETRO_DEVICE_JOYPAD, 0u, keypad_menu_button[i]) != 0)
                    input.keypad |= UINT32_C(1) << keypad_digit_bit[i + 1u];
            }
        }
        /* The handheld frontend takes Select for hotkeys, so player two has
           the triggers rather than a modifier. */
        turn_knob(&core.knobs[0], RETRO_DEVICE_ID_JOYPAD_L, RETRO_DEVICE_ID_JOYPAD_R);
        turn_knob(&core.knobs[1], RETRO_DEVICE_ID_JOYPAD_L2, RETRO_DEVICE_ID_JOYPAD_R2);
    }
    if (core.controller_device == RETRO_DEVICE_JOYPAD ||
        core.controller_device == RETRO_DEVICE_KEYBOARD) {
        input.rotary[0] = core.knobs[0];
        input.rotary[1] = core.knobs[1];
    }
    if (core.input_state != NULL && (core.controller_device == RETRO_DEVICE_JOYPAD ||
                                     core.controller_device == RETRO_DEVICE_KEYBOARD)) {
        for (unsigned i = 0; i < sizeof(keypad_digit_bit) / sizeof(keypad_digit_bit[0]); i++) {
            if (core.input_state(0u, RETRO_DEVICE_KEYBOARD, 0u, RETROK_0 + i) != 0 ||
                core.input_state(0u, RETRO_DEVICE_KEYBOARD, 0u, RETROK_KP0 + i) != 0)
                input.keypad |= UINT32_C(1) << keypad_digit_bit[i];
        }
    }

    size_t audio_samples = 0u;
    if (!advance_to_frame(&input, &audio_samples)) return;

    if (core.video_refresh != NULL) {
        core.video_refresh(core.xrgb8888, BALLERCADE_VIDEO_WIDTH, BALLERCADE_VIDEO_HEIGHT,
                           (size_t)BALLERCADE_VIDEO_WIDTH * sizeof(core.xrgb8888[0]));
    }
    if (core.audio_sample_batch != NULL) {
        (void)core.audio_sample_batch(core.stereo_s16, audio_samples);
    } else if (core.audio_sample != NULL) {
        for (size_t i = 0u; i < audio_samples; i++)
            core.audio_sample(core.stereo_s16[i * 2u], core.stereo_s16[i * 2u + 1u]);
    }
}

RETRO_API size_t retro_serialize_size(void) {
    return 0u;
}

RETRO_API bool retro_serialize(void *data, size_t len) {
    (void)data;
    (void)len;
    return false;
}

RETRO_API bool retro_unserialize(const void *data, size_t len) {
    (void)data;
    (void)len;
    return false;
}

RETRO_API void retro_cheat_reset(void) {
}

RETRO_API void retro_cheat_set(unsigned index, bool enabled, const char *code) {
    (void)index;
    (void)enabled;
    (void)code;
}

RETRO_API bool retro_load_game(const struct retro_game_info *game) {
    if (!core.initialized) return false;
    if (game == NULL || game->data == NULL) return refuse_load("no cartridge data");
    if (game->size != BALLERCADE_CART_2K_BYTES &&
        game->size != BALLERCADE_CART_4K_BYTES && game->size != BALLERCADE_CART_BYTES)
        return refuse_load("cartridge must be 2048, 4096 or 8192 bytes");
    if (core.environment == NULL) return false;
    if (!select_xrgb8888()) return refuse_load("the frontend does not support XRGB8888 video");

    const char *system_directory = NULL;
    if (!core.environment(RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY, &system_directory) ||
        system_directory == NULL || system_directory[0] == '\0')
        return refuse_load("the frontend gave no system directory");

    uint8_t firmware[BALLERCADE_FIRMWARE_BYTES];
    const char *firmware_problem = read_firmware(system_directory, firmware);
    if (firmware_problem != NULL) return refuse_load(firmware_problem);

    ballercade_machine *candidate = ballercade_create();
    if (candidate == NULL) return refuse_load("out of memory");
    ballercade_span firmware_span = {firmware, sizeof(firmware)};
    ballercade_span cart_span = {(const uint8_t *)game->data, game->size};
    ballercade_status status = ballercade_load(candidate, BALLERCADE_PROFILE_ID,
                                               firmware_span, cart_span);
    if (status != BALLERCADE_OK) {
        ballercade_destroy(candidate);
        return refuse_load(ballercade_status_string(status));
    }

    ballercade_cart_identity identity = {0};
    identity.size = (uint32_t)game->size;
    bool identity_valid = ballercade_identity_compute(cart_span, &identity);

    ballercade_machine *previous = core.machine;
    core.machine = candidate;
    core.knobs[0] = KNOB_REST;
    core.knobs[1] = KNOB_REST;
    core.identity = identity;
    core.identity_valid = identity_valid;
    if (previous != NULL) ballercade_destroy(previous);
    (void)core.environment(RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS, input_descriptors);
    log_identity(&identity, identity_valid);
    return true;
}

RETRO_API bool retro_load_game_special(unsigned game_type,
                                      const struct retro_game_info *info,
                                      size_t num_info) {
    (void)game_type;
    (void)info;
    (void)num_info;
    return false;
}

RETRO_API void retro_unload_game(void) {
    if (core.machine != NULL) {
        ballercade_destroy(core.machine);
        core.machine = NULL;
    }
    core.identity_valid = false;
    memset(&core.identity, 0, sizeof(core.identity));
}

RETRO_API unsigned retro_get_region(void) {
    return RETRO_REGION_NTSC;
}

RETRO_API void *retro_get_memory_data(unsigned id) {
    (void)id;
    return NULL;
}

RETRO_API size_t retro_get_memory_size(unsigned id) {
    (void)id;
    return 0u;
}
