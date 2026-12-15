#include "ballercade.h"

#include <errno.h>
#include <inttypes.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static size_t read_image(const char *path, uint8_t *buffer, size_t capacity) {
    FILE *file = fopen(path, "rb");
    if (file == NULL) return 0u;
    size_t count = fread(buffer, 1, capacity, file);
    int extra = fgetc(file);
    bool ok = extra == EOF && ferror(file) == 0;
    fclose(file);
    return ok ? count : 0u;
}

static bool parse_ticks(const char *text, uint64_t *ticks) {
    if (text == NULL || *text == '\0' || *text == '-') return false;
    errno = 0;
    char *end = NULL;
    unsigned long long value = strtoull(text, &end, 10);
    if (errno != 0 || end == text || *end != '\0') return false;
    *ticks = (uint64_t)value;
    return true;
}

static void usage(FILE *out) {
    fputs("Usage: ballercade-run --firmware FILE --cart FILE --ticks N [--trace]\n"
          "Provide 8 KiB of firmware and a raw 4 KiB or 8 KiB cartridge.\n"
          "A completed frame exits 0; a valid budget reached before a frame exits 2;\n"
          "unavailable inputs, invalid requests and other failures exit 1.\n", out);
}

static const char *device_name(uint8_t device) {
    switch (device) {
        case BALLERCADE_DEVICE_CPU: return "cpu";
        case BALLERCADE_DEVICE_MAGIC: return "magic";
        case BALLERCADE_DEVICE_VIDEO: return "video";
        case BALLERCADE_DEVICE_AUDIO: return "audio";
        default: return "unknown";
    }
}

static const char *kind_name(uint8_t kind) {
    switch (kind) {
        case BALLERCADE_TRACE_FETCH: return "fetch";
        case BALLERCADE_TRACE_MEMORY_READ: return "memory-read";
        case BALLERCADE_TRACE_MEMORY_WRITE: return "memory-write";
        case BALLERCADE_TRACE_IO_READ: return "io-read";
        case BALLERCADE_TRACE_IO_WRITE: return "io-write";
        case BALLERCADE_TRACE_MAGIC_WRITE: return "magic-write";
        case BALLERCADE_TRACE_FRAME: return "frame";
        case BALLERCADE_TRACE_INTERRUPT_ACK: return "interrupt-ack";
        default: return "unknown";
    }
}

int main(int argc, char **argv) {
    const char *firmware_path = NULL;
    const char *cart_path = NULL;
    const char *ticks_text = NULL;
    bool trace_enabled = false;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--help") == 0) { usage(stdout); return 0; }
        if (strcmp(argv[i], "--firmware") == 0 && i + 1 < argc) firmware_path = argv[++i];
        else if (strcmp(argv[i], "--cart") == 0 && i + 1 < argc) cart_path = argv[++i];
        else if (strcmp(argv[i], "--ticks") == 0 && i + 1 < argc) ticks_text = argv[++i];
        else if (strcmp(argv[i], "--trace") == 0) trace_enabled = true;
        else { usage(stderr); return 1; }
    }
    uint64_t ticks = 0;
    if (firmware_path == NULL || cart_path == NULL || !parse_ticks(ticks_text, &ticks)) {
        fputs("ballercade-run: provide firmware, cart and a nonnegative guest tick budget\n", stderr);
        return 1;
    }

    uint8_t firmware[BALLERCADE_FIRMWARE_BYTES];
    uint8_t cart[BALLERCADE_CART_BYTES];
    size_t firmware_size = read_image(firmware_path, firmware, sizeof(firmware));
    size_t cart_size = firmware_size == sizeof(firmware)
        ? read_image(cart_path, cart, sizeof(cart)) : 0u;
    if (cart_size == 0u) {
        fputs("ballercade-run: fixture input is unavailable or has an unsupported extent\n", stderr);
        return 1;
    }

    ballercade_machine *machine = ballercade_create();
    if (machine == NULL) {
        fputs("ballercade-run: cannot create machine\n", stderr);
        return 1;
    }
    ballercade_span firmware_span = {firmware, sizeof(firmware)};
    ballercade_span cart_span = {cart, cart_size};
    ballercade_status status = ballercade_load(machine, BALLERCADE_PROFILE_ID,
                                               firmware_span, cart_span);
    if (status != BALLERCADE_OK) {
        fprintf(stderr, "ballercade-run: load refused: %s\n", ballercade_status_string(status));
        ballercade_destroy(machine);
        return 1;
    }

    uint8_t video[BALLERCADE_VIDEO_BYTES];
    int16_t audio[800];
    ballercade_trace_event trace[64];
    ballercade_input neutral = {{0}, {128, 128, 128, 128}, 0};
    ballercade_advance_request request = {
        .tstates = ticks,
        .input = &neutral,
        .rgb24 = video,
        .rgb24_capacity = sizeof(video),
        .mono_s16 = audio,
        .mono_s16_capacity = sizeof(audio) / sizeof(audio[0]),
        .trace = trace_enabled ? trace : NULL,
        .trace_capacity = trace_enabled ? sizeof(trace) / sizeof(trace[0]) : 0u
    };
    ballercade_advance_result result = ballercade_advance(machine, &request);
    if (result.status != BALLERCADE_OK) {
        fprintf(stderr, "ballercade-run: advance refused: %s\n", ballercade_status_string(result.status));
        ballercade_destroy(machine);
        return 1;
    }
    const char *stop = result.stop_reason == BALLERCADE_STOP_FRAME ? "frame" : "budget";
    printf("stop=%s actual_tstates=%" PRIu64 " cumulative_tstates=%" PRIu64
           " complete_frames=%" PRIu64 " audio_samples=%zu\n",
           stop, result.actual_tstates, result.cumulative_tstates,
           result.complete_frames, result.audio_samples);
    if (trace_enabled) {
        for (size_t i = 0; i < result.trace_written; i++) {
            const ballercade_trace_event *event = &trace[i];
            printf("event t=%" PRIu64 " device=%s kind=%s address=0x%04x"
                   " destination=0x%04x value=0x%02x previous=0x%02x cpu_pc=0x%04x\n",
                   event->guest_tstates, device_name(event->device), kind_name(event->kind),
                   (unsigned)event->address, (unsigned)event->destination,
                   (unsigned)event->value, (unsigned)event->previous,
                   (unsigned)event->cpu_pc);
        }
        printf("trace_written=%zu trace_truncated=%s\n", result.trace_written,
               result.trace_truncated ? "yes" : "no");
    }
    ballercade_destroy(machine);
    return result.frame_complete ? 0 : 2;
}
