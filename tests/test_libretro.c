#define _POSIX_C_SOURCE 200809L
#ifdef __APPLE__
#define _DARWIN_C_SOURCE 1
#endif

#include "ballercade.h"
#include "content.h"
#include "graphics_cart.h"
#include "libretro.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "host_compat.h"

enum {
    PIXEL_COUNT = BALLERCADE_VIDEO_WIDTH * BALLERCADE_VIDEO_HEIGHT,
    MAX_AUDIO_SAMPLES =
        (BALLERCADE_MAX_ADVANCE_TSTATES * UINT64_C(384000)) /
            BALLERCADE_CPU_CLOCK_NUMERATOR + 1u,
    SYSTEM_PATH_CAPACITY = 4096
};

_Static_assert(GRAPHICS_CART_BYTES == BALLERCADE_CART_BYTES,
               "graphics cart size must match the machine cartridge size");

#define REQUIRE(condition) do { if (!(condition)) { \
    fprintf(stderr, "ASSERTION: %s:%d: %s\n", __FILE__, __LINE__, #condition); \
    return false; \
} } while (0)

#define CHECK(condition) do { if (!(condition)) { \
    fprintf(stderr, "ASSERTION: %s:%d: %s\n", __FILE__, __LINE__, #condition); \
    goto cleanup; \
} } while (0)

/* Marked assertions name the control rule they guard so the mutation harness
   can tell an intended kill from an unrelated crash. */
#define REQUIRE_MARKED(marker, condition) do { if (!(condition)) { \
    fprintf(stderr, "ASSERTION: " #marker " %s:%d: %s\n", __FILE__, __LINE__, #condition); \
    return false; \
} } while (0)

#define CHECK_MARKED(marker, condition) do { if (!(condition)) { \
    fprintf(stderr, "ASSERTION: " #marker " %s:%d: %s\n", __FILE__, __LINE__, #condition); \
    goto cleanup; \
} } while (0)

typedef unsigned (RETRO_CALLCONV *api_version_fn)(void);
typedef void (RETRO_CALLCONV *set_environment_fn)(retro_environment_t);
typedef void (RETRO_CALLCONV *set_video_refresh_fn)(retro_video_refresh_t);
typedef void (RETRO_CALLCONV *set_audio_sample_fn)(retro_audio_sample_t);
typedef void (RETRO_CALLCONV *set_audio_sample_batch_fn)(retro_audio_sample_batch_t);
typedef void (RETRO_CALLCONV *set_input_poll_fn)(retro_input_poll_t);
typedef void (RETRO_CALLCONV *set_input_state_fn)(retro_input_state_t);
typedef void (RETRO_CALLCONV *init_fn)(void);
typedef void (RETRO_CALLCONV *deinit_fn)(void);
typedef void (RETRO_CALLCONV *get_system_info_fn)(struct retro_system_info *);
typedef void (RETRO_CALLCONV *get_system_av_info_fn)(struct retro_system_av_info *);
typedef void (RETRO_CALLCONV *set_controller_port_device_fn)(unsigned, unsigned);
typedef void (RETRO_CALLCONV *reset_fn)(void);
typedef void (RETRO_CALLCONV *run_fn)(void);
typedef size_t (RETRO_CALLCONV *serialize_size_fn)(void);
typedef bool (RETRO_CALLCONV *serialize_fn)(void *, size_t);
typedef bool (RETRO_CALLCONV *unserialize_fn)(const void *, size_t);
typedef void (RETRO_CALLCONV *cheat_reset_fn)(void);
typedef void (RETRO_CALLCONV *cheat_set_fn)(unsigned, bool, const char *);
typedef bool (RETRO_CALLCONV *load_game_fn)(const struct retro_game_info *);
typedef bool (RETRO_CALLCONV *load_game_special_fn)(unsigned, const struct retro_game_info *, size_t);
typedef void (RETRO_CALLCONV *unload_game_fn)(void);
typedef unsigned (RETRO_CALLCONV *get_region_fn)(void);
typedef void *(RETRO_CALLCONV *get_memory_data_fn)(unsigned);
typedef size_t (RETRO_CALLCONV *get_memory_size_fn)(unsigned);

typedef struct retro_api {
    api_version_fn api_version;
    set_environment_fn set_environment;
    set_video_refresh_fn set_video_refresh;
    set_audio_sample_fn set_audio_sample;
    set_audio_sample_batch_fn set_audio_sample_batch;
    set_input_poll_fn set_input_poll;
    set_input_state_fn set_input_state;
    init_fn init;
    deinit_fn deinit;
    get_system_info_fn get_system_info;
    get_system_av_info_fn get_system_av_info;
    set_controller_port_device_fn set_controller_port_device;
    reset_fn reset;
    run_fn run;
    serialize_size_fn serialize_size;
    serialize_fn serialize;
    unserialize_fn unserialize;
    cheat_reset_fn cheat_reset;
    cheat_set_fn cheat_set;
    load_game_fn load_game;
    load_game_special_fn load_game_special;
    unload_game_fn unload_game;
    get_region_fn get_region;
    get_memory_data_fn get_memory_data;
    get_memory_size_fn get_memory_size;
} retro_api;

typedef struct frontend_observer {
    unsigned joypad_buttons;
    unsigned joypad_buttons2;
    unsigned number_row;
    unsigned number_pad;
    bool polled_this_run;
    unsigned poll_calls;
    unsigned state_calls;
    unsigned keyboard_calls;
    unsigned bad_input_order;
    unsigned bad_input_query;
    unsigned video_calls;
    unsigned bad_video;
    unsigned batch_calls;
    unsigned scalar_calls;
    unsigned bad_audio;
    unsigned width;
    unsigned height;
    size_t pitch;
    size_t audio_frames;
    uint8_t video[PIXEL_COUNT * sizeof(uint32_t)];
    int16_t stereo[MAX_AUDIO_SAMPLES * 2u];
} frontend_observer;

static frontend_observer observer;
static const char *frontend_system_directory;
static bool accept_pixel_format = true;
static bool support_system_directory = true;
static unsigned pixel_format_calls;
static unsigned system_directory_calls;
static unsigned screen_messages;
static unsigned log_errors;
static unsigned warn_logs;
static unsigned info_logs;
static char screen_message[256];
static char log_message[256];
static char warn_message[256];
static char info_message[256];

static void RETRO_CALLCONV frontend_log(enum retro_log_level level, const char *format, ...) {
    va_list arguments;
    va_start(arguments, format);
    (void)vsnprintf(log_message, sizeof(log_message), format, arguments);
    va_end(arguments);
    if (level == RETRO_LOG_ERROR) log_errors++;
    if (level == RETRO_LOG_WARN) {
        warn_logs++;
        (void)snprintf(warn_message, sizeof(warn_message), "%s", log_message);
    }
    if (level == RETRO_LOG_INFO) {
        info_logs++;
        (void)snprintf(info_message, sizeof(info_message), "%s", log_message);
    }
}
static enum retro_pixel_format negotiated_pixel_format;
static const struct retro_input_descriptor *input_descriptors;

/* Core-option fakes. The default is a V2 frontend that reads back "auto", so
   an ordinary load resolves through the shipped table. */
static unsigned core_options_version = 2u;
static bool support_core_options = true;
static unsigned option_command;
static unsigned option_registrations;
static char registered_option_key[64];
static char registered_option_values[8][64];
static unsigned registered_option_value_count;
static char registered_option_default[64];
static const char *control_option_value = "auto";
static bool support_get_variable = true;
static unsigned get_variable_calls;

static void record_option_definition(const char *key,
                                     const struct retro_core_option_value *values,
                                     const char *default_value) {
    option_registrations++;
    (void)snprintf(registered_option_key, sizeof(registered_option_key), "%s",
                   key != NULL ? key : "");
    registered_option_value_count = 0u;
    if (values != NULL) {
        for (size_t i = 0u; i < 8u && values[i].value != NULL; i++) {
            (void)snprintf(registered_option_values[i],
                           sizeof(registered_option_values[i]), "%s", values[i].value);
            registered_option_value_count++;
        }
    }
    (void)snprintf(registered_option_default, sizeof(registered_option_default), "%s",
                   default_value != NULL ? default_value : "");
}

static void record_variables(const struct retro_variable *variables) {
    option_registrations++;
    (void)snprintf(registered_option_key, sizeof(registered_option_key), "%s",
                   variables[0].key != NULL ? variables[0].key : "");
    registered_option_value_count = 0u;
    const char *list = variables[0].value != NULL ? strstr(variables[0].value, "; ") : NULL;
    if (list != NULL) {
        const char *start = list + 2;
        while (*start != '\0' && registered_option_value_count < 8u) {
            const char *end = strchr(start, '|');
            size_t length = end != NULL ? (size_t)(end - start) : strlen(start);
            if (length >= sizeof(registered_option_values[0]))
                length = sizeof(registered_option_values[0]) - 1u;
            memcpy(registered_option_values[registered_option_value_count], start, length);
            registered_option_values[registered_option_value_count][length] = '\0';
            registered_option_value_count++;
            if (end == NULL) break;
            start = end + 1;
        }
    }
    (void)snprintf(registered_option_default, sizeof(registered_option_default), "%s",
                   registered_option_value_count > 0u ? registered_option_values[0] : "");
}

#define RESOLVE(member, symbol_name) do { \
    void *symbol_address = dlsym(module, symbol_name); \
    if (symbol_address == NULL) { \
        fprintf(stderr, "ASSERTION: missing Libretro symbol %s\n", symbol_name); \
        return false; \
    } \
    _Static_assert(sizeof(api->member) == sizeof(symbol_address), "POSIX function pointer size"); \
    memcpy(&api->member, &symbol_address, sizeof(api->member)); \
} while (0)

static bool resolve_api(void *module, retro_api *api) {
    if (dlsym(module, "ballercade_create") != NULL) {
        fputs("ASSERTION: Libretro module exports the native machine API\n", stderr);
        return false;
    }
    RESOLVE(api_version, "retro_api_version");
    RESOLVE(set_environment, "retro_set_environment");
    RESOLVE(set_video_refresh, "retro_set_video_refresh");
    RESOLVE(set_audio_sample, "retro_set_audio_sample");
    RESOLVE(set_audio_sample_batch, "retro_set_audio_sample_batch");
    RESOLVE(set_input_poll, "retro_set_input_poll");
    RESOLVE(set_input_state, "retro_set_input_state");
    RESOLVE(init, "retro_init");
    RESOLVE(deinit, "retro_deinit");
    RESOLVE(get_system_info, "retro_get_system_info");
    RESOLVE(get_system_av_info, "retro_get_system_av_info");
    RESOLVE(set_controller_port_device, "retro_set_controller_port_device");
    RESOLVE(reset, "retro_reset");
    RESOLVE(run, "retro_run");
    RESOLVE(serialize_size, "retro_serialize_size");
    RESOLVE(serialize, "retro_serialize");
    RESOLVE(unserialize, "retro_unserialize");
    RESOLVE(cheat_reset, "retro_cheat_reset");
    RESOLVE(cheat_set, "retro_cheat_set");
    RESOLVE(load_game, "retro_load_game");
    RESOLVE(load_game_special, "retro_load_game_special");
    RESOLVE(unload_game, "retro_unload_game");
    RESOLVE(get_region, "retro_get_region");
    RESOLVE(get_memory_data, "retro_get_memory_data");
    RESOLVE(get_memory_size, "retro_get_memory_size");
    return true;
}

static bool read_exact_file(const char *path, uint8_t *bytes, size_t expected_size) {
    FILE *file = fopen(path, "rb");
    if (file == NULL) return false;
    size_t length = fread(bytes, 1u, expected_size, file);
    int extra = fgetc(file);
    bool ok = ferror(file) == 0 && length == expected_size && extra == EOF;
    if (fclose(file) != 0) ok = false;
    return ok;
}

static bool write_file(const char *path, const uint8_t *bytes, size_t size) {
    FILE *file = fopen(path, "wb");
    if (file == NULL) return false;
    bool ok = fwrite(bytes, 1u, size, file) == size;
    if (fclose(file) != 0) ok = false;
    return ok;
}

static bool make_system_directory(char directory[SYSTEM_PATH_CAPACITY],
                                  char firmware_path[SYSTEM_PATH_CAPACITY],
                                  const uint8_t firmware[BALLERCADE_FIRMWARE_BYTES]) {
    memcpy(directory, BALLERCADE_SCRATCH_PATTERN, sizeof(BALLERCADE_SCRATCH_PATTERN));
    if (mkdtemp(directory) == NULL) return false;
    int written = snprintf(firmware_path, SYSTEM_PATH_CAPACITY,
                           "%s/ballercade-boot.bin", directory);
    if (written < 0 || (size_t)written >= SYSTEM_PATH_CAPACITY) {
        (void)rmdir(directory);
        return false;
    }
    if (write_file(firmware_path, firmware, BALLERCADE_FIRMWARE_BYTES)) return true;
    (void)unlink(firmware_path);
    (void)rmdir(directory);
    return false;
}

static bool control_map_path(const char *directory, char path[SYSTEM_PATH_CAPACITY]) {
    int written = snprintf(path, SYSTEM_PATH_CAPACITY, "%s/%s", directory,
                           BALLERCADE_CONTROL_MAP_FILENAME);
    return written > 0 && (size_t)written < SYSTEM_PATH_CAPACITY;
}

static bool write_control_map(const char *directory, const char *text,
                              char path[SYSTEM_PATH_CAPACITY]) {
    if (!control_map_path(directory, path)) return false;
    return write_file(path, (const uint8_t *)text, strlen(text));
}

static bool write_repeated_map(const char *path, const char *hex, unsigned lines) {
    FILE *file = fopen(path, "wb");
    if (file == NULL) return false;
    bool ok = true;
    for (unsigned i = 0u; i < lines; i++)
        if (fprintf(file, "sha1 %s default\n", hex) < 0) ok = false;
    if (fclose(file) != 0) ok = false;
    return ok;
}

/* Exactly 64 KiB of valid lines followed by one byte, so truncation is the
   only condition the adapter reports. */
static bool write_truncated_map(const char *path, const char *line, size_t line_bytes) {
    FILE *file = fopen(path, "wb");
    if (file == NULL) return false;
    bool ok = true;
    for (unsigned i = 0u; i < BALLERCADE_CONTROL_MAP_LINES; i++)
        if (fwrite(line, 1u, line_bytes, file) != line_bytes) ok = false;
    if (fputc('x', file) == EOF) ok = false;
    if (fclose(file) != 0) ok = false;
    return ok;
}

/* 255 complete lines followed by a malformed line long enough that the 64 KiB
   boundary falls inside it, so the prefix ends mid-line. */
static bool write_midline_truncated_map(const char *path, const char *line) {
    FILE *file = fopen(path, "wb");
    if (file == NULL) return false;
    bool ok = true;
    for (unsigned i = 0u; i < BALLERCADE_CONTROL_MAP_LINES - 1u; i++)
        if (fwrite(line, 1u, BALLERCADE_CONTROL_MAP_LINE_BYTES, file) !=
            BALLERCADE_CONTROL_MAP_LINE_BYTES)
            ok = false;
    static const char partial[] = "not a map line";
    if (fwrite(partial, 1u, sizeof(partial) - 1u, file) != sizeof(partial) - 1u) ok = false;
    for (unsigned i = 0u; i < BALLERCADE_CONTROL_MAP_LINE_BYTES; i++)
        if (fputc(' ', file) == EOF) ok = false;
    if (fputc('\n', file) == EOF) ok = false;
    if (fclose(file) != 0) ok = false;
    return ok;
}

static bool frontend_environment(unsigned command, void *data) {
    if (command == RETRO_ENVIRONMENT_SET_PIXEL_FORMAT) {
        if (data == NULL) return false;
        pixel_format_calls++;
        negotiated_pixel_format = *(const enum retro_pixel_format *)data;
        return accept_pixel_format;
    }
    if (command == RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY) {
        if (data == NULL) return false;
        system_directory_calls++;
        if (!support_system_directory) return false;
        *(const char **)data = frontend_system_directory;
        return true;
    }
    if (command == RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS) {
        input_descriptors = data;
        return data != NULL;
    }
    if (command == RETRO_ENVIRONMENT_GET_LOG_INTERFACE) {
        if (data == NULL) return false;
        ((struct retro_log_callback *)data)->log = frontend_log;
        return true;
    }
    if (command == RETRO_ENVIRONMENT_SET_MESSAGE) {
        const struct retro_message *message = data;
        if (message == NULL || message->msg == NULL || message->frames == 0u) return false;
        screen_messages++;
        (void)snprintf(screen_message, sizeof(screen_message), "%s", message->msg);
        return true;
    }
    if (command == RETRO_ENVIRONMENT_GET_CORE_OPTIONS_VERSION) {
        if (data == NULL) return false;
        if (!support_core_options) return false;
        *(unsigned *)data = core_options_version;
        return true;
    }
    if (command == RETRO_ENVIRONMENT_SET_CORE_OPTIONS_V2) {
        const struct retro_core_options_v2 *options = data;
        if (options == NULL || options->definitions == NULL ||
            options->definitions[0].key == NULL) return false;
        option_command = command;
        record_option_definition(options->definitions[0].key,
                                 options->definitions[0].values,
                                 options->definitions[0].default_value);
        return true;
    }
    if (command == RETRO_ENVIRONMENT_SET_CORE_OPTIONS) {
        const struct retro_core_option_definition *options = data;
        if (options == NULL || options[0].key == NULL) return false;
        option_command = command;
        record_option_definition(options[0].key, options[0].values,
                                 options[0].default_value);
        return true;
    }
    if (command == RETRO_ENVIRONMENT_SET_VARIABLES) {
        const struct retro_variable *variables = data;
        if (variables == NULL || variables[0].key == NULL) return false;
        option_command = command;
        record_variables(variables);
        return true;
    }
    if (command == RETRO_ENVIRONMENT_GET_VARIABLE) {
        struct retro_variable *variable = data;
        if (variable == NULL) return false;
        get_variable_calls++;
        if (!support_get_variable) return false;
        variable->value = control_option_value;
        return true;
    }
    return false;
}

static void frontend_video(const void *data, unsigned width, unsigned height, size_t pitch) {
    observer.video_calls++;
    observer.width = width;
    observer.height = height;
    observer.pitch = pitch;
    if (data == NULL || width != BALLERCADE_VIDEO_WIDTH || height != BALLERCADE_VIDEO_HEIGHT ||
        pitch != (size_t)BALLERCADE_VIDEO_WIDTH * sizeof(uint32_t)) {
        observer.bad_video++;
        return;
    }
    memcpy(observer.video, data, sizeof(observer.video));
}

static void frontend_audio_sample(int16_t left, int16_t right) {
    observer.scalar_calls++;
    if (observer.scalar_calls > MAX_AUDIO_SAMPLES) {
        observer.bad_audio++;
        return;
    }
    size_t offset = (observer.scalar_calls - 1u) * 2u;
    observer.stereo[offset] = left;
    observer.stereo[offset + 1u] = right;
    observer.audio_frames++;
}

static size_t frontend_audio_batch(const int16_t *data, size_t frames) {
    observer.batch_calls++;
    if (data == NULL || frames > MAX_AUDIO_SAMPLES) {
        observer.bad_audio++;
        return 0u;
    }
    memcpy(observer.stereo, data, frames * 2u * sizeof(data[0]));
    observer.audio_frames = frames;
    return frames;
}

static void frontend_input_poll(void) {
    if (observer.polled_this_run) observer.bad_input_order++;
    observer.polled_this_run = true;
    observer.poll_calls++;
}

static int16_t frontend_input_state(unsigned port, unsigned device,
                                    unsigned index, unsigned id) {
    if (!observer.polled_this_run) observer.bad_input_order++;
    if (port > 1u || index != 0u) {
        observer.bad_input_query++;
        return 0;
    }
    if (device == RETRO_DEVICE_KEYBOARD && port != 0u) {
        observer.bad_input_query++;
        return 0;
    }
    if (device == RETRO_DEVICE_JOYPAD) {
        observer.state_calls++;
        unsigned buttons = port == 0u ? observer.joypad_buttons : observer.joypad_buttons2;
        switch (id) {
            case RETRO_DEVICE_ID_JOYPAD_UP:
            case RETRO_DEVICE_ID_JOYPAD_DOWN:
            case RETRO_DEVICE_ID_JOYPAD_LEFT:
            case RETRO_DEVICE_ID_JOYPAD_RIGHT:
            case RETRO_DEVICE_ID_JOYPAD_A:
            case RETRO_DEVICE_ID_JOYPAD_X:
            case RETRO_DEVICE_ID_JOYPAD_Y:
            case RETRO_DEVICE_ID_JOYPAD_B:
            case RETRO_DEVICE_ID_JOYPAD_L:
            case RETRO_DEVICE_ID_JOYPAD_R:
            case RETRO_DEVICE_ID_JOYPAD_L2:
            case RETRO_DEVICE_ID_JOYPAD_R2:
            case RETRO_DEVICE_ID_JOYPAD_SELECT:
            case RETRO_DEVICE_ID_JOYPAD_START:
            case RETRO_DEVICE_ID_JOYPAD_L3:
            case RETRO_DEVICE_ID_JOYPAD_R3:
                return (buttons & (1u << id)) != 0u;
        }
    } else if (device == RETRO_DEVICE_KEYBOARD) {
        observer.keyboard_calls++;
        if (id >= RETROK_0 && id <= RETROK_9)
            return (observer.number_row & (1u << (id - RETROK_0))) != 0u;
        if (id >= RETROK_KP0 && id <= RETROK_KP9)
            return (observer.number_pad & (1u << (id - RETROK_KP0))) != 0u;
    }
    observer.bad_input_query++;
    return 0;
}

static ballercade_input make_input(bool right, bool trigger) {
    ballercade_input input = {{0u, 0u, 0u, 0u}, {128u, 128u, 128u, 128u}, 0u};
    if (right) input.ports[0] = (uint8_t)(input.ports[0] | BALLERCADE_PLAYER_RIGHT);
    if (trigger) input.ports[0] = (uint8_t)(input.ports[0] | BALLERCADE_PLAYER_TRIGGER);
    return input;
}

static bool advance_native_frame(ballercade_machine *machine,
                                 const ballercade_input *input,
                                 uint8_t rgb24[BALLERCADE_VIDEO_BYTES],
                                 int16_t mono[MAX_AUDIO_SAMPLES],
                                 size_t *audio_samples) {
    ballercade_advance_request request = {
        .tstates = BALLERCADE_MAX_ADVANCE_TSTATES,
        .input = input,
        .rgb24 = rgb24,
        .rgb24_capacity = BALLERCADE_VIDEO_BYTES,
        .mono_s16 = mono,
        .mono_s16_capacity = MAX_AUDIO_SAMPLES,
        .trace = NULL,
        .trace_capacity = 0u
    };
    ballercade_advance_result result = ballercade_advance(machine, &request);
    if (result.status != BALLERCADE_OK || !result.frame_complete) return false;
    *audio_samples = result.audio_samples;
    return true;
}

static uint32_t expected_xrgb8888(const uint8_t *rgb24, size_t pixel) {
    size_t offset = pixel * 3u;
    return ((uint32_t)rgb24[offset] << 16u) |
           ((uint32_t)rgb24[offset + 1u] << 8u) |
           (uint32_t)rgb24[offset + 2u];
}

static uint32_t observed_pixel(unsigned x, unsigned y) {
    uint32_t pixel = 0u;
    size_t offset = ((size_t)y * BALLERCADE_VIDEO_WIDTH + x) * sizeof(pixel);
    memcpy(&pixel, observer.video + offset, sizeof(pixel));
    return pixel;
}

/* Maps a rendered pixel back to the witness program's 2-bit palette index. */
static unsigned observed_color_index(unsigned x, unsigned y) {
    static const uint32_t colors[] = {0x000000, 0x494949, 0x929292, 0xffffff};
    uint32_t actual = observed_pixel(x, y);
    for (unsigned i = 0; i < 4u; i++)
        if (actual == colors[i]) return i;
    return 4u;
}

/* Reconstructs one packed witness byte from the four pixels that show it. */
static uint8_t observed_screen_byte(unsigned offset) {
    unsigned value = 0u;
    for (unsigned pixel = 0; pixel < 4u; pixel++)
        value = (value << 2) | observed_color_index(offset * 4u + pixel, 0u);
    return (uint8_t)value;
}

static bool run_and_compare_frame(const retro_api *api, ballercade_machine *baseline,
                                  bool frontend_right, bool frontend_trigger,
                                  bool native_right, bool native_trigger,
                                  bool expect_input_queries, bool scalar_audio,
                                  uint32_t *witness_pixel) {
    uint8_t rgb24[BALLERCADE_VIDEO_BYTES];
    int16_t mono[MAX_AUDIO_SAMPLES];
    size_t expected_samples = 0u;
    ballercade_input input = make_input(native_right, native_trigger);
    REQUIRE(advance_native_frame(baseline, &input, rgb24, mono, &expected_samples));

    memset(&observer, 0, sizeof(observer));
    if (frontend_right) observer.joypad_buttons |= 1u << RETRO_DEVICE_ID_JOYPAD_RIGHT;
    if (frontend_trigger) observer.joypad_buttons |= 1u << RETRO_DEVICE_ID_JOYPAD_A;
    api->run();

    REQUIRE(observer.poll_calls == 1u);
    REQUIRE(observer.state_calls == (expect_input_queries ? 30u : 0u));
    REQUIRE(observer.keyboard_calls == (expect_input_queries ? 20u : 0u));
    REQUIRE(observer.bad_input_order == 0u);
    REQUIRE(observer.bad_input_query == 0u);
    REQUIRE(observer.video_calls == 1u && observer.bad_video == 0u);
    if (scalar_audio) {
        REQUIRE(observer.batch_calls == 0u && observer.scalar_calls == expected_samples);
    } else {
        REQUIRE(observer.batch_calls == 1u && observer.scalar_calls == 0u);
    }
    REQUIRE(observer.bad_audio == 0u && observer.audio_frames == expected_samples);

    for (size_t i = 0u; i < PIXEL_COUNT; i++) {
        uint32_t actual = 0u;
        memcpy(&actual, observer.video + i * sizeof(actual), sizeof(actual));
        REQUIRE(actual == expected_xrgb8888(rgb24, i));
    }
    for (size_t i = 0u; i < expected_samples; i++) {
        REQUIRE(observer.stereo[i * 2u] == mono[i]);
        REQUIRE(observer.stereo[i * 2u + 1u] == mono[i]);
    }
    *witness_pixel = observed_pixel(8u, 0u);
    return true;
}

static bool no_frontend_delivery(void) {
    return observer.poll_calls == 0u && observer.state_calls == 0u &&
           observer.keyboard_calls == 0u &&
           observer.video_calls == 0u && observer.batch_calls == 0u &&
           observer.scalar_calls == 0u;
}

/* Shows the keypad columns, guest ports 0..3 and both dials as packed screen
   bytes 0..9, so a frame's guest input is readable from the rendered pixels. */
static const uint8_t mapping_program[] = {
    0x3e, 0x02, 0xd3, 0x01,       /* Palette index 1, intensity 2. */
    0x3e, 0x04, 0xd3, 0x02,       /* Palette index 2, intensity 4. */
    0x3e, 0x07, 0xd3, 0x03,       /* Palette index 3, intensity 7. */
    0xdb, 0x14, 0x32, 0x00, 0x40, /* Column 0. */
    0xdb, 0x15, 0x32, 0x01, 0x40, /* Column 1. */
    0xdb, 0x16, 0x32, 0x02, 0x40, /* Column 2. */
    0xdb, 0x17, 0x32, 0x03, 0x40, /* Column 3. */
    0xdb, 0x10, 0x32, 0x04, 0x40, /* Guest port 0. */
    0xdb, 0x11, 0x32, 0x05, 0x40, /* Guest port 1. */
    0xdb, 0x12, 0x32, 0x06, 0x40, /* Guest port 2. */
    0xdb, 0x13, 0x32, 0x07, 0x40, /* Guest port 3. */
    0xdb, 0x1c, 0x32, 0x08, 0x40, /* Player-one knob. */
    0xdb, 0x1d, 0x32, 0x09, 0x40, /* Player-two knob. */
    0xc3, 0x0c, 0x20              /* Poll again. */
};

static bool check_input_frame(const retro_api *api, unsigned number_row,
                              unsigned number_pad, unsigned joypad,
                              uint32_t expected_matrix, uint8_t expected_switches) {
    static const uint32_t colors[] = {0x000000, 0x494949, 0x929292, 0xffffff};
    unsigned joypad2 = observer.joypad_buttons2;
    memset(&observer, 0, sizeof(observer));
    observer.joypad_buttons2 = joypad2;
    observer.number_row = number_row;
    observer.number_pad = number_pad;
    observer.joypad_buttons = joypad;
    api->run();
    REQUIRE(observer.poll_calls == 1u && observer.bad_input_order == 0u &&
            observer.bad_input_query == 0u && observer.bad_video == 0u &&
            observer.video_calls == 1u);
    for (unsigned column = 0; column < 4u; column++) {
        uint32_t packed = (expected_matrix >> (6u * column)) & 0x3fu;
        for (unsigned pixel = 0; pixel < 4u; pixel++) {
            unsigned color = (packed >> (6u - 2u * pixel)) & 3u;
            REQUIRE(observed_pixel(4u * column + pixel, 0u) == colors[color]);
        }
    }
    for (unsigned pixel = 0; pixel < 4u; pixel++) {
        unsigned color = ((unsigned)expected_switches >> (6u - 2u * pixel)) & 3u;
        REQUIRE(observed_pixel(16u + pixel, 0u) == colors[color]);
    }
    for (unsigned pixel = 0; pixel < 12u; pixel++)
        REQUIRE(observed_pixel(20u + pixel, 0u) == colors[0]);
    return true;
}

/* Runs one frame with both pads, then reads the keypad columns, all four guest
   ports and both dials back from the witness program's screen bytes. */
static bool players_frame(const retro_api *api, unsigned joypad1, unsigned joypad2,
                          unsigned number_row, unsigned number_pad,
                          uint32_t expected_keypad, const uint8_t expected_ports[4],
                          uint8_t expected_knob0, uint8_t expected_knob1) {
    memset(&observer, 0, sizeof(observer));
    observer.joypad_buttons = joypad1;
    observer.joypad_buttons2 = joypad2;
    observer.number_row = number_row;
    observer.number_pad = number_pad;
    api->run();
    REQUIRE(observer.poll_calls == 1u && observer.bad_input_order == 0u &&
            observer.bad_input_query == 0u && observer.bad_video == 0u &&
            observer.video_calls == 1u);
    /* One poll and thirty joypad state calls per two-pad frame. The keyboard
       loop short-circuits the numeric-pad query when a number-row digit is
       already held, so its call count is not fixed. */
    REQUIRE(observer.state_calls == 30u);
    REQUIRE(observer.keyboard_calls >= 19u && observer.keyboard_calls <= 20u);
    for (unsigned column = 0; column < 4u; column++)
        REQUIRE(observed_screen_byte(column) ==
                (uint8_t)((expected_keypad >> (6u * column)) & 0x3fu));
    for (unsigned port = 0; port < 4u; port++)
        REQUIRE(observed_screen_byte(4u + port) == expected_ports[port]);
    REQUIRE(observed_screen_byte(8u) == expected_knob0);
    REQUIRE(observed_screen_byte(9u) == expected_knob1);
    return true;
}

/* Runs one frame under an unsupported device: neutral guest input, one
   delivered video and audio frame, and the expected refusal counts. */
static bool refusal_frame(const retro_api *api, unsigned joypad1, unsigned joypad2,
                          unsigned expected_messages, unsigned expected_errors) {
    memset(&observer, 0, sizeof(observer));
    observer.joypad_buttons = joypad1;
    observer.joypad_buttons2 = joypad2;
    api->run();
    REQUIRE(observer.poll_calls == 1u);
    REQUIRE(observer.state_calls == 0u && observer.keyboard_calls == 0u);
    REQUIRE(observer.bad_input_query == 0u);
    REQUIRE(observer.video_calls == 1u && observer.bad_video == 0u);
    REQUIRE(observer.batch_calls == 1u && observer.scalar_calls == 0u);
    REQUIRE(observer.bad_audio == 0u && observer.audio_frames > 0u);
    REQUIRE(screen_messages == expected_messages);
    REQUIRE(log_errors == expected_errors);
    for (unsigned column = 0; column < 4u; column++)
        REQUIRE(observed_screen_byte(column) == 0u);
    for (unsigned port = 0; port < 4u; port++)
        REQUIRE(observed_screen_byte(4u + port) == 0u);
    REQUIRE(observed_screen_byte(8u) == 128u);
    REQUIRE(observed_screen_byte(9u) == 128u);
    return true;
}

/* Runs one frame holding `joypad` and reads back both knobs, which the input
   program copies to the ninth and tenth screen bytes. */
static bool knobs_read(const retro_api *api, unsigned joypad, unsigned expected,
                       unsigned second) {
    static const uint32_t colors[] = {0x000000, 0x494949, 0x929292, 0xffffff};
    memset(&observer, 0, sizeof(observer));
    observer.joypad_buttons = joypad;
    api->run();
    REQUIRE(observer.video_calls == 1u && observer.bad_input_query == 0u);
    for (unsigned pixel = 0; pixel < 4u; pixel++) {
        unsigned color = (expected >> (6u - 2u * pixel)) & 3u;
        REQUIRE(observed_pixel(32u + pixel, 0u) == colors[color]);
        color = (second >> (6u - 2u * pixel)) & 3u;
        REQUIRE(observed_pixel(36u + pixel, 0u) == colors[color]);
    }
    return true;
}

/* L and R turn a dial that stays where it was left and stops at both ends. */
static bool check_knob(const retro_api *api, const struct retro_game_info *game) {
    const unsigned down = 1u << RETRO_DEVICE_ID_JOYPAD_L;
    const unsigned up = 1u << RETRO_DEVICE_ID_JOYPAD_R;
    REQUIRE(api->load_game(game));
    REQUIRE(knobs_read(api, 0u, 128u, 128u));
    REQUIRE(knobs_read(api, up, 130u, 128u));
    REQUIRE(knobs_read(api, up, 132u, 128u));
    REQUIRE(knobs_read(api, 0u, 132u, 128u));
    REQUIRE(knobs_read(api, up | down, 132u, 128u));
    REQUIRE(knobs_read(api, down, 130u, 128u));
    api->reset(); /* A console reset does not move a physical dial. */
    REQUIRE(knobs_read(api, 0u, 130u, 128u));
    for (unsigned n = 0; n < 70u; n++) api->run();
    for (unsigned n = 0; n < 70u; n++) REQUIRE(knobs_read(api, down, n < 65u ? 128u - 2u * n : 0u, 128u));
    for (unsigned n = 0; n < 135u; n++) REQUIRE(knobs_read(api, up, n < 127u ? 2u * n + 2u : 255u, 128u));
    /* L2 and R2 turn player two's knob and leave player one's. No modifier:
       the handheld frontend reserves Select for its hotkeys. */
    const unsigned down2 = 1u << RETRO_DEVICE_ID_JOYPAD_L2;
    const unsigned up2 = 1u << RETRO_DEVICE_ID_JOYPAD_R2;
    REQUIRE(knobs_read(api, down2, 255u, 126u));
    REQUIRE(knobs_read(api, up2, 255u, 128u));
    REQUIRE(knobs_read(api, up2 | down2, 255u, 128u));
    REQUIRE(knobs_read(api, down | down2, 253u, 126u));
    REQUIRE(knobs_read(api, up | up2, 255u, 128u));
    for (unsigned n = 0; n < 70u; n++) REQUIRE(knobs_read(api, down2, 255u, n < 63u ? 126u - 2u * n : 0u));
    api->set_controller_port_device(0u, RETRO_DEVICE_KEYBOARD);
    REQUIRE(knobs_read(api, up2, 255u, 0u));
    /* An unsupported device refuses once and continues on neutral input. */
    screen_messages = 0u;
    log_errors = 0u;
    screen_message[0] = '\0';
    log_message[0] = '\0';
    api->set_controller_port_device(0u, RETRO_DEVICE_NONE);
    REQUIRE(knobs_read(api, down, 128u, 128u));
    REQUIRE(screen_messages == 1u && log_errors == 1u);
    REQUIRE(strstr(screen_message, "unsupported controller device") != NULL);
    REQUIRE(strstr(log_message, "unsupported controller device") != NULL);
    api->set_controller_port_device(0u, RETRO_DEVICE_JOYPAD);
    screen_messages = 0u;
    log_errors = 0u;
    REQUIRE(knobs_read(api, 0u, 255u, 0u));
    REQUIRE(screen_messages == 0u && log_errors == 0u);
    REQUIRE(api->load_game(game));
    REQUIRE(knobs_read(api, 0u, 128u, 128u));
    static const struct { unsigned button; const char *label; } turns[] = {
        {RETRO_DEVICE_ID_JOYPAD_L, "Knob Down"}, {RETRO_DEVICE_ID_JOYPAD_R, "Knob Up"},
        {RETRO_DEVICE_ID_JOYPAD_L2, "Player 2 Knob Down"},
        {RETRO_DEVICE_ID_JOYPAD_R2, "Player 2 Knob Up"}
    };
    for (unsigned i = 0; i < 4u; i++) {
        const struct retro_input_descriptor *entry = input_descriptors;
        while (entry->description != NULL && entry->id != turns[i].button) entry++;
        REQUIRE(entry->description != NULL && strcmp(entry->description, turns[i].label) == 0);
    }
    return true;
}

/* Both keypad banks: Start or L3 plus the D-pad and face buttons reaches the
   calculator digits, R3 reaches the calculator operators, play is suppressed
   while a bank is held, and nothing latches on release. */
static bool check_keypad_banks(const retro_api *api) {
    const unsigned start = 1u << RETRO_DEVICE_ID_JOYPAD_START;
    const unsigned l3 = 1u << RETRO_DEVICE_ID_JOYPAD_L3;
    const unsigned r3 = 1u << RETRO_DEVICE_ID_JOYPAD_R3;
    const unsigned select = 1u << RETRO_DEVICE_ID_JOYPAD_SELECT;
    const unsigned up = 1u << RETRO_DEVICE_ID_JOYPAD_UP;
    const unsigned down = 1u << RETRO_DEVICE_ID_JOYPAD_DOWN;
    const unsigned left = 1u << RETRO_DEVICE_ID_JOYPAD_LEFT;
    const unsigned right = 1u << RETRO_DEVICE_ID_JOYPAD_RIGHT;
    const unsigned a = 1u << RETRO_DEVICE_ID_JOYPAD_A;
    const unsigned b = 1u << RETRO_DEVICE_ID_JOYPAD_B;
    const unsigned x = 1u << RETRO_DEVICE_ID_JOYPAD_X;
    const unsigned y = 1u << RETRO_DEVICE_ID_JOYPAD_Y;

    /* Each row is the same input with and without its bank modifier. The
       released columns are what that input must do unmodified: movement or
       trigger for the D-pad and A, the keypad 1/2/3 aliases for X, Y and B. */
    static const struct {
        unsigned buttons;
        uint8_t keypad_bit;
        uint8_t released_switches;
        uint32_t released_keypad;
    } numbers[] = {
        {up | left, 22u, 0x05u, 0u},
        {up | right, 10u, 0x09u, 0u},
        {down | left, 20u, 0x06u, 0u},
        {down | right, 8u, 0x0au, 0u},
        {up, 16u, 0x01u, 0u},
        {down, 14u, 0x02u, 0u},
        {left, 21u, 0x04u, 0u},
        {right, 9u, 0x08u, 0u},
        {a, 15u, 0x10u, 0u},
        {b, 17u, 0u, UINT32_C(1) << 10},
        {x, 11u, 0u, UINT32_C(1) << 22},
        {y, 5u, 0u, UINT32_C(1) << 16}
    };
    static const struct {
        unsigned buttons;
        uint8_t keypad_bit;
        uint8_t released_switches;
        uint32_t released_keypad;
    } functions[] = {
        {up | left, 0u, 0x05u, 0u},
        {up | right, 2u, 0x09u, 0u},
        {down | left, 23u, 0x06u, 0u},
        {down | right, 13u, 0x0au, 0u},
        {up, 1u, 0x01u, 0u},
        {down, 19u, 0x02u, 0u},
        {left, 3u, 0x04u, 0u},
        {right, 18u, 0x08u, 0u},
        {a, 4u, 0x10u, 0u},
        {b, 7u, 0u, UINT32_C(1) << 10},
        {x, 12u, 0u, UINT32_C(1) << 22},
        {y, 6u, 0u, UINT32_C(1) << 16}
    };

    /* Every numbers-bank key, once with Start and again with L3. */
    for (size_t i = 0; i < sizeof(numbers) / sizeof(numbers[0]); i++) {
        uint32_t keypad = UINT32_C(1) << numbers[i].keypad_bit;
        const unsigned modifiers[] = {start, l3};
        for (size_t m = 0; m < sizeof(modifiers) / sizeof(modifiers[0]); m++) {
            REQUIRE(check_input_frame(api, 0u, 0u, modifiers[m] | numbers[i].buttons,
                                      keypad, 0u));
            REQUIRE(observer.state_calls == 30u && observer.keyboard_calls == 20u);
        }
        /* The same input without the modifier is ordinary play again. */
        REQUIRE(check_input_frame(api, 0u, 0u, numbers[i].buttons,
                                  numbers[i].released_keypad,
                                  numbers[i].released_switches));
        REQUIRE(observer.state_calls == 30u && observer.keyboard_calls == 20u);
    }
    /* Every functions-bank key. */
    for (size_t i = 0; i < sizeof(functions) / sizeof(functions[0]); i++) {
        uint32_t keypad = UINT32_C(1) << functions[i].keypad_bit;
        REQUIRE(check_input_frame(api, 0u, 0u, r3 | functions[i].buttons, keypad, 0u));
        REQUIRE(observer.state_calls == 30u && observer.keyboard_calls == 20u);
        REQUIRE(check_input_frame(api, 0u, 0u, functions[i].buttons,
                                  functions[i].released_keypad,
                                  functions[i].released_switches));
        REQUIRE(observer.state_calls == 30u && observer.keyboard_calls == 20u);
    }
    /* A modifier alone presses no key and no switch. */
    const unsigned alone[] = {start, l3, r3};
    for (size_t i = 0; i < sizeof(alone) / sizeof(alone[0]); i++) {
        REQUIRE(check_input_frame(api, 0u, 0u, alone[i], 0u, 0u));
        REQUIRE(observer.state_calls == 30u && observer.keyboard_calls == 20u);
    }
    /* Both modifiers held give the numbers bank precedence. */
    REQUIRE(check_input_frame(api, 0u, 0u, start | r3 | up, UINT32_C(1) << 16, 0u));
    REQUIRE(check_input_frame(api, 0u, 0u, l3 | r3 | up, UINT32_C(1) << 16, 0u));
    /* The bank key wins and the play trigger stays suppressed. */
    REQUIRE(check_input_frame(api, 0u, 0u, start | a, UINT32_C(1) << 15, 0u));
    REQUIRE(check_input_frame(api, 0u, 0u, r3 | a, UINT32_C(1) << 4, 0u));
    /* Three directions, and the opposite pair, emit no key in either bank. */
    static const unsigned rejected[] = {up | left | right, up | down};
    for (size_t i = 0; i < sizeof(rejected) / sizeof(rejected[0]); i++) {
        REQUIRE(check_input_frame(api, 0u, 0u, start | rejected[i], 0u, 0u));
        REQUIRE(check_input_frame(api, 0u, 0u, r3 | rejected[i], 0u, 0u));
    }
    /* Select is never queried, so it cannot change the bank decision. */
    REQUIRE(check_input_frame(api, 0u, 0u, select | up, 0u, 0x01u));
    REQUIRE(observer.state_calls == 30u);
    REQUIRE(check_input_frame(api, 0u, 0u, select | x, UINT32_C(1) << 22, 0u));
    REQUIRE(observer.state_calls == 30u);
    REQUIRE(check_input_frame(api, 0u, 0u, select | start | up, UINT32_C(1) << 16, 0u));
    REQUIRE(observer.state_calls == 30u);
    /* A key held across a bank switch changes meaning once and never latches. */
    static const struct {
        unsigned buttons;
        uint32_t keypad;
        uint8_t switches;
    } transition[] = {
        {up, 0u, 0x01u},
        {up | start, UINT32_C(1) << 16, 0u},
        {up | start | r3, UINT32_C(1) << 16, 0u},
        {up, 0u, 0x01u},
        {0u, 0u, 0u}
    };
    for (size_t i = 0; i < sizeof(transition) / sizeof(transition[0]); i++) {
        REQUIRE(check_input_frame(api, 0u, 0u, transition[i].buttons,
                                  transition[i].keypad, transition[i].switches));
        REQUIRE(observer.state_calls == 30u && observer.keyboard_calls == 20u);
    }
    return true;
}

static bool test_input_mapping(const retro_api *api) {
    /* Show the keypad columns and guest ports as adjacent packed screen bytes. */
    static const unsigned digit_bits[] = {17, 22, 16, 10, 21, 15, 9, 20, 14, 8};
    static const unsigned menu_buttons[] = {
        RETRO_DEVICE_ID_JOYPAD_X, RETRO_DEVICE_ID_JOYPAD_Y, RETRO_DEVICE_ID_JOYPAD_B
    };
    static const struct {
        unsigned button;
        uint8_t guest_switch;
        const char *label;
    } controller[] = {
        {RETRO_DEVICE_ID_JOYPAD_UP, 0x01, "Move Up"},
        {RETRO_DEVICE_ID_JOYPAD_DOWN, 0x02, "Move Down"},
        {RETRO_DEVICE_ID_JOYPAD_LEFT, 0x04, "Move Left"},
        {RETRO_DEVICE_ID_JOYPAD_RIGHT, 0x08, "Move Right"},
        {RETRO_DEVICE_ID_JOYPAD_A, 0x10, "Trigger"}
    };
    uint8_t cart[BALLERCADE_CART_BYTES] = {0};
    memcpy(cart, mapping_program, sizeof(mapping_program));
    struct retro_game_info game = {.data = cart, .size = sizeof(cart)};
    REQUIRE(api->load_game(&game));
    for (unsigned digit = 0; digit < 10u; digit++) {
        uint32_t expected = UINT32_C(1) << digit_bits[digit];
        REQUIRE(check_input_frame(api, 1u << digit, 0u, 0u, expected, 0u));
        REQUIRE(check_input_frame(api, 0u, 1u << digit, 0u, expected, 0u));
    }
    /* X, Y and B keep their keypad 1/2/3 aliases with no modifier held; the
       zero expected switches assert that the aliases do not also play. */
    for (unsigned i = 0; i < 3u; i++) {
        unsigned button = 1u << menu_buttons[i];
        uint32_t expected = UINT32_C(1) << digit_bits[i + 1u];
        REQUIRE(check_input_frame(api, 0u, 0u, button, expected, 0u));
    }
    for (size_t i = 0; i < sizeof(controller) / sizeof(controller[0]); i++) {
        REQUIRE(check_input_frame(api, 0u, 0u, 1u << controller[i].button,
                                  0u, controller[i].guest_switch));
    }
    unsigned diagonal_and_trigger = (1u << RETRO_DEVICE_ID_JOYPAD_UP) |
                                    (1u << RETRO_DEVICE_ID_JOYPAD_LEFT) |
                                    (1u << RETRO_DEVICE_ID_JOYPAD_A);
    unsigned combined = diagonal_and_trigger | (1u << menu_buttons[1]);
    REQUIRE(check_input_frame(api, 1u << 1, 1u << 3, combined,
                              (UINT32_C(1) << 22) | (UINT32_C(1) << 16) |
                              (UINT32_C(1) << 10), 0x15));
    REQUIRE(check_input_frame(api, 0u, 0u, 0u, 0u, 0u));
    api->set_controller_port_device(0u, RETRO_DEVICE_KEYBOARD);
    REQUIRE(check_input_frame(api, 1u << 1, 0u, combined, UINT32_C(1) << 22, 0u));
    screen_messages = 0u;
    log_errors = 0u;
    screen_message[0] = '\0';
    log_message[0] = '\0';
    api->set_controller_port_device(0u, RETRO_DEVICE_NONE);
    REQUIRE(check_input_frame(api, 1u << 1, 1u << 3, combined, 0u, 0u));
    REQUIRE(observer.keyboard_calls == 0u && observer.state_calls == 0u);
    REQUIRE(screen_messages == 1u && log_errors == 1u);
    REQUIRE(strstr(screen_message, "unsupported controller device") != NULL);
    api->set_controller_port_device(0u, RETRO_DEVICE_JOYPAD);
    screen_messages = 0u;
    log_errors = 0u;
    REQUIRE(check_input_frame(api, 0u, 0u, 0u, 0u, 0u));
    REQUIRE(screen_messages == 0u && log_errors == 0u);
    api->set_controller_port_device(1u, RETRO_DEVICE_NONE); /* Other ports are ignored. */
    REQUIRE(check_input_frame(api, 1u << 1, 1u << 3, combined,
                              (UINT32_C(1) << 22) | (UINT32_C(1) << 16) |
                              (UINT32_C(1) << 10), 0x15));
    REQUIRE(input_descriptors != NULL);
    for (size_t i = 0; i < sizeof(controller) / sizeof(controller[0]); i++) {
        const struct retro_input_descriptor *entry = input_descriptors;
        while (entry->description != NULL && entry->id != controller[i].button) entry++;
        REQUIRE(entry->description != NULL && strcmp(entry->description, controller[i].label) == 0);
        REQUIRE(entry->port == 0u && entry->device == RETRO_DEVICE_JOYPAD && entry->index == 0u);
    }
    for (unsigned i = 0; i < 3u; i++) {
        const struct retro_input_descriptor *entry = input_descriptors;
        while (entry->description != NULL && entry->id != menu_buttons[i]) entry++;
        const char *name = i == 0u ? "Keypad 1" : i == 1u ? "Keypad 2" : "Keypad 3";
        REQUIRE(entry->description != NULL && strcmp(entry->description, name) == 0);
        REQUIRE(entry->port == 0u && entry->device == RETRO_DEVICE_JOYPAD && entry->index == 0u);
    }
    /* RetroArch names the three bank modifiers so a player can find them. */
    static const struct {
        unsigned button;
        const char *label;
    } bank_descriptors[] = {
        {RETRO_DEVICE_ID_JOYPAD_START, "Numbers Keypad (Start)"},
        {RETRO_DEVICE_ID_JOYPAD_L3, "Numbers Keypad (L3 Fallback)"},
        {RETRO_DEVICE_ID_JOYPAD_R3, "Functions Keypad (R3)"}
    };
    for (size_t i = 0; i < sizeof(bank_descriptors) / sizeof(bank_descriptors[0]); i++) {
        const struct retro_input_descriptor *entry = input_descriptors;
        while (entry->description != NULL && entry->id != bank_descriptors[i].button) entry++;
        REQUIRE(entry->description != NULL &&
                strcmp(entry->description, bank_descriptors[i].label) == 0);
        REQUIRE(entry->port == 0u && entry->device == RETRO_DEVICE_JOYPAD && entry->index == 0u);
    }
    REQUIRE(check_keypad_banks(api));
    REQUIRE(check_knob(api, &game));
    return true;
}

/* Builds a cart identity from a table row's public 40-hex digest and size. */
static bool identity_from_row(const ballercade_control_row *row,
                              ballercade_cart_identity *identity) {
    if (row == NULL || row->sha1_hex == NULL || identity == NULL) return false;
    if (strlen(row->sha1_hex) != BALLERCADE_SHA1_HEX_CHARS) return false;
    for (size_t byte = 0; byte < BALLERCADE_SHA1_BYTES; byte++) {
        unsigned value = 0u;
        for (unsigned half = 0u; half < 2u; half++) {
            char hex = row->sha1_hex[2u * byte + half];
            unsigned digit;
            if (hex >= '0' && hex <= '9') digit = (unsigned)(hex - '0');
            else if (hex >= 'a' && hex <= 'f') digit = (unsigned)(hex - 'a') + 10u;
            else return false;
            value = value * 16u + digit;
        }
        identity->sha1[byte] = (uint8_t)value;
    }
    /* The table matches on (size, sha1), so the size must come from the row. */
    identity->size = row->size;
    return true;
}

/* The Wizard row names the safe default and its MAME-published digest resolves
   to that preset by identity. X, Y and B reach keypad 1, 2 and 3 unbanked. An
   identity with no table row still falls back to the same preset and reaches
   the same keys. */
static bool wizard_qualified_on_default(void) {
    const ballercade_control_row *row = ballercade_control_find_shortname("wizard");
    REQUIRE(row != NULL);
    REQUIRE(row->preset_id != NULL && strcmp(row->preset_id, "default") == 0);
    REQUIRE(row->provenance != NULL && strstr(row->provenance, ";assign:default") != NULL);

    ballercade_cart_identity identity;
    REQUIRE(identity_from_row(row, &identity));
    ballercade_preset_reason reason = BALLERCADE_PRESET_REASON_OPTION;
    const ballercade_preset *preset =
        ballercade_preset_resolve(&identity, NULL, NULL, 0u, &reason);
    REQUIRE(preset != NULL && preset->id != NULL);
    REQUIRE(strcmp(preset->id, "default") == 0);
    REQUIRE(reason == BALLERCADE_PRESET_REASON_IDENTITY);

    const uint32_t aliases = (UINT32_C(1) << BALLERCADE_PAD_X) |
                             (UINT32_C(1) << BALLERCADE_PAD_Y) |
                             (UINT32_C(1) << BALLERCADE_PAD_B);
    const uint32_t expected_keypad = (UINT32_C(1) << 22) |
                                     (UINT32_C(1) << 16) |
                                     (UINT32_C(1) << 10);
    ballercade_input input = {{0u, 0u, 0u, 0u}, {128u, 128u, 128u, 128u}, 0u};
    ballercade_preset_apply_for_port(preset, aliases, 0u, &input);
    REQUIRE(input.keypad == expected_keypad);
    REQUIRE(input.ports[0] == 0u);

    /* Negative control: an unassigned 4 KiB image has no table row and resolves
       by fallback, yet reaches the same unbanked keypad digits. */
    uint8_t unassigned[4096];
    memset(unassigned, 0xa5, sizeof(unassigned));
    ballercade_cart_identity unknown;
    REQUIRE(ballercade_identity_compute(
        (ballercade_span){unassigned, sizeof(unassigned)}, &unknown));
    REQUIRE(ballercade_control_lookup(&unknown) == NULL);
    reason = BALLERCADE_PRESET_REASON_OPTION;
    const ballercade_preset *fallback =
        ballercade_preset_resolve(&unknown, NULL, NULL, 0u, &reason);
    REQUIRE(fallback != NULL && fallback->id != NULL);
    REQUIRE(strcmp(fallback->id, "default") == 0);
    REQUIRE(reason == BALLERCADE_PRESET_REASON_FALLBACK);
    ballercade_input fallback_input = {{0u, 0u, 0u, 0u}, {128u, 128u, 128u, 128u}, 0u};
    ballercade_preset_apply_for_port(fallback, aliases, 0u, &fallback_input);
    REQUIRE(fallback_input.keypad == expected_keypad);
    REQUIRE(fallback_input.ports[0] == 0u);
    return true;
}

/* A refused load delivers no frame and, when the frontend can hear it, says
   why exactly once on screen and in the log. A null reason expects silence. */
static bool refused_load_says(const retro_api *api, const struct retro_game_info *game,
                              const char *reason) {
    memset(&observer, 0, sizeof(observer));
    screen_messages = 0u;
    log_errors = 0u;
    screen_message[0] = '\0';
    log_message[0] = '\0';
    REQUIRE(!api->load_game(game));
    REQUIRE(no_frontend_delivery());
    if (reason == NULL) {
        REQUIRE(screen_messages == 0u && log_errors == 0u);
        return true;
    }
    REQUIRE(screen_messages == 1u && log_errors == 1u);
    REQUIRE(strstr(screen_message, reason) != NULL);
    REQUIRE(strstr(log_message, reason) != NULL);
    return true;
}

typedef struct captured_frame {
    uint8_t video[PIXEL_COUNT * sizeof(uint32_t)];
    int16_t stereo[MAX_AUDIO_SAMPLES * 2u];
    size_t audio_frames;
} captured_frame;

static void save_captured_frame(captured_frame *saved) {
    memcpy(saved->video, observer.video, sizeof(saved->video));
    memcpy(saved->stereo, observer.stereo, sizeof(saved->stereo));
    saved->audio_frames = observer.audio_frames;
}

static bool captured_frame_matches(const captured_frame *expected) {
    return observer.audio_frames == expected->audio_frames &&
           memcmp(observer.video, expected->video, sizeof(expected->video)) == 0 &&
           memcmp(observer.stereo, expected->stereo,
                  expected->audio_frames * 2u * sizeof(expected->stereo[0])) == 0;
}

static bool write_sized_firmware(const char *path,
                                 const uint8_t *firmware,
                                 size_t size) {
    return write_file(path, firmware, size);
}

static bool check_cartridge_frame(const retro_api *api, uint32_t upper_pixel) {
    memset(&observer, 0, sizeof(observer));
    api->run();
    REQUIRE(observer.video_calls == 1u && observer.bad_video == 0u);
    REQUIRE(observed_pixel(0u, 0u) == UINT32_C(0x00ffffff));
    REQUIRE(observed_pixel(4u, 0u) == upper_pixel);
    return true;
}

static bool test_cartridge_extents(const retro_api *api) {
    static const uint8_t program[] = {
        0x3e, 0x07, 0xd3, 0x03,       /* Make palette index 3 white. */
        0x3a, 0xff, 0x2f, 0x32, 0x00, 0x40, /* Show byte at 0x2fff. */
        0x3a, 0x00, 0x30, 0x32, 0x01, 0x40, /* Show byte at 0x3000. */
        0x76                          /* HALT. */
    };
    static const uint8_t program_2k[] = {
        0x3e, 0x07, 0xd3, 0x03,       /* Make palette index 3 white. */
        0x3a, 0xff, 0x27, 0x32, 0x00, 0x40, /* Show byte at 0x27ff. */
        0x3a, 0x00, 0x28, 0x32, 0x01, 0x40, /* Show byte at 0x2800. */
        0x76                          /* HALT. */
    };
    uint8_t two_k_cart[BALLERCADE_CART_2K_BYTES] = {[0x07ff] = 0xc0u};
    uint8_t short_cart[BALLERCADE_CART_4K_BYTES] = {[0x0fff] = 0xc0u};
    uint8_t full_cart[BALLERCADE_CART_BYTES] = {[0x0fff] = 0xc0u};
    memcpy(two_k_cart, program_2k, sizeof(program_2k));
    memcpy(short_cart, program, sizeof(program));
    memcpy(full_cart, program, sizeof(program));
    struct retro_game_info full_game = {.data = full_cart, .size = sizeof(full_cart)};
    struct retro_game_info short_game = {.data = short_cart, .size = sizeof(short_cart)};
    struct retro_game_info two_k_game = {.data = two_k_cart, .size = sizeof(two_k_cart)};
    REQUIRE(api->load_game(&full_game));
    REQUIRE(check_cartridge_frame(api, UINT32_C(0x00000000)));
    REQUIRE(api->load_game(&short_game));
    REQUIRE(check_cartridge_frame(api, UINT32_C(0x00ffffff)));
    REQUIRE_MARKED(CONTROL_SIZE_ORACLE, api->load_game(&two_k_game));
    REQUIRE(check_cartridge_frame(api, UINT32_C(0x00ffffff)));
    REQUIRE(api->load_game(&full_game));
    REQUIRE(check_cartridge_frame(api, UINT32_C(0x00000000)));
    return true;
}

static bool contains_40_hex(const char *text) {
    size_t run = 0u;
    for (const char *p = text; *p != '\0'; p++) {
        bool hex = (*p >= '0' && *p <= '9') || (*p >= 'a' && *p <= 'f');
        run = hex ? run + 1u : 0u;
        if (run >= 40u) return true;
    }
    return false;
}

/* Identity is computed once per load and logged once: a resolved row names the
   size, the 40-hex identity and its preset id; an unknown cart names only the
   size. Frames, reset and a misleading path never re-hash or re-resolve. */
static bool test_identity_logging(const retro_api *api, const uint8_t *cart) {
    struct retro_game_info game = {.data = cart, .size = BALLERCADE_CART_BYTES};

    info_logs = 0u;
    info_message[0] = '\0';
    REQUIRE(api->load_game(&game));
    REQUIRE(info_logs == 1u);
    REQUIRE(strstr(info_message, "8192") != NULL);
    REQUIRE(strstr(info_message, "preset=default") != NULL);
    REQUIRE(strstr(info_message, "reason=identity") != NULL);
    REQUIRE(contains_40_hex(info_message));

    /* Frames and reset never recompute or re-log identity. */
    memset(&observer, 0, sizeof(observer));
    api->run();
    api->reset();
    REQUIRE(info_logs == 1u);

    /* The bytes, not the path, resolve the row. */
    struct retro_game_info misleading = {
        .path = "wizard-of-wor.bin",
        .data = cart,
        .size = BALLERCADE_CART_BYTES
    };
    info_logs = 0u;
    info_message[0] = '\0';
    REQUIRE(api->load_game(&misleading));
    REQUIRE(info_logs == 1u);
    REQUIRE(strstr(info_message, "preset=default") != NULL);
    REQUIRE(strstr(info_message, "reason=identity") != NULL);
    REQUIRE(strstr(info_message, "sha1=") != NULL);

    /* An unknown cart names its size, the fallback preset and reason, never a
       digest. These marked checks are the adapter's unknown-cart control. */
    uint8_t unknown_cart[BALLERCADE_CART_2K_BYTES] = {[0x07ff] = 0xc0u};
    struct retro_game_info unknown = {.data = unknown_cart, .size = sizeof(unknown_cart)};
    info_logs = 0u;
    info_message[0] = '\0';
    REQUIRE(api->load_game(&unknown));
    REQUIRE(info_logs == 1u);
    REQUIRE(strstr(info_message, "2048") != NULL);
    REQUIRE_MARKED(CONTROL_FALLBACK_ORACLE,
                   strstr(info_message, "preset=default") != NULL);
    REQUIRE_MARKED(CONTROL_FALLBACK_ORACLE,
                   strstr(info_message, "reason=fallback") != NULL);
    REQUIRE_MARKED(CONTROL_FALLBACK_ORACLE, !contains_40_hex(info_message));

    /* Unload clears identity; the next load logs exactly once again. */
    api->unload_game();
    info_logs = 0u;
    info_message[0] = '\0';
    REQUIRE(api->load_game(&game));
    REQUIRE(info_logs == 1u);
    REQUIRE(strstr(info_message, "preset=default") != NULL);
    return true;
}

static bool test_boundaries(const char *module_path,
                            const char *boot_path,
                            const char *cart_path) {
    uint8_t firmware[BALLERCADE_FIRMWARE_BYTES];
    uint8_t oversized_firmware[BALLERCADE_FIRMWARE_BYTES + 1u];
    uint8_t cart[BALLERCADE_CART_BYTES];
    uint8_t oversized_cart[BALLERCADE_CART_BYTES + 1u];
    char system_directory[SYSTEM_PATH_CAPACITY] = {0};
    char firmware_path[SYSTEM_PATH_CAPACITY] = {0};
    frontend_system_directory = NULL;
    pixel_format_calls = 0u;
    system_directory_calls = 0u;
    accept_pixel_format = true;
    support_system_directory = true;
    bool directory_created = false;
    bool initialized = false;
    bool loaded = false;
    bool success = false;
    void *module = NULL;
    ballercade_machine *baseline = NULL;
    retro_api api = {0};
    captured_frame initial_frame;

    CHECK(read_exact_file(boot_path, firmware, sizeof(firmware)));
    CHECK(read_exact_file(cart_path, cart, sizeof(cart)));
    memcpy(oversized_firmware, firmware, sizeof(firmware));
    oversized_firmware[BALLERCADE_FIRMWARE_BYTES] = 0xa5u;
    memcpy(oversized_cart, cart, sizeof(cart));
    oversized_cart[BALLERCADE_CART_BYTES] = 0x5au;
    CHECK(make_system_directory(system_directory, firmware_path, firmware));
    directory_created = true;
    frontend_system_directory = system_directory;

    module = dlopen(module_path, RTLD_NOW | RTLD_LOCAL);
    CHECK(module != NULL);
    CHECK(resolve_api(module, &api));
    CHECK(api.api_version() == RETRO_API_VERSION);
    api.set_environment(frontend_environment);
    api.set_video_refresh(frontend_video);
    api.set_audio_sample(frontend_audio_sample);
    api.set_audio_sample_batch(frontend_audio_batch);
    api.set_input_poll(frontend_input_poll);
    api.set_input_state(frontend_input_state);
    api.init();
    initialized = true;

    struct retro_game_info game = {
        .path = NULL,
        .data = cart,
        .size = sizeof(cart),
        .meta = NULL
    };
    struct retro_game_info null_cart = {
        .path = NULL,
        .data = NULL,
        .size = sizeof(cart),
        .meta = NULL
    };
    struct retro_game_info short_cart = {
        .path = NULL,
        .data = cart,
        .size = sizeof(cart) - 1u,
        .meta = NULL
    };
    struct retro_game_info short_2k_cart = {
        .path = NULL,
        .data = cart,
        .size = BALLERCADE_CART_2K_BYTES - 1u,
        .meta = NULL
    };
    struct retro_game_info long_cart = {
        .path = NULL,
        .data = oversized_cart,
        .size = sizeof(oversized_cart),
        .meta = NULL
    };
    CHECK(api.load_game(&game));
    loaded = true;
    CHECK(pixel_format_calls == 1u && system_directory_calls == 1u);

    baseline = ballercade_create();
    CHECK(baseline != NULL);
    ballercade_span firmware_span = {firmware, sizeof(firmware)};
    ballercade_span cart_span = {cart, sizeof(cart)};
    CHECK(ballercade_load(baseline, BALLERCADE_PROFILE_ID,
                          firmware_span, cart_span) == BALLERCADE_OK);

    CHECK(refused_load_says(&api, NULL, "no cartridge data"));
    CHECK(refused_load_says(&api, &null_cart, "no cartridge data"));
    CHECK(refused_load_says(&api, &short_2k_cart, "2048, 4096 or 8192 bytes"));
    CHECK(refused_load_says(&api, &short_cart, "2048, 4096 or 8192 bytes"));
    CHECK(refused_load_says(&api, &long_cart, "2048, 4096 or 8192 bytes"));

    CHECK(unlink(firmware_path) == 0);
    CHECK(refused_load_says(&api, &game, "ballercade-boot.bin not found"));
    CHECK(write_sized_firmware(firmware_path, firmware, sizeof(firmware) - 1u));
    CHECK(refused_load_says(&api, &game, "must be exactly 8192 bytes"));
    CHECK(write_sized_firmware(firmware_path, oversized_firmware,
                               sizeof(oversized_firmware)));
    CHECK(refused_load_says(&api, &game, "must be exactly 8192 bytes"));
    CHECK(write_sized_firmware(firmware_path, firmware, sizeof(firmware)));

    support_system_directory = false;
    CHECK(refused_load_says(&api, &game, "no system directory"));
    support_system_directory = true;
    frontend_system_directory = NULL;
    CHECK(refused_load_says(&api, &game, "no system directory"));
    frontend_system_directory = system_directory;

    api.set_environment(NULL);
    CHECK(refused_load_says(&api, &game, NULL));
    api.set_environment(frontend_environment);

    accept_pixel_format = false;
    CHECK(refused_load_says(&api, &game, "XRGB8888"));
    CHECK(negotiated_pixel_format == RETRO_PIXEL_FORMAT_XRGB8888);
    accept_pixel_format = true;

    /* An unsupported controller device refuses the load visibly. The mapping
       witness cart is active so refusal_frame can read the neutral input back
       from the rendered screen. */
    uint8_t mapping_cart[BALLERCADE_CART_BYTES] = {0};
    memcpy(mapping_cart, mapping_program, sizeof(mapping_program));
    struct retro_game_info mapping_game = {.data = mapping_cart, .size = sizeof(mapping_cart)};
    CHECK(api.load_game(&mapping_game));
    api.set_controller_port_device(0u, RETRO_DEVICE_NONE);
    CHECK(refused_load_says(&api, &game, "unsupported controller device"));
    /* The refused load already armed the refusal, so the next run must not
       repeat the message for the same unchanged device. */
    CHECK(refusal_frame(&api, 0u, 0u, 1u, 1u));
    /* A later supported load re-arms the refusal for a new device change. */
    api.set_controller_port_device(0u, RETRO_DEVICE_JOYPAD);
    CHECK(api.load_game(&mapping_game));
    screen_messages = 0u;
    log_errors = 0u;
    api.set_controller_port_device(0u, RETRO_DEVICE_NONE);
    CHECK(refusal_frame(&api, 0u, 0u, 1u, 1u));
    CHECK(!api.load_game(&game));
    CHECK(screen_messages == 1u && log_errors == 1u);
    api.set_controller_port_device(0u, RETRO_DEVICE_JOYPAD);
    /* Restore the standard cart for the frame comparisons that follow. */
    CHECK(api.load_game(&game));

    uint32_t witness = UINT32_MAX;
    CHECK(run_and_compare_frame(&api, baseline, false, false, false, false,
                                true, false, &witness));
    CHECK(witness == 0u);
    save_captured_frame(&initial_frame);
    CHECK(api.serialize_size() == 0u);
    CHECK(!api.serialize(NULL, 0u));
    CHECK(!api.unserialize(NULL, 0u));
    CHECK(!api.load_game_special(0u, &game, 1u));
    CHECK(api.get_region() == RETRO_REGION_NTSC);
    CHECK(api.get_memory_data(RETRO_MEMORY_SYSTEM_RAM) == NULL);
    CHECK(api.get_memory_size(RETRO_MEMORY_SYSTEM_RAM) == 0u);

    witness = UINT32_MAX;
    CHECK(run_and_compare_frame(&api, baseline, true, true, true, true,
                                true, false, &witness));
    CHECK(witness == UINT32_C(0x00ffffff));

    api.reset();
    CHECK(ballercade_reset(baseline) == BALLERCADE_OK);
    witness = UINT32_MAX;
    CHECK(run_and_compare_frame(&api, baseline, false, false, false, false,
                                true, false, &witness));
    CHECK(captured_frame_matches(&initial_frame));

    api.set_controller_port_device(0u, RETRO_DEVICE_NONE);
    witness = UINT32_MAX;
    CHECK(run_and_compare_frame(&api, baseline, true, true, false, false,
                                false, false, &witness));
    CHECK(witness == 0u);
    api.set_controller_port_device(0u, RETRO_DEVICE_JOYPAD);

    api.set_audio_sample_batch(NULL);
    api.reset();
    CHECK(ballercade_reset(baseline) == BALLERCADE_OK);
    witness = UINT32_MAX;
    CHECK(run_and_compare_frame(&api, baseline, false, false, false, false,
                                true, true, &witness));
    CHECK(captured_frame_matches(&initial_frame));
    api.set_audio_sample_batch(frontend_audio_batch);

    api.unload_game();
    loaded = false;
    memset(&observer, 0, sizeof(observer));
    api.run();
    CHECK(no_frontend_delivery());
    CHECK(api.load_game(&game));
    loaded = true;
    CHECK(ballercade_reset(baseline) == BALLERCADE_OK);
    witness = UINT32_MAX;
    CHECK(run_and_compare_frame(&api, baseline, false, false, false, false,
                                true, false, &witness));
    CHECK(captured_frame_matches(&initial_frame));
    witness = UINT32_MAX;
    CHECK(run_and_compare_frame(&api, baseline, true, true, true, true,
                                true, false, &witness));
    CHECK(witness == UINT32_C(0x00ffffff));

    CHECK(test_cartridge_extents(&api));
    success = true;

cleanup:
    if (loaded && api.unload_game != NULL) api.unload_game();
    if (initialized && api.deinit != NULL) api.deinit();
    if (baseline != NULL) ballercade_destroy(baseline);
    frontend_system_directory = NULL;
    if (module != NULL) (void)dlclose(module);
    if (directory_created) {
        (void)unlink(firmware_path);
        (void)rmdir(system_directory);
    }
    if (success) puts("Libretro lifecycle and refusal boundaries passed.");
    return success;
}

static bool test_success(const char *module_path,
                         const char *boot_path,
                         const char *cart_path) {
    uint8_t firmware[BALLERCADE_FIRMWARE_BYTES];
    uint8_t cart[BALLERCADE_CART_BYTES];
    char system_directory[SYSTEM_PATH_CAPACITY] = {0};
    char firmware_path[SYSTEM_PATH_CAPACITY] = {0};
    frontend_system_directory = NULL;
    pixel_format_calls = 0u;
    system_directory_calls = 0u;
    accept_pixel_format = true;
    support_system_directory = true;
    bool directory_created = false;
    bool initialized = false;
    bool loaded = false;
    bool success = false;
    void *module = NULL;
    ballercade_machine *baseline = NULL;
    retro_api api = {0};

    CHECK(read_exact_file(boot_path, firmware, sizeof(firmware)));
    CHECK(read_exact_file(cart_path, cart, sizeof(cart)));
    CHECK(make_system_directory(system_directory, firmware_path, firmware));
    directory_created = true;
    frontend_system_directory = system_directory;

    module = dlopen(module_path, RTLD_NOW | RTLD_LOCAL);
    CHECK(module != NULL);
    CHECK(resolve_api(module, &api));
    CHECK(api.api_version() == RETRO_API_VERSION);

    api.set_environment(frontend_environment);
    api.set_video_refresh(frontend_video);
    api.set_audio_sample(frontend_audio_sample);
    api.set_audio_sample_batch(frontend_audio_batch);
    api.set_input_poll(frontend_input_poll);
    api.set_input_state(frontend_input_state);

    struct retro_system_info system_info = {0};
    api.get_system_info(&system_info);
    CHECK(system_info.library_name != NULL && strcmp(system_info.library_name, "Ballercade") == 0);
    CHECK(system_info.library_version != NULL && strcmp(system_info.library_version, "0.1.0") == 0);
    CHECK(system_info.valid_extensions != NULL && strcmp(system_info.valid_extensions, "bin") == 0);
    CHECK(!system_info.need_fullpath && !system_info.block_extract);

    api.init();
    initialized = true;
    struct retro_game_info game = {
        .path = NULL,
        .data = cart,
        .size = sizeof(cart),
        .meta = NULL
    };
    info_logs = 0u;
    info_message[0] = '\0';
    option_registrations = 0u;
    get_variable_calls = 0u;
    CHECK(api.load_game(&game));
    loaded = true;
    CHECK(info_logs == 1u);
    CHECK(strstr(info_message, "8192") != NULL);
    CHECK(strstr(info_message, "preset=default") != NULL);
    CHECK(strstr(info_message, "reason=") != NULL);
    /* One registration with the fixed value list and default; the option is
       read once at load. */
    CHECK(option_registrations == 1u);
    CHECK(option_command == RETRO_ENVIRONMENT_SET_CORE_OPTIONS_V2);
    CHECK(strcmp(registered_option_key, "ballercade_control_preset") == 0);
    CHECK(registered_option_value_count == 2u);
    CHECK(strcmp(registered_option_values[0], "auto") == 0);
    CHECK(strcmp(registered_option_values[1], "default") == 0);
    CHECK(strcmp(registered_option_default, "auto") == 0);
    CHECK(get_variable_calls == 1u);
    CHECK(pixel_format_calls == 1u);
    CHECK(negotiated_pixel_format == RETRO_PIXEL_FORMAT_XRGB8888);
    CHECK(system_directory_calls == 1u);

    struct retro_system_av_info av_info = {0};
    api.get_system_av_info(&av_info);
    double expected_fps = ((double)BALLERCADE_CPU_CLOCK_NUMERATOR * 2.0) /
                          ((double)BALLERCADE_CPU_CLOCK_DENOMINATOR * 59605.0);
    CHECK(av_info.geometry.base_width == BALLERCADE_VIDEO_WIDTH);
    CHECK(av_info.geometry.base_height == BALLERCADE_VIDEO_HEIGHT);
    CHECK(av_info.geometry.max_width == BALLERCADE_VIDEO_WIDTH);
    CHECK(av_info.geometry.max_height == BALLERCADE_VIDEO_HEIGHT);
    CHECK(av_info.geometry.aspect_ratio ==
          (float)BALLERCADE_VIDEO_WIDTH / (float)BALLERCADE_VIDEO_HEIGHT);
    CHECK(av_info.timing.fps == expected_fps);
    CHECK(av_info.timing.sample_rate == BALLERCADE_AUDIO_RATE);

    baseline = ballercade_create();
    CHECK(baseline != NULL);
    ballercade_span firmware_span = {firmware, sizeof(firmware)};
    ballercade_span cart_span = {cart, sizeof(cart)};
    CHECK(ballercade_load(baseline, BALLERCADE_PROFILE_ID,
                          firmware_span, cart_span) == BALLERCADE_OK);

    uint32_t neutral_witness = UINT32_MAX;
    uint32_t active_witness = UINT32_MAX;
    CHECK(run_and_compare_frame(&api, baseline, false, false, false, false,
                                true, false, &neutral_witness));
    CHECK(neutral_witness == 0u);
    CHECK(run_and_compare_frame(&api, baseline, true, true, true, true,
                                true, false, &active_witness));
    CHECK(active_witness == UINT32_C(0x00ffffff));
    CHECK(active_witness != neutral_witness);
    CHECK(test_input_mapping(&api));
    CHECK(wizard_qualified_on_default());
    CHECK(test_identity_logging(&api, cart));
    success = true;

cleanup:
    if (loaded && api.unload_game != NULL) api.unload_game();
    if (initialized && api.deinit != NULL) api.deinit();
    if (baseline != NULL) ballercade_destroy(baseline);
    frontend_system_directory = NULL;
    if (module != NULL) (void)dlclose(module);
    if (directory_created) {
        (void)unlink(firmware_path);
        (void)rmdir(system_directory);
    }
    if (success) puts("Libretro ABI callbacks match the native synthetic baseline.");
    return success;
}

/* One frame of the graphics cart. Every expected value is a literal or follows
   from the frame number n. */
static bool check_graphics_frame(unsigned n) {
    static const uint32_t colors[] = {0x000000, 0x494949, 0x929292, 0xffffff};
    enum { DRAW, COLLISION, INTERRUPT, SCREEN, NAME_COUNT };
    static const char *const names[NAME_COUNT] = {"draw", "collision", "interrupt", "screen"};
    char differed[NAME_COUNT][96] = {{0}};

    for (unsigned y = 0; y < BALLERCADE_VIDEO_HEIGHT; y++) {
        for (unsigned x = 0; x < BALLERCADE_VIDEO_WIDTH; x++) {
            unsigned offset = y * GRAPHICS_SCREEN_ROW_BYTES + x / 4u;
            uint8_t packed = graphics_cart_expected_byte(n, offset);
            unsigned name = SCREEN;
            if (offset < 3u) name = DRAW;
            else if (offset == GRAPHICS_COUNTER_ADDRESS - GRAPHICS_SCREEN_BASE)
                name = INTERRUPT;
            else if (offset == GRAPHICS_COLLISION_ADDRESS - GRAPHICS_SCREEN_BASE)
                name = COLLISION;
            uint32_t expected = colors[((unsigned)packed >> (6u - 2u * (x % 4u))) & 3u];
            uint32_t actual = observed_pixel(x, y);
            if (actual != expected && differed[name][0] == '\0')
                (void)snprintf(differed[name], sizeof(differed[name]),
                               "pixel %u,%u is %06x, expected %06x",
                               x, y, (unsigned)actual, (unsigned)expected);
        }
    }

    int largest = 0;
    for (size_t i = 0u; i < observer.audio_frames && i < MAX_AUDIO_SAMPLES; i++)
        if (observer.stereo[i * 2u] > largest) largest = observer.stereo[i * 2u];
    if (largest != graphics_cart_expected_peak_sample(n) && differed[INTERRUPT][0] == '\0')
        (void)snprintf(differed[INTERRUPT], sizeof(differed[INTERRUPT]),
                       "largest left sample is %d, expected %d", largest,
                       graphics_cart_expected_peak_sample(n));

    bool ok = true;
    for (unsigned name = 0; name < NAME_COUNT; name++) {
        if (differed[name][0] == '\0') continue;
        fprintf(stderr, "ASSERTION: GRAPHICS_ORACLE %s: frame %u: %s\n",
                names[name], n, differed[name]);
        ok = false;
    }
    return ok;
}

/* A scanline interrupt each frame draws with expansion, shift, flop and XOR and
   reads port 0x08. Both routes run the same machine, so the literals in
   check_graphics_frame are what catches a wrong transform. */
static bool test_graphics(const char *module_path, const char *boot_path, const char *cart_path) {
    uint8_t firmware[BALLERCADE_FIRMWARE_BYTES];
    uint8_t cart[BALLERCADE_CART_BYTES] = {0};
    char system_directory[SYSTEM_PATH_CAPACITY] = {0};
    char firmware_path[SYSTEM_PATH_CAPACITY] = {0};
    frontend_system_directory = NULL;
    pixel_format_calls = 0u;
    system_directory_calls = 0u;
    accept_pixel_format = true;
    support_system_directory = true;
    bool directory_created = false;
    bool initialized = false;
    bool loaded = false;
    bool success = false;
    void *module = NULL;
    ballercade_machine *baseline = NULL;
    retro_api api = {0};

    uint8_t expected_cart[GRAPHICS_CART_BYTES];
    graphics_cart_build(expected_cart);
    CHECK(read_exact_file(cart_path, cart, sizeof(cart)));
    CHECK(memcmp(cart, expected_cart, sizeof(cart)) == 0);
    CHECK(read_exact_file(boot_path, firmware, sizeof(firmware)));
    CHECK(make_system_directory(system_directory, firmware_path, firmware));
    directory_created = true;
    frontend_system_directory = system_directory;

    module = dlopen(module_path, RTLD_NOW | RTLD_LOCAL);
    CHECK(module != NULL);
    CHECK(resolve_api(module, &api));
    api.set_environment(frontend_environment);
    api.set_video_refresh(frontend_video);
    api.set_audio_sample(frontend_audio_sample);
    api.set_audio_sample_batch(frontend_audio_batch);
    api.set_input_poll(frontend_input_poll);
    api.set_input_state(frontend_input_state);
    api.init();
    initialized = true;

    struct retro_game_info game = {.data = cart, .size = sizeof(cart)};
    CHECK(api.load_game(&game));
    loaded = true;

    baseline = ballercade_create();
    CHECK(baseline != NULL);
    ballercade_span firmware_span = {firmware, sizeof(firmware)};
    ballercade_span cart_span = {cart, sizeof(cart)};
    CHECK(ballercade_load(baseline, BALLERCADE_PROFILE_ID,
                          firmware_span, cart_span) == BALLERCADE_OK);

    bool ok = true;
    for (unsigned n = 1u; n <= 3u; n++) {
        uint32_t witness = 0u;
        CHECK(run_and_compare_frame(&api, baseline, false, false, false, false,
                                    true, false, &witness));
        ok = check_graphics_frame(n) && ok;
    }
    success = ok;

cleanup:
    if (loaded && api.unload_game != NULL) api.unload_game();
    if (initialized && api.deinit != NULL) api.deinit();
    if (baseline != NULL) ballercade_destroy(baseline);
    frontend_system_directory = NULL;
    if (module != NULL) (void)dlclose(module);
    if (directory_created) {
        (void)unlink(firmware_path);
        (void)rmdir(system_directory);
    }
    if (success) puts("Libretro graphics frames match the literal expectations.");
    return success;
}

static void reset_options_state(void) {
    memset(&observer, 0, sizeof(observer));
    screen_messages = 0u;
    log_errors = 0u;
    warn_logs = 0u;
    info_logs = 0u;
    get_variable_calls = 0u;
    option_registrations = 0u;
    option_command = 0u;
    registered_option_key[0] = '\0';
    registered_option_value_count = 0u;
    registered_option_default[0] = '\0';
    screen_message[0] = '\0';
    warn_message[0] = '\0';
    info_message[0] = '\0';
    pixel_format_calls = 0u;
    system_directory_calls = 0u;
    core_options_version = 2u;
    support_core_options = true;
    support_get_variable = true;
    control_option_value = "auto";
}

/* Loads once, checks the resolved reason, the warning budget, one success
   message and one registration, then proves a frame changes none of them. */
static bool load_with_option(const retro_api *api, const struct retro_game_info *game,
                             const char *value, ballercade_preset_reason expected,
                             unsigned expected_warns) {
    reset_options_state();
    control_option_value = value;
    REQUIRE(api->load_game(game));
    REQUIRE(info_logs == 1u);
    REQUIRE(strstr(info_message, "preset=default") != NULL);
    char reason_text[32];
    (void)snprintf(reason_text, sizeof(reason_text), "reason=%s",
                   ballercade_preset_reason_name(expected));
    REQUIRE(strstr(info_message, reason_text) != NULL);
    REQUIRE(warn_logs == expected_warns);
    REQUIRE(screen_messages == 1u);
    REQUIRE(strstr(screen_message, "control preset") != NULL);
    REQUIRE(option_registrations == 1u);
    REQUIRE(get_variable_calls == 1u);
    REQUIRE(system_directory_calls == 1u);
    REQUIRE(pixel_format_calls == 1u);

    memset(&observer, 0, sizeof(observer));
    api->run();
    REQUIRE(option_registrations == 1u);
    REQUIRE(get_variable_calls == 1u);
    REQUIRE(info_logs == 1u);
    REQUIRE(screen_messages == 1u);
    return true;
}

static bool test_options(const char *module_path, const char *boot_path,
                         const char *cart_path) {
    uint8_t firmware[BALLERCADE_FIRMWARE_BYTES];
    uint8_t cart[BALLERCADE_CART_BYTES];
    char system_directory[SYSTEM_PATH_CAPACITY] = {0};
    char firmware_path[SYSTEM_PATH_CAPACITY] = {0};
    char map_path[SYSTEM_PATH_CAPACITY] = {0};
    bool directory_created = false;
    bool initialized = false;
    bool loaded = false;
    bool success = false;
    void *module = NULL;
    retro_api api = {0};

    frontend_system_directory = NULL;
    reset_options_state();

    CHECK(read_exact_file(boot_path, firmware, sizeof(firmware)));
    CHECK(read_exact_file(cart_path, cart, sizeof(cart)));
    CHECK(make_system_directory(system_directory, firmware_path, firmware));
    directory_created = true;
    frontend_system_directory = system_directory;

    module = dlopen(module_path, RTLD_NOW | RTLD_LOCAL);
    CHECK(module != NULL);
    CHECK(resolve_api(module, &api));
    api.set_environment(frontend_environment);
    api.set_video_refresh(frontend_video);
    api.set_audio_sample(frontend_audio_sample);
    api.set_audio_sample_batch(frontend_audio_batch);
    api.set_input_poll(frontend_input_poll);
    api.set_input_state(frontend_input_state);
    api.init();
    initialized = true;

    struct retro_game_info game = {.data = cart, .size = sizeof(cart)};
    uint8_t unknown_cart[BALLERCADE_CART_2K_BYTES] = {[0x07ff] = 0xc0u};
    struct retro_game_info unknown = {.data = unknown_cart, .size = sizeof(unknown_cart)};

    ballercade_cart_identity identity;
    CHECK(ballercade_identity_compute((ballercade_span){cart, sizeof(cart)}, &identity));
    char cart_hex[BALLERCADE_SHA1_HEX_CHARS + 1];
    ballercade_identity_hex(&identity, cart_hex);

    /* No map: auto resolves through the shipped table and warns once. */
    CHECK(load_with_option(&api, &game, "auto", BALLERCADE_PRESET_REASON_IDENTITY, 1u));
    loaded = true;

    /* A known option id wins. */
    CHECK(load_with_option(&api, &game, "default", BALLERCADE_PRESET_REASON_OPTION, 1u));

    /* An unknown cart with an unknown option id reports option-unknown and no
       digest. */
    reset_options_state();
    control_option_value = "bogus";
    CHECK(api.load_game(&unknown));
    CHECK(info_logs == 1u);
    CHECK(strstr(info_message, "preset=default") != NULL);
    CHECK(strstr(info_message, "reason=option-unknown") != NULL);
    CHECK(!contains_40_hex(info_message));
    CHECK(warn_logs == 1u);
    CHECK(screen_messages == 1u);

    /* A valid map wins over the shipped table and logs no warning. */
    char map_text[256];
    int map_length = snprintf(map_text, sizeof(map_text), "sha1 %s default\n", cart_hex);
    CHECK(map_length > 0 && (size_t)map_length < sizeof(map_text));
    CHECK(write_control_map(system_directory, map_text, map_path));
    CHECK(load_with_option(&api, &game, "auto", BALLERCADE_PRESET_REASON_MAP, 0u));

    /* CRLF is tolerated. */
    map_length = snprintf(map_text, sizeof(map_text), "sha1 %s default\r\n", cart_hex);
    CHECK(map_length > 0 && (size_t)map_length < sizeof(map_text));
    CHECK(write_control_map(system_directory, map_text, map_path));
    CHECK(load_with_option(&api, &game, "auto", BALLERCADE_PRESET_REASON_MAP, 0u));

    /* A comment-only map is empty, not malformed. */
    CHECK(write_control_map(system_directory, "# no entries\n\n", map_path));
    CHECK(load_with_option(&api, &game, "auto", BALLERCADE_PRESET_REASON_IDENTITY, 0u));

    /* A malformed line warns once and falls back to the table. */
    CHECK(write_control_map(system_directory, "not a map line\n", map_path));
    CHECK(load_with_option(&api, &game, "auto", BALLERCADE_PRESET_REASON_IDENTITY, 1u));

    /* An unknown preset id is skipped and warns once. */
    map_length = snprintf(map_text, sizeof(map_text), "sha1 %s nosuchpreset\n", cart_hex);
    CHECK(map_length > 0 && (size_t)map_length < sizeof(map_text));
    CHECK(write_control_map(system_directory, map_text, map_path));
    CHECK(load_with_option(&api, &game, "auto", BALLERCADE_PRESET_REASON_IDENTITY, 1u));

    /* A duplicate identity is accepted; the last match wins. */
    map_length = snprintf(map_text, sizeof(map_text),
                          "sha1 %s default\nsha1 %s default\n", cart_hex, cart_hex);
    CHECK(map_length > 0 && (size_t)map_length < sizeof(map_text));
    CHECK(write_control_map(system_directory, map_text, map_path));
    CHECK(load_with_option(&api, &game, "auto", BALLERCADE_PRESET_REASON_MAP, 0u));

    /* A map over 64 KiB is truncated to its prefix and warns once. The prefix
       is exactly 256 valid lines so truncation is the only warning. */
    char line[BALLERCADE_CONTROL_MAP_LINE_BYTES + 1u];
    int line_length = snprintf(line, sizeof(line), "sha1 %s default", cart_hex);
    CHECK(line_length > 0 && (size_t)line_length < BALLERCADE_CONTROL_MAP_LINE_BYTES);
    for (size_t i = (size_t)line_length; i < BALLERCADE_CONTROL_MAP_LINE_BYTES - 1u; i++)
        line[i] = ' ';
    line[BALLERCADE_CONTROL_MAP_LINE_BYTES - 1u] = '\n';
    line[BALLERCADE_CONTROL_MAP_LINE_BYTES] = '\0';
    CHECK(control_map_path(system_directory, map_path));
    CHECK(write_truncated_map(map_path, line, BALLERCADE_CONTROL_MAP_LINE_BYTES));
    CHECK(load_with_option(&api, &game, "auto", BALLERCADE_PRESET_REASON_MAP, 1u));

    /* A prefix that ends mid-line drops the partial line, so truncation is
       still the only warning. */
    CHECK(write_midline_truncated_map(map_path, line));
    CHECK(load_with_option(&api, &game, "auto", BALLERCADE_PRESET_REASON_MAP, 1u));

    /* More than 256 lines drops the excess and warns once. */
    CHECK(write_repeated_map(map_path, cart_hex, BALLERCADE_CONTROL_MAP_LINES + 1u));
    CHECK(load_with_option(&api, &game, "auto", BALLERCADE_PRESET_REASON_MAP, 1u));

    /* A stale option value falls through for a known cart. */
    CHECK(unlink(map_path) == 0);
    CHECK(load_with_option(&api, &game, "stale-preset",
                           BALLERCADE_PRESET_REASON_IDENTITY, 1u));

    /* V1 and V0 frontends get the same one-option contract. */
    reset_options_state();
    core_options_version = 1u;
    CHECK(api.load_game(&game));
    CHECK(option_command == RETRO_ENVIRONMENT_SET_CORE_OPTIONS);
    CHECK(option_registrations == 1u);
    CHECK_MARKED(CONTROL_PRESET_KEY_ORACLE,
                 strcmp(registered_option_key, "ballercade_control_preset") == 0);
    CHECK(registered_option_value_count == 2u);
    CHECK(strcmp(registered_option_values[0], "auto") == 0);
    CHECK(strcmp(registered_option_values[1], "default") == 0);
    CHECK(strcmp(registered_option_default, "auto") == 0);

    reset_options_state();
    core_options_version = 0u;
    CHECK(api.load_game(&game));
    CHECK(option_command == RETRO_ENVIRONMENT_SET_VARIABLES);
    CHECK(option_registrations == 1u);
    CHECK(strcmp(registered_option_key, "ballercade_control_preset") == 0);
    CHECK(registered_option_value_count == 2u);
    CHECK(strcmp(registered_option_values[0], "auto") == 0);
    CHECK(strcmp(registered_option_values[1], "default") == 0);
    CHECK(strcmp(registered_option_default, "auto") == 0);

    /* A frontend without core-option or GET_VARIABLE support still loads. */
    reset_options_state();
    support_core_options = false;
    support_get_variable = false;
    CHECK(api.load_game(&game));
    CHECK(option_command == RETRO_ENVIRONMENT_SET_VARIABLES);
    CHECK(get_variable_calls == 1u);
    CHECK(strstr(info_message, "reason=identity") != NULL);

    /* auto stays selectable after an explicit default. */
    reset_options_state();
    control_option_value = "default";
    CHECK(api.load_game(&game));
    CHECK(strstr(info_message, "reason=option") != NULL);
    reset_options_state();
    control_option_value = "auto";
    CHECK(api.load_game(&game));
    CHECK(strstr(info_message, "reason=identity") != NULL);
    success = true;

cleanup:
    if (loaded && api.unload_game != NULL) api.unload_game();
    if (initialized && api.deinit != NULL) api.deinit();
    frontend_system_directory = NULL;
    if (module != NULL) (void)dlclose(module);
    (void)unlink(map_path);
    if (directory_created) {
        (void)unlink(firmware_path);
        (void)rmdir(system_directory);
    }
    if (success) puts("Libretro core option and control map cases passed.");
    return success;
}

/* Both pads under one active preset: player two reaches guest ports 1..3 and
   never player one's port or the shared dials, and port 1 has descriptors. */
static bool test_players(const char *module_path, const char *boot_path,
                         const char *cart_path) {
    uint8_t firmware[BALLERCADE_FIRMWARE_BYTES];
    uint8_t cart[BALLERCADE_CART_BYTES] = {0};
    char system_directory[SYSTEM_PATH_CAPACITY] = {0};
    char firmware_path[SYSTEM_PATH_CAPACITY] = {0};
    bool directory_created = false;
    bool initialized = false;
    bool loaded = false;
    bool success = false;
    void *module = NULL;
    retro_api api = {0};

    (void)cart_path; /* The mapping program replaces the generated cart. */
    frontend_system_directory = NULL;
    reset_options_state();
    control_option_value = "default";

    CHECK(read_exact_file(boot_path, firmware, sizeof(firmware)));
    memcpy(cart, mapping_program, sizeof(mapping_program));
    CHECK(make_system_directory(system_directory, firmware_path, firmware));
    directory_created = true;
    frontend_system_directory = system_directory;

    module = dlopen(module_path, RTLD_NOW | RTLD_LOCAL);
    CHECK(module != NULL);
    CHECK(resolve_api(module, &api));
    api.set_environment(frontend_environment);
    api.set_video_refresh(frontend_video);
    api.set_audio_sample(frontend_audio_sample);
    api.set_audio_sample_batch(frontend_audio_batch);
    api.set_input_poll(frontend_input_poll);
    api.set_input_state(frontend_input_state);
    api.init();
    initialized = true;

    struct retro_game_info game = {.data = cart, .size = sizeof(cart)};
    CHECK(api.load_game(&game));
    loaded = true;

    const uint8_t none[4] = {0u, 0u, 0u, 0u};
    const uint8_t player2_up[4] = {0u, 0x01u, 0x01u, 0x01u};
    const uint8_t both[4] = {0x08u, 0x01u, 0x01u, 0x01u};

    /* Player two's direction reaches guest ports 1, 2 and 3 and leaves port 0
       at zero; the shared dials do not move. */
    CHECK(players_frame(&api, 0u, 1u << RETRO_DEVICE_ID_JOYPAD_UP, 0u, 0u,
                        0u, player2_up, 128u, 128u));
    /* Player two's X still ORs keypad bit 22 into the shared keypad. */
    CHECK(players_frame(&api, 0u, 1u << RETRO_DEVICE_ID_JOYPAD_X, 0u, 0u,
                        UINT32_C(1) << 22, none, 128u, 128u));
    /* Player two's L cannot move either dial. */
    CHECK(players_frame(&api, 0u, 1u << RETRO_DEVICE_ID_JOYPAD_L, 0u, 0u,
                        0u, none, 128u, 128u));
    /* Player one's RIGHT and player two's UP stay isolated. */
    CHECK(players_frame(&api, 1u << RETRO_DEVICE_ID_JOYPAD_RIGHT,
                        1u << RETRO_DEVICE_ID_JOYPAD_UP, 0u, 0u,
                        0u, both, 128u, 128u));

    /* Keyboard digits on both the number row and the numeric pad press the
       same keypad bits with no modifier and while a bank is held; the
       keyboard path is not gated by the active preset. */
    static const unsigned digit_bits[] = {17, 22, 16, 10, 21, 15, 9, 20, 14, 8};
    for (unsigned digit = 0; digit < 10u; digit++) {
        uint32_t expected = UINT32_C(1) << digit_bits[digit];
        CHECK(players_frame(&api, 0u, 0u, 1u << digit, 0u, expected, none,
                            128u, 128u));
        CHECK(players_frame(&api, 0u, 0u, 0u, 1u << digit, expected, none,
                            128u, 128u));
        CHECK(players_frame(&api, 1u << RETRO_DEVICE_ID_JOYPAD_START, 0u,
                            1u << digit, 0u, expected, none, 128u, 128u));
        CHECK(players_frame(&api, 1u << RETRO_DEVICE_ID_JOYPAD_R3, 0u,
                            0u, 1u << digit, expected, none, 128u, 128u));
    }

    /* A run-time device change refuses once, visibly, and keeps the frame
       advancing on neutral input. */
    screen_messages = 0u;
    log_errors = 0u;
    screen_message[0] = '\0';
    log_message[0] = '\0';
    api.set_controller_port_device(0u, RETRO_DEVICE_NONE);
    CHECK(refusal_frame(&api, 1u << RETRO_DEVICE_ID_JOYPAD_RIGHT,
                        1u << RETRO_DEVICE_ID_JOYPAD_UP, 1u, 1u));
    CHECK(strstr(screen_message, "unsupported controller device") != NULL);
    CHECK(strstr(log_message, "unsupported controller device") != NULL);
    /* A second frame repeats neither the message nor the error log. */
    CHECK(refusal_frame(&api, 0u, 0u, 1u, 1u));
    /* A repeated identical set does not re-arm the refusal. */
    api.set_controller_port_device(0u, RETRO_DEVICE_NONE);
    CHECK(refusal_frame(&api, 0u, 0u, 1u, 1u));
    /* Restoring Joypad ends the refusal. */
    api.set_controller_port_device(0u, RETRO_DEVICE_JOYPAD);
    CHECK(players_frame(&api, 0u, 0u, 0u, 0u, 0u, none, 128u, 128u));
    CHECK(screen_messages == 1u && log_errors == 1u);

    /* Port 1 carries player-two descriptors. */
    REQUIRE(input_descriptors != NULL);
    static const struct {
        unsigned id;
        const char *label;
    } player2[] = {
        {RETRO_DEVICE_ID_JOYPAD_UP, "Player 2 Move Up"},
        {RETRO_DEVICE_ID_JOYPAD_DOWN, "Player 2 Move Down"},
        {RETRO_DEVICE_ID_JOYPAD_LEFT, "Player 2 Move Left"},
        {RETRO_DEVICE_ID_JOYPAD_RIGHT, "Player 2 Move Right"},
        {RETRO_DEVICE_ID_JOYPAD_A, "Player 2 Trigger"}
    };
    for (size_t i = 0; i < sizeof(player2) / sizeof(player2[0]); i++) {
        const struct retro_input_descriptor *entry = input_descriptors;
        while (entry->description != NULL &&
               !(entry->port == 1u && entry->id == player2[i].id))
            entry++;
        REQUIRE(entry->description != NULL &&
                strcmp(entry->description, player2[i].label) == 0);
        REQUIRE(entry->device == RETRO_DEVICE_JOYPAD && entry->index == 0u);
    }

    /* No input is polled or queried after unload. */
    api.unload_game();
    loaded = false;
    memset(&observer, 0, sizeof(observer));
    api.run();
    CHECK(no_frontend_delivery());
    success = true;

cleanup:
    if (loaded && api.unload_game != NULL) api.unload_game();
    if (initialized && api.deinit != NULL) api.deinit();
    frontend_system_directory = NULL;
    if (module != NULL) (void)dlclose(module);
    if (directory_created) {
        (void)unlink(firmware_path);
        (void)rmdir(system_directory);
    }
    if (success) puts("Libretro player-two ports and descriptors passed.");
    return success;
}

int main(int argc, char **argv) {
    bool boundaries = argc == 5 && strcmp(argv[4], "--boundaries") == 0;
    bool graphics = argc == 5 && strcmp(argv[4], "--graphics") == 0;
    bool options = argc == 5 && strcmp(argv[4], "--options") == 0;
    bool players = argc == 5 && strcmp(argv[4], "--players") == 0;
    if (argc != 4 && !boundaries && !graphics && !options && !players) {
        fputs("usage: ballercade_libretro_tests MODULE BOOT CART "
              "[--boundaries|--graphics|--options|--players]\n",
              stderr);
        return 2;
    }
    if (boundaries) return test_boundaries(argv[1], argv[2], argv[3]) ? 0 : 1;
    if (graphics) return test_graphics(argv[1], argv[2], argv[3]) ? 0 : 1;
    if (options) return test_options(argv[1], argv[2], argv[3]) ? 0 : 1;
    if (players) return test_players(argv[1], argv[2], argv[3]) ? 0 : 1;
    return test_success(argv[1], argv[2], argv[3]) ? 0 : 1;
}
