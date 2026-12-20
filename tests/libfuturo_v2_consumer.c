#include <libfuturo/libfuturo.h>

#include <stddef.h>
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
_Static_assert(sizeof(lf_media_slot) == 32, "v2 lf_media_slot is 32 bytes");
_Static_assert(sizeof(lf_media_slot_info) == 40,
               "v2 lf_media_slot_info is 40 bytes");
_Static_assert(sizeof(lf_time_info) == 32, "v2 lf_time_info is 32 bytes");
_Static_assert(sizeof(lf_load_request) == 48,
               "v2 lf_load_request is 48 bytes");

static const uint32_t k_ports[4] = {0x08U, 0x10U, 0x01U, 0x00U};
static const uint32_t k_rotary[4] = {0x80U, 0x81U, 0xFFU, 0x00U};
static const uint32_t k_keypad = UINT32_C(0x2A5C3F);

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

static lf_status set_all_devices(lf_instance *instance) {
  lf_input_value values[3] = {
      {
          .struct_size = sizeof(lf_input_value),
          .device_id = 1U,
          .value_count = 4U,
          .values = k_ports,
      },
      {
          .struct_size = sizeof(lf_input_value),
          .device_id = 2U,
          .value_count = 4U,
          .values = k_rotary,
      },
      {
          .struct_size = sizeof(lf_input_value),
          .device_id = 3U,
          .value_count = 1U,
          .values = &k_keypad,
      },
  };
  lf_input input = {
      .struct_size = sizeof(input),
      .buttons = 0U,
      .value_count = 3U,
      .values = values,
  };
  return lf_set_input(instance, &input);
}

static void check_device_bytes(const uint8_t *video, const char *prefix) {
  char description[112];
  for (unsigned index = 0U; index < 4U; ++index) {
    const int decoded = decode_screen_byte(
        video, input_witness_cart_port_offset(index));
    (void)snprintf(description, sizeof(description), "%s digital port %u",
                   prefix, index);
    check(decoded == (int)(k_ports[index] & 0xffU), description);
  }
  for (unsigned index = 0U; index < 4U; ++index) {
    const int decoded = decode_screen_byte(
        video, input_witness_cart_port_offset(4U + index));
    const unsigned expected = (k_keypad >> (6U * index)) & 0x3fU;
    (void)snprintf(description, sizeof(description), "%s keypad column %u",
                   prefix, index);
    check(decoded == (int)expected, description);
  }
  for (unsigned index = 0U; index < 4U; ++index) {
    const int decoded = decode_screen_byte(
        video, input_witness_cart_port_offset(8U + index));
    (void)snprintf(description, sizeof(description), "%s rotary channel %u",
                   prefix, index);
    check(decoded == (int)k_rotary[index], description);
  }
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
            v2.max_guest_units == UINT32_MAX &&
            v2.max_overshoot_units == 0U &&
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

static int check_capabilities(void) {
  static const lf_capability supported[] = {
      LF_CAP_LOGICAL_INPUT, LF_CAP_BOUNDED_EXECUTION, LF_CAP_SOFTWARE_VIDEO,
      LF_CAP_AUDIO};
  static const lf_capability v2_only[] = {
      LF_CAP_DEVICE_INPUT, LF_CAP_MEDIA_SLOTS, LF_CAP_GUEST_TICKS};
  static const lf_capability unsupported[] = {
      LF_CAP_IN_MEMORY_MEDIA_COPY, LF_CAP_SNAPSHOT, LF_CAP_HARDWARE_VIDEO,
      LF_CAP_CONCURRENT_USE};
  char description[112];

  for (size_t index = 0U; index < sizeof(supported) / sizeof(supported[0]);
       ++index) {
    uint32_t v2_supported_value = 0U;
    uint32_t v1_supported_value = 0U;
    const lf_status v2_status =
        lf_get_capability(BALLERCADE_PROFILE_ID_V2, NULL, supported[index],
                          &v2_supported_value);
    const lf_status v1_status =
        lf_get_capability(BALLERCADE_PROFILE_ID_V1, NULL, supported[index],
                          &v1_supported_value);
    (void)snprintf(description, sizeof(description),
                   "both profiles support capability %u",
                   (unsigned)supported[index]);
    check(v2_status == LF_OK && v2_supported_value == 1U &&
              v1_status == LF_OK && v1_supported_value == 1U,
          description);
  }
  for (size_t index = 0U; index < sizeof(v2_only) / sizeof(v2_only[0]);
       ++index) {
    uint32_t v2_supported_value = 0U;
    uint32_t v1_supported_value = 99U;
    const lf_status v2_status =
        lf_get_capability(BALLERCADE_PROFILE_ID_V2, NULL, v2_only[index],
                          &v2_supported_value);
    const lf_status v1_status =
        lf_get_capability(BALLERCADE_PROFILE_ID_V1, NULL, v2_only[index],
                          &v1_supported_value);
    (void)snprintf(description, sizeof(description),
                   "capability %u is v2-only", (unsigned)v2_only[index]);
    check(v2_status == LF_OK && v2_supported_value == 1U &&
              v1_status == LF_UNSUPPORTED && v1_supported_value == 0U,
          description);
  }
  for (size_t index = 0U; index < sizeof(unsupported) / sizeof(unsupported[0]);
       ++index) {
    uint32_t v2_supported_value = 99U;
    uint32_t v1_supported_value = 99U;
    const lf_status v2_status =
        lf_get_capability(BALLERCADE_PROFILE_ID_V2, NULL, unsupported[index],
                          &v2_supported_value);
    const lf_status v1_status =
        lf_get_capability(BALLERCADE_PROFILE_ID_V1, NULL, unsupported[index],
                          &v1_supported_value);
    (void)snprintf(description, sizeof(description),
                   "neither profile claims capability %u",
                   (unsigned)unsupported[index]);
    check(v2_status == LF_UNSUPPORTED && v2_supported_value == 0U &&
              v1_status == LF_UNSUPPORTED && v1_supported_value == 0U,
          description);
  }

  {
    uint32_t supported_value = 99U;
    check(lf_get_capability(BALLERCADE_PROFILE_ID_V2, NULL,
                            (lf_capability)99, &supported_value) ==
                  LF_INVALID_ARGUMENT &&
              supported_value == 0U,
          "refuse an unknown capability with zero support");
    supported_value = 99U;
    check(lf_get_capability("unknown-profile", NULL, LF_CAP_AUDIO,
                            &supported_value) == LF_INVALID_ARGUMENT &&
              supported_value == 0U,
          "refuse a capability query for an unknown profile");
    supported_value = 99U;
    check(lf_get_capability(BALLERCADE_PROFILE_ID_V2, "wrong-configuration",
                            LF_CAP_AUDIO, &supported_value) == LF_UNSUPPORTED &&
              supported_value == 0U,
          "refuse a capability query for an unknown configuration");
    check(lf_get_capability(BALLERCADE_PROFILE_ID_V2, NULL, LF_CAP_AUDIO,
                            NULL) == LF_INVALID_ARGUMENT,
          "refuse a NULL capability output");
  }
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

static int check_partial_input_tail(void) {
  lf_instance *instance = NULL;
  lf_status status = lf_create(BALLERCADE_PROFILE_ID_V2, NULL, &instance);
  check(status == LF_OK && instance != NULL,
        "create an instance for partial input tails");
  if (instance == NULL) return 0;
  for (size_t size = 25U; size <= 31U; ++size) {
    _Alignas(max_align_t) uint8_t raw[sizeof(lf_input)];
    const uint32_t buttons = 0U;
    const size_t value_count = 1U;
    char description[112];
    memset(raw, 0, sizeof(raw));
    memcpy(raw, &size, sizeof(size));
    memcpy(raw + offsetof(lf_input, buttons), &buttons, sizeof(buttons));
    memcpy(raw + offsetof(lf_input, value_count), &value_count,
           sizeof(value_count));
    raw[offsetof(lf_input, values)] = 1U;
    (void)snprintf(description, sizeof(description),
                   "refuse a %zu-byte input with a partial values pointer",
                   size);
    check(lf_set_input(instance, (const lf_input *)(const void *)raw) ==
              LF_INVALID_ARGUMENT,
          description);
  }
  (void)lf_destroy(&instance);
  return 0;
}

static int check_partial_load_tail(void) {
  lf_instance *instance = NULL;
  lf_load_result result = {.struct_size = sizeof(result)};
  lf_status status = lf_create(BALLERCADE_PROFILE_ID_V2, NULL, &instance);
  check(status == LF_OK && instance != NULL,
        "create an instance for partial load tails");
  if (instance == NULL) return 0;
  for (size_t size = 41U; size <= 47U; ++size) {
    _Alignas(max_align_t) uint8_t raw[sizeof(lf_load_request)];
    const size_t slot_count = 1U;
    char description[112];
    memset(raw, 0, sizeof(raw));
    memcpy(raw, &size, sizeof(size));
    memcpy(raw + offsetof(lf_load_request, slot_count), &slot_count,
           sizeof(slot_count));
    raw[offsetof(lf_load_request, slots)] = 1U;
    result.struct_size = sizeof(result);
    (void)snprintf(description, sizeof(description),
                   "refuse a %zu-byte request with a partial slots pointer",
                   size);
    check(lf_load(instance, (const lf_load_request *)(const void *)raw,
                  &result) == LF_INVALID_ARGUMENT,
          description);
  }
  (void)lf_destroy(&instance);
  return 0;
}

static int check_count_bounds(void) {
  static const uint32_t one_value = 0U;
  lf_input_value values[3] = {
      {.struct_size = sizeof(lf_input_value),
       .device_id = 1U,
       .value_count = 4U,
       .values = &one_value},
      {.struct_size = sizeof(lf_input_value),
       .device_id = 2U,
       .value_count = 4U,
       .values = &one_value},
      {.struct_size = sizeof(lf_input_value),
       .device_id = 3U,
       .value_count = 1U,
       .values = &one_value},
  };
  lf_input input = {
      .struct_size = sizeof(input),
      .buttons = 0U,
      .value_count = 4U,
      .values = values,
  };
  lf_media_slot slots[2] = {
      {.struct_size = sizeof(lf_media_slot),
       .slot_id = "firmware",
       .data = &one_value,
       .size_bytes = FIXTURE_BYTES},
      {.struct_size = sizeof(lf_media_slot),
       .slot_id = "cart",
       .data = &one_value,
       .size_bytes = FIXTURE_BYTES},
  };
  lf_load_request request = {
      .struct_size = sizeof(request),
      .slot_count = 3U,
      .slots = slots,
  };
  lf_load_result result = {.struct_size = sizeof(result)};
  lf_instance *instance = NULL;
  lf_status status = lf_create(BALLERCADE_PROFILE_ID_V2, NULL, &instance);
  check(status == LF_OK && instance != NULL,
        "create an instance for count-bound refusals");
  if (instance == NULL) return 0;
  check(lf_set_input(instance, &input) == LF_INVALID_ARGUMENT,
        "refuse more input devices than the topology declares");
  check(lf_load(instance, &request, &result) == LF_INVALID_ARGUMENT,
        "refuse more media slots than the topology declares");
  (void)lf_destroy(&instance);
  return 0;
}

static int check_media_slots(void) {
  lf_media_slot_info slots[2] = {
      {.struct_size = sizeof(lf_media_slot_info)},
      {.struct_size = sizeof(lf_media_slot_info)},
  };
  lf_media_slot_info short_slots[1] = {
      {.struct_size = sizeof(lf_media_slot_info)},
  };
  uint8_t before[sizeof(short_slots)];
  size_t required = 99U;
  lf_status status = lf_get_media_slots(BALLERCADE_PROFILE_ID_V2, NULL, NULL,
                                        0U, &required);
  check(status == LF_OK && required == 2U,
        "count two v2 media slots with a capacity of zero");
  status = lf_get_media_slots(BALLERCADE_PROFILE_ID_V2, NULL, slots, 2U,
                              &required);
  check(status == LF_OK && required == 2U, "fill two v2 media slots");
  check(slots[0].slot_id != NULL && strcmp(slots[0].slot_id, "firmware") == 0 &&
            slots[0].required == 1U && slots[0].copy_on_load == 1U &&
            slots[0].extent_count == 1U && slots[0].extents != NULL &&
            slots[0].extents[0] == 8192U,
        "report the firmware slot exactly");
  check(slots[1].slot_id != NULL && strcmp(slots[1].slot_id, "cart") == 0 &&
            slots[1].required == 1U && slots[1].copy_on_load == 1U &&
            slots[1].extent_count == 3U && slots[1].extents != NULL &&
            slots[1].extents[0] == 2048U && slots[1].extents[1] == 4096U &&
            slots[1].extents[2] == 8192U,
        "report the cart slot exactly");

  required = 99U;
  status = lf_get_media_slots("unknown-profile", NULL, NULL, 0U, &required);
  check(status == LF_INVALID_ARGUMENT && required == 0U,
        "refuse an unknown profile media query");
  required = 99U;
  status = lf_get_media_slots(BALLERCADE_PROFILE_ID_V2, "wrong-configuration",
                              NULL, 0U, &required);
  check(status == LF_UNSUPPORTED && required == 0U,
        "refuse an unknown configuration media query");
  required = 99U;
  status = lf_get_media_slots(BALLERCADE_PROFILE_ID_V1, NULL, NULL, 0U,
                              &required);
  check(status == LF_UNSUPPORTED && required == 0U,
        "refuse the v1 media topology");
  status = lf_get_media_slots(BALLERCADE_PROFILE_ID_V2, NULL, NULL, 2U,
                              &required);
  check(status == LF_INVALID_ARGUMENT,
        "refuse a nonzero capacity with a NULL slot array");
  memset(short_slots, 0x5a, sizeof(short_slots));
  short_slots[0].struct_size = sizeof(lf_media_slot_info);
  memcpy(before, short_slots, sizeof(before));
  required = 99U;
  status = lf_get_media_slots(BALLERCADE_PROFILE_ID_V2, NULL, short_slots, 1U,
                              &required);
  check(status == LF_BUFFER_TOO_SMALL && required == 2U &&
            memcmp(short_slots, before, sizeof(before)) == 0,
        "report a short slot buffer without writing any element");
  {
    lf_media_slot_info bad_slots[2] = {
        {.struct_size = sizeof(lf_media_slot_info)},
        {.struct_size = sizeof(lf_media_slot_info) - 1U},
    };
    uint8_t before_bad[sizeof(bad_slots)];
    memset(bad_slots, 0x5a, sizeof(bad_slots));
    bad_slots[0].struct_size = sizeof(lf_media_slot_info);
    bad_slots[1].struct_size = sizeof(lf_media_slot_info) - 1U;
    memcpy(before_bad, bad_slots, sizeof(before_bad));
    required = 99U;
    status = lf_get_media_slots(BALLERCADE_PROFILE_ID_V2, NULL, bad_slots, 2U,
                                &required);
    check(status == LF_INVALID_ARGUMENT &&
              memcmp(bad_slots, before_bad, sizeof(before_bad)) == 0,
          "refuse an undersized media element without writing any element");
  }
  return 0;
}

static lf_status load_typed(lf_instance *instance, const uint8_t *firmware,
                            size_t firmware_bytes, const uint8_t *cart,
                            size_t cart_bytes, lf_load_result *result);

static uint64_t expected_frame_ticks(uint64_t frame_number) {
  return (frame_number * UINT64_C(59605) + 1U) / 2U;
}

static lf_status advance_units(lf_instance *instance, uint8_t *video,
                               int16_t *audio, uint32_t work_units,
                               lf_run_result *result) {
  lf_run_request request = {
      .struct_size = sizeof(request),
      .work_units = work_units,
      .video_data = video,
      .video_capacity_bytes = VIDEO_BYTES,
      .video_stride_bytes = VIDEO_STRIDE,
      .audio_data = audio,
      .audio_capacity_samples = MAX_AUDIO_SAMPLES,
  };
  result->struct_size = sizeof(*result);
  return lf_advance(instance, &request, result);
}

static int check_time_info(const uint8_t *boot, const uint8_t *witness8) {
  static uint8_t video[VIDEO_BYTES];
  static int16_t audio[MAX_AUDIO_SAMPLES];
  lf_time_info info = {.struct_size = sizeof(info)};
  lf_time_info before = {.struct_size = sizeof(before)};
  lf_time_info untouched;
  lf_instance *instance = NULL;
  lf_load_result load = {.struct_size = sizeof(load)};
  lf_status status = lf_get_time_info(BALLERCADE_PROFILE_ID_V2, NULL, &info);
  check(status == LF_OK && info.work_unit == LF_TIME_FRAME &&
            info.core_tick_unit == LF_TIME_GUEST_TICK &&
            info.core_tick_id != NULL &&
            strcmp(info.core_tick_id, "z80-tstate") == 0 &&
            info.core_tick_rate_numerator == 14318181U &&
            info.core_tick_rate_denominator == 8U,
        "report the exact v2 time info");

  memset(&before, 0x5a, sizeof(before));
  before.struct_size = sizeof(before);
  memcpy(&untouched, &before, sizeof(untouched));
  status = lf_get_time_info(BALLERCADE_PROFILE_ID_V1, NULL, &before);
  check(status == LF_UNSUPPORTED &&
            memcmp(&before, &untouched, sizeof(before)) == 0,
        "refuse the v1 time info without writing");

  check(lf_get_time_info(BALLERCADE_PROFILE_ID_V2, NULL, NULL) ==
            LF_INVALID_ARGUMENT,
        "refuse a NULL time-info output");
  info.struct_size = sizeof(info) - 1U;
  check(lf_get_time_info(BALLERCADE_PROFILE_ID_V2, NULL, &info) ==
            LF_INVALID_ARGUMENT,
        "refuse an undersized time-info output");
  info.struct_size = sizeof(info);
  check(lf_get_time_info("unknown-profile", NULL, &info) ==
            LF_INVALID_ARGUMENT,
        "refuse an unknown profile time-info query");
  check(lf_get_time_info(BALLERCADE_PROFILE_ID_V2, "wrong-configuration",
                         &info) == LF_UNSUPPORTED,
        "refuse an unknown configuration time-info query");

  status = lf_create(BALLERCADE_PROFILE_ID_V2, NULL, &instance);
  check(status == LF_OK && instance != NULL,
        "create the time-info frame instance");
  if (instance == NULL) return 0;
  check(load_typed(instance, boot, FIXTURE_BYTES, witness8, FIXTURE_BYTES,
                   &load) == LF_OK &&
            load.loaded == 1U,
        "load typed spans for the time-info frames");
  for (uint64_t frame = 1U; frame <= 2U; ++frame) {
    lf_run_result result = {.struct_size = sizeof(result)};
    memset(video, 0, sizeof(video));
    memset(audio, 0, sizeof(audio));
    status = advance_units(instance, video, audio, 1U, &result);
    check(status == LF_OK && result.actual_units == 1U &&
              result.cumulative_units == frame &&
              result.core_ticks_valid == 1U &&
              result.core_tick_time_unit == LF_TIME_GUEST_TICK &&
              result.cumulative_core_ticks == expected_frame_ticks(frame),
          "report exact core ticks for a v2 frame");
  }
  {
    lf_run_result result = {.struct_size = sizeof(result)};
    memset(video, 0, sizeof(video));
    memset(audio, 0, sizeof(audio));
    status = advance_units(instance, video, audio, 2U, &result);
    check(status == LF_LIMIT_EXCEEDED && result.actual_units == 0U &&
              result.cumulative_units == 2U &&
              result.core_ticks_valid == 0U &&
              result.cumulative_core_ticks == 0U,
          "a rejected advance leaves ticks invalid and progress unchanged");
  }
  check(lf_destroy(&instance) == LF_OK && instance == NULL,
        "destroy the time-info instance");
  return 0;
}

static lf_status load_bcf1(lf_instance *instance, const uint8_t *envelope,
                           lf_load_result *result) {  lf_load_request request = {
      .struct_size = sizeof(request),
      .content_data = envelope,
      .content_size_bytes = ENVELOPE_BYTES,
  };
  result->struct_size = sizeof(*result);
  return lf_load(instance, &request, result);
}

static lf_status load_typed(lf_instance *instance, const uint8_t *firmware,
                            size_t firmware_bytes, const uint8_t *cart,
                            size_t cart_bytes, lf_load_result *result) {
  lf_media_slot slots[2] = {
      {
          .struct_size = sizeof(lf_media_slot),
          .slot_id = "firmware",
          .data = firmware,
          .size_bytes = firmware_bytes,
      },
      {
          .struct_size = sizeof(lf_media_slot),
          .slot_id = "cart",
          .data = cart,
          .size_bytes = cart_bytes,
      },
  };
  lf_load_request request = {
      .struct_size = sizeof(request),
      .slot_count = 2U,
      .slots = slots,
  };
  result->struct_size = sizeof(*result);
  return lf_load(instance, &request, result);
}

static int check_bcf1_and_typed(const uint8_t *boot, const uint8_t *witness8) {
  static uint8_t envelope[ENVELOPE_BYTES];
  static uint8_t witness[INPUT_WITNESS_CART_BYTES];
  static uint8_t bcf1_video[VIDEO_BYTES];
  static uint8_t typed_video[VIDEO_BYTES];
  static int16_t bcf1_audio[MAX_AUDIO_SAMPLES];
  static int16_t typed_audio[MAX_AUDIO_SAMPLES];
  lf_instance *bcf1 = NULL;
  lf_instance *typed = NULL;
  lf_load_result load = {.struct_size = sizeof(load)};
  lf_status status = LF_OK;

  make_envelope(envelope, boot, witness8, FIXTURE_BYTES);
  status = lf_create(BALLERCADE_PROFILE_ID_V2, NULL, &bcf1);
  check(status == LF_OK && bcf1 != NULL, "create the BCF1 instance");
  if (bcf1 == NULL) return 0;
  status = load_bcf1(bcf1, envelope, &load);
  check(status == LF_OK && load.loaded == 1U &&
            load.content_size_bytes == ENVELOPE_BYTES,
        "load the 8 KiB witness cart through BCF1");
  status = lf_create(BALLERCADE_PROFILE_ID_V2, NULL, &typed);
  check(status == LF_OK && typed != NULL, "create the typed instance");
  if (typed == NULL) {
    (void)lf_destroy(&bcf1);
    return 0;
  }
  status = load_typed(typed, boot, FIXTURE_BYTES, witness8, FIXTURE_BYTES,
                      &load);
  check(status == LF_OK && load.loaded == 1U &&
            load.content_size_bytes == FIXTURE_BYTES + FIXTURE_BYTES,
        "load separate firmware and 8 KiB cart spans");
  check(set_all_devices(bcf1) == LF_OK && set_all_devices(typed) == LF_OK,
        "set the same devices on both instances");
  {
    lf_run_result bcf1_result = {.struct_size = sizeof(bcf1_result)};
    lf_run_result typed_result = {.struct_size = sizeof(typed_result)};
    memset(bcf1_video, 0, sizeof(bcf1_video));
    memset(typed_video, 0, sizeof(typed_video));
    memset(bcf1_audio, 0, sizeof(bcf1_audio));
    memset(typed_audio, 0, sizeof(typed_audio));
    status = advance_one(bcf1, bcf1_video, bcf1_audio, &bcf1_result);
    check(status == LF_OK && bcf1_result.actual_units == 1U,
          "advance the BCF1 instance");
    status = advance_one(typed, typed_video, typed_audio, &typed_result);
    check(status == LF_OK && typed_result.actual_units == 1U,
          "advance the typed instance");
    check(memcmp(bcf1_video, typed_video, sizeof(bcf1_video)) == 0,
          "typed spans equal the BCF1-loaded frame");
    check_device_bytes(typed_video, "typed 8 KiB");
  }
  (void)lf_destroy(&bcf1);
  (void)lf_destroy(&typed);

  for (size_t cart_bytes = 2048U; cart_bytes <= 4096U; cart_bytes += 2048U) {
    lf_instance *small = NULL;
    char description[96];
    if (input_witness_cart_build(witness, cart_bytes) != 1) {
      check(0, "build a small witness cart");
      continue;
    }
    status = lf_create(BALLERCADE_PROFILE_ID_V2, NULL, &small);
    check(status == LF_OK && small != NULL, "create a small-cart instance");
    if (small == NULL) continue;
    status = load_typed(small, boot, FIXTURE_BYTES, witness, cart_bytes, &load);
    (void)snprintf(description, sizeof(description),
                   "load a %zu-byte typed cart", cart_bytes);
    check(status == LF_OK && load.loaded == 1U &&
              load.content_size_bytes == FIXTURE_BYTES + cart_bytes,
          description);
    check(set_all_devices(small) == LF_OK,
          "set devices on the small-cart instance");
    memset(typed_video, 0, sizeof(typed_video));
    memset(typed_audio, 0, sizeof(typed_audio));
    {
      lf_run_result result = {.struct_size = sizeof(result)};
      status = advance_one(small, typed_video, typed_audio, &result);
      check(status == LF_OK && result.actual_units == 1U,
            "advance the small-cart instance");
    }
    (void)snprintf(description, sizeof(description), "%zu-byte cart", cart_bytes);
    check_device_bytes(typed_video, description);
    (void)lf_destroy(&small);
  }
  return 0;
}

static int set_invalid_device(lf_instance *instance) {
  static const uint32_t bad_ports[4] = {0x20U, 0U, 0U, 0U};
  lf_input_value value = {
      .struct_size = sizeof(lf_input_value),
      .device_id = 1U,
      .value_count = 4U,
      .values = bad_ports,
  };
  lf_input input = {
      .struct_size = sizeof(input),
      .buttons = 0U,
      .value_count = 1U,
      .values = &value,
  };
  return (int)lf_set_input(instance, &input);
}

static int check_libf09_matrix(const uint8_t *boot, const uint8_t *witness8) {
  static uint8_t witness2k[INPUT_WITNESS_CART_BYTES];
  static uint8_t envelope[ENVELOPE_BYTES];
  static uint8_t video2k[VIDEO_BYTES];
  static uint8_t video8k[VIDEO_BYTES];
  static uint8_t videobcf1[VIDEO_BYTES];
  static uint8_t videocontrol[VIDEO_BYTES];
  static uint8_t videorefused[VIDEO_BYTES];
  static int16_t audio[MAX_AUDIO_SAMPLES];
  lf_instance *two_k = NULL;
  lf_instance *eight_k = NULL;
  lf_instance *bcf1 = NULL;
  lf_instance *control = NULL;
  lf_instance *refused = NULL;
  lf_load_result load = {.struct_size = sizeof(load)};
  lf_status status = LF_OK;

  check(input_witness_cart_build(witness2k, INPUT_WITNESS_CART_MIN_BYTES) == 1,
        "LIBF-09 build the 2 KiB witness cart");
  status = lf_create(BALLERCADE_PROFILE_ID_V2, NULL, &two_k);
  check(status == LF_OK && two_k != NULL, "LIBF-09 create the 2 KiB instance");
  status = lf_create(BALLERCADE_PROFILE_ID_V2, NULL, &eight_k);
  check(status == LF_OK && eight_k != NULL, "LIBF-09 create the 8 KiB instance");
  if (two_k == NULL || eight_k == NULL) {
    (void)lf_destroy(&two_k);
    (void)lf_destroy(&eight_k);
    return 0;
  }
  check(load_typed(two_k, boot, FIXTURE_BYTES, witness2k,
                   INPUT_WITNESS_CART_MIN_BYTES, &load) == LF_OK &&
            load.loaded == 1U,
        "LIBF-09 load the 2 KiB typed pair");
  check(load_typed(eight_k, boot, FIXTURE_BYTES, witness8, FIXTURE_BYTES,
                   &load) == LF_OK &&
            load.loaded == 1U,
        "LIBF-09 load the 8 KiB typed pair");
  check(set_all_devices(two_k) == LF_OK && set_all_devices(eight_k) == LF_OK,
        "LIBF-09 set keypad, rotary and digital devices on both sizes");

  memset(video2k, 0, sizeof(video2k));
  memset(video8k, 0, sizeof(video8k));
  memset(audio, 0, sizeof(audio));
  {
    lf_run_result result = {.struct_size = sizeof(result)};
    status = advance_one(two_k, video2k, audio, &result);
    check(status == LF_OK && result.actual_units == 1U,
          "LIBF-09 advance the 2 KiB instance");
    memset(audio, 0, sizeof(audio));
    result.struct_size = sizeof(result);
    status = advance_one(eight_k, video8k, audio, &result);
    check(status == LF_OK && result.actual_units == 1U,
          "LIBF-09 advance the 8 KiB instance");
  }
  check_device_bytes(video2k, "LIBF-09 2 KiB");
  check_device_bytes(video8k, "LIBF-09 8 KiB");
  check(memcmp(video2k, video8k, sizeof(video2k)) == 0,
        "LIBF-09 the 2 KiB and 8 KiB first frames match");

  make_envelope(envelope, boot, witness8, FIXTURE_BYTES);
  status = lf_create(BALLERCADE_PROFILE_ID_V2, NULL, &bcf1);
  check(status == LF_OK && bcf1 != NULL, "LIBF-09 create the BCF1 instance");
  if (bcf1 != NULL) {
    check(load_bcf1(bcf1, envelope, &load) == LF_OK && load.loaded == 1U,
          "LIBF-09 load the BCF1 pair");
    check(set_all_devices(bcf1) == LF_OK,
          "LIBF-09 set devices on the BCF1 instance");
    memset(videobcf1, 0, sizeof(videobcf1));
    memset(audio, 0, sizeof(audio));
    {
      lf_run_result result = {.struct_size = sizeof(result)};
      status = advance_one(bcf1, videobcf1, audio, &result);
      check(status == LF_OK && result.actual_units == 1U,
            "LIBF-09 advance the BCF1 instance");
    }
    check(memcmp(videobcf1, video8k, sizeof(videobcf1)) == 0,
          "LIBF-09 separate spans equal the BCF1 load of the same pair");
  }
  (void)lf_destroy(&bcf1);

  status = lf_create(BALLERCADE_PROFILE_ID_V2, NULL, &control);
  check(status == LF_OK && control != NULL,
        "LIBF-09 create the device-refusal control instance");
  status = lf_create(BALLERCADE_PROFILE_ID_V2, NULL, &refused);
  check(status == LF_OK && refused != NULL,
        "LIBF-09 create the device-refusal instance");
  if (control != NULL && refused != NULL) {
    check(load_typed(control, boot, FIXTURE_BYTES, witness8, FIXTURE_BYTES,
                     &load) == LF_OK &&
              load.loaded == 1U,
          "LIBF-09 load the control pair");
    check(load_typed(refused, boot, FIXTURE_BYTES, witness8, FIXTURE_BYTES,
                     &load) == LF_OK &&
              load.loaded == 1U,
          "LIBF-09 load the refusal pair");
    check(set_all_devices(control) == LF_OK &&
              set_all_devices(refused) == LF_OK,
          "LIBF-09 set the same valid devices on both instances");
    check(set_invalid_device(refused) == LF_INVALID_ARGUMENT,
          "LIBF-09 refuse an out-of-range device value");
    memset(videocontrol, 0, sizeof(videocontrol));
    memset(videorefused, 0, sizeof(videorefused));
    memset(audio, 0, sizeof(audio));
    {
      lf_run_result result = {.struct_size = sizeof(result)};
      status = advance_one(control, videocontrol, audio, &result);
      check(status == LF_OK && result.actual_units == 1U,
            "LIBF-09 advance the control instance");
      memset(audio, 0, sizeof(audio));
      result.struct_size = sizeof(result);
      status = advance_one(refused, videorefused, audio, &result);
      check(status == LF_OK && result.actual_units == 1U,
            "LIBF-09 advance the refusal instance");
    }
    check(memcmp(videocontrol, videorefused, sizeof(videocontrol)) == 0,
          "LIBF-09 a refused device set leaves pending input unchanged");
  }
  (void)lf_destroy(&control);
  (void)lf_destroy(&refused);
  (void)lf_destroy(&two_k);
  (void)lf_destroy(&eight_k);
  return 0;
}

static void check_typed_refusal(const char *name, lf_status expected,
                                lf_media_slot *slots, size_t slot_count,
                                const void *content, size_t content_bytes) {
  static uint8_t video[VIDEO_BYTES];
  static int16_t audio[MAX_AUDIO_SAMPLES];
  lf_instance *instance = NULL;
  lf_load_result load = {.struct_size = sizeof(load)};
  lf_run_result result = {.struct_size = sizeof(result)};
  lf_load_request request = {
      .struct_size = sizeof(request),
      .content_data = content,
      .content_size_bytes = content_bytes,
      .slot_count = slot_count,
      .slots = slots,
  };
  char description[112];
  lf_status status = lf_create(BALLERCADE_PROFILE_ID_V2, NULL, &instance);
  if (status != LF_OK || instance == NULL) {
    check(0, "create an instance for a typed refusal");
    return;
  }
  status = lf_load(instance, &request, &load);
  (void)snprintf(description, sizeof(description), "refuse %s", name);
  check(status == expected, description);
  status = advance_one(instance, video, audio, &result);
  (void)snprintf(description, sizeof(description),
                 "%s makes no progress", name);
  check(status == LF_INVALID_ARGUMENT, description);
  (void)lf_destroy(&instance);
}

static int check_typed_refusals(const uint8_t *boot, const uint8_t *witness8) {
  static uint8_t envelope[ENVELOPE_BYTES];
  lf_media_slot good[2] = {
      {.struct_size = sizeof(lf_media_slot), .slot_id = "firmware",
       .data = boot, .size_bytes = FIXTURE_BYTES},
      {.struct_size = sizeof(lf_media_slot), .slot_id = "cart",
       .data = witness8, .size_bytes = FIXTURE_BYTES},
  };
  lf_media_slot duplicate_firmware[2] = {
      {.struct_size = sizeof(lf_media_slot), .slot_id = "firmware",
       .data = boot, .size_bytes = FIXTURE_BYTES},
      {.struct_size = sizeof(lf_media_slot), .slot_id = "firmware",
       .data = boot, .size_bytes = FIXTURE_BYTES},
  };
  lf_media_slot duplicate_cart[2] = {
      {.struct_size = sizeof(lf_media_slot), .slot_id = "cart",
       .data = witness8, .size_bytes = FIXTURE_BYTES},
      {.struct_size = sizeof(lf_media_slot), .slot_id = "cart",
       .data = witness8, .size_bytes = FIXTURE_BYTES},
  };
  lf_media_slot unknown[2] = {
      {.struct_size = sizeof(lf_media_slot), .slot_id = "firmware",
       .data = boot, .size_bytes = FIXTURE_BYTES},
      {.struct_size = sizeof(lf_media_slot), .slot_id = "rom",
       .data = witness8, .size_bytes = FIXTURE_BYTES},
  };
  lf_media_slot null_data[2] = {
      {.struct_size = sizeof(lf_media_slot), .slot_id = "firmware",
       .data = NULL, .size_bytes = FIXTURE_BYTES},
      {.struct_size = sizeof(lf_media_slot), .slot_id = "cart",
       .data = witness8, .size_bytes = FIXTURE_BYTES},
  };
  lf_media_slot zero_size[2] = {
      {.struct_size = sizeof(lf_media_slot), .slot_id = "firmware",
       .data = boot, .size_bytes = 0U},
      {.struct_size = sizeof(lf_media_slot), .slot_id = "cart",
       .data = witness8, .size_bytes = FIXTURE_BYTES},
  };
  lf_media_slot bad_firmware[2] = {
      {.struct_size = sizeof(lf_media_slot), .slot_id = "firmware",
       .data = boot, .size_bytes = 6144U},
      {.struct_size = sizeof(lf_media_slot), .slot_id = "cart",
       .data = witness8, .size_bytes = FIXTURE_BYTES},
  };
  lf_media_slot bad_cart_6144[2] = {
      {.struct_size = sizeof(lf_media_slot), .slot_id = "firmware",
       .data = boot, .size_bytes = FIXTURE_BYTES},
      {.struct_size = sizeof(lf_media_slot), .slot_id = "cart",
       .data = witness8, .size_bytes = 6144U},
  };
  lf_media_slot bad_cart_8187[2] = {
      {.struct_size = sizeof(lf_media_slot), .slot_id = "firmware",
       .data = boot, .size_bytes = FIXTURE_BYTES},
      {.struct_size = sizeof(lf_media_slot), .slot_id = "cart",
       .data = witness8, .size_bytes = 8187U},
  };
  lf_media_slot missing_cart[1] = {
      {.struct_size = sizeof(lf_media_slot), .slot_id = "firmware",
       .data = boot, .size_bytes = FIXTURE_BYTES},
  };

  make_envelope(envelope, boot, witness8, FIXTURE_BYTES);
  check_typed_refusal("mixed envelope and slots", LF_INVALID_ARGUMENT, good, 2U,
                      envelope, ENVELOPE_BYTES);
  check_typed_refusal("NULL slots with a nonzero count", LF_INVALID_ARGUMENT,
                      NULL, 2U, NULL, 0U);
  check_typed_refusal("a duplicate firmware slot", LF_INVALID_ARGUMENT,
                      duplicate_firmware, 2U, NULL, 0U);
  check_typed_refusal("a duplicate cart slot", LF_INVALID_ARGUMENT,
                      duplicate_cart, 2U, NULL, 0U);
  check_typed_refusal("an unknown slot id", LF_INVALID_ARGUMENT, unknown, 2U,
                      NULL, 0U);
  check_typed_refusal("NULL slot data", LF_INVALID_ARGUMENT, null_data, 2U, NULL,
                      0U);
  check_typed_refusal("a zero slot size", LF_INVALID_ARGUMENT, zero_size, 2U,
                      NULL, 0U);
  check_typed_refusal("firmware other than 8192 bytes", LF_UNSUPPORTED,
                      bad_firmware, 2U, NULL, 0U);
  check_typed_refusal("a 6144-byte cart", LF_UNSUPPORTED, bad_cart_6144, 2U,
                      NULL, 0U);
  check_typed_refusal("an 8187-byte cart", LF_UNSUPPORTED, bad_cart_8187, 2U,
                      NULL, 0U);
  check_typed_refusal("a missing required cart", LF_INVALID_ARGUMENT,
                      missing_cart, 1U, NULL, 0U);
  return 0;
}

static int check_bcf1_refusals(const uint8_t *boot, const uint8_t *witness8) {
  static uint8_t envelope[ENVELOPE_BYTES];
  static uint8_t mutated[ENVELOPE_BYTES + 1U];
  lf_instance *instance = NULL;
  lf_load_result load = {.struct_size = sizeof(load)};
  lf_status status = LF_OK;

  make_envelope(envelope, boot, witness8, FIXTURE_BYTES);
  status = lf_create(BALLERCADE_PROFILE_ID_V2, NULL, &instance);
  check(status == LF_OK && instance != NULL,
        "create an instance for BCF1 refusal cases");
  if (instance == NULL) return 0;

  check(load_bcf1(instance, NULL, &load) == LF_INVALID_ARGUMENT,
        "refuse NULL BCF1 bytes");
  check(load_bcf1(instance, envelope, &load) == LF_OK,
        "accept exact BCF1 bytes before the mutation cases");

  memset(mutated, 0, sizeof(mutated));
  memcpy(mutated, envelope, ENVELOPE_BYTES);
  {
    lf_load_request request = {
        .struct_size = sizeof(request),
        .content_data = mutated,
        .content_size_bytes = 0U,
    };
    load.struct_size = sizeof(load);
    check(lf_load(instance, &request, &load) == LF_INVALID_ARGUMENT,
          "refuse empty BCF1 content");
    request.content_size_bytes = ENVELOPE_BYTES - 1U;
    load.struct_size = sizeof(load);
    check(lf_load(instance, &request, &load) == LF_INVALID_ARGUMENT,
          "refuse truncated BCF1 content");
    request.content_size_bytes = ENVELOPE_BYTES + 1U;
    load.struct_size = sizeof(load);
    check(lf_load(instance, &request, &load) == LF_INVALID_ARGUMENT,
          "refuse a BCF1 trailing byte");
  }
  memcpy(mutated, envelope, ENVELOPE_BYTES);
  mutated[0] = 'X';
  check(load_bcf1(instance, mutated, &load) == LF_INVALID_ARGUMENT,
        "refuse the BCF1 wrong magic");
  memcpy(mutated, envelope, ENVELOPE_BYTES);
  memcpy(mutated + 4U, "CA00", 4U);
  memcpy(mutated + 12U, "FW00", 4U);
  check(load_bcf1(instance, mutated, &load) == LF_INVALID_ARGUMENT,
        "refuse reversed BCF1 descriptors");
  memcpy(mutated, envelope, ENVELOPE_BYTES);
  write_u32_le(mutated + 8U, FIXTURE_BYTES - 1U);
  check(load_bcf1(instance, mutated, &load) == LF_INVALID_ARGUMENT,
        "refuse a BCF1 descriptor with the wrong image length");
  memcpy(mutated, envelope, ENVELOPE_BYTES);
  write_u32_le(mutated + 16U, 4096U);
  check(load_bcf1(instance, mutated, &load) == LF_INVALID_ARGUMENT,
        "refuse a compact BCF1 with a 4 KiB cartridge");
  {
    lf_load_request request = {
        .struct_size = sizeof(request),
        .content_data = envelope,
        .content_size_bytes = ENVELOPE_BYTES,
        .configuration_id = "wrong-configuration",
    };
    load.struct_size = sizeof(load);
    check(lf_load(instance, &request, &load) == LF_UNSUPPORTED,
          "refuse an unsupported BCF1 configuration");
  }
  (void)lf_destroy(&instance);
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
  check_capabilities();
  check_devices();
  check_partial_input_tail();
  check_partial_load_tail();
  check_count_bounds();
  check_media_slots();
  check_time_info(boot_image, witness);
  check_bcf1_and_typed(boot_image, witness);
  check_libf09_matrix(boot_image, witness);
  check_typed_refusals(boot_image, witness);
  check_bcf1_refusals(boot_image, witness);
  (void)printf("1..%zu\n", assertion_count);
  if (failed_assertions != 0U) ok = 0;
  return ok ? 0 : 1;
}
