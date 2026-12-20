#ifndef BALLERCADE_H
#define BALLERCADE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define BALLERCADE_PROFILE_ID "ballercade-astrocade-home-v1"
#define BALLERCADE_FIRMWARE_BYTES 8192u
#define BALLERCADE_CART_2K_BYTES 2048u
#define BALLERCADE_CART_4K_BYTES 4096u
#define BALLERCADE_CART_BYTES 8192u
#define BALLERCADE_VIDEO_WIDTH 160u
#define BALLERCADE_VIDEO_HEIGHT 102u
#define BALLERCADE_VIDEO_STRIDE (BALLERCADE_VIDEO_WIDTH * 3u)
#define BALLERCADE_VIDEO_BYTES (BALLERCADE_VIDEO_STRIDE * BALLERCADE_VIDEO_HEIGHT)
#define BALLERCADE_AUDIO_RATE 48000u
#define BALLERCADE_MAX_ADVANCE_TSTATES 29803u
#define BALLERCADE_CPU_CLOCK_NUMERATOR 14318181u
#define BALLERCADE_CPU_CLOCK_DENOMINATOR 8u

typedef struct ballercade_machine ballercade_machine;

typedef enum ballercade_status {
    BALLERCADE_OK = 0,
    BALLERCADE_INVALID_ARGUMENT,
    BALLERCADE_UNSUPPORTED_PROFILE,
    BALLERCADE_UNSUPPORTED_EXTENT,
    BALLERCADE_UNLOADED,
    BALLERCADE_INSUFFICIENT_CAPACITY,
    BALLERCADE_WORK_LIMIT,
    BALLERCADE_COUNTER_OVERFLOW,
    BALLERCADE_ALLOCATION_FAILURE
} ballercade_status;

typedef enum ballercade_stop_reason {
    BALLERCADE_STOP_NONE = 0,
    BALLERCADE_STOP_BUDGET,
    BALLERCADE_STOP_FRAME
} ballercade_stop_reason;

typedef struct ballercade_span {
    const uint8_t *data;
    size_t size;
} ballercade_span;

typedef struct ballercade_profile_metadata {
    const char *id;
    const char *name;
    uint32_t firmware_bytes;
    uint32_t cart_bytes; /* Cartridge ROM window size in bytes. */
    uint32_t video_width;
    uint32_t video_height;
    uint32_t audio_rate;
    uint32_t cpu_clock_numerator;
    uint32_t cpu_clock_denominator;
} ballercade_profile_metadata;

typedef struct ballercade_input {
    uint8_t ports[4];
    uint8_t rotary[4];
    uint32_t keypad;
} ballercade_input;

enum {
    BALLERCADE_PLAYER_UP = 0x01,
    BALLERCADE_PLAYER_DOWN = 0x02,
    BALLERCADE_PLAYER_LEFT = 0x04,
    BALLERCADE_PLAYER_RIGHT = 0x08,
    BALLERCADE_PLAYER_TRIGGER = 0x10
};

typedef enum ballercade_trace_device {
    BALLERCADE_DEVICE_CPU = 1,
    BALLERCADE_DEVICE_MAGIC = 2,
    BALLERCADE_DEVICE_VIDEO = 3,
    BALLERCADE_DEVICE_AUDIO = 4
} ballercade_trace_device;

typedef enum ballercade_trace_kind {
    BALLERCADE_TRACE_FETCH = 1,
    BALLERCADE_TRACE_MEMORY_READ,
    BALLERCADE_TRACE_MEMORY_WRITE,
    BALLERCADE_TRACE_IO_READ,
    BALLERCADE_TRACE_IO_WRITE,
    BALLERCADE_TRACE_MAGIC_WRITE,
    BALLERCADE_TRACE_FRAME,
    BALLERCADE_TRACE_INTERRUPT_ACK /* value is the supplied vector byte */
} ballercade_trace_kind;

typedef struct ballercade_trace_event {
    uint64_t guest_tstates;
    uint16_t address;
    uint16_t destination;
    uint16_t cpu_pc;
    uint8_t device;
    uint8_t kind;
    uint8_t value;
    uint8_t previous;
} ballercade_trace_event;

typedef struct ballercade_advance_request {
    uint64_t tstates;
    const ballercade_input *input;
    uint8_t *rgb24;
    size_t rgb24_capacity;
    int16_t *mono_s16;
    size_t mono_s16_capacity;
    ballercade_trace_event *trace;
    size_t trace_capacity;
} ballercade_advance_request;

typedef struct ballercade_advance_result {
    ballercade_status status;
    ballercade_stop_reason stop_reason;
    uint64_t requested_tstates;
    uint64_t actual_tstates;
    uint64_t cumulative_tstates;
    uint64_t complete_frames;
    bool frame_complete;
    size_t audio_samples;
    size_t trace_written;
    bool trace_truncated;
} ballercade_advance_result;

const char *ballercade_status_string(ballercade_status status);
const char *ballercade_profile_id(void);
const ballercade_profile_metadata *ballercade_get_profile_metadata(void);
ballercade_machine *ballercade_create(void);
void ballercade_destroy(ballercade_machine *machine);
ballercade_status ballercade_load(ballercade_machine *machine,
                                  const char *profile,
                                  ballercade_span firmware,
                                  ballercade_span cart);
ballercade_status ballercade_reset(ballercade_machine *machine);
ballercade_advance_result ballercade_advance(ballercade_machine *machine,
                                             const ballercade_advance_request *request);
ballercade_status ballercade_inspect(const ballercade_machine *machine,
                                     uint16_t address,
                                     uint8_t *value);
uint64_t ballercade_total_tstates(const ballercade_machine *machine);

#ifdef __cplusplus
}
#endif

#endif
