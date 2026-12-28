/* Independent native reference for the web module. It drives the machine through
   include/ballercade.h only, with its own container split, script parser and
   input mapping, so it shares no code with the web adapter and can disagree
   with it.

   usage: ballercade_web_reference CONTAINER SCRIPT|- FRAMES VIDEO AUDIO

   VIDEO receives one RGBA picture per frame and AUDIO the signed 16-bit
   little-endian mono samples. */
#include "ballercade.h"

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    CONTAINER_HEADER = 16,
    CONTAINER_CAPACITY = CONTAINER_HEADER + 8192 + 8192,
    FRAME_CAPACITY = 100000,
    SAMPLE_CAPACITY = 800,
    LINE_CAPACITY = 256
};

static void die(const char *message) {
    fprintf(stderr, "ballercade_web_reference: %s\n", message);
    exit(1);
}

static uint32_t le32(const uint8_t *bytes) {
    return (uint32_t)bytes[0] | (uint32_t)bytes[1] << 8 |
           (uint32_t)bytes[2] << 16 | (uint32_t)bytes[3] << 24;
}

/* Reads one unsigned number that starts with a digit; 0x selects hexadecimal. */
static unsigned long read_number(const char **cursor) {
    const char *text = *cursor;
    char *end = NULL;
    int base = 10;
    unsigned long value;
    if (text[0] < '0' || text[0] > '9') die("the input script needs a number");
    if (text[0] == '0' && (text[1] == 'x' || text[1] == 'X')) base = 16;
    errno = 0;
    value = strtoul(text, &end, base);
    if (errno != 0 || end == text) die("the input script has a bad number");
    *cursor = end;
    return value;
}

/* Lines are "FRAME mask" or "FIRST-LAST mask"; "#" starts a comment and
   overlapping lines combine. Frames that are not listed hold nothing. */
static void read_script(const char *path, uint32_t *held, unsigned long frames) {
    char line[LINE_CAPACITY];
    FILE *file = fopen(path, "rb");
    if (file == NULL) die("cannot open the input script");
    while (fgets(line, sizeof(line), file) != NULL) {
        const char *cursor;
        unsigned long first, last, mask;
        char *comment;
        if (strchr(line, '\n') == NULL && !feof(file)) die("an input script line is too long");
        comment = strchr(line, '#');
        if (comment != NULL) *comment = '\0';
        cursor = line + strspn(line, " \t\r\n");
        if (*cursor == '\0') continue;
        first = read_number(&cursor);
        last = first;
        if (*cursor == '-') {
            cursor++;
            last = read_number(&cursor);
        }
        if (*cursor != ' ' && *cursor != '\t') die("the input script needs a mask after its frames");
        cursor += strspn(cursor, " \t");
        mask = read_number(&cursor);
        if (cursor[strspn(cursor, " \t\r\n")] != '\0') die("the input script has trailing text");
        if (last < first || last >= frames) die("the input script has a bad frame range");
        if (mask > 0xffffffffUL || (mask & 0x80UL) != 0UL) die("the input script uses a reserved bit");
        for (unsigned long frame = first; frame <= last; frame++) held[frame] |= (uint32_t)mask;
    }
    if (ferror(file) != 0 || fclose(file) != 0) die("cannot read the input script");
}

static void write_bytes(FILE *file, const uint8_t *bytes, size_t size) {
    if (fwrite(bytes, 1, size, file) != size) die("cannot write an output file");
}

int main(int argc, char **argv) {
    static uint8_t container[CONTAINER_CAPACITY + 1];
    static uint8_t rgb[BALLERCADE_VIDEO_BYTES];
    static uint8_t rgba[BALLERCADE_VIDEO_WIDTH * BALLERCADE_VIDEO_HEIGHT * 4u];
    int16_t samples[SAMPLE_CAPACITY];
    uint8_t sample_bytes[SAMPLE_CAPACITY * 2];
    uint32_t *held;
    FILE *input_file, *video_file, *audio_file;
    ballercade_machine *machine;
    ballercade_span firmware, cart;
    size_t size;
    uint32_t firmware_bytes, cart_bytes;
    unsigned long frames;
    const char *frame_text;
    uint8_t knob = 128u;

    if (argc != 6) {
        fprintf(stderr, "usage: ballercade_web_reference CONTAINER SCRIPT|- FRAMES VIDEO AUDIO\n");
        return 2;
    }
    frame_text = argv[3];
    frames = read_number(&frame_text);
    if (*frame_text != '\0' || frames == 0UL || frames > FRAME_CAPACITY) die("bad frame count");

    input_file = fopen(argv[1], "rb");
    if (input_file == NULL) die("cannot open the container");
    size = fread(container, 1, sizeof(container), input_file);
    if (ferror(input_file) != 0 || fclose(input_file) != 0) die("cannot read the container");
    if (size < CONTAINER_HEADER || size > CONTAINER_CAPACITY) die("the container has a bad size");
    firmware_bytes = le32(container + 8);
    cart_bytes = le32(container + 12);
    if (firmware_bytes > size - CONTAINER_HEADER ||
        cart_bytes > size - CONTAINER_HEADER - firmware_bytes)
        die("the container lengths exceed the file");
    firmware.data = container + CONTAINER_HEADER;
    firmware.size = firmware_bytes;
    cart.data = container + CONTAINER_HEADER + firmware_bytes;
    cart.size = cart_bytes;

    held = calloc(frames, sizeof(*held));
    if (held == NULL) die("out of memory");
    if (strcmp(argv[2], "-") != 0) read_script(argv[2], held, frames);

    machine = ballercade_create();
    if (machine == NULL) die("cannot create the machine");
    if (ballercade_load(machine, BALLERCADE_PROFILE_ID, firmware, cart) != BALLERCADE_OK)
        die("the machine refused the content");
    video_file = fopen(argv[4], "wb");
    audio_file = fopen(argv[5], "wb");
    if (video_file == NULL || audio_file == NULL) die("cannot create an output file");

    for (unsigned long frame = 0; frame < frames; frame++) {
        const uint32_t mask = held[frame];
        ballercade_input input = {0};
        ballercade_advance_request request = {0};
        ballercade_advance_result result;

        /* Bits 0-4 are port 0; bit 5 turns the knob down by 2, then bit 6 up
           by 2, within 0..255; bits 8-31 are the keypad. */
        if ((mask & 0x20u) != 0u) knob = (uint8_t)(knob < 2u ? 0u : knob - 2u);
        if ((mask & 0x40u) != 0u) knob = (uint8_t)(knob > 253u ? 255u : knob + 2u);
        input.ports[0] = (uint8_t)(mask & 0x1fu);
        input.rotary[0] = knob;
        input.rotary[1] = 128u;
        input.rotary[2] = 128u;
        input.rotary[3] = 128u;
        input.keypad = mask >> 8;

        request.tstates = BALLERCADE_MAX_ADVANCE_TSTATES;
        request.input = &input;
        request.rgb24 = rgb;
        request.rgb24_capacity = sizeof(rgb);
        request.mono_s16 = samples;
        request.mono_s16_capacity = SAMPLE_CAPACITY;
        result = ballercade_advance(machine, &request);
        if (result.status != BALLERCADE_OK || !result.frame_complete ||
            result.audio_samples > SAMPLE_CAPACITY)
            die("the machine did not complete a frame");

        for (size_t pixel = 0; pixel < BALLERCADE_VIDEO_WIDTH * BALLERCADE_VIDEO_HEIGHT; pixel++) {
            memcpy(rgba + pixel * 4u, rgb + pixel * 3u, 3u);
            rgba[pixel * 4u + 3u] = 0xffu;
        }
        for (size_t index = 0; index < result.audio_samples; index++) {
            const uint16_t value = (uint16_t)samples[index];
            sample_bytes[index * 2u] = (uint8_t)(value & 0xffu);
            sample_bytes[index * 2u + 1u] = (uint8_t)(value >> 8);
        }
        write_bytes(video_file, rgba, sizeof(rgba));
        write_bytes(audio_file, sample_bytes, result.audio_samples * 2u);
    }

    if (fclose(video_file) != 0 || fclose(audio_file) != 0) die("cannot complete an output file");
    ballercade_destroy(machine);
    free(held);
    return 0;
}
