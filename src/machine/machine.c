#include "ballercade.h"
#include "machine_internal.h"

#define CHIPS_IMPL
#include "z80.h"

#include <limits.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

enum {
    SCREEN_SIZE = 4096,
    SCREEN_BYTES_PER_ROW = 40,
    RASTER_CLOCKS_PER_LINE = 455,
    RASTER_LINES_PER_FRAME = 262,
    RASTER_TOP_BORDER = 22,
    RASTER_FRAME_NUMERATOR = RASTER_CLOCKS_PER_LINE * RASTER_LINES_PER_FRAME / 2,
    SAMPLE_RATE_NUMERATOR = 384000
};

/* One bounded advance yields far fewer samples than the smallest SIZE_MAX. */
_Static_assert((UINT64_C(1) * BALLERCADE_MAX_ADVANCE_TSTATES * SAMPLE_RATE_NUMERATOR) /
               BALLERCADE_CPU_CLOCK_NUMERATOR < UINT16_MAX,
               "sample count must fit size_t");

struct ballercade_machine {
    ballercade_deallocate_fn deallocate;
    void *allocator_context;
    z80_t cpu;
    uint64_t pins;
    uint8_t firmware[BALLERCADE_FIRMWARE_BYTES];
    uint8_t cart[BALLERCADE_CART_BYTES];
    uint8_t screen[SCREEN_SIZE];
    uint8_t palette[8];
    uint8_t io_registers[32];
    uint8_t magic_control;
    bool magic_low_nibble_next;
    uint8_t magic_shift_data;
    uint8_t magic_rotate_rows[4];
    unsigned magic_rotate_phase;
    uint8_t magic_intercept;
    uint8_t horizontal_boundary;
    uint8_t background_pixels;
    uint8_t vertical_blank;
    ballercade_input input;
    bool loaded;

    uint8_t master_counter;
    uint8_t tone_a_counter;
    bool tone_a_high;
    uint8_t tone_b_counter;
    bool tone_b_high;
    uint8_t tone_c_counter;
    bool tone_c_high;
    uint8_t noise_clock;
    uint16_t noise_state;
    uint16_t vibrato_clock;
    bool scanline_irq_pending;
    bool scanline_irq_driven_last_tick;
    uint8_t scanline_irq_vector;
    uint64_t frame_phase;
    uint64_t sample_phase;
    uint32_t sample_level_sum;
    uint32_t sample_level_tstates;
    uint64_t total_tstates;
    uint64_t complete_frames;

    ballercade_trace_event *active_trace;
    size_t active_trace_capacity;
    size_t active_trace_written;
    bool active_trace_truncated;
    size_t active_audio_capacity;
    size_t active_audio_written;
    int16_t *active_audio;
};

static const uint64_t cpu_clock_hz = BALLERCADE_CPU_CLOCK_NUMERATOR;
static const ballercade_profile_metadata profile_metadata = {
    .id = BALLERCADE_PROFILE_ID,
    .name = "Bally Professional Arcade stock home subset",
    .firmware_bytes = BALLERCADE_FIRMWARE_BYTES,
    .cart_bytes = BALLERCADE_CART_BYTES,
    .video_width = BALLERCADE_VIDEO_WIDTH,
    .video_height = BALLERCADE_VIDEO_HEIGHT,
    .audio_rate = BALLERCADE_AUDIO_RATE,
    .cpu_clock_numerator = BALLERCADE_CPU_CLOCK_NUMERATOR,
    .cpu_clock_denominator = BALLERCADE_CPU_CLOCK_DENOMINATOR
};

/* Kinds that a full trace keeps in preference to ordinary bus records. */
static bool is_retained_kind(uint8_t kind) {
    return kind == BALLERCADE_TRACE_MAGIC_WRITE || kind == BALLERCADE_TRACE_FRAME ||
           kind == BALLERCADE_TRACE_INTERRUPT_ACK;
}

/* The record a full trace gives up for a retained `kind`: the latest one that is
   not retained or, for an acknowledge only, else the latest Magic write. Returns
   SIZE_MAX when there is none. */
static size_t replaceable_record(const ballercade_machine *machine, uint8_t kind) {
    for (size_t i = machine->active_trace_written; i > 0u; i--)
        if (!is_retained_kind(machine->active_trace[i - 1u].kind)) return i - 1u;
    if (kind == BALLERCADE_TRACE_INTERRUPT_ACK) {
        for (size_t i = machine->active_trace_written; i > 0u; i--)
            if (machine->active_trace[i - 1u].kind == BALLERCADE_TRACE_MAGIC_WRITE)
                return i - 1u;
    }
    return SIZE_MAX;
}

static void trace_event(ballercade_machine *machine, uint64_t timestamp,
                        uint8_t device, uint8_t kind, uint16_t address,
                        uint16_t destination, uint8_t value, uint8_t previous) {
    if (machine->active_trace == NULL || machine->active_trace_capacity == 0u) {
        if (machine->active_trace_capacity == 0u) machine->active_trace_truncated = true;
        return;
    }
    size_t index = machine->active_trace_written;
    if (index >= machine->active_trace_capacity) {
        machine->active_trace_truncated = true;
        if (!is_retained_kind(kind)) return;
        size_t dropped = replaceable_record(machine, kind);
        if (dropped == SIZE_MAX) return;
        /* Close the gap so the records stay in time order. */
        size_t last = machine->active_trace_written - 1u;
        if (dropped < last) {
            memmove(&machine->active_trace[dropped], &machine->active_trace[dropped + 1u],
                    (last - dropped) * sizeof(*machine->active_trace));
        }
        index = last;
    } else {
        machine->active_trace_written++;
    }
    ballercade_trace_event *event = &machine->active_trace[index];
    event->guest_tstates = timestamp;
    event->address = address;
    event->destination = destination;
    event->cpu_pc = machine->cpu.pc;
    event->device = device;
    event->kind = kind;
    event->value = value;
    event->previous = previous;
}

static uint8_t read_memory(const ballercade_machine *machine, uint16_t address) {
    if (address < 0x2000u) return machine->firmware[address];
    if (address < 0x4000u) return machine->cart[(size_t)address - 0x2000u];
    if (address < 0x5000u) return machine->screen[(size_t)address - 0x4000u];
    return 0xffu;
}

static uint8_t expand_magic_pixels(ballercade_machine *machine, uint8_t packed) {
    unsigned bits = machine->magic_low_nibble_next ? packed : packed >> 4u;
    unsigned colors = machine->io_registers[0x19u];
    uint8_t pixels = 0;
    machine->magic_low_nibble_next = !machine->magic_low_nibble_next;
    for (unsigned i = 0; i < 4u; i++) {
        unsigned index = (bits >> i) & 1u;
        unsigned color = (colors >> (2u * index)) & 3u;
        pixels = (uint8_t)(pixels | (color << (2u * i)));
    }
    return pixels;
}

/* The carry is the post-expand byte of the previous Magic write, from any
   address. */
static uint8_t shift_magic_pixels(ballercade_machine *machine, uint8_t pixels) {
    unsigned wide = ((unsigned)machine->magic_shift_data << 8u) | pixels;
    machine->magic_shift_data = pixels;
    return (uint8_t)(wide >> (2u * (machine->magic_control & 0x03u)));
}

/* Each output row reads one input column, starting at the left. Input row
   zero becomes the rightmost pixel after clockwise rotation. */
static uint8_t rotate_magic_column(const uint8_t rows[4], unsigned column) {
    unsigned shift = 6u - 2u * column;
    unsigned pixels = 0;
    for (unsigned row = 0; row < 4u; row++)
        pixels |= (((unsigned)rows[row] >> shift) & 3u) << (2u * row);
    return (uint8_t)pixels;
}

/* Reverse the four 2-bit pixels. */
static uint8_t flop_magic_pixels(uint8_t packed) {
    unsigned bits = packed;
    return (uint8_t)(((bits & 0x03u) << 6u) | ((bits & 0x0cu) << 2u) |
                     ((bits & 0x30u) >> 2u) | ((bits & 0xc0u) >> 6u));
}

/* Bits 4-7 flag the pixels that collided in the latest OR or XOR write and bits
   0-3 those since the last read of port 0x08. Bit 0 and bit 4 are the leftmost
   pixel. A collision is a nonzero pixel written over a nonzero pixel. */
static void record_intercept(ballercade_machine *machine, uint8_t previous,
                             uint8_t written) {
    unsigned flags = machine->magic_intercept & 0x0fu;
    for (unsigned pixel = 0; pixel < 4u; pixel++) {
        unsigned mask = 0xc0u >> (2u * pixel);
        if ((previous & mask) != 0u && (written & mask) != 0u) flags |= 0x11u << pixel;
    }
    machine->magic_intercept = (uint8_t)flags;
}

static void write_memory(ballercade_machine *machine, uint16_t address,
                         uint8_t value, uint64_t timestamp) {
    if (address < 0x1000u) {
        uint16_t destination = (uint16_t)(0x4000u + address);
        uint8_t previous = machine->screen[address];
        uint8_t transformed = (machine->magic_control & 0x08u) != 0u ?
            expand_magic_pixels(machine, value) : value;
        if ((machine->magic_control & 0x04u) != 0u) {
            unsigned phase = machine->magic_rotate_phase;
            machine->magic_rotate_phase = (phase + 1u) & 7u;
            if (phase < 4u) {
                machine->magic_rotate_rows[phase] = transformed;
                return;
            }
            transformed = rotate_magic_column(machine->magic_rotate_rows, phase - 4u);
        } else {
            transformed = shift_magic_pixels(machine, transformed);
        }
        if ((machine->magic_control & 0x40u) != 0u) transformed = flop_magic_pixels(transformed);
        if ((machine->magic_control & 0x30u) != 0u)
            record_intercept(machine, previous, transformed);
        if ((machine->magic_control & 0x10u) != 0u) transformed |= previous;
        else if ((machine->magic_control & 0x20u) != 0u) transformed ^= previous;
        machine->screen[address] = transformed;
        trace_event(machine, timestamp, BALLERCADE_DEVICE_MAGIC,
                    BALLERCADE_TRACE_MAGIC_WRITE, address, destination,
                    transformed, previous);
        return;
    }
    if (address >= 0x4000u && address < 0x5000u)
        machine->screen[(size_t)address - 0x4000u] = value;
    /* ROM writes and expansion/unmapped writes are ignored. */
}

static uint8_t read_port(ballercade_machine *machine, uint16_t address) {
    uint8_t port = (uint8_t)(address & 0xffu);
    if (port == 0x08u) {
        uint8_t flags = machine->magic_intercept;
        machine->magic_intercept = 0;
        return flags;
    }
    if (port >= 0x10u && port <= 0x13u)
        return machine->input.ports[(size_t)port - 0x10u];
    if (port >= 0x14u && port <= 0x17u) {
        unsigned shift = (unsigned)(port - 0x14u) * 6u;
        return (uint8_t)((machine->input.keypad >> shift) & 0x3fu);
    }
    if (port >= 0x1cu && port <= 0x1fu)
        return machine->input.rotary[(size_t)port - 0x1cu];
    return 0xffu;
}

static void write_port(ballercade_machine *machine, uint16_t address,
                       uint8_t value, uint64_t timestamp) {
    uint8_t port = (uint8_t)(address & 0xffu);
    if (port <= 0x07u) {
        machine->palette[port] = value;
    } else if (port == 0x09u) {
        machine->horizontal_boundary = (uint8_t)(value & 0x3fu);
        machine->background_pixels = (uint8_t)((value >> 6u) * 0x55u);
    } else if (port == 0x0au) {
        machine->vertical_blank = value;
    } else if (port == 0x0bu) {
        machine->palette[(address >> 8u) & 7u] = value;
    } else if (port == 0x0cu) {
        machine->magic_control = value;
        machine->magic_low_nibble_next = false;
        machine->magic_shift_data = 0;
        machine->magic_rotate_phase = 0;
        machine->io_registers[port] = value;
    } else if (port >= 0x0du && port <= 0x0fu) {
        machine->io_registers[port] = value;
        machine->scanline_irq_pending = false;
    } else if (port >= 0x10u && port <= 0x17u) {
        machine->io_registers[port] = value;
    } else if (port == 0x18u) {
        machine->io_registers[0x10u + ((address >> 8u) & 7u)] = value;
    } else if (port == 0x19u) {
        machine->io_registers[port] = value;
    }
    trace_event(machine, timestamp, BALLERCADE_DEVICE_CPU,
                BALLERCADE_TRACE_IO_WRITE, port, 0, value, 0);
}

static void service_bus(ballercade_machine *machine, uint64_t *pins,
                        uint64_t timestamp) {
    uint16_t address = Z80_GET_ADDR(*pins);
    uint8_t value = Z80_GET_DATA(*pins);
    if ((*pins & Z80_MREQ) != 0u) {
        if ((*pins & Z80_RD) != 0u) {
            value = read_memory(machine, address);
            *pins = (*pins & ~UINT64_C(0x00ff0000)) | ((uint64_t)value << 16);
            trace_event(machine, timestamp, BALLERCADE_DEVICE_CPU,
                        ((*pins & Z80_M1) != 0u) ? BALLERCADE_TRACE_FETCH : BALLERCADE_TRACE_MEMORY_READ,
                        address, 0, value, 0);
        } else if ((*pins & Z80_WR) != 0u) {
            write_memory(machine, address, value, timestamp);
            trace_event(machine, timestamp, BALLERCADE_DEVICE_CPU,
                        BALLERCADE_TRACE_MEMORY_WRITE, address, 0, value, 0);
        }
    } else if ((*pins & Z80_IORQ) != 0u) {
        if ((*pins & Z80_M1) != 0u) {
            Z80_SET_DATA(*pins, machine->scanline_irq_vector);
            machine->scanline_irq_pending = false;
            trace_event(machine, timestamp, BALLERCADE_DEVICE_CPU,
                        BALLERCADE_TRACE_INTERRUPT_ACK, 0, 0,
                        machine->scanline_irq_vector, 0);
        } else if ((*pins & Z80_RD) != 0u) {
            value = read_port(machine, address);
            *pins = (*pins & ~UINT64_C(0x00ff0000)) | ((uint64_t)value << 16);
            trace_event(machine, timestamp, BALLERCADE_DEVICE_CPU,
                        BALLERCADE_TRACE_IO_READ, (uint16_t)(address & 0xffu), 0, value, 0);
        } else if ((*pins & Z80_WR) != 0u) {
            write_port(machine, address, value, timestamp);
        }
    }
}

static void scanline_irq_clock(ballercade_machine *machine) {
    uint8_t control = machine->io_registers[0x0eu];
    if ((control & 0x08u) == 0u) return;
    unsigned line = ((unsigned)machine->io_registers[0x0fu] + RASTER_TOP_BORDER) %
                    RASTER_LINES_PER_FRAME;
    unsigned target = line * RASTER_CLOCKS_PER_LINE;
    uint64_t before = 2u * machine->frame_phase;
    uint64_t after = before + 4u;
    bool wraps = after >= (uint64_t)RASTER_FRAME_NUMERATOR * 2u;
    if (wraps) machine->scanline_irq_pending = false;
    if ((target == 0u && wraps) || (before < target && after >= target)) {
        machine->scanline_irq_pending = true;
        machine->scanline_irq_vector = machine->io_registers[0x0du];
    }
}

/* Sound follows the pinned MAME Astrocade model. Registers are indexed from
   port 0x10: master, tones A to C, vibrato, tone C volume with the noise
   controls, tone A and B volumes, and noise volume with the noise mask. */
static void noise_clock_tstate(ballercade_machine *machine) {
    if (++machine->noise_clock < 64u) return;
    machine->noise_clock = 0;
    unsigned state = machine->noise_state;
    unsigned feedback = ~((state >> 14u) ^ (state >> 13u)) & 1u;
    machine->noise_state = (uint16_t)((state << 1u) | feedback);
    machine->vibrato_clock++;
}

static uint8_t master_modulation(const ballercade_machine *machine) {
    const uint8_t *sound = &machine->io_registers[0x10u];
    if ((sound[5] & 0x10u) != 0u) {
        /* Noise modulation: noise bits 14..7, bit-reversed, under a mask. */
        unsigned window = (unsigned)(machine->noise_state >> 7u) & 0xffu;
        unsigned reversed = 0;
        for (unsigned bit = 0; bit < 8u; bit++)
            reversed |= ((window >> bit) & 1u) << (7u - bit);
        return (uint8_t)(reversed & sound[7]);
    }
    /* Vibrato: the depth applies while the selected clock bit is clear. */
    unsigned speed = sound[4] >> 6u;
    if (((machine->vibrato_clock >> speed) & 0x0200u) != 0u) return 0u;
    return (uint8_t)(sound[4] & 0x3fu);
}

static void tone_clock(uint8_t *counter, bool *high, uint8_t reload) {
    *counter = (uint8_t)(*counter + 1u);
    if (*counter != 0u) return;
    *high = !*high;
    *counter = (uint8_t)~reload;
}

static int32_t sound_level(const ballercade_machine *machine) {
    const uint8_t *sound = &machine->io_registers[0x10u];
    int32_t level = 0;
    if (machine->tone_a_high) level += (int32_t)(sound[6] & 0x0fu);
    if (machine->tone_b_high) level += (int32_t)(sound[6] >> 4u);
    if (machine->tone_c_high) level += (int32_t)(sound[5] & 0x0fu);
    if ((sound[5] & 0x20u) != 0u && (machine->noise_state & 0x4000u) != 0u)
        level += (int32_t)(sound[7] >> 4u);
    return level;
}

static void sound_clock_tstate(ballercade_machine *machine, uint64_t timestamp) {
    noise_clock_tstate(machine);
    machine->master_counter = (uint8_t)(machine->master_counter + 1u);
    if (machine->master_counter == 0u) {
        machine->master_counter = (uint8_t)((uint8_t)~machine->io_registers[0x10u] +
                                            master_modulation(machine));
        bool tone_a_was_high = machine->tone_a_high;
        tone_clock(&machine->tone_a_counter, &machine->tone_a_high, machine->io_registers[0x11u]);
        tone_clock(&machine->tone_b_counter, &machine->tone_b_high, machine->io_registers[0x12u]);
        tone_clock(&machine->tone_c_counter, &machine->tone_c_high, machine->io_registers[0x13u]);
        if (machine->tone_a_high != tone_a_was_high) {
            trace_event(machine, timestamp, BALLERCADE_DEVICE_AUDIO,
                        BALLERCADE_TRACE_IO_WRITE, 0x11u, 0, machine->tone_a_high ? 1u : 0u, 0);
        }
    }

    /* Averaging each sample's T-states keeps tones above the output Nyquist
       rate from folding down as loud audible ones. */
    machine->sample_level_sum += (uint32_t)sound_level(machine);
    machine->sample_level_tstates++;
    machine->sample_phase += SAMPLE_RATE_NUMERATOR;
    if (machine->sample_phase >= cpu_clock_hz) {
        machine->sample_phase -= cpu_clock_hz;
        if (machine->active_audio_written < machine->active_audio_capacity &&
            machine->active_audio != NULL) {
            /* Each voice's 0..15 volume code is projected linearly to quarter-scale
               S16, so the four voices together stay in range. */
            uint32_t sample = machine->sample_level_sum * 546u / machine->sample_level_tstates;
            machine->active_audio[machine->active_audio_written++] = (int16_t)sample;
        }
        machine->sample_level_sum = 0;
        machine->sample_level_tstates = 0;
    }
}

static void decode_color(uint8_t color_register, uint8_t rgb[3]) {
    /* Fixed-point RGB offsets (scale 100000) from the pinned MAME Astrocade
       model: R-Y = .75*sin(hue angle), B-Y = 1.15*cos(hue angle),
       G-Y = (-.299*(R-Y) - .114*(B-Y))/.587. Hue steps are 1/32 turn. */
    static const int32_t chroma[32][3] = {
        {     0,      0,       0},
        { 14632, -29358,  112790},
        { 28701, -35253,  106246},
        { 41668, -39794,   95619},
        { 53033, -42806,   81317},
        { 62360, -44172,   63891},
        { 69291, -43842,   44009},
        { 73559, -41826,   22435},
        { 75000, -38203,       0},
        { 73559, -33112,  -22435},
        { 69291, -26748,  -44009},
        { 62360, -19356,  -63891},
        { 53033, -11221,  -81317},
        { 41668,  -2654,  -95619},
        { 28701,   6014, -106246},
        { 14632,  14452, -112790},
        {     0,  22334, -115000},
        {-14632,  29358, -112790},
        {-28701,  35253, -106246},
        {-41668,  39794,  -95619},
        {-53033,  42806,  -81317},
        {-62360,  44172,  -63891},
        {-69291,  43842,  -44009},
        {-73559,  41826,  -22435},
        {-75000,  38203,       0},
        {-73559,  33112,   22435},
        {-69291,  26748,   44009},
        {-62360,  19356,   63891},
        {-53033,  11221,   81317},
        {-41668,   2654,   95619},
        {-28701,  -6014,  106246},
        {-14632, -14452,  112790},
    };
    int32_t intensity = color_register & 0x07u;
    unsigned hue = color_register >> 3u;
    if (hue == 0u) {
        uint8_t gray = (uint8_t)((intensity * 255 + 3) / 7);
        rgb[0] = rgb[1] = rgb[2] = gray;
        return;
    }

    /* Use an exact luminance of 2*intensity/15 before clamping to RGB8. */
    const int32_t scale = 15 * INT32_C(100000);
    for (unsigned channel = 0; channel < 3u; channel++) {
        int32_t level = intensity * INT32_C(200000) + 15 * chroma[hue][channel];
        if (level < 0) level = 0;
        if (level > scale) level = scale;
        rgb[channel] = (uint8_t)(level * 255 / scale);
    }
}

static void render_rgb24(const ballercade_machine *machine, uint8_t *rgb24) {
    uint8_t palette[8][3];
    for (unsigned index = 0; index < 8u; index++) {
        decode_color(machine->palette[index], palette[index]);
    }
    for (unsigned y = 0; y < BALLERCADE_VIDEO_HEIGHT; y++) {
        bool blank = y * 2u >= machine->vertical_blank;
        for (unsigned x = 0; x < BALLERCADE_VIDEO_WIDTH; x++) {
            size_t byte_index = (size_t)y * SCREEN_BYTES_PER_ROW + x / 4u;
            unsigned shift = (3u - (x % 4u)) * 2u;
            uint8_t packed = blank ? machine->background_pixels : machine->screen[byte_index];
            uint8_t pixel = (uint8_t)(((unsigned)packed >> shift) & 0x03u);
            uint8_t register_index = pixel;
            if ((x / 4u) < machine->horizontal_boundary) register_index = (uint8_t)(register_index + 4u);
            size_t offset = ((size_t)y * BALLERCADE_VIDEO_WIDTH + x) * 3u;
            memcpy(rgb24 + offset, palette[register_index], sizeof(palette[register_index]));
        }
    }
}

const char *ballercade_status_string(ballercade_status status) {
    switch (status) {
        case BALLERCADE_OK: return "ok";
        case BALLERCADE_INVALID_ARGUMENT: return "invalid argument";
        case BALLERCADE_UNSUPPORTED_PROFILE: return "unsupported profile";
        case BALLERCADE_UNSUPPORTED_EXTENT: return "unsupported image extent";
        case BALLERCADE_UNLOADED: return "machine has no loaded images";
        case BALLERCADE_INSUFFICIENT_CAPACITY: return "insufficient output or trace capacity";
        case BALLERCADE_WORK_LIMIT: return "requested guest work exceeds the per-call limit";
        case BALLERCADE_COUNTER_OVERFLOW: return "guest-time or frame counter overflow";
        case BALLERCADE_ALLOCATION_FAILURE: return "allocation failed";
        default: return "unknown status";
    }
}

const char *ballercade_profile_id(void) {
    return BALLERCADE_PROFILE_ID;
}

const ballercade_profile_metadata *ballercade_get_profile_metadata(void) {
    return &profile_metadata;
}

ballercade_machine *ballercade_machine_create_with_allocator(
    ballercade_allocate_fn allocate, ballercade_deallocate_fn deallocate,
    void *allocator_context) {
    if (allocate == NULL || deallocate == NULL) return NULL;
    ballercade_machine *machine = allocate(allocator_context, sizeof(*machine));
    if (machine == NULL) return NULL;
    memset(machine, 0, sizeof(*machine));
    machine->deallocate = deallocate;
    machine->allocator_context = allocator_context;
    machine->input.rotary[0] = 128u;
    machine->input.rotary[1] = 128u;
    machine->input.rotary[2] = 128u;
    machine->input.rotary[3] = 128u;
    return machine;
}

void ballercade_machine_destroy_with_allocator(ballercade_machine **owned) {
    if (owned == NULL || *owned == NULL) return;
    ballercade_machine *machine = *owned;
    *owned = NULL;
    machine->deallocate(machine->allocator_context, machine);
}

static void *default_machine_allocate(void *context, size_t bytes) {
    (void)context;
    return malloc(bytes);
}

static void default_machine_deallocate(void *context, void *allocation) {
    (void)context;
    free(allocation);
}

ballercade_machine *ballercade_create(void) {
    return ballercade_machine_create_with_allocator(
        default_machine_allocate, default_machine_deallocate, NULL);
}

void ballercade_destroy(ballercade_machine *machine) {
    ballercade_machine_destroy_with_allocator(&machine);
}

ballercade_status ballercade_load(ballercade_machine *machine,
                                  const char *profile,
                                  ballercade_span firmware,
                                  ballercade_span cart) {
    if (machine == NULL || profile == NULL) return BALLERCADE_INVALID_ARGUMENT;
    if (strcmp(profile, BALLERCADE_PROFILE_ID) != 0) return BALLERCADE_UNSUPPORTED_PROFILE;
    if (firmware.data == NULL || cart.data == NULL) return BALLERCADE_INVALID_ARGUMENT;
    if (firmware.size != BALLERCADE_FIRMWARE_BYTES ||
        (cart.size != BALLERCADE_CART_2K_BYTES &&
         cart.size != BALLERCADE_CART_4K_BYTES && cart.size != BALLERCADE_CART_BYTES))
        return BALLERCADE_UNSUPPORTED_EXTENT;

    memcpy(machine->firmware, firmware.data, BALLERCADE_FIRMWARE_BYTES);
    memcpy(machine->cart, cart.data, cart.size);
    memset(machine->cart + cart.size, 0xff, sizeof(machine->cart) - cart.size);
    machine->loaded = true;
    return ballercade_reset(machine);
}

ballercade_status ballercade_reset(ballercade_machine *machine) {
    if (machine == NULL) return BALLERCADE_INVALID_ARGUMENT;
    if (!machine->loaded) return BALLERCADE_UNLOADED;
    memset(machine->screen, 0, sizeof(machine->screen));
    memset(machine->palette, 0, sizeof(machine->palette));
    memset(machine->io_registers, 0, sizeof(machine->io_registers));
    machine->magic_control = 0;
    machine->magic_low_nibble_next = false;
    machine->magic_shift_data = 0;
    machine->magic_rotate_phase = 0;
    machine->magic_intercept = 0;
    machine->horizontal_boundary = 0;
    machine->background_pixels = 0;
    machine->vertical_blank = BALLERCADE_VIDEO_HEIGHT * 2u;
    memset(&machine->input, 0, sizeof(machine->input));
    for (size_t i = 0; i < 4u; i++) machine->input.rotary[i] = 128u;
    machine->master_counter = 0;
    machine->tone_a_counter = 0;
    machine->tone_a_high = false;
    machine->tone_b_counter = 0;
    machine->tone_b_high = false;
    machine->tone_c_counter = 0;
    machine->tone_c_high = false;
    machine->noise_clock = 0;
    machine->noise_state = 0;
    machine->vibrato_clock = 0;
    machine->frame_phase = 0;
    machine->scanline_irq_pending = false;
    machine->scanline_irq_driven_last_tick = false;
    machine->scanline_irq_vector = 0xffu;
    machine->sample_phase = 0;
    machine->sample_level_sum = 0;
    machine->sample_level_tstates = 0;
    machine->total_tstates = 0;
    machine->complete_frames = 0;
    machine->pins = z80_reset(&machine->cpu);
    return BALLERCADE_OK;
}

ballercade_advance_result ballercade_advance(ballercade_machine *machine,
                                             const ballercade_advance_request *request) {
    ballercade_advance_result result = {0};
    result.status = BALLERCADE_INVALID_ARGUMENT;
    if (machine == NULL || request == NULL) return result;
    result.requested_tstates = request->tstates;
    result.cumulative_tstates = machine->total_tstates;
    result.complete_frames = machine->complete_frames;
    if (!machine->loaded) { result.status = BALLERCADE_UNLOADED; return result; }
    if (request->trace_capacity != 0u && request->trace == NULL) return result;
    if (request->tstates == 0u) {
        result.status = BALLERCADE_OK;
        return result;
    }
    if (request->input == NULL) return result;
    if (request->tstates > BALLERCADE_MAX_ADVANCE_TSTATES) {
        result.status = BALLERCADE_WORK_LIMIT;
        return result;
    }
    uint64_t frame_remaining = (uint64_t)RASTER_FRAME_NUMERATOR - machine->frame_phase;
    uint64_t ticks_to_frame = (frame_remaining + 1u) / 2u;
    uint64_t actual = request->tstates < ticks_to_frame ? request->tstates : ticks_to_frame;
    bool completes_frame = actual == ticks_to_frame;
    if (UINT64_MAX - machine->total_tstates < actual ||
        (completes_frame && machine->complete_frames == UINT64_MAX)) {
        result.status = BALLERCADE_COUNTER_OVERFLOW;
        return result;
    }
    uint64_t sample_numerator = machine->sample_phase + actual * SAMPLE_RATE_NUMERATOR;
    size_t samples = (size_t)(sample_numerator / cpu_clock_hz);
    if (completes_frame && (request->rgb24 == NULL ||
                            request->rgb24_capacity < BALLERCADE_VIDEO_BYTES)) {
        result.status = BALLERCADE_INSUFFICIENT_CAPACITY;
        return result;
    }
    if (samples != 0u && (request->mono_s16 == NULL ||
                          request->mono_s16_capacity < samples)) {
        result.status = BALLERCADE_INSUFFICIENT_CAPACITY;
        return result;
    }

    machine->input = *request->input;
    machine->active_trace = request->trace;
    machine->active_trace_capacity = request->trace_capacity;
    machine->active_trace_written = 0;
    machine->active_trace_truncated = false;
    machine->active_audio = request->mono_s16;
    machine->active_audio_capacity = request->mono_s16_capacity;
    machine->active_audio_written = 0;

    for (uint64_t i = 0; i < actual; i++) {
        uint64_t timestamp = machine->total_tstates + 1u;
        bool driven = machine->scanline_irq_pending;
        machine->pins &= ~Z80_INT;
        if (driven) machine->pins |= Z80_INT;
        machine->pins = z80_tick(&machine->cpu, machine->pins);
        /* The CPU checks, at an instruction boundary, the INT level of the
           tick before it. A pulse-mode request lasts until the first boundary
           that saw it, whether or not interrupts were enabled there. An
           accepted request is cleared by its acknowledge cycle instead. */
        if (driven && machine->scanline_irq_driven_last_tick &&
            (machine->io_registers[0x0eu] & 0x04u) != 0u &&
            z80_opdone(&machine->cpu))
            machine->scanline_irq_pending = false;
        machine->scanline_irq_driven_last_tick = driven;
        service_bus(machine, &machine->pins, timestamp);
        sound_clock_tstate(machine, timestamp);
        scanline_irq_clock(machine);
        machine->frame_phase += 2u;
        machine->total_tstates = timestamp;
        if (machine->frame_phase >= (uint64_t)RASTER_FRAME_NUMERATOR) {
            machine->frame_phase -= (uint64_t)RASTER_FRAME_NUMERATOR;
            machine->complete_frames++;
            render_rgb24(machine, request->rgb24);
            trace_event(machine, timestamp, BALLERCADE_DEVICE_VIDEO,
                        BALLERCADE_TRACE_FRAME, 0, 0,
                        (uint8_t)(machine->complete_frames & 0xffu), 0);
        }
    }

    result.status = BALLERCADE_OK;
    result.actual_tstates = actual;
    result.cumulative_tstates = machine->total_tstates;
    result.complete_frames = machine->complete_frames;
    result.frame_complete = completes_frame;
    result.stop_reason = completes_frame ? BALLERCADE_STOP_FRAME : BALLERCADE_STOP_BUDGET;
    result.audio_samples = machine->active_audio_written;
    result.trace_written = machine->active_trace_written;
    result.trace_truncated = machine->active_trace_truncated;
    machine->active_trace = NULL;
    machine->active_trace_capacity = 0;
    machine->active_audio = NULL;
    machine->active_audio_capacity = 0;
    return result;
}

ballercade_status ballercade_inspect(const ballercade_machine *machine,
                                     uint16_t address,
                                     uint8_t *value) {
    if (machine == NULL || value == NULL) return BALLERCADE_INVALID_ARGUMENT;
    if (!machine->loaded) return BALLERCADE_UNLOADED;
    *value = read_memory(machine, address);
    return BALLERCADE_OK;
}

uint64_t ballercade_total_tstates(const ballercade_machine *machine) {
    return machine == NULL ? 0u : machine->total_tstates;
}

#ifdef BALLERCADE_MACHINE_DEBUG
#include "machine_debug.h"

ballercade_status ballercade_debug_snapshot_read(const ballercade_machine *machine,
                                                 ballercade_debug_snapshot *out) {
    if (machine == NULL || out == NULL) return BALLERCADE_INVALID_ARGUMENT;
    if (!machine->loaded) return BALLERCADE_UNLOADED;
    memcpy(out->screen, machine->screen, sizeof(out->screen));
    memcpy(out->palette, machine->palette, sizeof(out->palette));
    out->port08 = machine->magic_intercept;
    return BALLERCADE_OK;
}
#endif
