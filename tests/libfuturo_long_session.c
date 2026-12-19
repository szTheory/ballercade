#include <libfuturo/libfuturo.h>

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
  FIXTURE_BYTES = 8192,
  ENVELOPE_HEADER_BYTES = 20,
  ENVELOPE_BYTES = 16404,
  VIDEO_WIDTH = 160,
  VIDEO_HEIGHT = 102,
  VIDEO_STRIDE = 480,
  VIDEO_BYTES = VIDEO_WIDTH * VIDEO_HEIGHT * 3,
  MAX_AUDIO_SAMPLES = 800,
  SAMPLE_RATE_NUMERATOR = 384000,
  CPU_CLOCK_NUMERATOR = 14318181,
  LONG_SESSION_FRAMES = 3603,
  V1_SESSION_FRAMES = 8
};

#define BALLERCADE_PROFILE_ID_V1 "ballercade-astrocade-home-v1"
#define BALLERCADE_PROFILE_ID_V2 "ballercade-astrocade-home-v2"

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

/* The independent tick formula: the first frame takes 29,803 T-states and
   later frame intervals alternate between 29,802 and 29,803. */
static uint64_t expected_frame_ticks(uint64_t frame_number) {
  return (frame_number * UINT64_C(59605) + 1U) / 2U;
}

static size_t expected_cumulative_samples(uint64_t frame_number) {
  return (size_t)((expected_frame_ticks(frame_number) * SAMPLE_RATE_NUMERATOR) /
                  CPU_CLOCK_NUMERATOR);
}

static size_t expected_samples_for_frame(uint64_t frame_number) {
  return expected_cumulative_samples(frame_number) -
         expected_cumulative_samples(frame_number - 1U);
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

static int run_v2_long_session(const uint8_t *boot, const uint8_t *cart) {
  static uint8_t video[VIDEO_BYTES];
  static int16_t audio[MAX_AUDIO_SAMPLES];
  lf_media_slot slots[2] = {
      {.struct_size = sizeof(lf_media_slot),
       .slot_id = "firmware",
       .data = boot,
       .size_bytes = FIXTURE_BYTES},
      {.struct_size = sizeof(lf_media_slot),
       .slot_id = "cart",
       .data = cart,
       .size_bytes = FIXTURE_BYTES},
  };
  lf_load_request load_request = {
      .struct_size = sizeof(load_request),
      .slot_count = 2U,
      .slots = slots,
  };
  lf_load_result load = {.struct_size = sizeof(load)};
  lf_instance *instance = NULL;
  lf_status status = lf_create(BALLERCADE_PROFILE_ID_V2, NULL, &instance);
  int ninth_succeeded = 0;

  check(status == LF_OK && instance != NULL, "create the v2 long-session instance");
  if (instance == NULL) return 0;
  check(lf_load(instance, &load_request, &load) == LF_OK && load.loaded == 1U,
        "load the generated pair through typed spans");

  for (uint64_t frame = 1U; frame <= LONG_SESSION_FRAMES; ++frame) {
    lf_run_result result = {.struct_size = sizeof(result)};
    const uint64_t expected_ticks = expected_frame_ticks(frame);
    const size_t expected_samples = expected_samples_for_frame(frame);
    char description[128];
    int frame_ok = 1;

    memset(video, 0, sizeof(video));
    memset(audio, 0, sizeof(audio));
    status = advance_one(instance, video, audio, &result);
    if (status != LF_OK || result.actual_units != 1U ||
        result.cumulative_units != frame || result.core_ticks_valid != 1U ||
        result.cumulative_core_ticks != expected_ticks ||
        result.audio_produced_samples != expected_samples ||
        result.video_valid != 1U || result.audio_valid != 1U) {
      frame_ok = 0;
      (void)fprintf(stderr,
                    "frame %llu: status=%d actual=%u cumulative=%llu "
                    "ticks_valid=%u ticks=%llu expected_ticks=%llu "
                    "samples=%zu expected_samples=%zu video=%u audio=%u\n",
                    (unsigned long long)frame, (int)status,
                    (unsigned)result.actual_units,
                    (unsigned long long)result.cumulative_units,
                    (unsigned)result.core_ticks_valid,
                    (unsigned long long)result.cumulative_core_ticks,
                    (unsigned long long)expected_ticks,
                    result.audio_produced_samples, expected_samples,
                    (unsigned)result.video_valid, (unsigned)result.audio_valid);
    }
    (void)snprintf(description, sizeof(description),
                   "v2 frame %llu is one frame with exact cumulative ticks",
                   (unsigned long long)frame);
    check(frame_ok, description);
    if (frame == 9U && frame_ok != 0) ninth_succeeded = 1;
  }
  check(ninth_succeeded != 0, "the v2 session advances past the ninth frame");
  check(lf_destroy(&instance) == LF_OK && instance == NULL,
        "destroy the v2 long-session instance");
  return 1;
}

static int run_v1_capped_session(const uint8_t *boot, const uint8_t *cart) {
  static uint8_t envelope[ENVELOPE_BYTES];
  static uint8_t video[VIDEO_BYTES];
  static int16_t audio[MAX_AUDIO_SAMPLES];
  lf_load_request load_request = {0};
  lf_load_result load = {.struct_size = sizeof(load)};
  lf_instance *instance = NULL;
  lf_status status = LF_OK;
  uint64_t frame = 0U;

  make_envelope(envelope, boot, cart, FIXTURE_BYTES);
  load_request.struct_size = sizeof(load_request);
  load_request.content_data = envelope;
  load_request.content_size_bytes = ENVELOPE_BYTES;
  status = lf_create(BALLERCADE_PROFILE_ID_V1, NULL, &instance);
  check(status == LF_OK && instance != NULL, "create the v1 capped-session instance");
  if (instance == NULL) return 0;
  check(lf_load(instance, &load_request, &load) == LF_OK && load.loaded == 1U,
        "load the BCF1 envelope on the v1 profile");

  for (frame = 1U; frame <= V1_SESSION_FRAMES; ++frame) {
    lf_run_result result = {.struct_size = sizeof(result)};
    memset(video, 0, sizeof(video));
    memset(audio, 0, sizeof(audio));
    status = advance_one(instance, video, audio, &result);
    check(status == LF_OK && result.actual_units == 1U &&
              result.cumulative_units == frame &&
              result.core_ticks_valid == 0U &&
              result.cumulative_core_ticks == 0U,
          "v1 frame advances with invalid core ticks");
  }

  memset(video, 0x5a, sizeof(video));
  memset(audio, 0x5a, sizeof(audio));
  {
    lf_run_result result = {.struct_size = sizeof(result)};
    status = advance_one(instance, video, audio, &result);
    check(status == LF_LIMIT_EXCEEDED && result.cumulative_units == 8U &&
              result.actual_units == 0U && result.core_ticks_valid == 0U &&
              result.cumulative_core_ticks == 0U,
          "refuse the v1 ninth frame with unchanged progress");
  }
  {
    int untouched = 1;
    for (size_t index = 0U; index < sizeof(video); ++index) {
      if (video[index] != 0x5aU) untouched = 0;
    }
    for (size_t index = 0U; index < MAX_AUDIO_SAMPLES; ++index) {
      if (audio[index] != (int16_t)0x5a5a) untouched = 0;
    }
    check(untouched != 0, "the refused v1 ninth frame writes no output");
  }
  check(lf_destroy(&instance) == LF_OK && instance == NULL,
        "destroy the v1 capped-session instance");
  return 1;
}

int main(int argc, char **argv) {
  static uint8_t boot_image[FIXTURE_BYTES];
  static uint8_t cart_image[FIXTURE_BYTES];
  int ok = 1;

  if (argc != 3) {
    (void)fprintf(stderr,
                  "usage: ballercade_libfuturo_long_session BOOT.bin CART.bin\n");
    return 2;
  }
  check(read_exact_file(argv[1], boot_image, sizeof(boot_image)),
        "read the generated firmware fixture exactly");
  check(read_exact_file(argv[2], cart_image, sizeof(cart_image)),
        "read the generated cart fixture exactly");
  if (failed_assertions != 0U) return 1;

  run_v2_long_session(boot_image, cart_image);
  run_v1_capped_session(boot_image, cart_image);
  (void)printf("1..%zu\n", assertion_count);
  if (failed_assertions != 0U) ok = 0;
  return ok ? 0 : 1;
}
