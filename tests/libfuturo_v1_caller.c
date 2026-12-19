#include <libfuturo/libfuturo.h>

#include "ballercade.h"

#include <stddef.h>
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
  CANARY_BYTES = 8
};

#define BALLERCADE_PROFILE_ID "ballercade-astrocade-home-v1"
#define BALLERCADE_PROFILE_ID_V2 "ballercade-astrocade-home-v2"

/* The v1 caller's objects as compiled against the v0.4.0 header. The provider
   must accept these sizes unchanged and must not read or write past them. */
typedef struct lf_input_v1 {
  size_t struct_size;
  uint32_t buttons;
} lf_input_v1;

typedef struct lf_load_request_v1 {
  size_t struct_size;
  const void *content_data;
  size_t content_size_bytes;
  const char *configuration_id;
} lf_load_request_v1;

_Static_assert(sizeof(lf_input_v1) == 16, "v1 lf_input prefix is 16 bytes");
_Static_assert(sizeof(lf_load_request_v1) == 32,
               "v1 lf_load_request prefix is 32 bytes");
_Static_assert(sizeof(lf_create_options) == 32, "v1 lf_create_options size");
_Static_assert(sizeof(lf_profile) == 152, "v1 lf_profile size");
_Static_assert(sizeof(lf_run_request) == 56, "v1 lf_run_request size");
_Static_assert(sizeof(lf_run_result) == 128, "v1 lf_run_result size");
_Static_assert(sizeof(lf_load_result) == 32, "v1 lf_load_result size");
_Static_assert(sizeof(lf_media_info) == 32, "v1 lf_media_info size");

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

/* Place a zeroed object between two canary runs and return the object start. */
static uint8_t *canary_place(uint8_t *buffer, size_t object_bytes) {
  memset(buffer, 0xa5, CANARY_BYTES * 2U + object_bytes);
  memset(buffer + CANARY_BYTES, 0, object_bytes);
  return buffer + CANARY_BYTES;
}

static int canary_intact(const uint8_t *buffer, size_t object_bytes) {
  for (size_t index = 0U; index < CANARY_BYTES; ++index) {
    if (buffer[index] != 0xa5U) return 0;
    if (buffer[CANARY_BYTES + object_bytes + index] != 0xa5U) return 0;
  }
  return 1;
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

static uint64_t expected_frame_ticks(uint64_t frame_number) {
  return (frame_number * UINT64_C(59605) + 1U) / 2U;
}

static size_t expected_cumulative_samples(uint64_t frame_number) {
  const uint64_t ticks = expected_frame_ticks(frame_number);
  return (size_t)((ticks * SAMPLE_RATE_NUMERATOR) / CPU_CLOCK_NUMERATOR);
}

static size_t expected_samples_for_frame(uint64_t frame_number) {
  return expected_cumulative_samples(frame_number) -
         expected_cumulative_samples(frame_number - 1U);
}

int main(int argc, char **argv) {
  static uint8_t boot_image[FIXTURE_BYTES];
  static uint8_t cart_image[FIXTURE_BYTES];
  static uint8_t envelope[ENVELOPE_BYTES];
  static uint8_t provider_video[VIDEO_BYTES];
  static uint8_t native_video[VIDEO_BYTES];
  static int16_t provider_audio[MAX_AUDIO_SAMPLES];
  static int16_t native_audio[MAX_AUDIO_SAMPLES];
  lf_instance *instance = NULL;
  ballercade_machine *native = NULL;
  int ok = 1;

  if (argc != 3) {
    (void)fprintf(stderr,
                  "usage: ballercade_libfuturo_v1_caller BOOT.bin CART.bin\n");
    return 2;
  }
  check(read_exact_file(argv[1], boot_image, sizeof(boot_image)),
        "read generated firmware fixture exactly");
  check(read_exact_file(argv[2], cart_image, sizeof(cart_image)),
        "read generated cart fixture exactly");
  if (failed_assertions != 0U) return 1;

  memcpy(envelope, "BCF1FW00", 8U);
  write_u32_le(envelope + 8U, (uint32_t)FIXTURE_BYTES);
  memcpy(envelope + 12U, "CA00", 4U);
  write_u32_le(envelope + 16U, (uint32_t)FIXTURE_BYTES);
  memcpy(envelope + ENVELOPE_HEADER_BYTES, boot_image, FIXTURE_BYTES);
  memcpy(envelope + ENVELOPE_HEADER_BYTES + FIXTURE_BYTES, cart_image,
         FIXTURE_BYTES);

  {
    _Alignas(max_align_t)
    uint8_t buffer[CANARY_BYTES * 2U + sizeof(lf_profile)];
    lf_profile *profile =
        (lf_profile *)(void *)canary_place(buffer, sizeof(*profile));
    lf_status status = LF_INVALID_ARGUMENT;
    profile->struct_size = sizeof(*profile);
    status = lf_get_profile(BALLERCADE_PROFILE_ID, NULL, profile);
    check(status == LF_OK, "accept a v1-sized profile query");
    check(canary_intact(buffer, sizeof(*profile)),
          "profile query keeps both canaries");
    check(profile->profile_id != NULL &&
              strcmp(profile->profile_id, BALLERCADE_PROFILE_ID) == 0 &&
              profile->api_revision == 1U &&
              profile->behavior_revision == 5U &&
              profile->max_guest_units == 8U,
          "report the unchanged v1 profile values");
  }

  {
    _Alignas(max_align_t)
    uint8_t buffer[CANARY_BYTES * 2U + sizeof(lf_create_options)];
    lf_create_options *options =
        (lf_create_options *)(void *)canary_place(buffer, sizeof(*options));
    lf_status status = LF_INVALID_ARGUMENT;
    options->struct_size = sizeof(*options);
    status = lf_create(BALLERCADE_PROFILE_ID, options, &instance);
    check(status == LF_OK && instance != NULL,
          "accept v1-sized create options");
    check(canary_intact(buffer, sizeof(*options)),
          "create keeps both canaries");
  }
  if (instance == NULL) {
    (void)printf("1..%zu\n", assertion_count);
    return 1;
  }

  {
    _Alignas(max_align_t)
    uint8_t buffer[CANARY_BYTES * 2U + sizeof(lf_load_request_v1)];
    lf_load_request_v1 *request =
        (lf_load_request_v1 *)(void *)canary_place(buffer, sizeof(*request));
    lf_load_result result = {.struct_size = sizeof(result)};
    lf_status status = LF_INVALID_ARGUMENT;
    request->struct_size = sizeof(*request);
    request->content_data = envelope;
    request->content_size_bytes = ENVELOPE_BYTES;
    request->configuration_id = NULL;
    status = lf_load(instance, (const lf_load_request *)(const void *)request,
                     &result);
    check(status == LF_OK && result.loaded == 1U &&
              result.content_size_bytes == ENVELOPE_BYTES,
          "load the BCF1 envelope through a v1-sized request");
    check(canary_intact(buffer, sizeof(*request)),
          "load keeps both canaries");
  }

  {
    _Alignas(max_align_t)
    uint8_t buffer[CANARY_BYTES * 2U + sizeof(lf_input_v1)];
    lf_input_v1 *input =
        (lf_input_v1 *)(void *)canary_place(buffer, sizeof(*input));
    input->struct_size = 8U;
    input->buttons = 3U;
    check(lf_set_input(instance, (const lf_input *)(const void *)input) ==
              LF_INVALID_ARGUMENT,
          "reject an input struct_size below the v1 prefix");
    check(canary_intact(buffer, sizeof(*input)),
          "rejected short input keeps both canaries");
    input->struct_size = sizeof(*input);
    input->buttons = 4U;
    check(lf_set_input(instance, (const lf_input *)(const void *)input) ==
              LF_INVALID_ARGUMENT,
          "reject a button bit outside the v1 mask");
    check(canary_intact(buffer, sizeof(*input)),
          "rejected button keeps both canaries");
    input->buttons = 3U;
    check(lf_set_input(instance, (const lf_input *)(const void *)input) ==
              LF_OK,
          "accept a 16-byte v1 input");
    check(canary_intact(buffer, sizeof(*input)),
          "accepted input keeps both canaries");
  }

  {
    /* A 32-byte input carrying a nonzero device tail is refused by v1. */
    _Alignas(max_align_t)
    uint8_t buffer[CANARY_BYTES * 2U + sizeof(lf_input)];
    uint32_t tail_values[1] = {0U};
    lf_input_value tail_value = {
        .struct_size = sizeof(tail_value),
        .device_id = 1U,
        .value_count = 1U,
        .values = tail_values,
    };
    lf_input *tail =
        (lf_input *)(void *)canary_place(buffer, sizeof(*tail));
    tail->struct_size = sizeof(*tail);
    tail->buttons = 0U;
    tail->value_count = 1U;
    tail->values = &tail_value;
    check(lf_set_input(instance, tail) == LF_INVALID_ARGUMENT,
          "reject a nonzero device tail on the v1 profile");
    check(canary_intact(buffer, sizeof(*tail)),
          "rejected device tail keeps both canaries");
  }

  native = ballercade_create();
  check(native != NULL, "create an independent native machine");
  if (native != NULL) {
    const ballercade_span firmware = {.data = boot_image,
                                      .size = FIXTURE_BYTES};
    const ballercade_span cart = {.data = cart_image, .size = FIXTURE_BYTES};
    check(ballercade_load(native, BALLERCADE_PROFILE_ID, firmware, cart) ==
              BALLERCADE_OK,
          "load the same firmware and cart into the native machine");
  }

  for (uint64_t frame = 1U; frame <= 2U && native != NULL; ++frame) {
    const uint32_t buttons = frame == 1U ? 3U : 1U;
    const size_t expected_samples = expected_samples_for_frame(frame);
    const size_t expected_extent =
        (size_t)(VIDEO_HEIGHT - 1) * (size_t)VIDEO_STRIDE +
        (size_t)VIDEO_STRIDE;
    _Alignas(max_align_t)
    uint8_t input_buffer[CANARY_BYTES * 2U + sizeof(lf_input_v1)];
    _Alignas(max_align_t)
    uint8_t request_buffer[CANARY_BYTES * 2U + sizeof(lf_run_request)];
    _Alignas(max_align_t)
    uint8_t result_buffer[CANARY_BYTES * 2U + sizeof(lf_run_result)];
    lf_input_v1 *input =
        (lf_input_v1 *)(void *)canary_place(input_buffer, sizeof(*input));
    lf_run_request *request =
        (lf_run_request *)(void *)canary_place(request_buffer,
                                               sizeof(*request));
    lf_run_result *result =
        (lf_run_result *)(void *)canary_place(result_buffer, sizeof(*result));
    lf_status status = LF_INVALID_ARGUMENT;
    size_t audio_bytes = 0U;

    input->struct_size = sizeof(*input);
    input->buttons = buttons;
    check(lf_set_input(instance, (const lf_input *)(const void *)input) ==
              LF_OK,
          "set v1-sized input before the frame");
    check(canary_intact(input_buffer, sizeof(*input)),
          "frame input keeps both canaries");

    memset(provider_video, 0, sizeof(provider_video));
    memset(provider_audio, 0, sizeof(provider_audio));
    request->struct_size = sizeof(*request);
    request->work_units = 1U;
    request->video_data = provider_video;
    request->video_capacity_bytes = sizeof(provider_video);
    request->video_stride_bytes = (size_t)VIDEO_STRIDE;
    request->audio_data = provider_audio;
    request->audio_capacity_samples = MAX_AUDIO_SAMPLES;
    result->struct_size = sizeof(*result);
    status = lf_advance(instance, (const lf_run_request *)(const void *)request,
                        (lf_run_result *)(void *)result);
    check(status == LF_OK && result->actual_units == 1U &&
              result->video_valid == 1U && result->audio_valid == 1U,
          "advance one frame through v1-sized request and result");
    check(canary_intact(request_buffer, sizeof(*request)) &&
              canary_intact(result_buffer, sizeof(*result)),
          "advance keeps request and result canaries");
    check(result->audio_produced_samples == expected_samples,
          "report the audio sample count from the frame formula");
    check(result->video_extent_bytes == expected_extent,
          "report the video extent from the stride formula");

    {
      ballercade_input native_input = {0};
      ballercade_advance_request native_request = {0};
      ballercade_advance_result native_result = {0};
      for (size_t port = 0U; port < 4U; ++port) {
        native_input.rotary[port] = 128U;
      }
      if ((buttons & 1U) != 0U) {
        native_input.ports[0] |= BALLERCADE_PLAYER_RIGHT;
      }
      if ((buttons & 2U) != 0U) {
        native_input.ports[0] |= BALLERCADE_PLAYER_TRIGGER;
      }
      memset(native_video, 0, sizeof(native_video));
      memset(native_audio, 0, sizeof(native_audio));
      native_request.tstates = BALLERCADE_MAX_ADVANCE_TSTATES;
      native_request.input = &native_input;
      native_request.rgb24 = native_video;
      native_request.rgb24_capacity = sizeof(native_video);
      native_request.mono_s16 = native_audio;
      native_request.mono_s16_capacity = MAX_AUDIO_SAMPLES;
      native_result = ballercade_advance(native, &native_request);
      check(native_result.status == BALLERCADE_OK &&
                native_result.frame_complete &&
                native_result.audio_samples == expected_samples,
            "advance the native machine for the same frame");
      check(memcmp(provider_video, native_video, sizeof(provider_video)) == 0,
            "match the native RGB24 frame byte for byte");
      audio_bytes = result->audio_produced_samples * sizeof(int16_t);
      check(audio_bytes <= sizeof(provider_audio) &&
                native_result.audio_samples ==
                    result->audio_produced_samples &&
                memcmp(provider_audio, native_audio, audio_bytes) == 0,
            "match the native S16 audio byte for byte");
    }
  }

  {
    /* The v1 promise covers every provider profile, not only Ballercade. */
    static const uint8_t synthetic_content[4] = {'L', 'F', 'T', '1'};
    lf_instance *synthetic = NULL;
    lf_input_v1 synthetic_input = {.struct_size = sizeof(lf_input_v1),
                                   .buttons = 0U};
    lf_load_request_v1 synthetic_request = {0};
    lf_load_result synthetic_load = {.struct_size = sizeof(synthetic_load)};

    check(lf_create("synthetic-v1", NULL, &synthetic) == LF_OK &&
              synthetic != NULL,
          "create an existing profile with v1-sized options");
    if (synthetic != NULL) {
      synthetic_request.struct_size = sizeof(synthetic_request);
      synthetic_request.content_data = synthetic_content;
      synthetic_request.content_size_bytes = sizeof(synthetic_content);
      synthetic_request.configuration_id = NULL;
      check(lf_load(synthetic,
                    (const lf_load_request *)(const void *)&synthetic_request,
                    &synthetic_load) == LF_OK &&
                synthetic_load.loaded == 1U,
            "load an existing profile through a 32-byte request");
      check(lf_set_input(synthetic,
                         (const lf_input *)(const void *)&synthetic_input) ==
                LF_OK,
            "set a 16-byte input on an existing profile");
      check(lf_destroy(&synthetic) == LF_OK && synthetic == NULL,
            "destroy the existing-profile instance");
    }
  }

  check(lf_destroy(&instance) == LF_OK && instance == NULL,
        "destroy the v1 caller instance");

  {
    /* The same v1-sized objects drive the v2 profile. */
    lf_instance *v2 = NULL;
    ballercade_machine *native_v2 = NULL;
    _Alignas(max_align_t)
    uint8_t input_buffer[CANARY_BYTES * 2U + sizeof(lf_input_v1)];
    _Alignas(max_align_t)
    uint8_t request_buffer[CANARY_BYTES * 2U + sizeof(lf_load_request_v1)];
    uint8_t video[VIDEO_BYTES];
    uint8_t native_v2_video[VIDEO_BYTES];
    int16_t audio[MAX_AUDIO_SAMPLES];
    int16_t native_v2_audio[MAX_AUDIO_SAMPLES];
    lf_input_v1 *v2_input =
        (lf_input_v1 *)(void *)canary_place(input_buffer, sizeof(*v2_input));
    lf_load_request_v1 *v2_request = (lf_load_request_v1 *)(void *)
        canary_place(request_buffer, sizeof(*v2_request));
    lf_load_result load = {.struct_size = sizeof(load)};
    const uint32_t buttons = 3U;

    check(lf_create(BALLERCADE_PROFILE_ID_V2, NULL, &v2) == LF_OK &&
              v2 != NULL,
          "create the v2 profile with v1-sized objects");
    if (v2 != NULL) {
      v2_request->struct_size = sizeof(*v2_request);
      v2_request->content_data = envelope;
      v2_request->content_size_bytes = ENVELOPE_BYTES;
      v2_request->configuration_id = NULL;
      check(lf_load(v2, (const lf_load_request *)(const void *)v2_request,
                    &load) == LF_OK &&
                load.loaded == 1U,
            "load BCF1 through a 32-byte request on the v2 profile");
      check(canary_intact(request_buffer, sizeof(*v2_request)),
            "v2 load keeps both request canaries");

      v2_input->struct_size = sizeof(*v2_input);
      v2_input->buttons = buttons;
      check(lf_set_input(v2, (const lf_input *)(const void *)v2_input) ==
                LF_OK,
            "set a 16-byte input on the v2 profile");
      check(canary_intact(input_buffer, sizeof(*v2_input)),
            "v2 input keeps both canaries");

      native_v2 = ballercade_create();
      check(native_v2 != NULL,
            "create an independent native machine for the v2 frame");
      if (native_v2 != NULL) {
        const ballercade_span firmware = {.data = boot_image,
                                          .size = FIXTURE_BYTES};
        const ballercade_span cart = {.data = cart_image,
                                      .size = FIXTURE_BYTES};
        check(ballercade_load(native_v2, BALLERCADE_PROFILE_ID, firmware,
                              cart) == BALLERCADE_OK,
              "load the native machine for the v2 frame");
      }

      {
        _Alignas(max_align_t)
        uint8_t run_buffer[CANARY_BYTES * 2U + sizeof(lf_run_request)];
        _Alignas(max_align_t)
        uint8_t result_buffer[CANARY_BYTES * 2U + sizeof(lf_run_result)];
        lf_run_request *run =
            (lf_run_request *)(void *)canary_place(run_buffer, sizeof(*run));
        lf_run_result *result = (lf_run_result *)(void *)canary_place(
            result_buffer, sizeof(*result));
        memset(video, 0, sizeof(video));
        memset(audio, 0, sizeof(audio));
        run->struct_size = sizeof(*run);
        run->work_units = 1U;
        run->video_data = video;
        run->video_capacity_bytes = sizeof(video);
        run->video_stride_bytes = (size_t)VIDEO_STRIDE;
        run->audio_data = audio;
        run->audio_capacity_samples = MAX_AUDIO_SAMPLES;
        result->struct_size = sizeof(*result);
        check(lf_advance(v2, run, result) == LF_OK &&
                  result->actual_units == 1U,
              "advance the v2 profile through a v1-sized request");
        check(canary_intact(run_buffer, sizeof(*run)) &&
                  canary_intact(result_buffer, sizeof(*result)),
              "v2 advance keeps request and result canaries");
      }

      if (native_v2 != NULL) {
        ballercade_input native_input = {0};
        ballercade_advance_request native_request = {0};
        ballercade_advance_result native_result = {0};
        for (size_t port = 0U; port < 4U; ++port) {
          native_input.rotary[port] = 128U;
        }
        if ((buttons & 1U) != 0U) {
          native_input.ports[0] |= BALLERCADE_PLAYER_RIGHT;
        }
        if ((buttons & 2U) != 0U) {
          native_input.ports[0] |= BALLERCADE_PLAYER_TRIGGER;
        }
        memset(native_v2_video, 0, sizeof(native_v2_video));
        memset(native_v2_audio, 0, sizeof(native_v2_audio));
        native_request.tstates = BALLERCADE_MAX_ADVANCE_TSTATES;
        native_request.input = &native_input;
        native_request.rgb24 = native_v2_video;
        native_request.rgb24_capacity = sizeof(native_v2_video);
        native_request.mono_s16 = native_v2_audio;
        native_request.mono_s16_capacity = MAX_AUDIO_SAMPLES;
        native_result = ballercade_advance(native_v2, &native_request);
        check(native_result.status == BALLERCADE_OK &&
                  native_result.frame_complete,
              "advance the native machine for the v2 frame");
        check(memcmp(video, native_v2_video, sizeof(video)) == 0,
              "match the native RGB24 frame byte for byte on the v2 profile");
      }

      {
        lf_instance *typed = NULL;
        uint8_t typed_video[VIDEO_BYTES];
        int16_t typed_audio[MAX_AUDIO_SAMPLES];
        lf_media_slot slots[2] = {
            {.struct_size = sizeof(lf_media_slot),
             .slot_id = "firmware",
             .data = boot_image,
             .size_bytes = FIXTURE_BYTES},
            {.struct_size = sizeof(lf_media_slot),
             .slot_id = "cart",
             .data = cart_image,
             .size_bytes = FIXTURE_BYTES},
        };
        lf_load_request typed_request = {
            .struct_size = sizeof(typed_request),
            .slot_count = 2U,
            .slots = slots,
        };
        lf_load_result typed_load = {.struct_size = sizeof(typed_load)};
        check(lf_create(BALLERCADE_PROFILE_ID_V2, NULL, &typed) == LF_OK &&
                  typed != NULL,
              "create a typed-span instance on the v2 profile");
        if (typed != NULL) {
          check(lf_load(typed, &typed_request, &typed_load) == LF_OK &&
                    typed_load.loaded == 1U,
                "load separate typed spans on the v2 profile");
          v2_input->struct_size = sizeof(*v2_input);
          v2_input->buttons = buttons;
          check(lf_set_input(typed,
                             (const lf_input *)(const void *)v2_input) ==
                    LF_OK,
                "set the same v1-sized input on the typed instance");
          memset(typed_video, 0, sizeof(typed_video));
          memset(typed_audio, 0, sizeof(typed_audio));
          {
            lf_run_request typed_run = {
                .struct_size = sizeof(typed_run),
                .work_units = 1U,
                .video_data = typed_video,
                .video_capacity_bytes = sizeof(typed_video),
                .video_stride_bytes = (size_t)VIDEO_STRIDE,
                .audio_data = typed_audio,
                .audio_capacity_samples = MAX_AUDIO_SAMPLES,
            };
            lf_run_result typed_result = {.struct_size = sizeof(typed_result)};
            check(lf_advance(typed, &typed_run, &typed_result) == LF_OK &&
                      typed_result.actual_units == 1U,
                  "advance the typed-span instance");
          }
          check(memcmp(video, typed_video, sizeof(video)) == 0,
                "typed 8 KiB spans match the BCF1 frame");
        }
        check(lf_destroy(&typed) == LF_OK && typed == NULL,
              "destroy the typed-span instance");
      }
    }
    check(lf_destroy(&v2) == LF_OK && v2 == NULL,
          "destroy the v2 profile instance");
    ballercade_destroy(native_v2);
  }

  ballercade_destroy(native);
  (void)printf("1..%zu\n", assertion_count);
  if (failed_assertions != 0U) ok = 0;
  return ok ? 0 : 1;
}
