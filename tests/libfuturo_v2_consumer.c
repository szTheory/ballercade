#include <libfuturo/libfuturo.h>

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "input_witness_cart.h"

enum {
  FIXTURE_BYTES = 8192,
  ENVELOPE_HEADER_BYTES = 20,
  ENVELOPE_BYTES = 16404,
  VIDEO_WIDTH = 160,
  VIDEO_HEIGHT = 102,
  VIDEO_STRIDE = 480,
  VIDEO_BYTES = VIDEO_WIDTH * VIDEO_HEIGHT * 3,
  MAX_AUDIO_SAMPLES = 800
};

#define BALLERCADE_PROFILE_ID_V1 "ballercade-astrocade-home-v1"
#define BALLERCADE_PROFILE_ID_V2 "ballercade-astrocade-home-v2"
#define BALLERCADE_CONFIGURATION_ID "ballercade-home-default"

_Static_assert(sizeof(lf_input) == 32, "v2 lf_input is 32 bytes");
_Static_assert(sizeof(lf_input_value) == 24, "v2 lf_input_value is 24 bytes");
_Static_assert(sizeof(lf_input_device) == 32, "v2 lf_input_device is 32 bytes");

static size_t assertion_count;
static size_t failed_assertions;

static void check(int condition, const char *description) {
  assertion_count++;
  if (condition) {
    (void)printf("ok %zu - %s\n", assertion_count, description);
  } else {
    failed_assertions++;
    (void)printf("not ok %zu - %s\n", assertion_count, description);
  }
}

static int read_exact_file(const char *path, uint8_t *destination,
                           size_t expected_bytes) {
  FILE *file = fopen(path, "rb");
  int valid = 0;
  size_t count = 0U;
  if (file == NULL) return 0;
  count = fread(destination, 1U, expected_bytes, file);
  if (count == expected_bytes && fgetc(file) == EOF && ferror(file) == 0) {
    valid = 1;
  }
  if (fclose(file) != 0) valid = 0;
  return valid;
}

static void write_u32_le(uint8_t *destination, uint32_t value) {
  destination[0] = (uint8_t)value;
  destination[1] = (uint8_t)(value >> 8U);
  destination[2] = (uint8_t)(value >> 16U);
  destination[3] = (uint8_t)(value >> 24U);
}

static void make_envelope(uint8_t *envelope, const uint8_t *boot,
                          const uint8_t *cart, size_t cart_bytes) {
  memcpy(envelope, "BCF1FW00", 8U);
  write_u32_le(envelope + 8U, (uint32_t)FIXTURE_BYTES);
  memcpy(envelope + 12U, "CA00", 4U);
  write_u32_le(envelope + 16U, (uint32_t)cart_bytes);
  memcpy(envelope + ENVELOPE_HEADER_BYTES, boot, FIXTURE_BYTES);
  memcpy(envelope + ENVELOPE_HEADER_BYTES + FIXTURE_BYTES, cart, cart_bytes);
}

static uint8_t rgb_component(uint8_t color_register) {
  return (uint8_t)(((uint16_t)(color_register & 7U) * 255U + 3U) / 7U);
}

/* Decode one screen byte from four RGB24 pixels under the witness palette.
   Returns -1 when a pixel does not match any palette entry. */
static int decode_screen_byte(const uint8_t *video, size_t offset) {
  static const uint8_t palette[4] = {0U, 2U, 4U, 7U};
  unsigned value = 0U;
  for (unsigned pixel = 0U; pixel < 4U; ++pixel) {
    const uint8_t *rgb = video + (offset * 4U + pixel) * 3U;
    int matched = -1;
    for (unsigned index = 0U; index < 4U; ++index) {
      const uint8_t component = rgb_component(palette[index]);
      if (rgb[0] == component && rgb[1] == component &&
          rgb[2] == component) {
        matched = (int)index;
        break;
      }
    }
    if (matched < 0) return -1;
    value |= (unsigned)matched << ((3U - pixel) * 2U);
  }
  return (int)value;
}

static lf_status advance_one(lf_instance *instance, uint8_t *video,
                             int16_t *audio, lf_run_result *result) {
  lf_run_request request = {
      .struct_size = sizeof(request),
      .work_units = 1U,
      .video_data = video,
      .video_capacity_bytes = VIDEO_BYTES,
      .video_stride_bytes = VIDEO_STRIDE,
      .audio_data = audio,
      .audio_capacity_samples = MAX_AUDIO_SAMPLES,
  };
  result->struct_size = sizeof(*result);
  return lf_advance(instance, &request, result);
}

static int check_profile(void) {
  lf_profile v2 = {.struct_size = sizeof(v2)};
  lf_profile v1 = {.struct_size = sizeof(v1)};
  lf_status status = lf_get_profile(BALLERCADE_PROFILE_ID_V2, NULL, &v2);
  check(status == LF_OK, "query the v2 profile");
  check(v2.profile_id != NULL &&
            strcmp(v2.profile_id, BALLERCADE_PROFILE_ID_V2) == 0 &&
            v2.effective_configuration_id != NULL &&
            strcmp(v2.effective_configuration_id,
                   BALLERCADE_CONFIGURATION_ID) == 0,
        "report the v2 profile and configuration ids");
  check(v2.api_revision == 2U && v2.behavior_revision == 6U &&
            v2.input_mask == 3U && v2.max_work_units == 1U &&
            v2.max_guest_units == 8U && v2.max_overshoot_units == 0U &&
            v2.atomic_quantum_units == 1U,
        "report exact v2 revisions, input and work bounds");
  check(v2.time_unit == LF_TIME_FRAME &&
            v2.input_sampling == LF_INPUT_AT_ADVANCE_START &&
            v2.frame_rate_numerator == 14318181U &&
            v2.frame_rate_denominator == 238420U,
        "report the exact v2 frame cadence and input sampling");
  check(v2.video_format == LF_VIDEO_RGB24 && v2.video_width == VIDEO_WIDTH &&
            v2.video_height == VIDEO_HEIGHT &&
            v2.video_bytes_per_pixel == 3U &&
            v2.min_video_stride_bytes == VIDEO_STRIDE,
        "report the v2 RGB24 video shape and minimum stride");
  check(v2.audio_encoding == LF_AUDIO_S16_NATIVE &&
            v2.audio_layout == LF_AUDIO_INTERLEAVED &&
            v2.audio_rate_numerator == 48000U &&
            v2.audio_rate_denominator == 1U && v2.audio_channels == 1U &&
            v2.max_audio_samples_per_call == MAX_AUDIO_SAMPLES,
        "report the v2 mono S16 rate and scalar capacity");
  check(v2.media_extent_bytes == 0U &&
            v2.max_content_bytes == ENVELOPE_BYTES,
        "report the v2 media extent and content limit");

  status = lf_get_profile(BALLERCADE_PROFILE_ID_V1, NULL, &v1);
  check(status == LF_OK && v1.api_revision == 1U &&
            v1.behavior_revision == 5U && v1.max_guest_units == 8U,
        "keep the v1 profile at revisions 1 and 5");
  return 0;
}

static int check_devices(void) {
  lf_input_device devices[3] = {
      {.struct_size = sizeof(lf_input_device)},
      {.struct_size = sizeof(lf_input_device)},
      {.struct_size = sizeof(lf_input_device)},
  };
  lf_input_device short_devices[2] = {
      {.struct_size = sizeof(lf_input_device)},
      {.struct_size = sizeof(lf_input_device)},
  };
  lf_input_device bad_element[3] = {
      {.struct_size = sizeof(lf_input_device)},
      {.struct_size = sizeof(lf_input_device) - 1U},
      {.struct_size = sizeof(lf_input_device)},
  };
  uint8_t before[sizeof(short_devices)];
  uint8_t before_bad[sizeof(bad_element)];
  size_t required = 99U;
  lf_status status = lf_get_input_devices(BALLERCADE_PROFILE_ID_V2, NULL, NULL,
                                          0U, &required);
  check(status == LF_OK && required == 3U,
        "count three v2 input devices with a capacity of zero");
  status = lf_get_input_devices(BALLERCADE_PROFILE_ID_V2, NULL, devices, 3U,
                                &required);
  check(status == LF_OK && required == 3U, "fill three v2 input devices");
  check(devices[0].device_id == 1U &&
            devices[0].kind == LF_INPUT_DEVICE_DIGITAL_MASK &&
            devices[0].value_count == 4U && devices[0].value_max == 5U &&
            devices[0].neutral == 0U,
        "report the digital-mask topology exactly");
  check(devices[1].device_id == 2U &&
            devices[1].kind == LF_INPUT_DEVICE_ABSOLUTE &&
            devices[1].value_count == 4U && devices[1].value_max == 255U &&
            devices[1].neutral == 128U,
        "report the absolute topology exactly");
  check(devices[2].device_id == 3U &&
            devices[2].kind == LF_INPUT_DEVICE_BITMAP &&
            devices[2].value_count == 1U && devices[2].value_max == 24U &&
            devices[2].neutral == 0U,
        "report the bitmap topology exactly");

  required = 99U;
  status = lf_get_input_devices("unknown-profile", NULL, NULL, 0U, &required);
  check(status == LF_INVALID_ARGUMENT && required == 0U,
        "refuse an unknown profile with a zero count");
  required = 99U;
  status = lf_get_input_devices(BALLERCADE_PROFILE_ID_V2, "wrong-configuration",
                                NULL, 0U, &required);
  check(status == LF_UNSUPPORTED && required == 0U,
        "refuse an unknown configuration with a zero count");
  required = 99U;
  status = lf_get_input_devices(BALLERCADE_PROFILE_ID_V1, NULL, NULL, 0U,
                                &required);
  check(status == LF_UNSUPPORTED && required == 0U,
        "refuse the v1 profile topology");
  status = lf_get_input_devices(BALLERCADE_PROFILE_ID_V2, NULL, NULL, 3U,
                                &required);
  check(status == LF_INVALID_ARGUMENT,
        "refuse a nonzero capacity with a NULL array");

  memset(short_devices, 0x5a, sizeof(short_devices));
  memcpy(before, short_devices, sizeof(before));
  required = 99U;
  status = lf_get_input_devices(BALLERCADE_PROFILE_ID_V2, NULL, short_devices,
                                2U, &required);
  check(status == LF_BUFFER_TOO_SMALL && required == 3U &&
            memcmp(short_devices, before, sizeof(before)) == 0,
        "report a short buffer without writing any element");

  memset(bad_element, 0x5a, sizeof(bad_element));
  bad_element[0].struct_size = sizeof(lf_input_device);
  bad_element[1].struct_size = sizeof(lf_input_device) - 1U;
  bad_element[2].struct_size = sizeof(lf_input_device);
  memcpy(before_bad, bad_element, sizeof(before_bad));
  required = 99U;
  status = lf_get_input_devices(BALLERCADE_PROFILE_ID_V2, NULL, bad_element,
                                3U, &required);
  check(status == LF_INVALID_ARGUMENT &&
            memcmp(bad_element, before_bad, sizeof(before_bad)) == 0,
        "refuse an undersized element without writing any element");
  return 0;
}

static int check_digital_input(const uint8_t *boot, const uint8_t *witness,
                               size_t witness_bytes) {
  static uint8_t envelope[ENVELOPE_BYTES];
  static uint8_t video[VIDEO_BYTES];
  static int16_t audio[MAX_AUDIO_SAMPLES];
  static const uint32_t ports[4] = {0x08U, 0x10U, 0x01U, 0x00U};
  static const uint32_t rotary[4] = {0x80U, 0x81U, 0xFFU, 0x00U};
  const uint32_t keypad = UINT32_C(0x2A5C3F);
  lf_instance *instance = NULL;
  lf_status status = LF_OK;
  lf_input_value values[3] = {
      {
          .struct_size = sizeof(lf_input_value),
          .device_id = 1U,
          .value_count = 4U,
          .values = ports,
      },
      {
          .struct_size = sizeof(lf_input_value),
          .device_id = 2U,
          .value_count = 4U,
          .values = rotary,
      },
      {
          .struct_size = sizeof(lf_input_value),
          .device_id = 3U,
          .value_count = 1U,
          .values = &keypad,
      },
  };
  lf_input input = {
      .struct_size = sizeof(input),
      .buttons = 0U,
      .value_count = 3U,
      .values = values,
  };
  lf_load_request request = {.struct_size = sizeof(request)};
  lf_load_result load = {.struct_size = sizeof(load)};

  status = lf_create(BALLERCADE_PROFILE_ID_V2, NULL, &instance);
  check(status == LF_OK && instance != NULL, "create a v2 instance");
  if (instance == NULL) return 0;
  make_envelope(envelope, boot, witness, witness_bytes);
  request.content_data = envelope;
  request.content_size_bytes = ENVELOPE_BYTES;
  status = lf_load(instance, &request, &load);
  check(status == LF_OK && load.loaded == 1U, "load the BCF1 witness envelope");
  status = lf_set_input(instance, &input);
  check(status == LF_OK, "accept all three device kinds");
  for (unsigned frame = 1U; frame <= 2U; ++frame) {
    lf_run_result result = {.struct_size = sizeof(result)};
    char description[64];
    memset(video, 0, sizeof(video));
    memset(audio, 0, sizeof(audio));
    status = advance_one(instance, video, audio, &result);
    check(status == LF_OK && result.actual_units == 1U,
          "advance one v2 witness frame");
    for (unsigned index = 0U; index < 4U; ++index) {
      const size_t offset = input_witness_cart_port_offset(index);
      const int decoded = decode_screen_byte(video, offset);
      (void)snprintf(description, sizeof(description),
                     "frame %u renders digital port %u", frame, index);
      check(decoded == (int)(ports[index] & 0xffU), description);
    }
    for (unsigned index = 0U; index < 4U; ++index) {
      const size_t offset = input_witness_cart_port_offset(4U + index);
      const int decoded = decode_screen_byte(video, offset);
      const unsigned expected = (keypad >> (6U * index)) & 0x3fU;
      (void)snprintf(description, sizeof(description),
                     "frame %u renders keypad column %u", frame, index);
      check(decoded == (int)expected, description);
    }
    for (unsigned index = 0U; index < 4U; ++index) {
      const size_t offset = input_witness_cart_port_offset(8U + index);
      const int decoded = decode_screen_byte(video, offset);
      (void)snprintf(description, sizeof(description),
                     "frame %u renders rotary channel %u", frame, index);
      check(decoded == (int)rotary[index], description);
    }
  }
  check(lf_destroy(&instance) == LF_OK && instance == NULL,
        "destroy the v2 instance");
  return 0;
}

int main(int argc, char **argv) {
  static uint8_t boot_image[FIXTURE_BYTES];
  static uint8_t cart_fixture[FIXTURE_BYTES];
  static uint8_t witness[INPUT_WITNESS_CART_BYTES];
  int ok = 1;

  if (argc != 3) {
    (void)fprintf(stderr,
                  "usage: ballercade_libfuturo_v2_consumer BOOT.bin CART.bin\n");
    return 2;
  }
  check(read_exact_file(argv[1], boot_image, sizeof(boot_image)),
        "read the generated firmware fixture exactly");
  check(read_exact_file(argv[2], cart_fixture, sizeof(cart_fixture)),
        "read the generated cart fixture exactly");
  if (failed_assertions != 0U) return 1;
  check(input_witness_cart_build(witness, sizeof(witness)) == 1,
        "build the 8 KiB input witness cart");
  check_profile();
  check_devices();
  check_digital_input(boot_image, witness, sizeof(witness));
  (void)printf("1..%zu\n", assertion_count);
  if (failed_assertions != 0U) ok = 0;
  return ok ? 0 : 1;
}
