#include "ballercade.h"
#include "machine_debug.h"

#include <math.h>
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#undef NDEBUG
#define REQUIRE(condition) do { if (!(condition)) { \
    fprintf(stderr, "ASSERTION: %s:%d: %s\n", __FILE__, __LINE__, #condition); \
    return false; \
} } while (0)

enum { FRAME_BYTES = BALLERCADE_VIDEO_BYTES, TEST_TRACE_CAPACITY = 32000,
       RESET_TRACE_CAPACITY = 64000 };

static uint8_t *read_file(const char *path, size_t expected_size) {
    FILE *file = fopen(path, "rb");
    if (file == NULL) return NULL;
    uint8_t *bytes = malloc(expected_size + 1u);
    if (bytes == NULL) { fclose(file); return NULL; }
    size_t length = fread(bytes, 1, expected_size + 1u, file);
    bool failed = ferror(file) != 0;
    fclose(file);
    if (failed || length != expected_size) { free(bytes); return NULL; }
    return bytes;
}

typedef struct fixture {
    uint8_t *boot;
    uint8_t *cart;
} fixture;

static bool load_fixture_files(fixture *f, const char *boot_path, const char *cart_path) {
    f->boot = read_file(boot_path, BALLERCADE_FIRMWARE_BYTES);
    f->cart = read_file(cart_path, BALLERCADE_CART_BYTES);
    return f->boot != NULL && f->cart != NULL;
}

static void free_fixture(fixture *f) {
    free(f->boot); free(f->cart);
    f->boot = NULL; f->cart = NULL;
}

static ballercade_machine *new_loaded_machine(const fixture *f) {
    ballercade_machine *m = ballercade_create();
    if (m == NULL) return NULL;
    ballercade_span firmware = {f->boot, BALLERCADE_FIRMWARE_BYTES};
    ballercade_span cart = {f->cart, BALLERCADE_CART_BYTES};
    if (ballercade_load(m, BALLERCADE_PROFILE_ID, firmware, cart) != BALLERCADE_OK) {
        ballercade_destroy(m); return NULL;
    }
    return m;
}

static ballercade_input make_input(uint8_t port0) {
    ballercade_input in = {{0}, {128, 128, 128, 128}, 0};
    in.ports[0] = port0;
    return in;
}

static void request_buffers(ballercade_advance_request *r, const ballercade_input *in,
                            uint8_t *video, size_t video_capacity,
                            int16_t *audio, size_t audio_capacity,
                            ballercade_trace_event *trace, size_t trace_capacity,
                            uint64_t tstates) {
    *r = (ballercade_advance_request){
        .tstates = tstates, .input = in,
        .rgb24 = video, .rgb24_capacity = video_capacity,
        .mono_s16 = audio, .mono_s16_capacity = audio_capacity,
        .trace = trace, .trace_capacity = trace_capacity
    };
}

/* The CPU T-state at which sample `index` is taken. */
static uint64_t sample_tstate(size_t index) {
    return ((uint64_t)(index + 1u) * BALLERCADE_CPU_CLOCK_NUMERATOR + UINT64_C(383999)) /
           UINT64_C(384000);
}

static uint32_t expected_audio_samples(uint64_t ticks) {
    return (uint32_t)((ticks * UINT64_C(384000)) / BALLERCADE_CPU_CLOCK_NUMERATOR);
}

static uint8_t component_at(const uint8_t *rgb, unsigned x, unsigned y, unsigned channel) {
    return rgb[((size_t)y * BALLERCADE_VIDEO_WIDTH + x) * 3u + channel];
}

static bool find_event(const ballercade_trace_event *events, size_t count, uint8_t kind,
                       uint16_t address, ballercade_trace_event *found) {
    for (size_t i = 0; i < count; i++) {
        if (events[i].kind == kind && events[i].address == address) {
            if (found != NULL) *found = events[i];
            return true;
        }
    }
    return false;
}

static bool test_magic(const fixture *f) {
    const ballercade_profile_metadata *metadata = ballercade_get_profile_metadata();
    REQUIRE(metadata != NULL && strcmp(metadata->id, BALLERCADE_PROFILE_ID) == 0);
    REQUIRE(metadata->firmware_bytes == 8192u && metadata->cart_bytes == 8192u);
    REQUIRE(metadata->video_width == 160u && metadata->video_height == 102u);
    REQUIRE(metadata->audio_rate == 48000u && metadata->cpu_clock_numerator == 14318181u &&
            metadata->cpu_clock_denominator == 8u);
    ballercade_machine *m = new_loaded_machine(f);
    REQUIRE(m != NULL);
    uint8_t *video = calloc(FRAME_BYTES, 1);
    int16_t audio[800] = {0};
    ballercade_trace_event *trace = calloc(TEST_TRACE_CAPACITY, sizeof(*trace));
    REQUIRE(video != NULL && trace != NULL);
    ballercade_input input = make_input(0);
    ballercade_advance_request request;
    request_buffers(&request, &input, video, FRAME_BYTES, audio, 800, trace,
                    TEST_TRACE_CAPACITY, BALLERCADE_MAX_ADVANCE_TSTATES);
    ballercade_advance_result result = ballercade_advance(m, &request);
    REQUIRE(result.status == BALLERCADE_OK);
    REQUIRE(result.actual_tstates == 29803u);
    REQUIRE(result.cumulative_tstates == 29803u);
    REQUIRE(result.frame_complete && result.stop_reason == BALLERCADE_STOP_FRAME);
    REQUIRE(result.complete_frames == 1u);
    REQUIRE(result.audio_samples == expected_audio_samples(29803u));

    uint8_t screen = 0;
    REQUIRE(ballercade_inspect(m, 0x4001, &screen) == BALLERCADE_OK);
    const bool magic_matches = screen == (uint8_t)(0x55u ^ 0xaau);
    if (!magic_matches) {
        free(trace);
        free(video);
        ballercade_destroy(m);
        fputs("MAGIC_XOR_ORACLE\n", stderr);
        REQUIRE(magic_matches);
    }
    for (unsigned x = 4; x < 8; x++) {
        REQUIRE(component_at(video, x, 0, 0) == 255u);
        REQUIRE(component_at(video, x, 0, 1) == 255u);
        REQUIRE(component_at(video, x, 0, 2) == 255u);
    }
    /* The independent 0x4000 sentinel uses pixel code 2 and grayscale level 4. */
    REQUIRE(component_at(video, 0, 0, 0) == 146u);
    REQUIRE(component_at(video, 0, 0, 1) == 146u);
    REQUIRE(component_at(video, 0, 0, 2) == 146u);

    ballercade_trace_event magic_event;
    REQUIRE(find_event(trace, result.trace_written, BALLERCADE_TRACE_MAGIC_WRITE, 0x0001, &magic_event));
    REQUIRE(magic_event.destination == 0x4001u);
    REQUIRE(magic_event.previous == 0xaau && magic_event.value == 0xffu);
    REQUIRE(find_event(trace, result.trace_written, BALLERCADE_TRACE_FRAME, 0, &magic_event));
    REQUIRE(magic_event.guest_tstates == 29803u);

    /* Counter oracle: reset counters, master reload 0xe0 (32 T), Tone A reload 0xfc.
       With initial master count zero, its first pulse is at 256 T; the 256th
       Tone-A clock toggles at 256 + 255*32 = 8416 T. */
    const uint64_t first_transition_tick = 256u + 255u * 32u;
    const uint64_t sample_after_transition =
        (((first_transition_tick - 1u) * UINT64_C(384000)) /
         BALLERCADE_CPU_CLOCK_NUMERATOR) + 1u;
    REQUIRE(sample_after_transition < result.audio_samples);
    /* The sample that straddles the edge is high for part of its T-states. */
    const size_t edge = (size_t)sample_after_transition - 1u;
    const uint64_t before = sample_tstate(edge - 1u);
    const uint64_t high = sample_tstate(edge) - first_transition_tick + 1u;
    REQUIRE(audio[edge - 1u] == 0);
    REQUIRE(audio[edge] == (int)(high * 8190u / (sample_tstate(edge) - before)));
    REQUIRE(audio[edge + 1u] == 8190);
    REQUIRE(audio[0] == 0);
    bool audio_nonconstant = false;
    for (size_t i = 1; i < result.audio_samples; i++) {
        if (audio[i] != audio[0]) { audio_nonconstant = true; break; }
    }
    REQUIRE(audio_nonconstant);

    free(trace); free(video); ballercade_destroy(m);
    return true;
}

static bool test_bus(const fixture *f) {
    ballercade_machine *m = new_loaded_machine(f);
    REQUIRE(m != NULL);
    uint8_t *video = calloc(FRAME_BYTES, 1);
    int16_t audio[800] = {0};
    ballercade_trace_event *trace = calloc(TEST_TRACE_CAPACITY, sizeof(*trace));
    REQUIRE(video != NULL && trace != NULL);
    ballercade_input input = make_input(0);
    ballercade_advance_request request;
    request_buffers(&request, &input, video, FRAME_BYTES, audio, 800, trace,
                    TEST_TRACE_CAPACITY, BALLERCADE_MAX_ADVANCE_TSTATES);
    ballercade_advance_result result = ballercade_advance(m, &request);
    REQUIRE(result.status == BALLERCADE_OK && !result.trace_truncated);
    REQUIRE(result.trace_written >= 4u);
    REQUIRE(trace[0].kind == BALLERCADE_TRACE_FETCH && trace[0].address == 0x0000u &&
            trace[0].value == 0xc3u && trace[0].guest_tstates == 1u);
    REQUIRE(trace[1].kind == BALLERCADE_TRACE_MEMORY_READ && trace[1].address == 0x0001u &&
            trace[1].value == 0x00u);
    REQUIRE(trace[2].kind == BALLERCADE_TRACE_MEMORY_READ && trace[2].address == 0x0002u &&
            trace[2].value == 0x20u);
    REQUIRE(trace[3].kind == BALLERCADE_TRACE_FETCH && trace[3].address == 0x2000u &&
            trace[3].value == 0x3eu);

    bool reset_fetch = false, cart_fetch = false, io_read = false, io_write = false;
    bool screen_write_vector = false, input_read_vector = false, magic_control_vector = false;
    bool upper_boundary_event = false;
    for (size_t i = 0; i < result.trace_written; i++) {
        const ballercade_trace_event *e = &trace[i];
        if (e->kind == BALLERCADE_TRACE_FETCH && e->address == 0x0000u) reset_fetch = true;
        if (e->kind == BALLERCADE_TRACE_FETCH && e->address == 0x2000u) cart_fetch = true;
        if (e->kind == BALLERCADE_TRACE_IO_READ && e->address == 0x0010u) io_read = true;
        if (e->kind == BALLERCADE_TRACE_IO_WRITE && e->address == 0x000cu) io_write = true;
        if (e->kind == BALLERCADE_TRACE_MEMORY_WRITE && e->address == 0x4000u && e->value == 0xa5u)
            screen_write_vector = true;
        if (e->kind == BALLERCADE_TRACE_IO_READ && e->address == 0x0010u && e->value == 0u)
            input_read_vector = true;
        if (e->kind == BALLERCADE_TRACE_IO_WRITE && e->address == 0x000cu && e->value == 0x20u)
            magic_control_vector = true;
        if (e->kind == BALLERCADE_TRACE_MAGIC_WRITE && e->address == 0x0fffu &&
            e->destination == 0x4fffu && e->value == 0x31u) upper_boundary_event = true;
    }
    REQUIRE(reset_fetch && cart_fetch && io_read && io_write && screen_write_vector &&
            input_read_vector && magic_control_vector && upper_boundary_event);
    uint8_t value = 0;
    REQUIRE(ballercade_inspect(m, 0x4fff, &value) == BALLERCADE_OK && value == 0x31u);
    REQUIRE(ballercade_inspect(m, 0x4000, &value) == BALLERCADE_OK && value == 0xa5u);

    /* A ROM write at 0x1000 is ignored and does not wrap into screen RAM. */
    size_t magic_at_1000 = 0;
    for (size_t i = 0; i < result.trace_written; i++)
        if (trace[i].kind == BALLERCADE_TRACE_MAGIC_WRITE && trace[i].address == 0x1000u)
            magic_at_1000++;
    REQUIRE(magic_at_1000 == 0u);

    size_t exact_capacity = result.trace_written;
    ballercade_machine *trace_exact = new_loaded_machine(f);
    REQUIRE(trace_exact != NULL && exact_capacity > 1u);
    ballercade_trace_event *exact_trace = calloc(exact_capacity, sizeof(*exact_trace));
    REQUIRE(exact_trace != NULL);
    request_buffers(&request, &input, video, FRAME_BYTES, audio, 800, exact_trace,
                    exact_capacity, BALLERCADE_MAX_ADVANCE_TSTATES);
    result = ballercade_advance(trace_exact, &request);
    REQUIRE(result.status == BALLERCADE_OK && result.trace_written == exact_capacity && !result.trace_truncated);
    free(exact_trace); ballercade_destroy(trace_exact);

    ballercade_machine *trace_short = new_loaded_machine(f);
    REQUIRE(trace_short != NULL);
    ballercade_trace_event *short_trace = calloc(exact_capacity - 1u, sizeof(*short_trace));
    REQUIRE(short_trace != NULL);
    request_buffers(&request, &input, video, FRAME_BYTES, audio, 800, short_trace,
                    exact_capacity - 1u, BALLERCADE_MAX_ADVANCE_TSTATES);
    result = ballercade_advance(trace_short, &request);
    REQUIRE(result.status == BALLERCADE_OK && result.trace_written == exact_capacity - 1u && result.trace_truncated);
    free(short_trace); ballercade_destroy(trace_short);

    ballercade_machine *trace_tight = new_loaded_machine(f);
    REQUIRE(trace_tight != NULL);
    ballercade_trace_event tight_trace[2];
    request.trace = tight_trace;
    request.trace_capacity = 2u;
    result = ballercade_advance(trace_tight, &request);
    REQUIRE(result.status == BALLERCADE_OK && result.trace_written == 2u && result.trace_truncated);
    REQUIRE(tight_trace[0].kind == BALLERCADE_TRACE_MAGIC_WRITE);
    REQUIRE(tight_trace[1].kind == BALLERCADE_TRACE_MAGIC_WRITE);
    REQUIRE(tight_trace[0].guest_tstates < tight_trace[1].guest_tstates);
    ballercade_destroy(trace_tight);

    ballercade_machine *trace_zero = new_loaded_machine(f);
    REQUIRE(trace_zero != NULL);
    request_buffers(&request, &input, video, FRAME_BYTES, audio, 800, NULL, 0,
                    BALLERCADE_MAX_ADVANCE_TSTATES);
    result = ballercade_advance(trace_zero, &request);
    REQUIRE(result.status == BALLERCADE_OK && result.trace_written == 0u && result.trace_truncated);

    free(trace); free(video); ballercade_destroy(trace_zero); ballercade_destroy(m);
    return true;
}

static bool test_block_io(const fixture *f) {
    /* Low port for a direct write, low port for a block write, high byte, value. */
    static const uint8_t writes[][4] = {
        {0x07, 0x0b, 0xaf, 0x07}, /* Left palette, color 3. */
        {0x00, 0x0b, 0xf8, 0x02}, /* Right palette, color 0. */
        {0x10, 0x18, 0xa8, 0x1f}, /* Master divider. */
        {0x11, 0x18, 0xa9, 0x03}, /* Tone A divider. */
        {0x16, 0x18, 0xae, 0x0f}, /* Tone A volume. */
        {0x17, 0x18, 0xaf, 0x00}, /* Noise volume must not mute Tone A. */
    };
    static const uint8_t draw[] = {
        0x3e, 0x01, 0xd3, 0x09,       /* Select left palette for the first byte. */
        0x3e, 0xc0, 0x32, 0x00, 0x40, /* Pixel index 3 at x=0. */
        0x76,                         /* HALT. */
    };
    uint8_t video[2][FRAME_BYTES];
    int16_t audio[2][800];
    size_t sample_count[2];
    ballercade_input neutral = make_input(0);
    for (size_t route = 0; route < 2u; route++) {
        uint8_t cart[BALLERCADE_CART_BYTES] = {0};
        size_t length = 0;
        for (size_t i = 0; i < sizeof(writes) / sizeof(writes[0]); i++) {
            const uint8_t instruction[] = {
                0x01, writes[i][route], writes[i][2], /* LD BC, port */
                0x3e, writes[i][3],                   /* LD A, value */
                0xed, 0x79,                           /* OUT (C), A */
            };
            memcpy(cart + length, instruction, sizeof(instruction));
            length += sizeof(instruction);
        }
        memcpy(cart + length, draw, sizeof(draw));
        fixture test = {f->boot, cart};
        ballercade_machine *machine = new_loaded_machine(&test);
        REQUIRE(machine != NULL);
        ballercade_advance_request request;
        request_buffers(&request, &neutral, video[route], sizeof(video[route]),
                        audio[route], 800, NULL, 0, BALLERCADE_MAX_ADVANCE_TSTATES);
        ballercade_advance_result result = ballercade_advance(machine, &request);
        ballercade_destroy(machine);
        REQUIRE(result.status == BALLERCADE_OK && result.frame_complete);
        sample_count[route] = result.audio_samples;
    }
    REQUIRE(component_at(video[0], 0, 0, 0) == 255u);
    REQUIRE(component_at(video[0], 4, 0, 0) == 73u);
    REQUIRE(memcmp(video[0], video[1], FRAME_BYTES) == 0);
    REQUIRE(sample_count[0] == sample_count[1] && sample_count[0] > 250u);
    /* Sample 225 is high for 12 of its 37 T-states. */
    REQUIRE(audio[0][0] == 0 && audio[0][225] == 2656 && audio[0][226] == 8190);
    REQUIRE(memcmp(audio[0], audio[1], sample_count[0] * sizeof(audio[0][0])) == 0);
    return true;
}

/* The pinned MAME Astrocade palette, in its own floating-point form. Ballercade
   keeps a documented grayscale for hue zero. */
static void reference_color(unsigned value, uint8_t rgb[3]) {
    unsigned hue = value >> 3u, intensity = value & 7u;
    if (hue == 0u) {
        rgb[0] = rgb[1] = rgb[2] = (uint8_t)((intensity * 255u + 3u) / 7u);
        return;
    }
    const double angle = (hue / 32.0) * (2.0 * 3.14159265358979323846);
    const float ry = (float)(0.75 * sin(angle));
    const float by = (float)(1.15 * cos(angle));
    const float y = (float)(2u * intensity / 15.0);
    const int raw[3] = {
        (int)((ry + y) * 255),
        (int)(((y - 0.299f * (ry + y) - 0.114f * (by + y)) / 0.587f) * 255),
        (int)((by + y) * 255),
    };
    for (unsigned channel = 0; channel < 3u; channel++)
        rgb[channel] = (uint8_t)(raw[channel] < 0 ? 0 : raw[channel] > 255 ? 255 : raw[channel]);
}

static bool test_palette_rgb(const fixture *f) {
    for (unsigned base = 0; base < 256u; base += 8u) {
        uint8_t cart[BALLERCADE_CART_BYTES] = {0};
        size_t length = 0;
        for (unsigned port = 0; port < 8u; port++) {
            const uint8_t load[] = {0x3e, (uint8_t)(base + port), 0xd3, (uint8_t)port};
            memcpy(cart + length, load, sizeof(load));
            length += sizeof(load);
        }
        static const uint8_t draw[] = {
            0x3e, 0x01, 0xd3, 0x09,       /* Left palette for the first byte. */
            0x3e, 0x1b, 0x32, 0x00, 0x40, /* Pixels 0, 1, 2, 3 on both sides. */
            0x32, 0x01, 0x40,
            0x76,
        };
        memcpy(cart + length, draw, sizeof(draw));
        fixture test = {f->boot, cart};
        ballercade_machine *machine = new_loaded_machine(&test);
        REQUIRE(machine != NULL);
        uint8_t video[FRAME_BYTES];
        int16_t audio[800];
        ballercade_input input = make_input(0);
        ballercade_advance_request request;
        request_buffers(&request, &input, video, sizeof(video), audio, 800, NULL, 0,
                        BALLERCADE_MAX_ADVANCE_TSTATES);
        ballercade_advance_result result = ballercade_advance(machine, &request);
        ballercade_destroy(machine);
        REQUIRE(result.status == BALLERCADE_OK && result.frame_complete);
        /* Columns 0..3 show registers 4..7; columns 4..7 show registers 0..3. */
        for (unsigned x = 0; x < 8u; x++) {
            uint8_t expected[3];
            reference_color(base + ((x + 4u) & 7u), expected);
            for (unsigned channel = 0; channel < 3; channel++) {
                REQUIRE(component_at(video, x, 0, channel) == expected[channel]);
            }
        }
    }
    return true;
}

/* Runs a program that loads the eight sound registers (ports 0x10..0x17) and
   halts, then returns the audio of `frames` frames (800 samples each at most). */
static bool sound_frames(const fixture *f, const uint8_t registers[8], unsigned frames,
                         int16_t *audio, size_t *count) {
    uint8_t cart[BALLERCADE_CART_BYTES] = {0};
    size_t length = 0;
    for (uint8_t i = 0; i < 8u; i++) {
        const uint8_t load[] = {0x3e, registers[i], 0xd3, (uint8_t)(0x10u + i)};
        memcpy(cart + length, load, sizeof(load));
        length += sizeof(load);
    }
    cart[length] = 0x76; /* HALT. */
    fixture test = {f->boot, cart};
    ballercade_machine *machine = new_loaded_machine(&test);
    if (machine == NULL) return false;
    uint8_t video[FRAME_BYTES];
    ballercade_input input = make_input(0);
    bool ok = true;
    *count = 0;
    for (unsigned n = 0; ok && n < frames; n++) {
        ballercade_advance_request request;
        request_buffers(&request, &input, video, sizeof(video), audio + *count, 800, NULL, 0,
                        BALLERCADE_MAX_ADVANCE_TSTATES);
        ballercade_advance_result result = ballercade_advance(machine, &request);
        ok = result.status == BALLERCADE_OK && result.frame_complete;
        *count += result.audio_samples;
    }
    ballercade_destroy(machine);
    return ok;
}

/* A sample is the mean voice level over the T-states since the previous one. */
typedef int (*level_at)(const uint8_t registers[8], uint64_t tstate);

static int mean_sample(level_at level, const uint8_t registers[8], size_t index) {
    uint64_t first = index == 0u ? 1u : sample_tstate(index - 1u) + 1u;
    uint64_t last = sample_tstate(index);
    uint64_t sum = 0;
    for (uint64_t t = first; t <= last; t++) sum += (uint64_t)level(registers, t);
    return (int)(sum * 546u / (last - first + 1u));
}

/* Master 99 clocks the tones at 256 + n * 100 T, and with counters starting at
   zero each tone first toggles on its 256th clock. */
static int tones_level(const uint8_t registers[8], uint64_t t) {
    (void)registers;
    const uint64_t first = 256u + 255u * 100u; /* 25,756 T */
    if (t < first) return 0;
    uint64_t clocks = (t - first) / 100u;
    return (clocks % 2u < 1u ? 3 : 0)      /* A: toggles every clock. */
           + (clocks % 4u < 2u ? 5 : 0)    /* B: every second clock. */
           + (clocks % 8u < 4u ? 9 : 0);   /* C: every fourth clock. */
}

/* Tone A alone with divider zero toggles every master clock, so master 35
   gives 24.9 kHz, above the output Nyquist rate. */
static int ultrasonic_level(const uint8_t registers[8], uint64_t t) {
    (void)registers;
    const uint64_t first = 256u + 255u * 36u;
    return t >= first && (t - first) / 36u % 2u == 0u ? 15 : 0;
}

/* Tones B and C have their own dividers and volumes and add to tone A. */
static bool test_sound_tones(const fixture *f) {
    static const uint8_t registers[8] = {99, 0, 1, 3, 0, 9, 0x53, 0};
    static const uint8_t ultrasonic[8] = {35, 0, 0, 0, 0, 0, 0x0f, 0};
    int16_t audio[800];
    size_t count = 0;
    REQUIRE(sound_frames(f, registers, 1u, audio, &count));
    bool sounded = false;
    for (size_t i = 0; i < count; i++) {
        REQUIRE(audio[i] == mean_sample(tones_level, registers, i));
        sounded = sounded || audio[i] == 17 * 546;
    }
    REQUIRE(sounded);
    REQUIRE(sound_frames(f, ultrasonic, 1u, audio, &count));
    bool partial = false;
    for (size_t i = 0; i < count; i++) {
        REQUIRE(audio[i] == mean_sample(ultrasonic_level, ultrasonic, i));
        partial = partial || (audio[i] > 0 && audio[i] < 15 * 546);
    }
    REQUIRE(partial);
    return true;
}

/* The noise generator shifts every 64 T from zero, filling with ones. Bit 14
   is first set by the 15th shift and first clear again at the 29th. */
static int noise_level(const uint8_t registers[8], uint64_t t) {
    (void)registers;
    uint16_t noise = 0;
    for (uint64_t i = 0; i < t / 64u; i++)
        noise = (uint16_t)((noise << 1u) | (((noise >> 14u) & 1u) == ((noise >> 13u) & 1u)));
    return (noise & 0x4000u) != 0u ? 15 : 0;
}

/* Each voice alone adds nothing at volume 0 and never gets quieter as its
   volume rises to 15. */
static bool test_sound_volume(const fixture *f) {
    static const struct {
        uint8_t registers[8];
        unsigned volume_register, shift;
    } voices[] = {
        {{99, 0, 0, 0, 0, 0, 0x00, 0}, 6u, 0u},    /* Tone A. */
        {{99, 0, 1, 0, 0, 0, 0x00, 0}, 6u, 4u},    /* Tone B. */
        {{99, 0, 0, 3, 0, 0, 0x00, 0}, 5u, 0u},    /* Tone C. */
        {{0, 0, 0, 0, 0, 0x20, 0x00, 0}, 7u, 4u},  /* Noise. */
    };
    int16_t audio[800];
    size_t count = 0;
    for (size_t voice = 0; voice < sizeof(voices) / sizeof(voices[0]); voice++) {
        long previous = 0;
        for (unsigned volume = 0; volume <= 15u; volume++) {
            uint8_t registers[8];
            memcpy(registers, voices[voice].registers, sizeof(registers));
            registers[voices[voice].volume_register] |=
                (uint8_t)(volume << voices[voice].shift);
            REQUIRE(sound_frames(f, registers, 1u, audio, &count));
            long total = 0;
            for (size_t i = 0; i < count; i++) total += audio[i];
            REQUIRE(volume == 0u ? total == 0 : total > previous);
            previous = total;
        }
    }
    return true;
}

static bool test_sound_noise(const fixture *f) {
    static const uint8_t enabled[8] = {0, 0, 0, 0, 0, 0x20, 0, 0xf0};
    static const uint8_t disabled[8] = {0, 0, 0, 0, 0, 0x00, 0, 0xf0};
    int16_t audio[800];
    size_t count = 0;
    REQUIRE(noise_level(enabled, 14u * 64u) == 0 && noise_level(enabled, 15u * 64u) == 15 &&
            noise_level(enabled, 29u * 64u) == 0);
    REQUIRE(sound_frames(f, enabled, 1u, audio, &count));
    for (size_t i = 0; i < count; i++) REQUIRE(audio[i] == mean_sample(noise_level, enabled, i));
    REQUIRE(sound_frames(f, disabled, 1u, audio, &count));
    for (size_t i = 0; i < count; i++) REQUIRE(audio[i] == 0);
    return true;
}

/* Master period, in T-states, chosen by the reload that happens at `at`. */
static uint64_t modulated_period(const uint8_t registers[8], uint64_t at) {
    uint64_t shifts = at / 64u;
    uint64_t period = (uint64_t)registers[0] + 1u;
    if ((registers[5] & 0x10u) == 0u) {
        if (((shifts >> (registers[4] >> 6u)) & 0x200u) == 0u) period -= registers[4] & 0x3fu;
        return ((period - 1u) & 0xffu) + 1u; /* The 8-bit reload wraps. */
    }
    uint16_t noise = 0;
    for (uint64_t i = 0; i < shifts; i++)
        noise = (uint16_t)((noise << 1u) | (((noise >> 14u) & 1u) == ((noise >> 13u) & 1u)));
    unsigned added = 0;
    /* Mask bit 7 takes noise bit 7, down to mask bit 0 taking noise bit 14. */
    for (unsigned bit = 0; bit < 8u; bit++)
        if ((registers[7] & (0x80u >> bit)) != 0u && (((unsigned)noise >> (7u + bit)) & 1u) != 0u)
            added += 0x80u >> bit;
    return ((period - added - 1u) & 0xffu) + 1u;
}

/* Vibrato and noise modulation both add to the master counter's reload, which
   shortens the master period. Tone A with divider zero first rises on the
   256th master clock and then toggles on every one. */
static bool test_sound_modulation(const fixture *f) {
    static const uint8_t cases[][8] = {
        {199, 0, 0, 0, 40, 0x00, 0x0f, 0},        /* Vibrato, fastest. */
        {199, 0, 0, 0, 0x40 | 40, 0x00, 0x0f, 0}, /* Half as fast. */
        {199, 0, 0, 0, 40, 0x10, 0x0f, 0},        /* Noise mode, empty mask. */
        {199, 0, 0, 0, 0, 0x10, 0x0f, 0x80},      /* One reversed noise bit. */
        {255, 0, 0, 0, 0, 0x10, 0x0f, 0x7f},      /* The other seven. */
        {199, 0, 0, 0, 0x80 | 40, 0x00, 0x0f, 0}, /* Quarter speed. */
        {199, 0, 0, 0, 0xc0 | 40, 0x00, 0x0f, 0}, /* Eighth speed. */
        {199, 0, 0, 0, 0x3f, 0x00, 0x0f, 0},      /* Every depth bit. */
        {20, 0, 0, 0, 40, 0x00, 0x0f, 0},         /* Reload wraps. */
    };
    for (size_t which = 0; which < sizeof(cases) / sizeof(cases[0]); which++) {
        static int16_t audio[12 * 800];
        size_t count = 0;
        REQUIRE(sound_frames(f, cases[which], 12u, audio, &count));
        uint64_t next = 256u, t = 0;
        unsigned clocks = 0, rises = 0;
        for (size_t i = 0; i < count; i++) {
            uint64_t sum = 0, tstates = 0;
            while (t < sample_tstate(i)) {
                t++;
                if (next <= t) {
                    clocks++;
                    next += modulated_period(cases[which], next);
                }
                sum += clocks >= 256u && (clocks - 256u) % 2u == 0u ? 15u : 0u;
                tstates++;
            }
            REQUIRE(audio[i] == (int)(sum * 546u / tstates));
            rises += i > 0u && audio[i] != 0 && audio[i - 1u] == 0;
        }
        REQUIRE(rises > 10u);
    }
    return true;
}

/* Reset clears every oscillator, phase and noise state: after it, a program that
   plays all voices sounds exactly as it does from a fresh load. */
static bool test_sound_reset(const fixture *f) {
    static const uint8_t cases[][8] = {
        {31, 1, 3, 7, 0x40 | 20, 0x2f, 0x97, 0xf0}, /* Vibrato and noise voice. */
        {99, 2, 5, 9, 0, 0x3f, 0x97, 0xf5},         /* Noise modulation. */
    };
    for (size_t which = 0; which < sizeof(cases) / sizeof(cases[0]); which++) {
        uint8_t cart[BALLERCADE_CART_BYTES] = {0};
        size_t length = 0;
        for (uint8_t i = 0; i < 8u; i++) {
            const uint8_t load[] = {0x3e, cases[which][i], 0xd3, (uint8_t)(0x10u + i)};
            memcpy(cart + length, load, sizeof(load));
            length += sizeof(load);
        }
        cart[length] = 0x76; /* HALT. */
        fixture test = {f->boot, cart};
        ballercade_machine *fresh = new_loaded_machine(&test);
        ballercade_machine *used = new_loaded_machine(&test);
        REQUIRE(fresh != NULL && used != NULL);
        uint8_t video[FRAME_BYTES];
        ballercade_input input = make_input(0);
        int16_t audio[2][800];
        ballercade_advance_request request;
        /* Stop away from a frame boundary so every phase is mid-way. */
        request_buffers(&request, &input, video, sizeof(video), audio[1], 800, NULL, 0, 12345u);
        REQUIRE(ballercade_advance(used, &request).status == BALLERCADE_OK);
        REQUIRE(ballercade_reset(used) == BALLERCADE_OK);
        for (unsigned frame = 0; frame < 3; frame++) {
            ballercade_machine *machines[2] = {fresh, used};
            size_t samples[2];
            for (size_t i = 0; i < 2; i++) {
                request_buffers(&request, &input, video, sizeof(video), audio[i], 800, NULL, 0,
                                BALLERCADE_MAX_ADVANCE_TSTATES);
                ballercade_advance_result result = ballercade_advance(machines[i], &request);
                REQUIRE(result.status == BALLERCADE_OK && result.frame_complete);
                samples[i] = result.audio_samples;
            }
            REQUIRE(samples[0] == samples[1]);
            REQUIRE(memcmp(audio[0], audio[1], samples[0] * sizeof(int16_t)) == 0);
        }
        ballercade_destroy(fresh);
        ballercade_destroy(used);
    }
    return true;
}

static bool test_magic_expand(const fixture *f) {
    static const uint8_t program[] = {
        0x3e, 0x09, 0xd3, 0x19,       /* Map zero to 1 and one to 2. */
        0x3e, 0x08, 0xd3, 0x0c,       /* Expand, starting at the high nibble. */
        0x3e, 0xa3, 0x32, 0x00, 0x00, /* 1010 => 2,1,2,1. */
        0x32, 0x05, 0x40,             /* Direct RAM does not advance the nibble. */
        0x32, 0x01, 0x00,             /* 0011 => 1,1,2,2. */
        0x32, 0x04, 0x00,             /* High nibble again. */
        0x3e, 0xf0, 0x32, 0x02, 0x40,
        0x3e, 0x28, 0xd3, 0x0c,       /* Reprogramming resets to high. */
        0x3e, 0xa3, 0x32, 0x02, 0x00, /* Expand, then XOR with 0xf0. */
        0x3e, 0x30, 0x32, 0x03, 0x40,
        0x3e, 0x18, 0xd3, 0x0c,
        0x3e, 0xa3, 0x32, 0x03, 0x00, /* Expand, then OR with 0x30. */
        0x3e, 0x30, 0xd3, 0x0c,       /* OR and XOR both set: OR wins. */
        0x3e, 0x3c, 0x32, 0x06, 0x40,
        0x3e, 0x66, 0x32, 0x06, 0x00,
        0x3e, 0x08, 0xd3, 0x0c,       /* Expand only. */
        0x3e, 0xa3, 0x32, 0x07, 0x00, /* High nibble. */
        0x3e, 0x08, 0xd3, 0x0c,       /* The same value also restarts at high. */
        0x3e, 0xa3, 0x32, 0x08, 0x00,
        0x3e, 0x06, 0xd3, 0x19,       /* New colors keep the nibble phase, */
        0x32, 0x00, 0x10,             /* as does a write past the Magic window. */
        0x3e, 0xa3, 0x32, 0x09, 0x00, /* Low nibble: 0011 => 2,2,1,1. */
        0x76
    };
    static const uint8_t expected[] = {0x99, 0x5a, 0x69, 0xb9, 0x99, 0xa3, 0x7e,
                                       0x99, 0x99, 0xa5};
    uint8_t cart[BALLERCADE_CART_BYTES] = {0};
    memcpy(cart, program, sizeof(program));
    fixture test = {f->boot, cart};
    ballercade_machine *machine = new_loaded_machine(&test);
    REQUIRE(machine != NULL);
    uint8_t video[FRAME_BYTES];
    int16_t audio[800];
    ballercade_input input = make_input(0);
    ballercade_advance_request request;
    request_buffers(&request, &input, video, sizeof(video), audio, 800,
                    NULL, 0, BALLERCADE_MAX_ADVANCE_TSTATES);
    ballercade_advance_result result = ballercade_advance(machine, &request);
    REQUIRE(result.status == BALLERCADE_OK && result.frame_complete);
    for (size_t i = 0; i < sizeof(expected); i++) {
        uint8_t packed = 0;
        REQUIRE(ballercade_inspect(machine, (uint16_t)(0x4000u + i), &packed) == BALLERCADE_OK);
        REQUIRE(packed == expected[i]);
    }
    ballercade_destroy(machine);
    return true;
}

/* Run `cart` for one complete frame per call with neutral input. */
static bool run_frame(ballercade_machine *machine, uint8_t *video) {
    int16_t audio[800];
    ballercade_input input = make_input(0);
    ballercade_advance_request request;
    request_buffers(&request, &input, video, FRAME_BYTES, audio, 800,
                    NULL, 0, BALLERCADE_MAX_ADVANCE_TSTATES);
    ballercade_advance_result result = ballercade_advance(machine, &request);
    return result.status == BALLERCADE_OK && result.frame_complete;
}

static bool test_intercept(const fixture *f) {
    static const uint8_t program[] = {
        0x3e, 0xc0, 0x32, 0x00, 0x40, /* Screen byte 0: leftmost pixel. */
        0x3e, 0x30, 0x32, 0x01, 0x40, /* Byte 1: second pixel. */
        0x3e, 0x0f, 0x32, 0x02, 0x40, /* Byte 2: two rightmost pixels. */
        0x3e, 0x55, 0x32, 0x00, 0x00, /* A direct Magic write never collides. */
        0xdb, 0x08, 0x32, 0x00, 0x41,
        0x3e, 0xc0, 0x32, 0x00, 0x40,
        0x3e, 0x10, 0xd3, 0x0c,       /* OR */
        0x3e, 0x15, 0x32, 0x03, 0x00, /* Over an empty byte. */
        0xdb, 0x08, 0x32, 0x01, 0x41,
        0x3e, 0x40, 0x32, 0x00, 0x00, /* Leftmost pixel. */
        0xdb, 0x08, 0x32, 0x02, 0x41,
        0xdb, 0x08, 0x32, 0x03, 0x41, /* The read cleared it. */
        0x3e, 0x20, 0x32, 0x01, 0x00, /* Second pixel, then a miss. */
        0x3e, 0x01, 0x32, 0x04, 0x00,
        0xdb, 0x08, 0x32, 0x04, 0x41,
        0x3e, 0x20, 0xd3, 0x0c,       /* XOR */
        0x3e, 0x05, 0x32, 0x02, 0x00, /* Two rightmost pixels. */
        0xdb, 0x08, 0x32, 0x05, 0x41,
        0x3e, 0x04, 0xd3, 0x19,       /* Expand zero to 0, one to 1. */
        0x3e, 0x28, 0xd3, 0x0c,       /* Expand and XOR. */
        0x3e, 0x80, 0x32, 0x00, 0x00, /* Source bits miss byte 0 until expanded. */
        0xdb, 0x08, 0x32, 0x06, 0x41,
        0x3e, 0xc0, 0x32, 0x00, 0x40, /* Screen byte 0, then OR over it. */
        0x3e, 0x10, 0xd3, 0x0c,
        0x3e, 0x40, 0x32, 0x00, 0x00, /* Leftmost pixel collides: 0x11. */
        0x3e, 0x00, 0xd3, 0x0c,       /* Plain Magic write: no OR, no XOR. */
        0x3e, 0x55, 0x32, 0x01, 0x00,
        0xdb, 0x08, 0x32, 0x07, 0x41, /* It left the register alone. */
        0x76
    };
    static const uint8_t expected[] = {0x00, 0x00, 0x11, 0x00, 0x02, 0xcc, 0x11, 0x11};
    uint8_t cart[BALLERCADE_CART_BYTES] = {0};
    memcpy(cart, program, sizeof(program));
    fixture test = {f->boot, cart};
    ballercade_machine *machine = new_loaded_machine(&test);
    REQUIRE(machine != NULL);
    uint8_t video[FRAME_BYTES];
    uint8_t flags[sizeof(expected)];
    bool ok = run_frame(machine, video);
    for (size_t i = 0; ok && i < sizeof(expected); i++) {
        ok = ballercade_inspect(machine, (uint16_t)(0x4100u + i), &flags[i]) == BALLERCADE_OK;
    }
    ballercade_destroy(machine);
    REQUIRE(ok);
    for (size_t i = 0; i < sizeof(expected); i++) {
        if (flags[i] != expected[i])
            fprintf(stderr, "INTERCEPT_ORACLE read %zu: 0x%02x\n", i, flags[i]);
        REQUIRE(flags[i] == expected[i]);
    }
    return true;
}

/* The dump path must observe without perturbing: a snapshot never clears the
   pending Magic collision flags, so a later guest IN of port 0x08 sees them.

   Timing, by hand from the program bytes (boot JP is 10 T-states):
     LD A,n 7 + LD (nn),A 13 = 20; LD A,n 7 + OUT (n),A 11 = 18;
     LD A,n 7 + LD (nn),A 13 = 20; LD B,0 7: 65 T-states, so 75 in total.
   The Magic write is the 58th T-state of the cart, well before 1000.
   DJNZ taken is 13 and falls through at 8: 255 * 13 + 8 = 3323, ending at 3398.
   IN A,(n) 11 and LD (nn),A 13 end at 3422, then HALT. So 1000 T-states stop
   inside the delay after the collision, and 3000 more finish the program, all
   inside the 29803 T-states of the first frame. */
static bool advance_tstates(ballercade_machine *machine, uint8_t *video, uint64_t tstates) {
    ballercade_input input = make_input(0);
    int16_t audio[800];
    ballercade_advance_request request;
    request_buffers(&request, &input, video, FRAME_BYTES, audio, 800, NULL, 0, tstates);
    ballercade_advance_result result = ballercade_advance(machine, &request);
    return result.status == BALLERCADE_OK && !result.frame_complete &&
           result.actual_tstates >= tstates;
}

static bool check_port08_dump(ballercade_machine *a, ballercade_machine *b,
                              ballercade_machine *unloaded) {
    uint8_t video[FRAME_BYTES];
    REQUIRE(a != NULL && b != NULL && unloaded != NULL);
    REQUIRE(advance_tstates(a, video, 1000u));
    REQUIRE(advance_tstates(b, video, 1000u));
    ballercade_debug_snapshot first, second, third;
    REQUIRE(ballercade_debug_snapshot_read(a, &first) == BALLERCADE_OK);
    REQUIRE(ballercade_debug_snapshot_read(a, &second) == BALLERCADE_OK);
    REQUIRE(ballercade_debug_snapshot_read(a, &third) == BALLERCADE_OK);
    ballercade_debug_snapshot *snaps[] = {&first, &second, &third};
    for (size_t i = 0; i < 3u; i++) {
        if (snaps[i]->port08 != 0x11u)
            fprintf(stderr, "PORT08_DUMP_ORACLE pending_after_dump: snapshot %zu 0x%02x\n",
                    i, snaps[i]->port08);
        REQUIRE(snaps[i]->port08 == 0x11u);
        REQUIRE(snaps[i]->screen[0] == 0xc0u);
        REQUIRE(snaps[i]->screen[0x100] == 0x00u);
    }
    fprintf(stderr, "PORT08_DUMP_ORACLE pending_after_dump: repeated snapshots equal\n");
    REQUIRE(memcmp(&first, &second, sizeof(first)) == 0);
    REQUIRE(memcmp(&second, &third, sizeof(first)) == 0);

    REQUIRE(advance_tstates(a, video, 3000u));
    REQUIRE(advance_tstates(b, video, 3000u));
    uint8_t read_back = 0;
    REQUIRE(ballercade_inspect(a, 0x4100, &read_back) == BALLERCADE_OK);
    if (read_back != 0x11u)
        fprintf(stderr, "PORT08_DUMP_ORACLE pending_after_dump: guest read 0x%02x\n", read_back);
    REQUIRE(read_back == 0x11u);
    ballercade_debug_snapshot final_a, final_b;
    REQUIRE(ballercade_debug_snapshot_read(a, &final_a) == BALLERCADE_OK);
    REQUIRE(final_a.port08 == 0x00u);
    REQUIRE(final_a.screen[0x100] == 0x11u);

    REQUIRE(ballercade_inspect(b, 0x4100, &read_back) == BALLERCADE_OK);
    REQUIRE(read_back == 0x11u);
    REQUIRE(ballercade_debug_snapshot_read(b, &final_b) == BALLERCADE_OK);
    fprintf(stderr, "PORT08_DUMP_ORACLE pending_after_dump: final state equal\n");
    REQUIRE(memcmp(&final_a, &final_b, sizeof(final_a)) == 0);

    REQUIRE(ballercade_debug_snapshot_read(NULL, &first) == BALLERCADE_INVALID_ARGUMENT);
    REQUIRE(ballercade_debug_snapshot_read(a, NULL) == BALLERCADE_INVALID_ARGUMENT);
    REQUIRE(ballercade_debug_snapshot_read(unloaded, &first) == BALLERCADE_UNLOADED);
    return true;
}

static bool test_port08_dump(const fixture *f) {
    static const uint8_t program[] = {
        0x3e, 0xc0, 0x32, 0x00, 0x40, /* Screen byte 0: leftmost pixel. */
        0x3e, 0x10, 0xd3, 0x0c,       /* OR */
        0x3e, 0x40, 0x32, 0x00, 0x00, /* Magic write onto 0xc0: flags 0x11. */
        0x06, 0x00, 0x10, 0xfe,       /* LD B,0; DJNZ to itself. */
        0xdb, 0x08, 0x32, 0x00, 0x41, /* Read the flags, store at 0x4100. */
        0x76
    };
    uint8_t cart[BALLERCADE_CART_BYTES] = {0};
    memcpy(cart, program, sizeof(program));
    fixture test = {f->boot, cart};
    ballercade_machine *a = new_loaded_machine(&test);
    ballercade_machine *b = new_loaded_machine(&test);
    ballercade_machine *unloaded = ballercade_create();
    bool ok = check_port08_dump(a, b, unloaded);
    ballercade_destroy(unloaded);
    ballercade_destroy(a);
    ballercade_destroy(b);
    return ok;
}

/* One guest program per vector: select the transform, set the screen bytes,
   write them through the Magic window, then copy port 0x08 to 0x4100. */
struct magic_vector {
    const char *name;
    uint8_t control;
    uint8_t colors;
    uint8_t before[8];
    uint8_t written[8];
    size_t count;
    uint8_t stored[8];
    uint8_t flags;
};

/* A byte is four pixels, left to right from bits 7-6, so 0x1b is pixels
   0,1,2,3 and its flop 0xe4 is 3,2,1,0. */
static const struct magic_vector magic_vectors[] = {
    {"shift0", 0x00, 0x00, {0x00, 0x00}, {0x1b, 0x00}, 2, {0x1b, 0x00}, 0x00},
    {"shift1", 0x01, 0x00, {0x00, 0x00}, {0x1b, 0x00}, 2, {0x06, 0xc0}, 0x00},
    {"shift2", 0x02, 0x00, {0x00, 0x00}, {0x1b, 0x00}, 2, {0x01, 0xb0}, 0x00},
    {"shift3", 0x03, 0x00, {0x00, 0x00}, {0x1b, 0x00}, 2, {0x00, 0x6c}, 0x00},
    {"shift2_run", 0x02, 0x00, {0x00, 0x00, 0x00}, {0x1b, 0xe4, 0x00}, 3,
     {0x01, 0xbe, 0x40}, 0x00},
    /* The upper-left pixel becomes the upper-right pixel. Bit 0 is set to
       check that rotate takes priority over shift. */
    {"rotate_clockwise", 0x05, 0x00, {0xa5, 0x5a, 0x3c, 0xc3}, {0xc0}, 8,
     {0xa5, 0x5a, 0x3c, 0xc3, 0x03, 0, 0, 0}, 0x00},
    /* Flop moves the rotated pixel back to the left, where XOR clears the
       prefill. The following blank output rows leave the accumulated bit. */
    {"rotate_flop_xor", 0x65, 0x00, {0, 0, 0, 0, 0xc0}, {0xc0}, 8,
     {0}, 0x01},
    /* With colors 0 and 1, the high nibble a contributes the leftmost and
       third pixels of row zero. After rotation they are at the right edge. */
    {"rotate_expand", 0x0d, 0x04, {0}, {0xa0}, 8,
     {0, 0, 0, 0, 0x01, 0, 0x01, 0}, 0x00},
    {"flop", 0x40, 0x00, {0x00, 0x00}, {0x1b, 0x40}, 2, {0xe4, 0x01}, 0x00},
    {"shift1_flop", 0x41, 0x00, {0x00, 0x00}, {0x1b, 0x00}, 2, {0x90, 0x03}, 0x00},
    {"shift2_flop", 0x42, 0x00, {0x00, 0x00}, {0x1b, 0x00}, 2, {0x40, 0x0e}, 0x00},
    {"shift3_flop", 0x43, 0x00, {0x00, 0x00}, {0x1b, 0x00}, 2, {0x00, 0x39}, 0x00},
    {"expand_shift1", 0x09, 0x09, {0x00, 0x00}, {0xa3, 0xa3}, 2, {0x26, 0x56}, 0x00},
    {"expand_flop", 0x48, 0x09, {0x00, 0x00}, {0xa3, 0xa3}, 2, {0x66, 0xa5}, 0x00},
    {"expand_shift1_flop", 0x49, 0x09, {0x00, 0x00}, {0xa3, 0xa3}, 2,
     {0x98, 0x95}, 0x00},
    /* flop_xor would report 0x11, not 0x88, and shift1_flop_xor 0x00, not
       0x89, if collisions used the byte before flop. */
    {"flop_xor", 0x60, 0x00, {0xc3}, {0x40}, 1, {0xc2}, 0x88},
    {"shift1_xor_off_pixel", 0x21, 0x00, {0xc0}, {0x40}, 1, {0xd0}, 0x00},
    {"shift1_flop_xor", 0x61, 0x00, {0xc0, 0x03}, {0x1b, 0x00}, 2, {0x50, 0x00}, 0x89},
    {"shift2_flop_xor", 0x62, 0x00, {0x40, 0x00}, {0x1b, 0x00}, 2, {0x00, 0x0e}, 0x01},
    {"shift3_flop_xor", 0x63, 0x00, {0x55, 0x0c}, {0x1b, 0x00}, 2, {0x55, 0x35}, 0x44},
    {"shift1_flop_or_wins", 0x71, 0x00, {0xc0, 0x03}, {0x1b, 0x00}, 2,
     {0xd0, 0x03}, 0x89},
    {"expand_shift1_flop_xor", 0x69, 0x09, {0x0f, 0x30}, {0xa3, 0xa3}, 2,
     {0x97, 0xa5}, 0x26},
};

static bool check_magic_vector(const fixture *f, const struct magic_vector *v) {
    uint8_t cart[BALLERCADE_CART_BYTES] = {0};
    size_t at = 0;
    cart[at++] = 0x3e; cart[at++] = v->control; cart[at++] = 0xd3; cart[at++] = 0x0c;
    cart[at++] = 0x3e; cart[at++] = v->colors; cart[at++] = 0xd3; cart[at++] = 0x19;
    for (size_t i = 0; i < v->count; i++) {
        cart[at++] = 0x3e; cart[at++] = v->before[i];
        cart[at++] = 0x32; cart[at++] = (uint8_t)i; cart[at++] = 0x40;
    }
    for (size_t i = 0; i < v->count; i++) {
        cart[at++] = 0x3e; cart[at++] = v->written[i];
        cart[at++] = 0x32; cart[at++] = (uint8_t)i; cart[at++] = 0x00;
    }
    cart[at++] = 0xdb; cart[at++] = 0x08;
    cart[at++] = 0x32; cart[at++] = 0x00; cart[at++] = 0x41;
    cart[at] = 0x76;
    fixture test = {f->boot, cart};
    ballercade_machine *machine = new_loaded_machine(&test);
    uint8_t video[FRAME_BYTES];
    bool ok = machine != NULL && run_frame(machine, video);
    if (!ok) fprintf(stderr, "MAGIC_TRANSFORM_ORACLE %s: did not run\n", v->name);
    for (size_t i = 0; ok && i <= v->count; i++) {
        uint16_t address = (uint16_t)(i < v->count ? 0x4000u + i : 0x4100u);
        uint8_t expected = i < v->count ? v->stored[i] : v->flags;
        uint8_t actual = 0;
        if (ballercade_inspect(machine, address, &actual) != BALLERCADE_OK ||
            actual != expected) {
            fprintf(stderr, "MAGIC_TRANSFORM_ORACLE %s: 0x%04x is 0x%02x, not 0x%02x\n",
                    v->name, address, actual, expected);
            ok = false;
        }
    }
    ballercade_destroy(machine);
    return ok;
}

/* Every source byte 0x00..0xff in order, checked against a pixel-by-pixel
   statement of shift and flop. */
static bool check_magic_property(const fixture *f, uint8_t control) {
    const uint8_t program[] = {
        0x3e, control, 0xd3, 0x0c,
        0x21, 0x00, 0x00,             /* LD HL, Magic window */
        0xaf,                         /* XOR A */
        0x77, 0x23, 0x3c, 0x20, 0xfb, /* Write, advance, until A wraps. */
        0x76
    };
    uint8_t cart[BALLERCADE_CART_BYTES] = {0};
    memcpy(cart, program, sizeof(program));
    fixture test = {f->boot, cart};
    ballercade_machine *machine = new_loaded_machine(&test);
    uint8_t video[FRAME_BYTES];
    bool ok = machine != NULL && run_frame(machine, video);
    unsigned k = control & 3u;
    bool flop = (control & 0x40u) != 0u;
    for (unsigned i = 0; ok && i < 256u; i++) {
        unsigned shifted[4];
        for (unsigned q = 0; q < 4u; q++) {
            unsigned source = q < k ? (i == 0u ? 0u : i - 1u) : i;
            unsigned from = q < k ? 4u - k + q : q - k;
            shifted[q] = (source >> (6u - 2u * from)) & 3u;
        }
        unsigned expected = 0;
        for (unsigned pixel = 0; pixel < 4u; pixel++)
            expected = expected * 4u + shifted[flop ? 3u - pixel : pixel];
        uint8_t actual = 0;
        ok = ballercade_inspect(machine, (uint16_t)(0x4000u + i), &actual) == BALLERCADE_OK &&
             actual == expected;
    }
    if (!ok) fprintf(stderr, "MAGIC_TRANSFORM_ORACLE property_%02x:\n", control);
    ballercade_destroy(machine);
    return ok;
}

/* The shift carry is the previous Magic write, wherever it went. */
static void build_carry_cart(uint8_t *cart) {
    static const uint8_t program[] = {
        0x3e, 0x01, 0xd3, 0x0c,       /* Shift 1. */
        0x3e, 0x1b, 0x32, 0x27, 0x00, /* End of row 0, */
        0x3e, 0x00, 0x32, 0x28, 0x00, /* start of row 1. */
        0x3e, 0x1b, 0x32, 0x01, 0x02, /* Descending addresses. */
        0x3e, 0x00, 0x32, 0x00, 0x02,
        0x3e, 0x1b, 0x32, 0x00, 0x03,
        0x3e, 0x55, 0x32, 0x01, 0x43, /* A direct RAM write keeps the carry. */
        0x3e, 0x00, 0x32, 0x02, 0x03,
        0x3e, 0x1b, 0x32, 0x10, 0x03,
        0x3e, 0x55, 0x32, 0x00, 0x10, /* So does a write past the window. */
        0x3e, 0x00, 0x32, 0x11, 0x03,
        0x3e, 0x1b, 0x32, 0x20, 0x03,
        0xd3, 0x19, 0xd3, 0x2c,       /* So do other ports */
        0xdb, 0x08,                   /* and an intercept read. */
        0x3e, 0x00, 0x32, 0x21, 0x03,
        0x3e, 0x1b, 0x32, 0x30, 0x03,
        0x3e, 0x01, 0xd3, 0x0c,       /* The same control value clears it. */
        0x3e, 0x00, 0x32, 0x31, 0x03,
        0x3e, 0x1b, 0x32, 0x40, 0x03,
        0x3e, 0x02, 0xd3, 0x0c,       /* So does a new value. */
        0x3e, 0x00, 0x32, 0x41, 0x03,
        0x3e, 0x0c, 0xd3, 0x19,       /* Expand zero to 0, one to 3. */
        0x3e, 0x09, 0xd3, 0x0c,       /* Expand and shift 1. */
        0x3e, 0x0f, 0x32, 0x00, 0x04,
        0x3e, 0x0f, 0x32, 0x01, 0x04,
        0x3e, 0x00, 0x32, 0x02, 0x04, /* Software flush: two zero writes, */
        0x3e, 0x00, 0x32, 0x03, 0x04,
        0x3e, 0xf0, 0x32, 0x04, 0x04, /* then the high nibble again. */
        0x3e, 0x0c, 0x32, 0x00, 0x46,
        0x3e, 0xc0, 0x32, 0x01, 0x46,
        0x3e, 0x21, 0xd3, 0x0c,       /* Shift 1 and XOR. */
        0x3e, 0x1b, 0x32, 0x00, 0x06,
        0x3e, 0x00, 0x32, 0x01, 0x06, /* Collides only through the carry. */
        0xdb, 0x08, 0x32, 0x00, 0x45,
        0x76
    };
    memcpy(cart, program, sizeof(program));
}

static bool check_carry_screen(ballercade_machine *machine) {
    static const struct {
        const char *name;
        uint16_t address;
        uint8_t value;
    } expected[] = {
        {"carry_rows", 0x4027, 0x06}, {"carry_rows", 0x4028, 0xc0},
        {"carry_descending", 0x4201, 0x06}, {"carry_descending", 0x4200, 0xc0},
        {"carry_direct_write", 0x4300, 0x06}, {"carry_direct_write", 0x4301, 0x55},
        {"carry_direct_write", 0x4302, 0xc0},
        {"carry_past_window", 0x4310, 0x06}, {"carry_past_window", 0x4311, 0xc0},
        {"carry_other_ports", 0x4320, 0x06}, {"carry_other_ports", 0x4321, 0xc0},
        {"carry_same_value_control", 0x4330, 0x06},
        {"carry_same_value_control", 0x4331, 0x00},
        {"carry_new_control", 0x4340, 0x06}, {"carry_new_control", 0x4341, 0x00},
        {"carry_flush_expand", 0x4400, 0x00}, {"carry_flush_expand", 0x4401, 0x3f},
        {"carry_flush_expand", 0x4402, 0xc0}, {"carry_flush_expand", 0x4403, 0x00},
        {"carry_flush_expand", 0x4404, 0x3f},
        {"carry_collision", 0x4600, 0x0a}, {"carry_collision", 0x4601, 0x00},
        {"carry_collision", 0x4500, 0x15}, /* Port 0x08 flags. */
    };
    bool ok = true;
    for (size_t i = 0; i < sizeof(expected) / sizeof(expected[0]); i++) {
        uint8_t actual = 0;
        if (ballercade_inspect(machine, expected[i].address, &actual) != BALLERCADE_OK ||
            actual != expected[i].value) {
            fprintf(stderr, "MAGIC_TRANSFORM_ORACLE %s: 0x%04x is 0x%02x, not 0x%02x\n",
                    expected[i].name, expected[i].address, actual, expected[i].value);
            ok = false;
        }
    }
    return ok;
}

/* The carry program must not depend on advance division, another instance or an
   earlier run, and the carry must cross a frame boundary. */
static bool test_magic_carry_replay(const fixture *f) {
    uint8_t cart[BALLERCADE_CART_BYTES] = {0};
    build_carry_cart(cart);
    fixture test = {f->boot, cart};
    uint8_t video[FRAME_BYTES];
    int16_t audio[800];
    ballercade_input input = make_input(0);
    ballercade_advance_request request;
    request_buffers(&request, &input, video, FRAME_BYTES, audio, 800, NULL, 0, 1);
    ballercade_machine *machines[2] = {new_loaded_machine(&test), new_loaded_machine(&test)};
    REQUIRE(machines[0] != NULL && machines[1] != NULL);
    bool complete[2] = {false, false};
    while (!complete[0] || !complete[1]) {
        for (size_t i = 0; i < 2; i++) {
            if (complete[i]) continue;
            ballercade_advance_result result = ballercade_advance(machines[i], &request);
            REQUIRE(result.status == BALLERCADE_OK && result.actual_tstates == 1u);
            complete[i] = result.frame_complete;
        }
    }
    bool ok = check_carry_screen(machines[0]);
    ok = check_carry_screen(machines[1]) && ok;
    ballercade_destroy(machines[0]);
    ballercade_destroy(machines[1]);

    ballercade_machine *machine = new_loaded_machine(&test);
    REQUIRE(machine != NULL);
    request.tstates = 100;
    ballercade_advance_result partial = ballercade_advance(machine, &request);
    REQUIRE(partial.status == BALLERCADE_OK && !partial.frame_complete);
    for (unsigned run = 0; run < 2; run++) {
        REQUIRE(ballercade_reset(machine) == BALLERCADE_OK);
        REQUIRE(run_frame(machine, video));
        ok = check_carry_screen(machine) && ok;
    }
    ballercade_destroy(machine);

    static const uint8_t program[] = {
        0x3e, 0x0c, 0x32, 0x00, 0x40,
        0x3e, 0xc0, 0x32, 0x01, 0x40,
        0x3e, 0x21, 0xd3, 0x0c,       /* Shift 1 and XOR. */
        0x3e, 0x1b, 0x32, 0x00, 0x00,
        0x01, 0x00, 0x06,             /* LD BC, 0x0600 */
        0x0b, 0x78, 0xb1, 0x20, 0xfb, /* Delay into the second frame. */
        0x32, 0x01, 0x00,             /* A is zero here. */
        0xdb, 0x08, 0x32, 0x00, 0x41,
        0x76
    };
    memset(cart, 0, sizeof(cart));
    memcpy(cart, program, sizeof(program));
    machine = new_loaded_machine(&test);
    REQUIRE(machine != NULL);
    static const uint16_t addresses[] = {0x4000, 0x4001, 0x4100};
    static const uint8_t frames[2][3] = {{0x0a, 0xc0, 0x00}, {0x0a, 0x00, 0x15}};
    for (unsigned frame = 0; frame < 2; frame++) {
        REQUIRE(run_frame(machine, video));
        for (size_t i = 0; i < 3; i++) {
            uint8_t actual = 0;
            if (ballercade_inspect(machine, addresses[i], &actual) != BALLERCADE_OK ||
                actual != frames[frame][i]) {
                fprintf(stderr, "MAGIC_TRANSFORM_ORACLE carry_frame_boundary: "
                                "frame %u 0x%04x is 0x%02x, not 0x%02x\n",
                        frame + 1u, addresses[i], actual, frames[frame][i]);
                ok = false;
            }
        }
    }
    ballercade_destroy(machine);
    return ok;
}

/* An interrupt between two Magic writes keeps the carry, including a handler
   that rewrites the interrupt ports. The HALT puts the interrupt between them. */
static bool check_carry_interrupt(const fixture *f) {
    static const uint8_t startup[] = {
        0x31, 0xf0, 0x4f,             /* LD SP, 0x4ff0 */
        0x3e, 0x21, 0xed, 0x47,       /* LD I, 0x21 (via A) */
        0xed, 0x5e,                   /* IM 2 */
        0x3e, 0x4a, 0xd3, 0x0d,       /* Vector at 0x214a. */
        0x3e, 0x28, 0xd3, 0x0f,       /* Home line 40. */
        0x3e, 0x01, 0xd3, 0x0c,       /* Shift 1. */
        0x3e, 0x1b, 0x32, 0x00, 0x00,
        0x3e, 0x08, 0xd3, 0x0e,       /* Enable scanline IRQ. */
        0xfb, 0x76,                   /* EI, then wait for it. */
        0x3e, 0x00, 0x32, 0x01, 0x00,
        0xf3, 0x76
    };
    static const uint8_t handler[] = {
        0x3e, 0x4a, 0xd3, 0x0d,       /* Rewrite the vector, */
        0x3e, 0x28, 0xd3, 0x0f,       /* the line */
        0xaf, 0xd3, 0x0e,             /* and the control, turning it off. */
        0x21, 0x00, 0x41, 0x34,       /* Count at 0x4100. */
        0xed, 0x4d                    /* RETI */
    };
    uint8_t cart[BALLERCADE_CART_BYTES] = {0};
    memcpy(cart, startup, sizeof(startup));
    memcpy(cart + 0x100, handler, sizeof(handler));
    cart[0x14a] = 0x00;
    cart[0x14b] = 0x21;
    fixture test = {f->boot, cart};
    ballercade_machine *machine = new_loaded_machine(&test);
    uint8_t video[FRAME_BYTES];
    bool ok = machine != NULL && run_frame(machine, video);
    if (!ok) fprintf(stderr, "MAGIC_TRANSFORM_ORACLE carry_interrupt: did not run\n");
    static const uint16_t addresses[] = {0x4000, 0x4001, 0x4100};
    static const uint8_t expected[] = {0x06, 0xc0, 0x01};
    for (size_t i = 0; ok && i < 3; i++) {
        uint8_t actual = 0;
        if (ballercade_inspect(machine, addresses[i], &actual) != BALLERCADE_OK ||
            actual != expected[i]) {
            fprintf(stderr, "MAGIC_TRANSFORM_ORACLE carry_interrupt: "
                            "0x%04x is 0x%02x, not 0x%02x\n",
                    addresses[i], actual, expected[i]);
            ok = false;
        }
    }
    ballercade_destroy(machine);
    return ok;
}

/* Every expectation runs so that each failing name is printed. */
static bool test_magic_transform(const fixture *f) {
    bool ok = true;
    for (size_t i = 0; i < sizeof(magic_vectors) / sizeof(magic_vectors[0]); i++)
        ok = check_magic_vector(f, &magic_vectors[i]) && ok;
    static const uint8_t controls[] = {0x01, 0x02, 0x03, 0x40, 0x41, 0x42, 0x43};
    for (size_t i = 0; i < sizeof(controls); i++)
        ok = check_magic_property(f, controls[i]) && ok;

    uint8_t cart[BALLERCADE_CART_BYTES] = {0};
    build_carry_cart(cart);
    fixture test = {f->boot, cart};
    ballercade_machine *machine = new_loaded_machine(&test);
    REQUIRE(machine != NULL);
    uint8_t video[FRAME_BYTES];
    REQUIRE(run_frame(machine, video));
    ok = check_carry_screen(machine) && ok;
    ballercade_destroy(machine);
    ok = test_magic_carry_replay(f) && ok;
    ok = check_carry_interrupt(f) && ok;
    REQUIRE(ok);
    return true;
}

/* Ports above 0x1f must not alias the video, Magic, interrupt or input ports. */
static bool test_ports(const fixture *f) {
    static const uint8_t program[] = {
        0x3e, 0x20, 0xd3, 0x0c,       /* XOR */
        0x3e, 0x00, 0xd3, 0x2c,       /* Must not reprogram Magic. */
        0x3e, 0x0f, 0x32, 0x00, 0x40,
        0x3e, 0xff, 0x32, 0x00, 0x00, /* 0x0f XOR 0xff. */
        0xdb, 0x28, 0x32, 0x00, 0x41, /* Must not read the intercept. */
        0xdb, 0x08, 0x32, 0x01, 0x41,
        0xdb, 0x30, 0x32, 0x02, 0x41, /* Must not read controller port 0. */
        0xdb, 0x10, 0x32, 0x03, 0x41,
        0x76
    };
    static const uint8_t expected[] = {0xff, 0xcc, 0xff, 0x08};
    uint8_t cart[BALLERCADE_CART_BYTES] = {0};
    memcpy(cart, program, sizeof(program));
    fixture test = {f->boot, cart};
    ballercade_machine *machine = new_loaded_machine(&test);
    REQUIRE(machine != NULL);
    uint8_t video[FRAME_BYTES];
    int16_t audio[800];
    ballercade_trace_event trace[256];
    ballercade_input input = make_input(0x08);
    ballercade_advance_request request;
    request_buffers(&request, &input, video, sizeof(video), audio, 800,
                    trace, 256, 400);
    ballercade_advance_result result = ballercade_advance(machine, &request);
    REQUIRE(result.status == BALLERCADE_OK && !result.trace_truncated);
    uint8_t value = 0;
    REQUIRE(ballercade_inspect(machine, 0x4000, &value) == BALLERCADE_OK);
    REQUIRE(value == 0xf0);
    for (size_t i = 0; i < sizeof(expected); i++) {
        REQUIRE(ballercade_inspect(machine, (uint16_t)(0x4100u + i), &value) == BALLERCADE_OK);
        REQUIRE(value == expected[i]);
    }
    /* The trace names the port the guest addressed. */
    REQUIRE(find_event(trace, result.trace_written, BALLERCADE_TRACE_IO_WRITE, 0x2c, NULL));
    REQUIRE(find_event(trace, result.trace_written, BALLERCADE_TRACE_IO_READ, 0x30, NULL));
    ballercade_destroy(machine);
    return true;
}

static bool test_scanline_irq(const fixture *f) {
    static const uint8_t startup[] = {
        0x31, 0xf0, 0x4f,             /* LD SP, 0x4ff0 */
        0x3e, 0x21, 0xed, 0x47,       /* LD I, 0x21 (via A) */
        0xed, 0x5e,                   /* IM 2 */
        0x3e, 0x4a, 0xd3, 0x0d,       /* Vector at 0x214a. */
        0x3e, 0x28, 0xd3, 0x0f,       /* Home line 40. */
        0x3e, 0x08, 0xd3, 0x0e,       /* Enable scanline IRQ. */
        0xfb,                         /* EI */
        0x76, 0x18, 0xfd,             /* Halt, then loop back after IRQ. */
    };
    static const uint8_t handler[] = {
        0x21, 0x00, 0x40, 0x34,       /* INC (HL) at 0x4000. */
        0xfb, 0xed, 0x4d,             /* EI, RETI */
    };
    static const uint8_t controls[] = {0x08, 0x00, 0x0c};
    uint8_t video[FRAME_BYTES];
    int16_t audio[800];
    ballercade_input input = make_input(0);
    for (size_t mode = 0; mode < sizeof(controls); mode++) {
        uint8_t cart[BALLERCADE_CART_BYTES] = {0};
        memcpy(cart, startup, sizeof(startup));
        cart[18] = controls[mode];
        memcpy(cart + 0x100, handler, sizeof(handler));
        cart[0x14a] = 0x00;
        cart[0x14b] = 0x21;
        fixture test = {f->boot, cart};
        ballercade_machine *machine = new_loaded_machine(&test);
        REQUIRE(machine != NULL);
        ballercade_advance_request request;
        /* Line 40 begins at (40 + 22) * 455 / 4 CPU T-states. */
        request_buffers(&request, &input, video, sizeof(video), audio, 800,
                        NULL, 0, 7052);
        ballercade_advance_result result = ballercade_advance(machine, &request);
        uint8_t marker = 0;
        REQUIRE(result.status == BALLERCADE_OK && !result.frame_complete);
        REQUIRE(ballercade_inspect(machine, 0x4000, &marker) == BALLERCADE_OK);
        REQUIRE(marker == 0);
        request.tstates = 128;
        result = ballercade_advance(machine, &request);
        REQUIRE(result.status == BALLERCADE_OK && !result.frame_complete);
        REQUIRE(ballercade_inspect(machine, 0x4000, &marker) == BALLERCADE_OK);
        REQUIRE(marker == (controls[mode] == 0 ? 0 : 1));
        request.tstates = BALLERCADE_MAX_ADVANCE_TSTATES;
        REQUIRE(ballercade_advance(machine, &request).frame_complete);
        REQUIRE(ballercade_advance(machine, &request).frame_complete);
        REQUIRE(ballercade_inspect(machine, 0x4000, &marker) == BALLERCADE_OK);
        REQUIRE(marker == (controls[mode] == 0 ? 0 : 2));
        REQUIRE(ballercade_reset(machine) == BALLERCADE_OK);
        REQUIRE(ballercade_inspect(machine, 0x4000, &marker) == BALLERCADE_OK);
        REQUIRE(marker == 0);
        ballercade_destroy(machine);
    }
    return true;
}

/* Pulse mode must deliver every request to a CPU that leaves interrupts on,
   wherever the scanline falls inside an instruction. */
static bool test_irq_pulse(const fixture *f) {
    enum { FRAMES = 8 };
    static const uint8_t startup[] = {
        0x31, 0xf0, 0x4f,             /* LD SP, 0x4ff0 */
        0x3e, 0x21, 0xed, 0x47,       /* LD I, 0x21 */
        0xed, 0x5e,                   /* IM 2 */
        0x3e, 0x00, 0xd3, 0x0d,       /* Vector at 0x2100. */
        0x3e, 0x00, 0xd3, 0x0f,       /* Home line, patched below. */
        0x3e, 0x0c, 0xd3, 0x0e,       /* Enable pulse-mode scanline IRQ. */
        0xfb,                         /* EI */
    };
    static const uint8_t handler[] = {
        0x21, 0x00, 0x40, 0x34,       /* INC (HL) at 0x4000. */
        0xfb, 0xed, 0x4d,             /* EI, RETI */
    };
    static const struct { uint8_t bytes[9]; size_t size; } loops[] = {
        {{0x76, 0x18, 0xfd}, 3},                         /* HALT */
        {{0x00, 0x00, 0x18, 0xfc}, 4},                   /* NOP, NOP */
        {{0x3a, 0x00, 0x40, 0x23, 0x18, 0xfa}, 6},       /* 13 T and 6 T. */
        {{0xdd, 0x23, 0xed, 0x44, 0xcb, 0x00, 0x18, 0xf8}, 8}, /* Prefixed. */
    };
    static const uint8_t lines[] = {0, 1, 39, 40, 41, 101, 150, 239, 240};
    uint8_t video[FRAME_BYTES];
    for (size_t loop = 0; loop < sizeof(loops) / sizeof(loops[0]); loop++) {
        for (size_t line = 0; line < sizeof(lines); line++) {
            uint8_t cart[BALLERCADE_CART_BYTES] = {0};
            memcpy(cart, startup, sizeof(startup));
            cart[14] = lines[line];
            memcpy(cart + sizeof(startup), loops[loop].bytes, loops[loop].size);
            cart[0x100] = 0x80;
            cart[0x101] = 0x21;
            memcpy(cart + 0x180, handler, sizeof(handler));
            fixture test = {f->boot, cart};
            ballercade_machine *machine = new_loaded_machine(&test);
            REQUIRE(machine != NULL);
            for (unsigned frame = 1; frame <= FRAMES; frame++) {
                REQUIRE(run_frame(machine, video));
                /* Home line 240 is raster line 0: it is raised at the wrap
                   and taken in the following frame. */
                unsigned expected = lines[line] == 240u ? frame - 1u : frame;
                uint8_t taken = 0;
                REQUIRE(ballercade_inspect(machine, 0x4000, &taken) == BALLERCADE_OK);
                if (taken != expected) {
                    fprintf(stderr, "loop %zu line %u frame %u: taken %u, expected %u\n",
                            loop, lines[line], frame, taken, expected);
                    ballercade_destroy(machine);
                    return false;
                }
            }
            ballercade_destroy(machine);
        }
    }
    return true;
}

static bool advance_and_count(ballercade_machine *machine, uint8_t buttons,
                              uint64_t tstates, uint8_t *taken) {
    uint8_t video[FRAME_BYTES];
    int16_t audio[800];
    ballercade_input input = make_input(buttons);
    ballercade_advance_request request;
    request_buffers(&request, &input, video, sizeof(video), audio, 800,
                    NULL, 0, tstates);
    return ballercade_advance(machine, &request).status == BALLERCADE_OK &&
           ballercade_inspect(machine, 0x4000, taken) == BALLERCADE_OK;
}

/* The program keeps interrupts disabled until a controller switch is closed,
   then optionally writes an interrupt register and enables interrupts. */
static ballercade_machine *new_irq_gate_machine(const fixture *f, uint8_t control,
                                                uint8_t line, int write_port,
                                                uint8_t write_value) {
    static const uint8_t program[] = {
        0x31, 0xf0, 0x4f,             /* LD SP, 0x4ff0 */
        0x3e, 0x21, 0xed, 0x47,       /* LD I, 0x21 */
        0xed, 0x5e,                   /* IM 2 */
        0x3e, 0x00, 0xd3, 0x0d,       /* Vector at 0x2100. */
        0x3e, 0x00, 0xd3, 0x0f,       /* Home line, patched. */
        0x3e, 0x00, 0xd3, 0x0e,       /* Control, patched. */
        0xdb, 0x10, 0xcb, 0x47, 0x28, 0xfa, /* Wait for the switch. */
        0x00, 0x00, 0x00, 0x00,       /* Optional register write, patched. */
        0xfb,                         /* EI */
        0x18, 0xfe,                   /* JR $ */
    };
    static const uint8_t handler[] = {
        0x21, 0x00, 0x40, 0x34,       /* INC (HL) at 0x4000. */
        0xfb, 0xed, 0x4d,             /* EI, RETI */
    };
    uint8_t cart[BALLERCADE_CART_BYTES] = {0};
    memcpy(cart, program, sizeof(program));
    cart[14] = line;
    cart[18] = control;
    if (write_port >= 0) {
        cart[27] = 0x3e; cart[28] = write_value;
        cart[29] = 0xd3; cart[30] = (uint8_t)write_port;
    }
    cart[0x100] = 0x80;
    cart[0x101] = 0x21;
    memcpy(cart + 0x180, handler, sizeof(handler));
    fixture test = {f->boot, cart};
    return new_loaded_machine(&test);
}

/* Interrupts stay enabled while the program copies each new controller value to
   `port`, so the test can reprogram the interrupt registers while it runs. */
static ballercade_machine *new_irq_watch_machine(const fixture *f, uint8_t control,
                                                 uint8_t line, uint8_t port) {
    static const uint8_t program[] = {
        0x31, 0xf0, 0x4f,             /* LD SP, 0x4ff0 */
        0x3e, 0x21, 0xed, 0x47,       /* LD I, 0x21 */
        0xed, 0x5e,                   /* IM 2 */
        0x3e, 0x00, 0xd3, 0x0d,       /* Vector at 0x2100. */
        0x3e, 0x00, 0xd3, 0x0f,       /* Home line, patched. */
        0x3e, 0x00, 0xd3, 0x0e,       /* Control, patched. */
        0x06, 0x00,                   /* LD B, 0 */
        0xfb,                         /* EI */
        0xdb, 0x10, 0xb8, 0x28, 0xfb, /* Wait until the value differs from B. */
        0x47, 0xd3, 0x00,             /* LD B, A; OUT (port), A, patched. */
        0x18, 0xf6,                   /* JR to the wait. */
    };
    static const uint8_t handler[] = {
        0x21, 0x00, 0x40, 0x34,       /* INC (HL) at 0x4000. */
        0xfb, 0xed, 0x4d,             /* EI, RETI */
    };
    uint8_t cart[BALLERCADE_CART_BYTES] = {0};
    memcpy(cart, program, sizeof(program));
    cart[14] = line;
    cart[18] = control;
    cart[31] = port;
    cart[0x100] = 0x80;
    cart[0x101] = 0x21;
    memcpy(cart + 0x180, handler, sizeof(handler));
    fixture test = {f->boot, cart};
    return new_loaded_machine(&test);
}

/* Only port 0x0e bit 3 enables the scanline interrupt, and clearing it after
   interrupts have been arriving stops them. */
static bool test_irq_disable(const fixture *f) {
    static const struct { uint8_t control, total; } frames[] = {
        {0x08, 1},                    /* Enabled. */
        {0x00, 1}, {0x00, 1},         /* Disabled after use. */
        {0x08, 2},                    /* Enabled again. */
        {0x07, 2},                    /* Pulse and lightpen bits do not enable. */
        {0xf7, 2},                    /* Nor does any other bit. */
        {0x0c, 3},
    };
    ballercade_machine *machine = new_irq_watch_machine(f, 0x00, 40, 0x0e);
    REQUIRE(machine != NULL);
    for (size_t i = 0; i < sizeof(frames) / sizeof(frames[0]); i++) {
        uint8_t taken = 0;
        REQUIRE(advance_and_count(machine, frames[i].control,
                                  BALLERCADE_MAX_ADVANCE_TSTATES, &taken));
        if (taken != frames[i].total)
            fprintf(stderr, "frame %zu control 0x%02x: taken %u, expected %u\n",
                    i, frames[i].control, taken, frames[i].total);
        REQUIRE(taken == frames[i].total);
    }
    ballercade_destroy(machine);
    return true;
}

static bool test_irq_clearing(const fixture *f) {
    static const uint8_t controls[] = {0x08, 0x0c};
    uint8_t taken = 0;
    REQUIRE(test_irq_disable(f));
    for (size_t mode = 0; mode < sizeof(controls); mode++) {
        const uint8_t control = controls[mode];
        const bool level = control == 0x08;

        /* Enabled later in the same frame: only level mode still requests. */
        ballercade_machine *machine = new_irq_gate_machine(f, control, 40, -1, 0);
        REQUIRE(machine != NULL);
        REQUIRE(advance_and_count(machine, 0, 10000, &taken) && taken == 0);
        REQUIRE(advance_and_count(machine, 1, 1000, &taken));
        REQUIRE(taken == (level ? 1u : 0u));
        ballercade_destroy(machine);

        /* Enabled in the next frame, ahead of its scanline: the old request
           is gone, and the new one arrives on time. */
        machine = new_irq_gate_machine(f, control, 40, -1, 0);
        REQUIRE(machine != NULL);
        REQUIRE(advance_and_count(machine, 0, BALLERCADE_MAX_ADVANCE_TSTATES, &taken));
        REQUIRE(advance_and_count(machine, 1, 1000, &taken) && taken == 0);
        REQUIRE(advance_and_count(machine, 0, 10000, &taken) && taken == 1);
        ballercade_destroy(machine);

        /* A write to any interrupt register discards a pending request. */
        const uint8_t writes[][2] = {{0x0d, 0x00}, {0x0e, control}, {0x0f, 40}};
        for (size_t i = 0; i < sizeof(writes) / sizeof(writes[0]); i++) {
            machine = new_irq_gate_machine(f, control, 40, writes[i][0], writes[i][1]);
            REQUIRE(machine != NULL);
            REQUIRE(advance_and_count(machine, 0, 10000, &taken) && taken == 0);
            REQUIRE(advance_and_count(machine, 1, 1000, &taken) && taken == 0);
            ballercade_destroy(machine);
        }

        /* Home line 240 is raster line 0, reached only at the frame wrap. */
        machine = new_irq_gate_machine(f, control, 240, -1, 0);
        REQUIRE(machine != NULL);
        REQUIRE(advance_and_count(machine, 1, BALLERCADE_MAX_ADVANCE_TSTATES, &taken));
        REQUIRE(taken == 0);
        REQUIRE(advance_and_count(machine, 0, 1000, &taken) && taken == 1);
        ballercade_destroy(machine);
    }
    return true;
}

static bool same_events(const ballercade_trace_event *a,
                        const ballercade_trace_event *b, size_t count) {
    for (size_t i = 0; i < count; i++) {
        if (a[i].guest_tstates != b[i].guest_tstates || a[i].address != b[i].address ||
            a[i].destination != b[i].destination || a[i].cpu_pc != b[i].cpu_pc ||
            a[i].device != b[i].device || a[i].kind != b[i].kind ||
            a[i].value != b[i].value || a[i].previous != b[i].previous) return false;
    }
    return true;
}

/* With the trigger held the cartridge dirties every device and stops mid-frame.
   With neutral input it probes the devices one at a time, so state that survives
   reset changes what a freshly loaded machine would do. */
static bool test_reset(const fixture *f) {
    static const uint8_t start[] = {
        0x31, 0xf0, 0x4f,             /* LD SP, 0x4ff0 */
        0x3e, 0x21, 0xed, 0x47,       /* LD I, 0x21 */
        0xed, 0x5e,                   /* IM 2 */
        0xdb, 0x10, 0xcb, 0x67,       /* Trigger held? */
        0xc2, 0x00, 0x24,             /* JP NZ, dirty at 0x2400. */
        0xdb, 0x08, 0x32, 0x00, 0x41, /* Probe the intercept register. */
        0xfb, 0x00, 0x00, 0xf3,       /* Probe for a pending request. */
        0x3e, 0xa3, 0x32, 0x00, 0x00, /* Probe the Magic control. */
        0x32, 0x01, 0x00,
        0x3e, 0x08, 0xd3, 0x0c,       /* Probe the expand colors. */
        0x3e, 0xa3, 0x32, 0x02, 0x00,
        0x3e, 0x1b, 0x32, 0x03, 0x40, /* Pixels for the palette and video */
        0x32, 0x28, 0x40,             /* registers to show. */
        0x32, 0x50, 0x40, 0x32, 0xfc, 0x4f,
        0xdb, 0x10, 0xcb, 0x47, 0x28, 0xfa, /* Wait for the second frame. */
        0x3e, 0x01, 0xd3, 0x00, 0x3e, 0x02, 0xd3, 0x01,
        0x3e, 0x03, 0xd3, 0x02, 0x3e, 0x04, 0xd3, 0x03,
        0x3e, 0x05, 0xd3, 0x04, 0x3e, 0x06, 0xd3, 0x05,
        0x3e, 0x07, 0xd3, 0x06, 0x3e, 0x02, 0xd3, 0x07,
        0x3e, 0x0f, 0xd3, 0x16,       /* Probe the oscillator registers. */
        0x3e, 0x08, 0xd3, 0x0e,       /* Probe the interrupt line and vector. */
        0xfb, 0x76,                   /* EI, then one HALT per interrupt. */
        0xdb, 0x10, 0xcb, 0x4f, 0x28, 0xf9,
        0x3e, 0x04, 0xd3, 0x0a,       /* Probe the background pixels. */
        0x76, 0x18, 0xfd,
    };
    static const uint8_t dirty[] = {
        0x3e, 0x05, 0xd3, 0x00, 0xd3, 0x01, 0xd3, 0x02, 0xd3, 0x03,
        0xd3, 0x04, 0xd3, 0x05, 0xd3, 0x06, 0xd3, 0x07,
        0x3e, 0x45, 0xd3, 0x09,       /* Background and split. */
        0x3e, 0x02, 0xd3, 0x0a,       /* Vertical blank. */
        0x3e, 0x03, 0xd3, 0x10,       /* Sound. */
        0x3e, 0x01, 0xd3, 0x11,
        0x3e, 0x0f, 0xd3, 0x16,
        0x3e, 0x09, 0xd3, 0x19,       /* Expand colors. */
        0x3e, 0xff, 0x32, 0x00, 0x42,
        0x3e, 0x10, 0xd3, 0x0c,
        0x3e, 0xff, 0x32, 0x00, 0x02, /* Collide. */
        0x3e, 0x28, 0xd3, 0x0c,       /* Expand and XOR, */
        0x3e, 0xa3, 0x32, 0x01, 0x02, /* left on the low nibble. */
        0x3e, 0x40, 0xd3, 0x0d,
        0x3e, 0x28, 0xd3, 0x0f,
        0x3e, 0x08, 0xd3, 0x0e,       /* Raise at line 40 with DI. */
        0x76,
    };
    static const uint8_t handlers[] = {
        0x21, 0x01, 0x41, 0x34, 0xfb, 0xed, 0x4d, /* Count at 0x4101. */
        0x00,
        0x21, 0x02, 0x41, 0x34, 0xfb, 0xed, 0x4d, /* Count at 0x4102. */
    };
    uint8_t cart[BALLERCADE_CART_BYTES] = {0};
    memcpy(cart, start, sizeof(start));
    memcpy(cart + 0x400, dirty, sizeof(dirty));
    memcpy(cart + 0x300, handlers, sizeof(handlers));
    cart[0x100] = 0x00; cart[0x101] = 0x23; /* Vector 0x00. */
    cart[0x140] = 0x08; cart[0x141] = 0x23; /* Vector 0x40, dirty. */
    cart[0x1ff] = 0x00; cart[0x200] = 0x23; /* Vector 0xff, reset. */
    fixture test = {f->boot, cart};
    ballercade_machine *fresh = new_loaded_machine(&test);
    ballercade_machine *used = new_loaded_machine(&test);
    REQUIRE(fresh != NULL && used != NULL);
    uint8_t taken = 0;
    REQUIRE(advance_and_count(used, BALLERCADE_PLAYER_TRIGGER, 20000, &taken));
    uint8_t value = 0;
    REQUIRE(ballercade_inspect(used, 0x4200, &value) == BALLERCADE_OK && value == 0xff);
    REQUIRE(ballercade_inspect(used, 0x4201, &value) == BALLERCADE_OK && value == 0x99);
    REQUIRE(ballercade_reset(used) == BALLERCADE_OK);

    uint8_t video[2][FRAME_BYTES];
    int16_t audio[2][800];
    ballercade_trace_event *trace[2];
    trace[0] = calloc(RESET_TRACE_CAPACITY, sizeof(**trace));
    trace[1] = calloc(RESET_TRACE_CAPACITY, sizeof(**trace));
    REQUIRE(trace[0] != NULL && trace[1] != NULL);
    for (unsigned frame = 0; frame < 3; frame++) {
        ballercade_advance_result result[2];
        static const uint8_t switches[] = {
            0, BALLERCADE_PLAYER_UP, BALLERCADE_PLAYER_UP | BALLERCADE_PLAYER_DOWN};
        ballercade_input input = make_input(switches[frame]);
        ballercade_machine *machines[2] = {fresh, used};
        for (size_t i = 0; i < 2; i++) {
            ballercade_advance_request request;
            request_buffers(&request, &input, video[i], FRAME_BYTES, audio[i], 800,
                            trace[i], RESET_TRACE_CAPACITY, BALLERCADE_MAX_ADVANCE_TSTATES);
            result[i] = ballercade_advance(machines[i], &request);
            REQUIRE(result[i].status == BALLERCADE_OK && result[i].frame_complete);
            REQUIRE(!result[i].trace_truncated);
        }
        REQUIRE(result[0].audio_samples == result[1].audio_samples);
        REQUIRE(memcmp(audio[0], audio[1], result[0].audio_samples * sizeof(int16_t)) == 0);
        REQUIRE(memcmp(video[0], video[1], FRAME_BYTES) == 0);
        REQUIRE(result[0].trace_written == result[1].trace_written);
        REQUIRE(same_events(trace[0], trace[1], result[0].trace_written));
    }
    for (unsigned address = 0x4000; address < 0x5000; address++) {
        uint8_t expected = 0;
        REQUIRE(ballercade_inspect(fresh, (uint16_t)address, &expected) == BALLERCADE_OK);
        REQUIRE(ballercade_inspect(used, (uint16_t)address, &value) == BALLERCADE_OK);
        REQUIRE(value == expected);
    }
    /* The probes ran and the interrupt enabled in the second frame arrived. */
    REQUIRE(ballercade_inspect(fresh, 0x4101, &value) == BALLERCADE_OK && value != 0);
    free(trace[0]); free(trace[1]);
    ballercade_destroy(fresh); ballercade_destroy(used);
    return true;
}

/* Advance once and return the number of acknowledges and the last one's time. */
static bool advance_for_ack(ballercade_machine *machine, uint8_t buttons,
                            uint64_t tstates, unsigned *count, uint64_t *when) {
    static ballercade_trace_event trace[RESET_TRACE_CAPACITY];
    uint8_t video[FRAME_BYTES];
    int16_t audio[800];
    ballercade_input input = make_input(buttons);
    ballercade_advance_request request;
    request_buffers(&request, &input, video, sizeof(video), audio, 800,
                    trace, RESET_TRACE_CAPACITY, tstates);
    ballercade_advance_result result = ballercade_advance(machine, &request);
    if (result.status != BALLERCADE_OK || result.trace_truncated) return false;
    for (size_t i = 0; i < result.trace_written; i++) {
        if (trace[i].kind != BALLERCADE_TRACE_INTERRUPT_ACK) continue;
        (*count)++;
        *when = trace[i].guest_tstates;
    }
    return true;
}

/* A request for home line n is raised at raster line (n + 22) mod 262, 455
   clocks per line and four clocks per T-state, then taken within the current
   instruction and the interrupt response. */
static bool arrives_on_line(uint64_t when, unsigned line) {
    unsigned raster_line = (line + 22u) % 262u;
    uint64_t raised = raster_line == 0u ? 29803u : (raster_line * 455u + 3u) / 4u;
    return when > raised && when <= raised + 32u;
}

static bool test_irq_lines(const fixture *f) {
    static const uint8_t lines[] = {0, 1, 40, 41, 101, 151, 239, 240, 255};
    for (size_t i = 0; i < sizeof(lines); i++) {
        ballercade_machine *machine = new_irq_watch_machine(f, 0x08, lines[i], 0x0f);
        REQUIRE(machine != NULL);
        unsigned count = 0;
        uint64_t when = 0;
        REQUIRE(advance_for_ack(machine, 0, BALLERCADE_MAX_ADVANCE_TSTATES, &count, &when));
        /* Home line 240 is raised at the wrap and taken in the next frame. */
        if (lines[i] == 240u) {
            REQUIRE(count == 0u);
            REQUIRE(advance_for_ack(machine, 0, 100, &count, &when));
        }
        if (count != 1u || !arrives_on_line(when, lines[i]))
            fprintf(stderr, "line %u: %u acknowledges, last at %llu\n",
                    lines[i], count, (unsigned long long)when);
        REQUIRE(count == 1u && arrives_on_line(when, lines[i]));
        ballercade_destroy(machine);
    }

    /* Reprogramming the line while enabled takes effect in the same frame. */
    ballercade_machine *machine = new_irq_watch_machine(f, 0x08, 40, 0x0f);
    REQUIRE(machine != NULL);
    unsigned count = 0;
    uint64_t when = 0;
    REQUIRE(advance_for_ack(machine, 0, 10000, &count, &when));
    REQUIRE(count == 1u && arrives_on_line(when, 40));
    REQUIRE(advance_for_ack(machine, 150, 19803, &count, &when));
    REQUIRE(count == 2u && arrives_on_line(when, 150));
    ballercade_destroy(machine);
    return true;
}

/* An acknowledge stays in a full trace, even one already holding only Magic
   records and even when it has to replace one of them. */
static bool check_saturated_irq_trace(const fixture *f) {
    static const uint8_t program[] = {
        0x31, 0xf0, 0x4f,             /* LD SP, 0x4ff0 */
        0x3e, 0x21, 0xed, 0x47,       /* LD I, 0x21 */
        0xed, 0x5e,                   /* IM 2 */
        0x3e, 0x00, 0xd3, 0x0d,       /* Vector at 0x2100. */
        0x3e, 0x28, 0xd3, 0x0f,       /* Home line 40. */
        0x3e, 0x08, 0xd3, 0x0e,       /* Enable scanline IRQ. */
        0x21, 0x00, 0x00,             /* LD HL, the Magic window. */
        0xfb,                         /* EI */
        0x77, 0x18, 0xfd,             /* Store, loop. */
    };
    static const uint8_t handler[] = {0xfb, 0xed, 0x4d}; /* EI, RETI */
    enum { STORE_OFFSET = 25 };
    static const struct {
        size_t capacity;
        bool store;
    } cases[] = {{0u, true}, {1u, true}, {2u, true}, {64u, true}, {8u, false}};

    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        uint8_t cart[BALLERCADE_CART_BYTES] = {0};
        memcpy(cart, program, sizeof(program));
        if (!cases[c].store) cart[STORE_OFFSET] = 0x00; /* NOP */
        cart[0x100] = 0x80;
        cart[0x101] = 0x21;
        memcpy(cart + 0x180, handler, sizeof(handler));
        fixture test = {f->boot, cart};
        ballercade_machine *machine = new_loaded_machine(&test);
        REQUIRE(machine != NULL);

        ballercade_trace_event trace[64];
        uint8_t video[FRAME_BYTES];
        int16_t audio[800];
        ballercade_input input = make_input(0);
        ballercade_advance_request request;
        size_t capacity = cases[c].capacity;
        request_buffers(&request, &input, video, sizeof(video), audio, 800,
                        capacity == 0u ? NULL : trace, capacity,
                        BALLERCADE_MAX_ADVANCE_TSTATES);
        ballercade_advance_result result = ballercade_advance(machine, &request);
        ballercade_destroy(machine);
        REQUIRE(result.status == BALLERCADE_OK);
        REQUIRE(result.trace_written == capacity && result.trace_truncated);

        if (capacity == 1u) {
            if (trace[0].kind != BALLERCADE_TRACE_INTERRUPT_ACK)
                fprintf(stderr, "IRQ_RETENTION_ORACLE one-slot trace lost its acknowledge\n");
            REQUIRE(trace[0].kind == BALLERCADE_TRACE_INTERRUPT_ACK);
        } else if (capacity == 2u) {
            REQUIRE(trace[0].kind == BALLERCADE_TRACE_MAGIC_WRITE);
            REQUIRE(trace[1].kind == BALLERCADE_TRACE_INTERRUPT_ACK);
            REQUIRE(trace[0].guest_tstates < trace[1].guest_tstates);
        } else if (capacity == 64u) {
            for (size_t i = 0; i < 63u; i++)
                REQUIRE(trace[i].kind == BALLERCADE_TRACE_MAGIC_WRITE);
            REQUIRE(trace[63].kind == BALLERCADE_TRACE_INTERRUPT_ACK);
            REQUIRE(trace[63].device == BALLERCADE_DEVICE_CPU && trace[63].value == 0x00u);
            REQUIRE(trace[63].guest_tstates > 7052u && trace[63].guest_tstates < 7100u);
            for (size_t i = 1; i < 64u; i++)
                REQUIRE(trace[i - 1u].guest_tstates < trace[i].guest_tstates);
        } else if (capacity == 8u) {
            REQUIRE(trace[0].kind == BALLERCADE_TRACE_FETCH && trace[0].address == 0x0000u);
            REQUIRE(trace[6].kind == BALLERCADE_TRACE_INTERRUPT_ACK);
            REQUIRE(trace[7].kind == BALLERCADE_TRACE_FRAME);
        }
    }
    return true;
}

/* Several acknowledges in one frame all stay in a full trace. Each takes the
   latest Magic record, so the earliest ones remain. Once no other record can be
   given up, a later acknowledge is dropped. */
static bool check_repeated_irq_trace(const fixture *f) {
    static const uint8_t program[] = {
        0x31, 0xf0, 0x4f,             /* LD SP, 0x4ff0 */
        0x3e, 0x21, 0xed, 0x47,       /* LD I, 0x21 */
        0xed, 0x5e,                   /* IM 2 */
        0x3e, 0x00, 0xd3, 0x0d,       /* Vector at 0x2100. */
        0x3e, 0x28, 0xd3, 0x0f,       /* Home line 40. */
        0x3e, 0x08, 0xd3, 0x0e,       /* Enable scanline IRQ. */
        0x06, 0x28,                   /* LD B, the current line. */
        0x21, 0x00, 0x00,             /* LD HL, the Magic window. */
        0xfb,                         /* EI */
        0x77, 0x18, 0xfd,             /* Store, loop. */
    };
    /* Move the line down by 80: 40, 120, 200, then 24, which has passed. */
    static const uint8_t handler[] = {
        0x78, 0xc6, 0x50, 0x47,       /* B += 80 */
        0xd3, 0x0f,                   /* Request the new line. */
        0xfb, 0xed, 0x4d              /* EI, RETI */
    };
    static const unsigned lines[] = {40u, 120u, 200u};
    enum { STORE_OFFSET = 27, LINE_COUNT = 3, WITNESSES = 64 };
    uint8_t cart[BALLERCADE_CART_BYTES] = {0};
    memcpy(cart, program, sizeof(program));
    cart[0x100] = 0x80;
    cart[0x101] = 0x21;
    memcpy(cart + 0x180, handler, sizeof(handler));
    fixture test = {f->boot, cart};

    uint8_t video[FRAME_BYTES];
    int16_t audio[800];
    ballercade_input input = make_input(0);
    ballercade_advance_request request;

    /* An untruncated run names the Magic writes that a full trace must keep. */
    ballercade_machine *machine = new_loaded_machine(&test);
    ballercade_trace_event *full = calloc(RESET_TRACE_CAPACITY, sizeof(*full));
    REQUIRE(machine != NULL && full != NULL);
    request_buffers(&request, &input, video, sizeof(video), audio, 800,
                    full, RESET_TRACE_CAPACITY, BALLERCADE_MAX_ADVANCE_TSTATES);
    ballercade_advance_result result = ballercade_advance(machine, &request);
    REQUIRE(result.status == BALLERCADE_OK && !result.trace_truncated);
    uint64_t magic_times[WITNESSES];
    size_t magic_count = 0;
    size_t ack_count = 0;
    for (size_t i = 0; i < result.trace_written; i++) {
        if (full[i].kind == BALLERCADE_TRACE_MAGIC_WRITE && magic_count < WITNESSES)
            magic_times[magic_count++] = full[i].guest_tstates;
        if (full[i].kind == BALLERCADE_TRACE_INTERRUPT_ACK) ack_count++;
    }
    REQUIRE(magic_count == WITNESSES && ack_count == LINE_COUNT);
    free(full);
    ballercade_destroy(machine);

    static const struct {
        size_t capacity;
        size_t acks;
    } cases[] = {{1u, 1u}, {2u, 2u}, {64u, 3u}};
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        /* Exactly the capacity, so a write past it is seen under ASan. */
        ballercade_trace_event *trace = calloc(cases[c].capacity, sizeof(*trace));
        machine = new_loaded_machine(&test);
        REQUIRE(machine != NULL && trace != NULL);
        request_buffers(&request, &input, video, sizeof(video), audio, 800,
                        trace, cases[c].capacity, BALLERCADE_MAX_ADVANCE_TSTATES);
        result = ballercade_advance(machine, &request);
        REQUIRE(result.status == BALLERCADE_OK && result.trace_truncated);
        REQUIRE(result.trace_written == cases[c].capacity);
        size_t magic = cases[c].capacity - cases[c].acks;
        for (size_t i = 0; i < magic; i++) {
            REQUIRE(trace[i].kind == BALLERCADE_TRACE_MAGIC_WRITE);
            REQUIRE(trace[i].guest_tstates == magic_times[i]);
        }
        for (size_t i = 0; i < cases[c].acks; i++) {
            REQUIRE(trace[magic + i].kind == BALLERCADE_TRACE_INTERRUPT_ACK);
            REQUIRE(arrives_on_line(trace[magic + i].guest_tstates, lines[i]));
        }
        free(trace);
        ballercade_destroy(machine);
    }

    /* Without Magic writes the acknowledges displace ordinary bus records. */
    cart[STORE_OFFSET] = 0x00; /* NOP */
    ballercade_trace_event trace[8];
    machine = new_loaded_machine(&test);
    REQUIRE(machine != NULL);
    request_buffers(&request, &input, video, sizeof(video), audio, 800,
                    trace, 8u, BALLERCADE_MAX_ADVANCE_TSTATES);
    result = ballercade_advance(machine, &request);
    REQUIRE(result.status == BALLERCADE_OK && result.trace_truncated);
    REQUIRE(result.trace_written == 8u);
    REQUIRE(trace[0].kind == BALLERCADE_TRACE_FETCH && trace[0].address == 0x0000u);
    for (size_t i = 0; i < LINE_COUNT; i++) {
        REQUIRE(trace[4u + i].kind == BALLERCADE_TRACE_INTERRUPT_ACK);
        REQUIRE(arrives_on_line(trace[4u + i].guest_tstates, lines[i]));
    }
    REQUIRE(trace[7].kind == BALLERCADE_TRACE_FRAME);
    ballercade_destroy(machine);
    return true;
}

/* A trace shows when a request was taken and which vector byte it supplied. */
static bool test_irq_trace(const fixture *f) {
    REQUIRE(test_irq_lines(f));
    REQUIRE(check_saturated_irq_trace(f));
    REQUIRE(check_repeated_irq_trace(f));
    ballercade_machine *machine = new_irq_gate_machine(f, 0x08, 40, -1, 0);
    REQUIRE(machine != NULL);
    ballercade_trace_event *trace = calloc(TEST_TRACE_CAPACITY, sizeof(*trace));
    REQUIRE(trace != NULL);
    uint8_t video[FRAME_BYTES];
    int16_t audio[800];
    ballercade_input input = make_input(1);
    ballercade_advance_request request;
    request_buffers(&request, &input, video, sizeof(video), audio, 800,
                    trace, TEST_TRACE_CAPACITY, 7200);
    ballercade_advance_result result = ballercade_advance(machine, &request);
    REQUIRE(result.status == BALLERCADE_OK && !result.trace_truncated);
    size_t count = 0;
    ballercade_trace_event ack = {0};
    for (size_t i = 0; i < result.trace_written; i++) {
        if (trace[i].kind != BALLERCADE_TRACE_INTERRUPT_ACK) continue;
        ack = trace[i];
        count++;
    }
    REQUIRE(count == 1u);
    REQUIRE(ack.device == BALLERCADE_DEVICE_CPU && ack.value == 0x00u);
    /* Line 40 is raised at raster clock 62 * 455, four clocks per T-state. */
    REQUIRE(ack.guest_tstates > 7052u && ack.guest_tstates < 7100u);
    free(trace);
    ballercade_destroy(machine);
    return true;
}

static bool test_vertical_blank_line(const fixture *f, uint8_t first_blank) {
    static const uint8_t program[] = {
        0x3e, 0x07, 0xd3, 0x01,       /* Right palette, pixel 1. */
        0x3e, 0x04, 0xd3, 0x02,       /* Right palette, background pixel 2. */
        0x3e, 0x07, 0xd3, 0x05,       /* Left palette, pixel 1. */
        0x3e, 0x02, 0xd3, 0x06,       /* Left palette, background pixel 2. */
        0x3e, 0x81, 0xd3, 0x09,       /* Background pixel 2, split at x=4. */
        0x3e, 0x00, 0xd3, 0x0a,       /* First blank raster line, patched. */
        0x3e, 0x55, 0x32, 0x28, 0x40, /* Last displayed RAM row, x=0. */
        0x32, 0x29, 0x40,             /* Last displayed RAM row, x=4. */
        0x32, 0x50, 0x40,             /* Hidden RAM row, x=0. */
        0x32, 0x51, 0x40,             /* Hidden RAM row, x=4. */
        0x76
    };
    uint8_t cart[BALLERCADE_CART_BYTES] = {0};
    memcpy(cart, program, sizeof(program));
    cart[21] = first_blank;
    fixture test = {f->boot, cart};
    ballercade_machine *machine = new_loaded_machine(&test);
    REQUIRE(machine != NULL);
    uint8_t video[FRAME_BYTES];
    int16_t audio[800];
    ballercade_input input = make_input(0);
    ballercade_advance_request request;
    request_buffers(&request, &input, video, sizeof(video), audio, 800,
                    NULL, 0, BALLERCADE_MAX_ADVANCE_TSTATES);
    ballercade_advance_result result = ballercade_advance(machine, &request);
    uint8_t hidden = 0;
    REQUIRE(ballercade_inspect(machine, 0x4050, &hidden) == BALLERCADE_OK);
    ballercade_destroy(machine);
    REQUIRE(result.status == BALLERCADE_OK && result.frame_complete);
    REQUIRE(hidden == 0x55u);
    /* Output row y samples raster line 2y and is blank from first_blank on. */
    for (unsigned y = 1; y <= 2u; y++) {
        const bool blank = y * 2u >= first_blank;
        const uint8_t *row = video + (size_t)y * BALLERCADE_VIDEO_STRIDE;
        REQUIRE(row[0] == (blank ? 73u : 255u));
        REQUIRE(row[4u * 3u] == (blank ? 146u : 255u));
    }
    return true;
}

static bool test_vertical_blank(const fixture *f) {
    /* 4 is the case that separates ">=" from ">". */
    static const uint8_t lines[] = {0, 3, 4, 5};
    for (size_t i = 0; i < sizeof(lines); i++)
        REQUIRE(test_vertical_blank_line(f, lines[i]));
    return true;
}

static bool test_devices(const fixture *f) {
    REQUIRE(test_vertical_blank(f));
    static const uint8_t inputs[] = {0x00u, 0x08u, 0x10u, 0x18u};
    static const uint8_t expected_bytes[] = {0x00u, 0xc0u, 0x30u, 0xf0u};
    static const uint8_t expected_rgb[] = {0u, 255u, 0u, 255u};
    for (size_t scenario = 0; scenario < 4u; scenario++) {
        ballercade_machine *m = new_loaded_machine(f);
        REQUIRE(m != NULL);
        uint8_t *video = calloc(FRAME_BYTES, 1);
        int16_t audio[800] = {0};
        REQUIRE(video != NULL);
        ballercade_input input = make_input(inputs[scenario]);
        ballercade_advance_request request;
        request_buffers(&request, &input, video, FRAME_BYTES, audio, 800, NULL, 0,
                        BALLERCADE_MAX_ADVANCE_TSTATES);
        ballercade_advance_result result = ballercade_advance(m, &request);
        REQUIRE(result.status == BALLERCADE_OK && result.frame_complete);
        uint8_t screen = 0;
        REQUIRE(ballercade_inspect(m, 0x4002, &screen) == BALLERCADE_OK);
        REQUIRE(screen == expected_bytes[scenario]);
        REQUIRE(component_at(video, 8, 0, 0) == expected_rgb[scenario]);
        if (scenario == 2u) REQUIRE(component_at(video, 9, 0, 0) == 255u);
        if (scenario == 3u) REQUIRE(component_at(video, 9, 0, 0) == 255u);
        if (scenario != 0u) {
            REQUIRE(component_at(video, 8, 0, 1) == expected_rgb[scenario]);
            REQUIRE(component_at(video, 8, 0, 2) == expected_rgb[scenario]);
        }
        free(video); ballercade_destroy(m);
    }

    /* Rotary and keypad remain represented but do not affect this digital port witness. */
    ballercade_machine *aux_machine = new_loaded_machine(f);
    ballercade_machine *neutral_machine = new_loaded_machine(f);
    REQUIRE(aux_machine != NULL && neutral_machine != NULL);
    uint8_t *aux_video = calloc(FRAME_BYTES, 1);
    uint8_t *neutral_video = calloc(FRAME_BYTES, 1);
    int16_t aux_audio[800] = {0}, neutral_audio[800] = {0};
    REQUIRE(aux_video != NULL && neutral_video != NULL);
    ballercade_input aux = make_input(0); aux.rotary[0] = 255; aux.keypad = 0x00ffffffu;
    ballercade_input neutral = make_input(0);
    ballercade_advance_request request;
    request_buffers(&request, &aux, aux_video, FRAME_BYTES, aux_audio, 800, NULL, 0, 29803u);
    REQUIRE(ballercade_advance(aux_machine, &request).status == BALLERCADE_OK);
    request_buffers(&request, &neutral, neutral_video, FRAME_BYTES, neutral_audio, 800, NULL, 0, 29803u);
    REQUIRE(ballercade_advance(neutral_machine, &request).status == BALLERCADE_OK);
    REQUIRE(memcmp(aux_video, neutral_video, FRAME_BYTES) == 0);
    REQUIRE(memcmp(aux_audio, neutral_audio, expected_audio_samples(29803u) * sizeof(int16_t)) == 0);

    /* Two handles advanced in alternating schedules keep independent input and screen state. */
    ballercade_machine *interleaved_a = new_loaded_machine(f);
    ballercade_machine *interleaved_b = new_loaded_machine(f);
    REQUIRE(interleaved_a != NULL && interleaved_b != NULL);
    ballercade_input right_input = make_input(0x08u), trigger_input = make_input(0x10u);
    ballercade_advance_request interleaved_request;
    request_buffers(&interleaved_request, &right_input, aux_video, FRAME_BYTES,
                    aux_audio, 800, NULL, 0, 1000u);
    REQUIRE(ballercade_advance(interleaved_a, &interleaved_request).status == BALLERCADE_OK);
    request_buffers(&interleaved_request, &trigger_input, neutral_video, FRAME_BYTES,
                    neutral_audio, 800, NULL, 0, 500u);
    REQUIRE(ballercade_advance(interleaved_b, &interleaved_request).status == BALLERCADE_OK);
    request_buffers(&interleaved_request, &right_input, aux_video, FRAME_BYTES,
                    aux_audio, 800, NULL, 0, BALLERCADE_MAX_ADVANCE_TSTATES);
    REQUIRE(ballercade_advance(interleaved_a, &interleaved_request).status == BALLERCADE_OK);
    request_buffers(&interleaved_request, &trigger_input, neutral_video, FRAME_BYTES,
                    neutral_audio, 800, NULL, 0, BALLERCADE_MAX_ADVANCE_TSTATES);
    REQUIRE(ballercade_advance(interleaved_b, &interleaved_request).status == BALLERCADE_OK);
    uint8_t interleaved_a_pixel = 0, interleaved_b_pixel = 0;
    REQUIRE(ballercade_inspect(interleaved_a, 0x4002, &interleaved_a_pixel) == BALLERCADE_OK);
    REQUIRE(ballercade_inspect(interleaved_b, 0x4002, &interleaved_b_pixel) == BALLERCADE_OK);
    REQUIRE(interleaved_a_pixel == 0xc0u && interleaved_b_pixel == 0x30u);
    ballercade_destroy(interleaved_a); ballercade_destroy(interleaved_b);

    REQUIRE(ballercade_reset(neutral_machine) == BALLERCADE_OK);
    request_buffers(&request, &neutral, neutral_video, FRAME_BYTES, neutral_audio, 800, NULL, 0, 29803u);
    REQUIRE(ballercade_advance(neutral_machine, &request).status == BALLERCADE_OK);

    /* Reset returns to neutral and restarts Tone A and sample phase exactly. */
    REQUIRE(ballercade_reset(aux_machine) == BALLERCADE_OK);
    ballercade_input right = make_input(0x08);
    request_buffers(&request, &right, aux_video, FRAME_BYTES, aux_audio, 800, NULL, 0, 29803u);
    REQUIRE(ballercade_advance(aux_machine, &request).status == BALLERCADE_OK);
    REQUIRE(ballercade_reset(aux_machine) == BALLERCADE_OK);
    request_buffers(&request, &neutral, aux_video, FRAME_BYTES, aux_audio, 800, NULL, 0, 29803u);
    REQUIRE(ballercade_advance(aux_machine, &request).status == BALLERCADE_OK);
    REQUIRE(memcmp(aux_video, neutral_video, FRAME_BYTES) == 0);
    REQUIRE(memcmp(aux_audio, neutral_audio, expected_audio_samples(29803u) * sizeof(int16_t)) == 0);

    free(aux_video); free(neutral_video);
    ballercade_destroy(aux_machine); ballercade_destroy(neutral_machine);
    return true;
}

/* Keypad bit b reaches only port 0x14 + b/6, bit b%6, for all 24 keys. */
static bool test_keypad_columns(const fixture *f) {
    static const uint8_t program[] = {
        0xdb, 0x14, 0x32, 0x00, 0x40, /* Column 0. */
        0xdb, 0x15, 0x32, 0x01, 0x40, /* Column 1. */
        0xdb, 0x16, 0x32, 0x02, 0x40, /* Column 2. */
        0xdb, 0x17, 0x32, 0x03, 0x40, /* Column 3. */
        0xc3, 0x00, 0x20              /* Poll again. */
    };
    uint8_t cart[BALLERCADE_CART_BYTES] = {0};
    memcpy(cart, program, sizeof(program));
    fixture test = {f->boot, cart};
    ballercade_machine *machine = new_loaded_machine(&test);
    REQUIRE(machine != NULL);
    uint8_t video[FRAME_BYTES];
    int16_t audio[800];
    ballercade_advance_request request;
    ballercade_input input = make_input(0);
    for (unsigned bit = 0; bit < 24u; bit++) {
        input.keypad = UINT32_C(1) << bit;
        request_buffers(&request, &input, video, sizeof(video), audio, 800,
                        NULL, 0, BALLERCADE_MAX_ADVANCE_TSTATES);
        ballercade_advance_result result = ballercade_advance(machine, &request);
        REQUIRE(result.status == BALLERCADE_OK && result.frame_complete);
        for (unsigned column = 0; column < 4u; column++) {
            uint8_t value = 0;
            REQUIRE(ballercade_inspect(machine, (uint16_t)(0x4000u + column),
                                       &value) == BALLERCADE_OK);
            uint8_t expected =
                (uint8_t)(column == bit / 6u ? (1u << (bit % 6u)) : 0u);
            REQUIRE(value == expected);
        }
    }
    input.keypad = UINT32_C(0x00ffffff);
    request_buffers(&request, &input, video, sizeof(video), audio, 800,
                    NULL, 0, BALLERCADE_MAX_ADVANCE_TSTATES);
    ballercade_advance_result result = ballercade_advance(machine, &request);
    REQUIRE(result.status == BALLERCADE_OK && result.frame_complete);
    for (unsigned column = 0; column < 4u; column++) {
        uint8_t value = 0;
        REQUIRE(ballercade_inspect(machine, (uint16_t)(0x4000u + column),
                                   &value) == BALLERCADE_OK);
        REQUIRE(value == 0x3fu);
    }
    ballercade_destroy(machine);
    return true;
}

static bool test_cartridge_extents(const fixture *f) {
    uint8_t short_cart[BALLERCADE_CART_4K_BYTES] = {[0x0fff] = 0x5au};
    uint8_t two_k_cart[BALLERCADE_CART_2K_BYTES] = {[0x07ff] = 0x5au};
    uint8_t full_cart[BALLERCADE_CART_BYTES] = {
        [0x0fff] = 0x6bu, [0x1000] = 0x12u, [0x1fff] = 0x34u
    };
    ballercade_span firmware = {f->boot, BALLERCADE_FIRMWARE_BYTES};
    ballercade_span cart = {full_cart, sizeof(full_cart)};
    ballercade_machine *m = ballercade_create();
    REQUIRE(m != NULL);
    REQUIRE(ballercade_load(m, BALLERCADE_PROFILE_ID, firmware, cart) == BALLERCADE_OK);
    uint8_t value = 0;
    REQUIRE(ballercade_inspect(m, 0x3000, &value) == BALLERCADE_OK && value == 0x12u);

    ballercade_span smaller = {short_cart, sizeof(short_cart)};
    ballercade_status status = ballercade_load(m, BALLERCADE_PROFILE_ID, firmware, smaller);
    if (status != BALLERCADE_OK) ballercade_destroy(m);
    REQUIRE(status == BALLERCADE_OK);
    REQUIRE(ballercade_inspect(m, 0x2fff, &value) == BALLERCADE_OK && value == 0x5au);
    REQUIRE(ballercade_inspect(m, 0x3000, &value) == BALLERCADE_OK && value == 0xffu);
    REQUIRE(ballercade_inspect(m, 0x3fff, &value) == BALLERCADE_OK && value == 0xffu);

    smaller.size--;
    REQUIRE(ballercade_load(m, BALLERCADE_PROFILE_ID, firmware, smaller) ==
            BALLERCADE_UNSUPPORTED_EXTENT);
    REQUIRE(ballercade_inspect(m, 0x2fff, &value) == BALLERCADE_OK && value == 0x5au);
    REQUIRE(ballercade_inspect(m, 0x3000, &value) == BALLERCADE_OK && value == 0xffu);
    REQUIRE(ballercade_load(m, BALLERCADE_PROFILE_ID, firmware, cart) == BALLERCADE_OK);
    REQUIRE(ballercade_inspect(m, 0x2fff, &value) == BALLERCADE_OK && value == 0x6bu);
    REQUIRE(ballercade_inspect(m, 0x3000, &value) == BALLERCADE_OK && value == 0x12u);
    REQUIRE(ballercade_inspect(m, 0x3fff, &value) == BALLERCADE_OK && value == 0x34u);

    ballercade_span two_k = {two_k_cart, sizeof(two_k_cart)};
    REQUIRE(ballercade_load(m, BALLERCADE_PROFILE_ID, firmware, two_k) == BALLERCADE_OK);
    REQUIRE(ballercade_inspect(m, 0x27ff, &value) == BALLERCADE_OK && value == 0x5au);
    REQUIRE(ballercade_inspect(m, 0x2800, &value) == BALLERCADE_OK && value == 0xffu);
    REQUIRE(ballercade_inspect(m, 0x3fff, &value) == BALLERCADE_OK && value == 0xffu);
    ballercade_destroy(m);
    return true;
}

static bool test_boundaries(const fixture *f) {
    REQUIRE(test_cartridge_extents(f));
    ballercade_machine *m = new_loaded_machine(f);
    ballercade_machine *control = new_loaded_machine(f);
    REQUIRE(m != NULL && control != NULL);
    uint8_t bad_bytes[BALLERCADE_FIRMWARE_BYTES + 1u] = {0};
    ballercade_span good_fw = {f->boot, BALLERCADE_FIRMWARE_BYTES};
    ballercade_span good_cart = {f->cart, BALLERCADE_CART_BYTES};
    ballercade_span null_zero = {NULL, 0};
    ballercade_span null_one = {NULL, 1};
    REQUIRE(ballercade_load(m, BALLERCADE_PROFILE_ID, null_zero, good_cart) == BALLERCADE_INVALID_ARGUMENT);
    REQUIRE(ballercade_load(m, BALLERCADE_PROFILE_ID, null_one, good_cart) == BALLERCADE_INVALID_ARGUMENT);
    REQUIRE(ballercade_load(m, BALLERCADE_PROFILE_ID, good_fw, null_zero) == BALLERCADE_INVALID_ARGUMENT);
    REQUIRE(ballercade_load(m, BALLERCADE_PROFILE_ID, good_fw, null_one) == BALLERCADE_INVALID_ARGUMENT);
    REQUIRE(ballercade_load(m, "unsupported", good_fw, good_cart) == BALLERCADE_UNSUPPORTED_PROFILE);
    ballercade_span short_span = {bad_bytes, BALLERCADE_FIRMWARE_BYTES - 1u};
    ballercade_span long_span = {bad_bytes, BALLERCADE_FIRMWARE_BYTES + 1u};
    REQUIRE(ballercade_load(m, BALLERCADE_PROFILE_ID, short_span, good_cart) == BALLERCADE_UNSUPPORTED_EXTENT);
    REQUIRE(ballercade_load(m, BALLERCADE_PROFILE_ID, long_span, good_cart) == BALLERCADE_UNSUPPORTED_EXTENT);
    short_span.size = BALLERCADE_CART_BYTES - 1u;
    long_span.size = BALLERCADE_CART_BYTES + 1u;
    REQUIRE(ballercade_load(m, BALLERCADE_PROFILE_ID, good_fw, short_span) == BALLERCADE_UNSUPPORTED_EXTENT);
    REQUIRE(ballercade_load(m, BALLERCADE_PROFILE_ID, good_fw, long_span) == BALLERCADE_UNSUPPORTED_EXTENT);
    static const size_t refused_sizes[] = {
        BALLERCADE_CART_2K_BYTES - 1u, BALLERCADE_CART_2K_BYTES + 1u,
        BALLERCADE_CART_4K_BYTES - 1u, BALLERCADE_CART_4K_BYTES + 1u,
        8187u, 7376u, 7931u
    };
    for (size_t i = 0; i < sizeof(refused_sizes) / sizeof(refused_sizes[0]); i++) {
        ballercade_span refused = {bad_bytes, refused_sizes[i]};
        REQUIRE(ballercade_load(m, BALLERCADE_PROFILE_ID, good_fw, refused) ==
                BALLERCADE_UNSUPPORTED_EXTENT);
    }
    long_span.data = bad_bytes; long_span.size = SIZE_MAX;
    REQUIRE(ballercade_load(m, BALLERCADE_PROFILE_ID, long_span, good_cart) == BALLERCADE_UNSUPPORTED_EXTENT);

    uint8_t *video = malloc(FRAME_BYTES + 1u);
    uint8_t *control_video = malloc(FRAME_BYTES + 1u);
    int16_t audio[801];
    REQUIRE(video != NULL && control_video != NULL);
    memset(video, 0x5a, FRAME_BYTES + 1u); memset(control_video, 0, FRAME_BYTES + 1u);
    control_video[FRAME_BYTES] = 0x7cu;
    for (size_t i = 0; i < 801u; i++) audio[i] = 0x1234;
    ballercade_input neutral = make_input(0);
    ballercade_advance_request request;
    request_buffers(&request, &neutral, video, FRAME_BYTES - 1u, audio, 800, NULL, 0, 29803u);
    ballercade_advance_result result = ballercade_advance(m, &request);
    REQUIRE(result.status == BALLERCADE_INSUFFICIENT_CAPACITY);
    REQUIRE(ballercade_total_tstates(m) == 0u);
    REQUIRE(video[0] == 0x5au && video[FRAME_BYTES] == 0x5au && audio[0] == 0x1234);

    request_buffers(&request, &neutral, video, FRAME_BYTES + 1u, audio,
                    (size_t)expected_audio_samples(29803u) - 1u, NULL, 0, 29803u);
    result = ballercade_advance(m, &request);
    REQUIRE(result.status == BALLERCADE_INSUFFICIENT_CAPACITY);
    REQUIRE(ballercade_total_tstates(m) == 0u && video[0] == 0x5au && audio[0] == 0x1234);

    uint64_t expected_ticks = 0;
    int16_t *expected_audio = calloc(800u, sizeof(*expected_audio));
    REQUIRE(expected_audio != NULL);
    ballercade_advance_request control_request;
    request_buffers(&control_request, &neutral, control_video, FRAME_BYTES,
                    expected_audio, expected_audio_samples(29803u), NULL, 0, 29803u);
    ballercade_advance_result control_result = ballercade_advance(control, &control_request);
    REQUIRE(control_result.status == BALLERCADE_OK);
    expected_ticks = control_result.cumulative_tstates;

    request_buffers(&request, &neutral, video, FRAME_BYTES + 1u, audio,
                    (size_t)expected_audio_samples(29803u) + 1u, NULL, 0, 29803u);
    result = ballercade_advance(m, &request);
    REQUIRE(result.status == BALLERCADE_OK && result.actual_tstates == expected_ticks);
    REQUIRE(video[FRAME_BYTES] == 0x5au && audio[result.audio_samples] == 0x1234);
    REQUIRE(control_video[FRAME_BYTES] == 0x7cu);
    REQUIRE(memcmp(video, control_video, FRAME_BYTES) == 0);
    REQUIRE(memcmp(audio, expected_audio, result.audio_samples * sizeof(int16_t)) == 0);

    /* First and second rational frame edges: 29802 is short, then frame at
       29803; the next frame is 29802 T-states later at cumulative 59605. */
    ballercade_machine *edge_machine = new_loaded_machine(f);
    REQUIRE(edge_machine != NULL);
    memset(video, 0x6b, FRAME_BYTES + 1u);
    request_buffers(&request, &neutral, video, FRAME_BYTES, audio, 800, NULL, 0, 29802u);
    result = ballercade_advance(edge_machine, &request);
    REQUIRE(result.status == BALLERCADE_OK && !result.frame_complete &&
            result.cumulative_tstates == 29802u && result.stop_reason == BALLERCADE_STOP_BUDGET);
    REQUIRE(video[0] == 0x6bu && video[FRAME_BYTES - 1u] == 0x6bu);
    request_buffers(&request, &neutral, video, FRAME_BYTES, audio, 800, NULL, 0, 2u);
    result = ballercade_advance(edge_machine, &request);
    REQUIRE(result.status == BALLERCADE_OK && result.frame_complete && result.requested_tstates == 2u &&
            result.actual_tstates == 1u &&
            result.cumulative_tstates == 29803u);
    memset(video, 0x4d, FRAME_BYTES);
    request_buffers(&request, &neutral, video, FRAME_BYTES, audio, 800, NULL, 0, 1u);
    result = ballercade_advance(edge_machine, &request);
    REQUIRE(result.status == BALLERCADE_OK && !result.frame_complete && result.cumulative_tstates == 29804u);
    REQUIRE(video[0] == 0x4du && video[FRAME_BYTES - 1u] == 0x4du);
    ballercade_destroy(edge_machine);

    ballercade_machine *two_frame_machine = new_loaded_machine(f);
    REQUIRE(two_frame_machine != NULL);
    request_buffers(&request, &neutral, video, FRAME_BYTES, audio, 800, NULL, 0, 29803u);
    REQUIRE(ballercade_advance(two_frame_machine, &request).cumulative_tstates == 29803u);
    request_buffers(&request, &neutral, video, FRAME_BYTES, audio, 800, NULL, 0, 29803u);
    result = ballercade_advance(two_frame_machine, &request);
    REQUIRE(result.status == BALLERCADE_OK && result.frame_complete && result.requested_tstates == 29803u &&
            result.actual_tstates == 29802u &&
            result.cumulative_tstates == 59605u && result.complete_frames == 2u);
    ballercade_destroy(two_frame_machine);

    /* A zero-work call does not latch the input carried by that query. */
    ballercade_machine *zero_probe = new_loaded_machine(f);
    REQUIRE(zero_probe != NULL);
    ballercade_machine *unloaded = ballercade_create();
    REQUIRE(unloaded != NULL);
    REQUIRE(ballercade_reset(unloaded) == BALLERCADE_UNLOADED);
    uint8_t unloaded_value = 0;
    REQUIRE(ballercade_inspect(unloaded, 0x4000, &unloaded_value) == BALLERCADE_UNLOADED);
    request_buffers(&request, &neutral, video, FRAME_BYTES + 1u, audio, 800, NULL, 0, 1u);
    REQUIRE(ballercade_advance(unloaded, &request).status == BALLERCADE_UNLOADED);
    ballercade_destroy(unloaded);
    ballercade_input right = make_input(BALLERCADE_PLAYER_RIGHT);
    request_buffers(&request, &right, video, FRAME_BYTES + 1u, audio, 800, NULL, 0, 0u);
    result = ballercade_advance(zero_probe, &request);
    REQUIRE(result.status == BALLERCADE_OK && result.actual_tstates == 0u);
    request_buffers(&request, &neutral, video, FRAME_BYTES + 1u, audio, 800, NULL, 0, 29803u);
    REQUIRE(ballercade_advance(zero_probe, &request).status == BALLERCADE_OK);
    uint8_t screen = 0xff;
    REQUIRE(ballercade_inspect(zero_probe, 0x4002, &screen) == BALLERCADE_OK && screen == 0x00u);

    ballercade_advance_request invalid = {.tstates = 29804u, .input = &neutral,
        .rgb24 = video, .rgb24_capacity = FRAME_BYTES + 1u,
        .mono_s16 = audio, .mono_s16_capacity = 800};
    memset(video, 0x39, FRAME_BYTES + 1u); audio[0] = 0x3456;
    result = ballercade_advance(zero_probe, &invalid);
    REQUIRE(result.status == BALLERCADE_WORK_LIMIT && ballercade_total_tstates(zero_probe) == 29803u);
    REQUIRE(video[0] == 0x39u && video[FRAME_BYTES] == 0x39u && audio[0] == 0x3456);
    invalid.tstates = 1u; invalid.trace = NULL; invalid.trace_capacity = 1u;
    REQUIRE(ballercade_advance(zero_probe, &invalid).status == BALLERCADE_INVALID_ARGUMENT);
    REQUIRE(ballercade_total_tstates(zero_probe) == 29803u);
    REQUIRE(video[0] == 0x39u && audio[0] == 0x3456);

    ballercade_advance_request null_output = {.tstates = 29803u, .input = &neutral,
        .rgb24 = NULL, .rgb24_capacity = SIZE_MAX,
        .mono_s16 = audio, .mono_s16_capacity = SIZE_MAX};
    REQUIRE(ballercade_advance(control, &null_output).status == BALLERCADE_INSUFFICIENT_CAPACITY);
    REQUIRE(ballercade_total_tstates(control) == 29803u);

    free(expected_audio); free(control_video); free(video);
    ballercade_destroy(zero_probe); ballercade_destroy(control); ballercade_destroy(m);
    return true;
}

static uint64_t expected_frame_tick(unsigned frame) {
    return ((uint64_t)frame * UINT64_C(59605) + 1u) / 2u;
}

/* Interrupts, alternating expansion nibbles, collisions, blanking and the split
   must not depend on where the caller divides its advances. */
static bool test_partitioned_devices(const fixture *f) {
    enum { FRAMES = 8 };
    static const uint8_t program[] = {
        0x31, 0xf0, 0x4f,             /* LD SP, 0x4ff0 */
        0x3e, 0x21, 0xed, 0x47,       /* LD I, 0x21 */
        0xed, 0x5e,                   /* IM 2 */
        0x3e, 0x00, 0xd3, 0x0d,       /* Vector at 0x2100. */
        0x3e, 0x28, 0xd3, 0x0f,       /* Home line 40. */
        0x3e, 0x0c, 0xd3, 0x0e,       /* Pulse mode. */
        0x3e, 0x1b, 0xd3, 0x19,       /* Expand colors. */
        0x3e, 0x07, 0xd3, 0x01, 0xd3, 0x05,
        0x3e, 0x45, 0xd3, 0x09,       /* Background and split. */
        0x3e, 0x50, 0xd3, 0x0a,       /* Blank from raster line 80. */
        0x3e, 0x69, 0xd3, 0x0c,       /* Expand, shift, flop and XOR. */
        0x21, 0x00, 0x00,             /* LD HL, Magic window */
        0xf3, 0x3e, 0xa3, 0x77,       /* DI; first nibble, */
        0x23, 0x23, 0x23, 0x77,       /* second nibble. */
        0xfb, 0x23,                   /* EI */
        0x7c, 0xe6, 0x07, 0x67,       /* Keep HL below the stack. */
        0xdb, 0x08, 0x32, 0xff, 0x4f, /* Copy the intercept register. */
        0x00, 0x00, 0x00, 0x00, 0x00,
        0x18, 0xe5,                   /* Loop to DI. */
    };
    static const uint8_t handler[] = {
        0xf5, 0x3a, 0xfe, 0x4f, 0x3c, 0x32, 0xfe, 0x4f, /* Count at 0x4ffe. */
        0xf1, 0xfb, 0xed, 0x4d,
    };
    uint8_t cart[BALLERCADE_CART_BYTES] = {0};
    memcpy(cart, program, sizeof(program));
    cart[0x100] = 0x80;
    cart[0x101] = 0x21;
    memcpy(cart + 0x180, handler, sizeof(handler));
    fixture test = {f->boot, cart};
    ballercade_machine *whole = new_loaded_machine(&test);
    ballercade_machine *split = new_loaded_machine(&test);
    REQUIRE(whole != NULL && split != NULL);
    uint8_t whole_video[FRAME_BYTES], split_video[FRAME_BYTES];
    int16_t whole_audio[800], split_audio[800], chunk_audio[800];
    ballercade_input input = make_input(0);
    ballercade_advance_request request;
    for (unsigned frame = 0; frame < FRAMES; frame++) {
        request_buffers(&request, &input, whole_video, FRAME_BYTES, whole_audio, 800,
                        NULL, 0, BALLERCADE_MAX_ADVANCE_TSTATES);
        ballercade_advance_result expected = ballercade_advance(whole, &request);
        REQUIRE(expected.status == BALLERCADE_OK && expected.frame_complete);
        /* One T-state per call divides every pair of device operations. */
        request_buffers(&request, &input, split_video, FRAME_BYTES, chunk_audio, 800,
                        NULL, 0, 1);
        size_t samples = 0;
        ballercade_advance_result result;
        do {
            result = ballercade_advance(split, &request);
            REQUIRE(result.status == BALLERCADE_OK && result.actual_tstates == 1u);
            REQUIRE(samples + result.audio_samples <= 800u);
            memcpy(split_audio + samples, chunk_audio, result.audio_samples * sizeof(int16_t));
            samples += result.audio_samples;
        } while (!result.frame_complete);
        REQUIRE(samples == expected.audio_samples);
        REQUIRE(memcmp(whole_audio, split_audio, samples * sizeof(int16_t)) == 0);
        REQUIRE(memcmp(whole_video, split_video, FRAME_BYTES) == 0);
        for (unsigned address = 0x4000; address < 0x5000; address++) {
            uint8_t a = 0, b = 0;
            REQUIRE(ballercade_inspect(whole, (uint16_t)address, &a) == BALLERCADE_OK);
            REQUIRE(ballercade_inspect(split, (uint16_t)address, &b) == BALLERCADE_OK);
            REQUIRE(a == b);
        }
    }
    uint8_t taken = 0;
    REQUIRE(ballercade_inspect(whole, 0x4ffe, &taken) == BALLERCADE_OK);
    /* Some pulses meet the DI window, so both outcomes are compared. */
    REQUIRE(taken > 0 && taken < FRAMES);
    ballercade_destroy(whole); ballercade_destroy(split);
    return true;
}

static bool test_determinism(const fixture *f) {
    REQUIRE(test_partitioned_devices(f));
    enum { FRAMES = 10, CHUNK_COUNT = 9 };
    static const uint64_t chunks[CHUNK_COUNT] = {1, 113, 997, 29, 4096, 271, 17, 2048, 83};
    ballercade_machine *whole = new_loaded_machine(f);
    ballercade_machine *partitioned = new_loaded_machine(f);
    REQUIRE(whole != NULL && partitioned != NULL);
    uint8_t *whole_video = malloc(FRAME_BYTES);
    uint8_t *split_video = malloc(FRAME_BYTES);
    int16_t *whole_audio = calloc(9000u, sizeof(*whole_audio));
    int16_t *split_audio = calloc(9000u, sizeof(*split_audio));
    int16_t frame_audio_a[800], frame_audio_b[800];
    uint8_t *whole_frames = malloc((size_t)FRAMES * FRAME_BYTES);
    uint8_t *split_frames = malloc((size_t)FRAMES * FRAME_BYTES);
    REQUIRE(whole_video != NULL && split_video != NULL && whole_audio != NULL && split_audio != NULL &&
            whole_frames != NULL && split_frames != NULL);
    size_t whole_audio_size = 0, split_audio_size = 0;

    for (unsigned frame = 0; frame < FRAMES; frame++) {
        uint8_t bits = (uint8_t)((frame % 4u) * 8u);
        ballercade_input in = make_input(bits);
        ballercade_advance_request request;
        request_buffers(&request, &in, whole_video, FRAME_BYTES, frame_audio_a, 800, NULL, 0,
                        BALLERCADE_MAX_ADVANCE_TSTATES);
        ballercade_advance_result result = ballercade_advance(whole, &request);
        REQUIRE(result.status == BALLERCADE_OK && result.frame_complete);
        memcpy(whole_frames + (size_t)frame * FRAME_BYTES, whole_video, FRAME_BYTES);
        memcpy(whole_audio + whole_audio_size, frame_audio_a, result.audio_samples * sizeof(int16_t));
        whole_audio_size += result.audio_samples;

        uint64_t target_tick = expected_frame_tick(frame + 1u);
        while (ballercade_total_tstates(partitioned) < target_tick) {
            uint64_t remaining = target_tick - ballercade_total_tstates(partitioned);
            uint64_t requested = chunks[(split_audio_size + (size_t)frame) % CHUNK_COUNT];
            if (requested > remaining) requested = remaining;
            request_buffers(&request, &in, split_video, FRAME_BYTES, frame_audio_b, 800, NULL, 0, requested);
            result = ballercade_advance(partitioned, &request);
            REQUIRE(result.status == BALLERCADE_OK && result.actual_tstates == requested);
            memcpy(split_audio + split_audio_size, frame_audio_b, result.audio_samples * sizeof(int16_t));
            split_audio_size += result.audio_samples;
            if (result.frame_complete) {
                REQUIRE(ballercade_total_tstates(partitioned) == target_tick);
                memcpy(split_frames + (size_t)frame * FRAME_BYTES, split_video, FRAME_BYTES);
            }
        }
    }
    REQUIRE(memcmp(whole_frames, split_frames, (size_t)FRAMES * FRAME_BYTES) == 0);
    REQUIRE(whole_audio_size == split_audio_size);
    REQUIRE(memcmp(whole_audio, split_audio, whole_audio_size * sizeof(int16_t)) == 0);
    REQUIRE(whole_audio_size == expected_audio_samples(expected_frame_tick(FRAMES)));
    REQUIRE(ballercade_total_tstates(whole) == expected_frame_tick(FRAMES));
    REQUIRE(ballercade_total_tstates(partitioned) == expected_frame_tick(FRAMES));

    /* Isolated instances keep their own frame phase, sound and screen memory. */
    uint8_t whole_value = 0, split_value = 0;
    REQUIRE(ballercade_inspect(whole, 0x4002, &whole_value) == BALLERCADE_OK);
    REQUIRE(ballercade_inspect(partitioned, 0x4002, &split_value) == BALLERCADE_OK);
    REQUIRE(whole_value == split_value);
    REQUIRE(expected_frame_tick(1) == 29803u && expected_frame_tick(2) == 59605u);
    REQUIRE(expected_frame_tick(3) == 89408u && expected_frame_tick(4) == 119210u);

    free(whole_video); free(split_video); free(whole_audio); free(split_audio);
    free(whole_frames); free(split_frames);
    ballercade_destroy(whole); ballercade_destroy(partitioned);
    return true;
}

int main(int argc, char **argv) {
    const char *case_name = NULL, *boot_path = NULL, *cart_path = NULL;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--case") == 0 && i + 1 < argc) case_name = argv[++i];
        else if (strcmp(argv[i], "--boot") == 0 && i + 1 < argc) boot_path = argv[++i];
        else if (strcmp(argv[i], "--cart") == 0 && i + 1 < argc) cart_path = argv[++i];
        else { fprintf(stderr, "unknown test argument\n"); return 2; }
    }
    if (case_name == NULL || boot_path == NULL || cart_path == NULL) {
        fprintf(stderr, "test requires --case, --boot and --cart\n"); return 2;
    }
    fixture f = {0};
    if (!load_fixture_files(&f, boot_path, cart_path)) {
        fprintf(stderr, "could not load generated fixture images\n"); free_fixture(&f); return 2;
    }
    bool ok = false;
    if (strcmp(case_name, "magic") == 0) ok = test_magic(&f);
    else if (strcmp(case_name, "magic_expand") == 0) ok = test_magic_expand(&f);
    else if (strcmp(case_name, "magic_transform") == 0) ok = test_magic_transform(&f);
    else if (strcmp(case_name, "intercept") == 0) ok = test_intercept(&f);
    else if (strcmp(case_name, "port08_dump") == 0) ok = test_port08_dump(&f);
    else if (strcmp(case_name, "ports") == 0) ok = test_ports(&f);
    else if (strcmp(case_name, "bus") == 0) ok = test_bus(&f);
    else if (strcmp(case_name, "block_io") == 0) ok = test_block_io(&f);
    else if (strcmp(case_name, "palette_rgb") == 0) ok = test_palette_rgb(&f);
    else if (strcmp(case_name, "sound_tones") == 0) ok = test_sound_tones(&f);
    else if (strcmp(case_name, "sound_noise") == 0) ok = test_sound_noise(&f);
    else if (strcmp(case_name, "sound_modulation") == 0) ok = test_sound_modulation(&f);
    else if (strcmp(case_name, "sound_reset") == 0) ok = test_sound_reset(&f);
    else if (strcmp(case_name, "sound_volume") == 0) ok = test_sound_volume(&f);
    else if (strcmp(case_name, "scanline_irq") == 0) ok = test_scanline_irq(&f);
    else if (strcmp(case_name, "irq_pulse") == 0) ok = test_irq_pulse(&f);
    else if (strcmp(case_name, "irq_clearing") == 0) ok = test_irq_clearing(&f);
    else if (strcmp(case_name, "irq_trace") == 0) ok = test_irq_trace(&f);
    else if (strcmp(case_name, "reset") == 0) ok = test_reset(&f);
    else if (strcmp(case_name, "devices") == 0) ok = test_devices(&f);
    else if (strcmp(case_name, "keypad_columns") == 0) ok = test_keypad_columns(&f);
    else if (strcmp(case_name, "boundaries") == 0) ok = test_boundaries(&f);
    else if (strcmp(case_name, "determinism") == 0) ok = test_determinism(&f);
    else { fprintf(stderr, "unknown test case\n"); free_fixture(&f); return 2; }
    free_fixture(&f);
    if (!ok) return 1;
    printf("%s: passed\n", case_name);
    return 0;
}
