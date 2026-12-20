#include "ballercade.h"
#include "content.h"
#include "libretro.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    SYSTEM_PATH_CAPACITY = 4096,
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
    /* One visible refusal per actual device change; a repeated identical set
       must not re-arm it. */
    bool controller_refused;
    /* Resolved once per successful load; never recomputed on run or reset. */
    ballercade_cart_identity identity;
    /* The active control preset. It is static data from the content module. */
    const ballercade_preset *preset;
    /* The local override map is read once at load and parsed in place. */
    char map_text[BALLERCADE_CONTROL_MAP_BYTES + 1u];
    ballercade_control_map_entry map_entries[BALLERCADE_CONTROL_MAP_LINES];
    size_t map_entry_count;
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

/* RetroPad ids and ballercade_pad bit positions use different orders, so the
   held mask is translated explicitly. SELECT is deliberately absent: a
   handheld frontend reserves it for hotkeys. */
typedef struct pad_translation {
    unsigned retro_button;
    ballercade_pad pad;
} pad_translation;

static const pad_translation pad_translations[] = {
    {RETRO_DEVICE_ID_JOYPAD_UP, BALLERCADE_PAD_UP},
    {RETRO_DEVICE_ID_JOYPAD_DOWN, BALLERCADE_PAD_DOWN},
    {RETRO_DEVICE_ID_JOYPAD_LEFT, BALLERCADE_PAD_LEFT},
    {RETRO_DEVICE_ID_JOYPAD_RIGHT, BALLERCADE_PAD_RIGHT},
    {RETRO_DEVICE_ID_JOYPAD_A, BALLERCADE_PAD_A},
    {RETRO_DEVICE_ID_JOYPAD_B, BALLERCADE_PAD_B},
    {RETRO_DEVICE_ID_JOYPAD_X, BALLERCADE_PAD_X},
    {RETRO_DEVICE_ID_JOYPAD_Y, BALLERCADE_PAD_Y},
    {RETRO_DEVICE_ID_JOYPAD_L, BALLERCADE_PAD_L},
    {RETRO_DEVICE_ID_JOYPAD_R, BALLERCADE_PAD_R},
    {RETRO_DEVICE_ID_JOYPAD_L2, BALLERCADE_PAD_L2},
    {RETRO_DEVICE_ID_JOYPAD_R2, BALLERCADE_PAD_R2},
    {RETRO_DEVICE_ID_JOYPAD_START, BALLERCADE_PAD_START},
    {RETRO_DEVICE_ID_JOYPAD_L3, BALLERCADE_PAD_L3},
    {RETRO_DEVICE_ID_JOYPAD_R3, BALLERCADE_PAD_R3}
};

static uint32_t poll_pad(unsigned port) {
    uint32_t held = 0u;
    for (size_t i = 0u; i < sizeof(pad_translations) / sizeof(pad_translations[0]); i++) {
        if (core.input_state(port, RETRO_DEVICE_JOYPAD, 0u,
                             pad_translations[i].retro_button) != 0)
            held |= UINT32_C(1) << (unsigned)pad_translations[i].pad;
    }
    return held;
}

/* One enumerated core option. Phase 18 ships only auto and default, so the
   value list is fixed at load and never changes at runtime. */
static const char control_option_info[] =
    "auto uses the cartridge identity. default is the alpha.4 layout.";

static struct retro_core_option_v2_definition control_option_v2_definitions[] = {
    {
        .key = BALLERCADE_CONTROL_OPTION_KEY,
        .desc = "Control Preset",
        .info = control_option_info,
        .values = {
            {BALLERCADE_CONTROL_OPTION_AUTO, "Auto (cartridge identity)"},
            {BALLERCADE_PRESET_DEFAULT_ID, "Default (alpha.4 layout)"}
        },
        .default_value = BALLERCADE_CONTROL_OPTION_AUTO
    },
    {0}
};

static struct retro_core_options_v2 control_options_v2 = {
    NULL, control_option_v2_definitions
};

static struct retro_core_option_definition control_option_v1_definitions[] = {
    {
        .key = BALLERCADE_CONTROL_OPTION_KEY,
        .desc = "Control Preset",
        .info = control_option_info,
        .values = {
            {BALLERCADE_CONTROL_OPTION_AUTO, "Auto (cartridge identity)"},
            {BALLERCADE_PRESET_DEFAULT_ID, "Default (alpha.4 layout)"}
        },
        .default_value = BALLERCADE_CONTROL_OPTION_AUTO
    },
    {0}
};

static struct retro_variable control_option_v0[] = {
    {BALLERCADE_CONTROL_OPTION_KEY, "Control Preset; auto|default"},
    {NULL, NULL}
};

/* Register once at load. The frontend callback may not be final in
   retro_set_environment, and a null callback makes this a no-op. The
   SET_* return value is not a success flag, so it is ignored. */
static void register_control_option(void) {
    if (core.environment == NULL) return;
    unsigned version = 0u;
    if (!core.environment(RETRO_ENVIRONMENT_GET_CORE_OPTIONS_VERSION, &version))
        version = 0u;
    if (version >= 2u)
        (void)core.environment(RETRO_ENVIRONMENT_SET_CORE_OPTIONS_V2, &control_options_v2);
    else if (version >= 1u)
        (void)core.environment(RETRO_ENVIRONMENT_SET_CORE_OPTIONS,
                               control_option_v1_definitions);
    else
        (void)core.environment(RETRO_ENVIRONMENT_SET_VARIABLES, control_option_v0);
}

static const char *read_control_option(void) {
    if (core.environment == NULL) return NULL;
    struct retro_variable variable = {BALLERCADE_CONTROL_OPTION_KEY, NULL};
    if (!core.environment(RETRO_ENVIRONMENT_GET_VARIABLE, &variable)) return NULL;
    return variable.value;
}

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
    {1u, RETRO_DEVICE_JOYPAD, 0u, RETRO_DEVICE_ID_JOYPAD_UP, "Player 2 Move Up"},
    {1u, RETRO_DEVICE_JOYPAD, 0u, RETRO_DEVICE_ID_JOYPAD_DOWN, "Player 2 Move Down"},
    {1u, RETRO_DEVICE_JOYPAD, 0u, RETRO_DEVICE_ID_JOYPAD_LEFT, "Player 2 Move Left"},
    {1u, RETRO_DEVICE_JOYPAD, 0u, RETRO_DEVICE_ID_JOYPAD_RIGHT, "Player 2 Move Right"},
    {1u, RETRO_DEVICE_JOYPAD, 0u, RETRO_DEVICE_ID_JOYPAD_A, "Player 2 Trigger"},
    {0u, 0u, 0u, 0u, NULL}
};

static bool select_xrgb8888(void) {
    if (core.environment == NULL) return false;
    enum retro_pixel_format format = RETRO_PIXEL_FORMAT_XRGB8888;
    return core.environment(RETRO_ENVIRONMENT_SET_PIXEL_FORMAT, &format);
}

/* One visible, path-free message and one error log. A frontend shows only
   "failed to load", so tell the player why. */
static void refuse_message(const char *reason) {
    if (core.environment == NULL) return;
    char text[160];
    (void)snprintf(text, sizeof(text), "Ballercade: %s", reason);
    struct retro_log_callback logging = {0};
    if (core.environment(RETRO_ENVIRONMENT_GET_LOG_INTERFACE, &logging) && logging.log != NULL)
        logging.log(RETRO_LOG_ERROR, "%s\n", text);
    struct retro_message message = {text, 300u};
    (void)core.environment(RETRO_ENVIRONMENT_SET_MESSAGE, &message);
}

static bool refuse_load(const char *reason) {
    refuse_message(reason);
    return false;
}

/* Identity is logged exactly once per load. A resolved row names the size, the
   40-hex identity, the active preset and why it was chosen; an unknown cart
   names only the size, preset and reason, so no digest is invented for owner
   content. retro_load_game has already rejected the inputs compute cannot
   hash, so identity is always available. */
static void log_identity(const ballercade_cart_identity *identity,
                         const ballercade_preset *preset, const char *reason) {
    if (core.environment == NULL) return;
    struct retro_log_callback logging = {0};
    if (!core.environment(RETRO_ENVIRONMENT_GET_LOG_INTERFACE, &logging) ||
        logging.log == NULL) return;
    const char *preset_id =
        preset != NULL ? preset->id : BALLERCADE_PRESET_DEFAULT_ID;
    const char *why = reason != NULL ? reason : "fallback";
    const ballercade_control_row *row = ballercade_control_lookup(identity);
    if (row == NULL) {
        logging.log(RETRO_LOG_INFO,
                    "Ballercade: cartridge %u bytes preset=%s reason=%s\n",
                    (unsigned)identity->size, preset_id, why);
        return;
    }
    char hex[BALLERCADE_SHA1_HEX_CHARS + 1];
    ballercade_identity_hex(identity, hex);
    logging.log(RETRO_LOG_INFO,
                "Ballercade: cartridge %u bytes sha1=%s preset=%s reason=%s\n",
                (unsigned)identity->size, hex, preset_id, why);
}

/* Joins a system directory and a filename into one bounded path. Returns false
   when the result would not fit; the caller owns the failure message. */
static bool join_system_path(char path[SYSTEM_PATH_CAPACITY],
                             const char *directory, const char *filename) {
    size_t directory_length = strlen(directory);
    size_t separator =
        directory_length == 0u || directory[directory_length - 1u] != '/' ? 1u : 0u;
    size_t filename_length = strlen(filename);
    if (directory_length > SYSTEM_PATH_CAPACITY ||
        separator > SYSTEM_PATH_CAPACITY - directory_length ||
        filename_length >= SYSTEM_PATH_CAPACITY - directory_length - separator)
        return false;

    memcpy(path, directory, directory_length);
    size_t offset = directory_length;
    if (separator != 0u) path[offset++] = '/';
    memcpy(path + offset, filename, filename_length + 1u);
    return true;
}

/* Returns why the firmware could not be read, or NULL when it was. */
static const char *read_firmware(const char *system_directory,
                                 uint8_t firmware[BALLERCADE_FIRMWARE_BYTES]) {
    static const char missing[] = "ballercade-boot.bin not found in the system directory";
    static const char filename[] = "ballercade-boot.bin";
    char path[SYSTEM_PATH_CAPACITY];

    if (!join_system_path(path, system_directory, filename)) return missing;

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

/* One bounded, path-free warning. The map is a convenience, so no map problem
   ever fails a load. */
static void log_warning(const char *text) {
    if (core.environment == NULL) return;
    struct retro_log_callback logging = {0};
    if (!core.environment(RETRO_ENVIRONMENT_GET_LOG_INTERFACE, &logging) ||
        logging.log == NULL) return;
    logging.log(RETRO_LOG_WARN, "%s\n", text);
}

/* Reads the owner-local override map once. Missing, unreadable, truncated or
   malformed maps each log one bounded warning and fall back to no entries. */
static void read_control_map(const char *system_directory) {
    static const char filename[] = BALLERCADE_CONTROL_MAP_FILENAME;
    char path[SYSTEM_PATH_CAPACITY];
    core.map_entry_count = 0u;
    core.map_text[0] = '\0';

    if (!join_system_path(path, system_directory, filename)) {
        log_warning("Ballercade: the control map path is too long; using the shipped table");
        return;
    }

    errno = 0;
    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        if (errno == ENOENT)
            log_warning("Ballercade: no control map in the system directory; using the shipped table");
        else
            log_warning("Ballercade: the control map could not be opened; using the shipped table");
        return;
    }
    size_t length = fread(core.map_text, 1u, BALLERCADE_CONTROL_MAP_BYTES + 1u, file);
    bool readable = ferror(file) == 0;
    if (fclose(file) != 0) readable = false;
    if (!readable) {
        core.map_text[0] = '\0';
        log_warning("Ballercade: the control map could not be read; using the shipped table");
        return;
    }
    if (length > BALLERCADE_CONTROL_MAP_BYTES) {
        length = BALLERCADE_CONTROL_MAP_BYTES;
        /* Drop a partial trailing line so truncation emits exactly one warning:
           a mid-line prefix is not a malformed map line. */
        while (length > 0u && core.map_text[length - 1u] != '\n') length--;
        log_warning("Ballercade: the control map exceeds 65536 bytes; reading the prefix");
    }
    core.map_text[length] = '\0';
    size_t rejected = 0u;
    core.map_entry_count = ballercade_control_map_parse(
        core.map_text, length, core.map_entries, BALLERCADE_CONTROL_MAP_LINES, &rejected);
    if (rejected != 0u)
        log_warning("Ballercade: the control map has malformed or excess lines; skipping them");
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
    core.preset = ballercade_preset_default();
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
    core.controller_refused = false;
    memset(&core.identity, 0, sizeof(core.identity));
    core.preset = NULL;
    core.map_entry_count = 0u;
    core.map_text[0] = '\0';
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
    if (port != 0u) return;
    /* Only an actual value change re-arms the refusal. */
    if (device == core.controller_device) return;
    core.controller_device = device;
    core.controller_refused = false;
}

RETRO_API void retro_reset(void) {
    if (core.machine != NULL) (void)ballercade_reset(core.machine);
}

RETRO_API void retro_run(void) {
    if (core.machine == NULL) return;
    /* Refuse an unsupported device once per actual change, then keep the
       session running on the neutral seed so the frontend is not frozen. */
    if (core.controller_device != RETRO_DEVICE_JOYPAD &&
        core.controller_device != RETRO_DEVICE_KEYBOARD) {
        if (!core.controller_refused) {
            refuse_message("unsupported controller device");
            core.controller_refused = true;
        }
    }
    if (core.input_poll != NULL) core.input_poll();

    ballercade_input input = {{0u, 0u, 0u, 0u}, {128u, 128u, 128u, 128u}, 0u};
    if (core.controller_device == RETRO_DEVICE_JOYPAD && core.input_state != NULL) {
        /* Seed the dials from where the player left them, let the preset apply
           each pad, then keep the new dial positions once. Player two drives
           guest ports 1..3 under the same preset and never touches the dials. */
        input.rotary[0] = core.knobs[0];
        input.rotary[1] = core.knobs[1];
        ballercade_preset_apply_for_port(core.preset, poll_pad(0u), 0u, &input);
        uint32_t held2 = poll_pad(1u);
        for (unsigned port = 1u; port < 4u; port++)
            ballercade_preset_apply_for_port(core.preset, held2, port, &input);
        core.knobs[0] = input.rotary[0];
        core.knobs[1] = input.rotary[1];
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
    /* Check the device before any load work. A refusal is spoken once per
       actual device change: retro_run may already have armed the flag for this
       unchanged device, so the load still fails without a second message. */
    if (core.controller_device != RETRO_DEVICE_JOYPAD &&
        core.controller_device != RETRO_DEVICE_KEYBOARD) {
        if (core.controller_refused) return false;
        core.controller_refused = true;
        return refuse_load("unsupported controller device");
    }
    register_control_option();
    if (!select_xrgb8888()) return refuse_load("the frontend does not support XRGB8888 video");

    const char *system_directory = NULL;
    if (!core.environment(RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY, &system_directory) ||
        system_directory == NULL || system_directory[0] == '\0')
        return refuse_load("the frontend gave no system directory");

    uint8_t firmware[BALLERCADE_FIRMWARE_BYTES];
    const char *firmware_problem = read_firmware(system_directory, firmware);
    if (firmware_problem != NULL) return refuse_load(firmware_problem);

    read_control_map(system_directory);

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
    /* The null span and oversized size compute rejects were refused above, so
       this call cannot fail here. */
    (void)ballercade_identity_compute(cart_span, &identity);

    /* Resolve once per load: core option over local map over shipped table
       over default. A malformed preset falls back to the default instead of
       reaching the evaluator. */
    const char *option_value = read_control_option();
    ballercade_preset_reason reason = BALLERCADE_PRESET_REASON_FALLBACK;
    const ballercade_preset *preset = ballercade_preset_resolve(
        &identity, option_value, core.map_entries, core.map_entry_count, &reason);
    /* Forward guard: unreachable while only the shipped default exists, but
       this is the boundary where a future per-title preset reaches the
       evaluator, so a malformed preset must never cross it. */
    if (preset == NULL || !ballercade_preset_validate(preset)) {
        preset = ballercade_preset_default();
        reason = BALLERCADE_PRESET_REASON_FALLBACK;
    }
    const char *reason_name = ballercade_preset_reason_name(reason);

    ballercade_machine *previous = core.machine;
    core.machine = candidate;
    core.knobs[0] = BALLERCADE_KNOB_REST;
    core.knobs[1] = BALLERCADE_KNOB_REST;
    core.identity = identity;
    core.preset = preset;
    if (previous != NULL) ballercade_destroy(previous);
    (void)core.environment(RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS, input_descriptors);

    /* One bounded success message per load; retro_run never repeats it. */
    char preset_message[96];
    (void)snprintf(preset_message, sizeof(preset_message),
                   "Ballercade: control preset %s (%s)", preset->id, reason_name);
    struct retro_message message = {preset_message, 180u};
    (void)core.environment(RETRO_ENVIRONMENT_SET_MESSAGE, &message);

    log_identity(&identity, preset, reason_name);
    /* A supported, successful load re-arms the refusal for a later change. */
    core.controller_refused = false;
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
    memset(&core.identity, 0, sizeof(core.identity));
    core.preset = NULL;
    core.map_entry_count = 0u;
    core.map_text[0] = '\0';
    core.controller_refused = false;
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
