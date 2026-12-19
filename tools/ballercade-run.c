#include "ballercade.h"
#include "machine_debug.h"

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

enum { MAX_DUMP_FRAMES = 10000 };

static void usage(FILE *out) {
    fputs("Usage: ballercade-run --firmware FILE --cart FILE --ticks N [--trace]\n"
          "       ballercade-run --firmware FILE --cart FILE --frames N [--dump-state FILE]\n"
          "                      [--dump-magic FILE] [--dump-audio FILE]\n"
          "Provide 8 KiB of firmware and a raw 2 KiB, 4 KiB or 8 KiB cartridge.\n"
          "--frames N runs N complete frames (1 to 10000) and cannot be combined with\n"
          "--ticks or --trace; --dump-state FILE writes one state block per frame.\n"
          "--dump-magic FILE writes one Magic trace summary per frame.\n"
          "--dump-audio FILE writes the 48 kHz mono audio as signed 16-bit little-endian.\n"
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

static uint64_t fnv1a64(const uint8_t *bytes, size_t count) {
    uint64_t hash = UINT64_C(0xcbf29ce484222325);
    for (size_t i = 0; i < count; i++) {
        hash ^= bytes[i];
        hash *= UINT64_C(0x100000001b3);
    }
    return hash;
}

static bool write_hex(FILE *file, const uint8_t *bytes, size_t count) {
    static const char digits[] = "0123456789abcdef";
    char line[2u * BALLERCADE_DEBUG_SCREEN_BYTES + 1u];
    for (size_t i = 0; i < count; i++) {
        line[2u * i] = digits[bytes[i] >> 4u];
        line[2u * i + 1u] = digits[bytes[i] & 0x0fu];
    }
    line[2u * count] = '\0';
    return fputs(line, file) >= 0;
}

static bool write_block(FILE *file, uint64_t frame, const ballercade_debug_snapshot *snap) {
    if (fprintf(file, "frame=%" PRIu64 "\nscreen=", frame) < 0) return false;
    if (!write_hex(file, snap->screen, sizeof(snap->screen))) return false;
    if (fprintf(file, "\nscreen_fnv1a64=%016" PRIx64 "\npalette=",
                fnv1a64(snap->screen, sizeof(snap->screen))) < 0) return false;
    if (!write_hex(file, snap->palette, sizeof(snap->palette))) return false;
    return fprintf(file, "\nport08=%02x\n", (unsigned)snap->port08) >= 0;
}

static bool write_magic_frame(FILE *out, uint64_t frame, const ballercade_trace_event *events,
                              size_t count, unsigned *control) {
    unsigned controls = 0, rotates = 0, writes = 0, modes = 0;
    for (size_t i = 0; i < count; i++) {
        const ballercade_trace_event *event = &events[i];
        if (event->device == BALLERCADE_DEVICE_CPU &&
            event->kind == BALLERCADE_TRACE_IO_WRITE && event->address == 0x0cu) {
            *control = event->value;
            controls++;
            if ((*control & 4u) != 0u) rotates++;
        } else if (event->kind == BALLERCADE_TRACE_MEMORY_WRITE && event->address < 0x1000u) {
            writes++;
            if ((*control & 4u) != 0u) modes |= 4u;
            else if ((*control & 3u) != 0u) modes |= 1u;
            if ((*control & 0x40u) != 0u) modes |= 2u;
        }
    }
    return fprintf(out, "%" PRIu64 " %u %u %u %u\n",
                   frame, controls, rotates, writes, modes) >= 0;
}

static int run_frames(ballercade_machine *machine, uint64_t frames, const char *dump_path,
                      const char *magic_path, const char *audio_path) {
    uint8_t video[BALLERCADE_VIDEO_BYTES];
    int16_t audio[800];
    ballercade_input neutral = {{0}, {128, 128, 128, 128}, 0};
    FILE *dump = NULL;
    FILE *magic = NULL;
    FILE *pcm = NULL;
    bool created_magic = false;
    bool created_pcm = false;
    ballercade_trace_event *trace = NULL;
    const size_t trace_capacity = 4u * BALLERCADE_MAX_ADVANCE_TSTATES;
    unsigned control = 0;
    if (dump_path != NULL) {
        dump = fopen(dump_path, "wb");
        if (dump == NULL) {
            fprintf(stderr, "ballercade-run: cannot create dump file\n");
            return 1;
        }
        if (fputs("format=ballercade-state-dump-1\n", dump) < 0) goto write_failed;
    }
    if (magic_path != NULL) {
        trace = malloc(trace_capacity * sizeof(*trace));
        if (trace == NULL) goto write_failed;
        magic = fopen(magic_path, "wb");
        if (magic == NULL) goto write_failed;
        created_magic = true;
        if (fputs("frame control_writes rotate_bit_writes magic_writes modes\n", magic) < 0) {
            goto write_failed;
        }
    }
    if (audio_path != NULL) {
        pcm = fopen(audio_path, "wb");
        if (pcm == NULL) goto write_failed;
        created_pcm = true;
    }
    uint64_t cumulative = 0;
    uint64_t complete = 0;
    for (uint64_t n = 1; n <= frames; n++) {
        ballercade_advance_request request = {
            .tstates = BALLERCADE_MAX_ADVANCE_TSTATES,
            .input = &neutral,
            .rgb24 = video,
            .rgb24_capacity = sizeof(video),
            .mono_s16 = audio,
            .mono_s16_capacity = sizeof(audio) / sizeof(audio[0]),
            .trace = trace,
            .trace_capacity = trace != NULL ? trace_capacity : 0u
        };
        ballercade_advance_result result = ballercade_advance(machine, &request);
        if (result.status != BALLERCADE_OK || !result.frame_complete) {
            fprintf(stderr, "ballercade-run: frame %" PRIu64 " did not complete: %s\n", n,
                    ballercade_status_string(result.status));
            goto failed;
        }
        cumulative = result.cumulative_tstates;
        complete = result.complete_frames;
        for (size_t i = 0; pcm != NULL && i < result.audio_samples; i++) {
            uint16_t sample = (uint16_t)audio[i];
            if (fputc(sample & 0xff, pcm) == EOF || fputc(sample >> 8, pcm) == EOF) {
                goto write_failed;
            }
        }
        if (dump != NULL) {
            ballercade_debug_snapshot snap;
            if (ballercade_debug_snapshot_read(machine, &snap) != BALLERCADE_OK) {
                fprintf(stderr, "ballercade-run: snapshot refused at frame %" PRIu64 "\n", n);
                goto failed;
            }
            if (!write_block(dump, complete, &snap)) goto write_failed;
        }
        if (magic != NULL) {
            if (result.trace_truncated) {
                fprintf(stderr, "ballercade-run: Magic trace truncated at frame %" PRIu64 "\n", n);
                goto failed;
            }
            if (!write_magic_frame(magic, complete, trace, result.trace_written, &control)) {
                goto write_failed;
            }
        }
    }
    if (dump != NULL && fclose(dump) != 0) {
        dump = NULL;
        goto write_failed;
    }
    dump = NULL;
    if (magic != NULL && fclose(magic) != 0) {
        magic = NULL;
        goto write_failed;
    }
    magic = NULL;
    if (pcm != NULL && fclose(pcm) != 0) {
        pcm = NULL;
        goto write_failed;
    }
    pcm = NULL;
    free(trace);
    printf("frames=%" PRIu64 " cumulative_tstates=%" PRIu64 " complete_frames=%" PRIu64 "\n",
           frames, cumulative, complete);
    return 0;
write_failed:
    fprintf(stderr, "ballercade-run: writing the capture failed\n");
failed:
    if (dump != NULL) fclose(dump);
    if (magic != NULL) fclose(magic);
    if (pcm != NULL) fclose(pcm);
    free(trace);
    if (dump_path != NULL) remove(dump_path);
    if (created_magic) remove(magic_path);
    if (created_pcm) remove(audio_path);
    return 1;
}

int main(int argc, char **argv) {
    const char *firmware_path = NULL;
    const char *cart_path = NULL;
    const char *ticks_text = NULL;
    const char *frames_text = NULL;
    const char *dump_path = NULL;
    const char *magic_path = NULL;
    const char *audio_path = NULL;
    bool trace_enabled = false;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--help") == 0) { usage(stdout); return 0; }
        if (strcmp(argv[i], "--firmware") == 0 && i + 1 < argc) firmware_path = argv[++i];
        else if (strcmp(argv[i], "--cart") == 0 && i + 1 < argc) cart_path = argv[++i];
        else if (strcmp(argv[i], "--ticks") == 0 && i + 1 < argc) ticks_text = argv[++i];
        else if (strcmp(argv[i], "--frames") == 0 && i + 1 < argc) frames_text = argv[++i];
        else if (strcmp(argv[i], "--dump-state") == 0 && i + 1 < argc) dump_path = argv[++i];
        else if (strcmp(argv[i], "--dump-magic") == 0 && i + 1 < argc) magic_path = argv[++i];
        else if (strcmp(argv[i], "--dump-audio") == 0 && i + 1 < argc) audio_path = argv[++i];
        else if (strcmp(argv[i], "--trace") == 0) trace_enabled = true;
        else { usage(stderr); return 1; }
    }
    uint64_t ticks = 0;
    uint64_t frames = 0;
    if (frames_text != NULL) {
        if (ticks_text != NULL || trace_enabled) {
            fputs("ballercade-run: --frames cannot be combined with --ticks or --trace\n", stderr);
            return 1;
        }
        if (!parse_ticks(frames_text, &frames) || frames < 1u || frames > MAX_DUMP_FRAMES) {
            fputs("ballercade-run: --frames must be from 1 to 10000\n", stderr);
            return 1;
        }
        if (firmware_path == NULL || cart_path == NULL) {
            fputs("ballercade-run: provide firmware, cart and a frame count\n", stderr);
            return 1;
        }
        if (dump_path != NULL && magic_path != NULL && strcmp(dump_path, magic_path) == 0) {
            fputs("ballercade-run: capture paths must differ\n", stderr);
            return 1;
        }
        if (audio_path != NULL &&
            ((dump_path != NULL && strcmp(audio_path, dump_path) == 0) ||
             (magic_path != NULL && strcmp(audio_path, magic_path) == 0))) {
            fputs("ballercade-run: capture paths must differ\n", stderr);
            return 1;
        }
    } else if (dump_path != NULL || magic_path != NULL || audio_path != NULL) {
        fputs("ballercade-run: capture options require --frames\n", stderr);
        return 1;
    } else if (firmware_path == NULL || cart_path == NULL || !parse_ticks(ticks_text, &ticks)) {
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

    if (frames_text != NULL) {
        int code = run_frames(machine, frames, dump_path, magic_path, audio_path);
        ballercade_destroy(machine);
        return code;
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
