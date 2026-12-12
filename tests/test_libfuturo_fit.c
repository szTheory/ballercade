#include "ballercade.h"
#include "libfuturo_projection.h"

#include <libfuturo/libfuturo.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
  FIXTURE_BYTES = 8192,
  ENVELOPE_HEADER_BYTES = 20,
  SDK_VIDEO_BYTES = 4,
  SDK_AUDIO_SAMPLES = 8
};

#define FIT_NATIVE_AUDIO_CAPACITY \
  (((size_t)BALLERCADE_MAX_ADVANCE_TSTATES * 384000u) / \
       BALLERCADE_CPU_CLOCK_NUMERATOR + 1u)

static size_t assertions;
static int all_passed = 1;

static void tap_assert(int passed, const char *name) {
  assertions++;
  (void)printf("%s %zu - %s\n", passed ? "ok" : "not ok", assertions, name);
  if (!passed) all_passed = 0;
}

static int read_fixture(const char *path, uint8_t bytes[FIXTURE_BYTES]) {
  FILE *file = fopen(path, "rb");
  long length = 0;
  int valid = 0;
  if (file == NULL) return 0;
  if (fseek(file, 0L, SEEK_END) == 0 &&
      (length = ftell(file)) == (long)FIXTURE_BYTES &&
      fseek(file, 0L, SEEK_SET) == 0 &&
      fread(bytes, 1u, FIXTURE_BYTES, file) == FIXTURE_BYTES &&
      fgetc(file) == EOF && ferror(file) == 0) {
    valid = 1;
  }
  if (fclose(file) != 0) valid = 0;
  return valid;
}

static void write_u32_le(uint8_t *destination, uint32_t value) {
  destination[0] = (uint8_t)value;
  destination[1] = (uint8_t)(value >> 8u);
  destination[2] = (uint8_t)(value >> 16u);
  destination[3] = (uint8_t)(value >> 24u);
}

static uint8_t *make_envelope(const uint8_t firmware[FIXTURE_BYTES],
                              const uint8_t cart[FIXTURE_BYTES]) {
  uint8_t *envelope = calloc(BALLERCADE_FIT_ENVELOPE_BYTES, 1u);
  if (envelope == NULL) return NULL;
  memcpy(envelope, "BCF1FW00", 8u);
  write_u32_le(envelope + 8u, FIXTURE_BYTES);
  memcpy(envelope + 12u, "CA00", 4u);
  write_u32_le(envelope + 16u, FIXTURE_BYTES);
  memcpy(envelope + ENVELOPE_HEADER_BYTES, firmware, FIXTURE_BYTES);
  memcpy(envelope + ENVELOPE_HEADER_BYTES + FIXTURE_BYTES, cart,
         FIXTURE_BYTES);
  return envelope;
}

static ballercade_advance_result run_native_frame(
    ballercade_machine *machine, const ballercade_input *input,
    uint8_t video[BALLERCADE_VIDEO_BYTES],
    int16_t audio[FIT_NATIVE_AUDIO_CAPACITY]) {
  ballercade_advance_request request = {
      .tstates = BALLERCADE_MAX_ADVANCE_TSTATES,
      .input = input,
      .rgb24 = video,
      .rgb24_capacity = BALLERCADE_VIDEO_BYTES,
      .mono_s16 = audio,
      .mono_s16_capacity = FIT_NATIVE_AUDIO_CAPACITY,
  };
  return ballercade_advance(machine, &request);
}

static int padded_video_matches(const uint8_t *padded, size_t stride,
                                const uint8_t packed[BALLERCADE_VIDEO_BYTES]) {
  for (size_t row = 0u; row < BALLERCADE_VIDEO_HEIGHT; ++row) {
    if (memcmp(padded + row * stride,
               packed + row * (size_t)BALLERCADE_VIDEO_STRIDE,
               BALLERCADE_VIDEO_STRIDE) != 0) {
      return 0;
    }
    if (row + 1u < BALLERCADE_VIDEO_HEIGHT) {
      for (size_t padding = BALLERCADE_VIDEO_STRIDE; padding < stride;
           ++padding) {
        if (padded[row * stride + padding] != 0xa5u) return 0;
      }
    }
  }
  return 1;
}

static void run_fit_request(ballercade_fit_instance *instance,
                            uint32_t work_units, uint32_t buttons,
                            uint8_t *video, size_t video_capacity,
                            size_t video_stride, int16_t *audio,
                            size_t audio_capacity,
                            ballercade_fit_result *out) {
  ballercade_fit_request request = {
      .struct_size = sizeof(request),
      .work_units = work_units,
      .buttons = buttons,
      .video_data = video,
      .video_capacity_bytes = video_capacity,
      .video_stride_bytes = video_stride,
      .audio_data = audio,
      .audio_capacity_samples = audio_capacity,
  };
  *out = ballercade_fit_advance(instance, &request);
}

static int all_bytes_are(const uint8_t *bytes, size_t size, uint8_t value) {
  for (size_t index = 0u; index < size; ++index) {
    if (bytes[index] != value) return 0;
  }
  return 1;
}

static void test_sdk_control(void) {
  static const struct {
    lf_capability capability;
    const char *name;
  } capabilities[] = {
      {LF_CAP_LOGICAL_INPUT, "logical input"},
      {LF_CAP_BOUNDED_EXECUTION, "bounded execution"},
      {LF_CAP_SOFTWARE_VIDEO, "software video"},
      {LF_CAP_AUDIO, "audio"},
  };
  lf_profile profile = {.struct_size = sizeof(profile)};
  lf_instance *instance = NULL;
  uint8_t video[SDK_VIDEO_BYTES] = {0};
  int16_t audio[SDK_AUDIO_SAMPLES] = {0};
  lf_status profile_status =
      lf_get_profile("synthetic-v1", NULL, &profile);
  tap_assert(profile_status == LF_OK && profile.profile_id != NULL &&
                 strcmp(profile.profile_id, "synthetic-v1") == 0 &&
                 profile.core_id != NULL &&
                 strcmp(profile.core_id, "synthetic") == 0 &&
                 profile.build_id != NULL && profile.build_id[0] != '\0' &&
                 profile.effective_configuration_id != NULL &&
                 strcmp(profile.effective_configuration_id,
                        "synthetic-default") == 0 &&
                 profile.video_format == LF_VIDEO_GRAY8 &&
                 profile.video_width == 2u && profile.video_height == 2u &&
                 profile.audio_encoding == LF_AUDIO_S16_NATIVE &&
                 profile.audio_channels == 1u &&
                 profile.audio_rate_numerator == 8000u &&
                 profile.time_unit == LF_TIME_SYNTHETIC_STEP &&
                 profile.max_work_units == 4u &&
                 profile.max_guest_units == 8u &&
                 profile.max_overshoot_units == 0u,
             "actual pinned SDK reports its synthetic-v1 default contract");
  (void)printf("# libfuturo source=%s profile=%s core=%s build=%s api=%u behavior=%u\n",
               BALLERCADE_LIBFUTURO_COMMIT,
               profile.profile_id == NULL ? "(none)" : profile.profile_id,
               profile.core_id == NULL ? "(none)" : profile.core_id,
               profile.build_id == NULL ? "(none)" : profile.build_id,
               profile.api_revision, profile.behavior_revision);

  int capabilities_ok = profile_status == LF_OK;
  for (size_t index = 0u;
       index < sizeof(capabilities) / sizeof(capabilities[0]); ++index) {
    uint32_t supported = 0u;
    lf_status status = lf_get_capability("synthetic-v1", NULL,
                                         capabilities[index].capability,
                                         &supported);
    if (status != LF_OK || supported != 1u) capabilities_ok = 0;
  }
  tap_assert(capabilities_ok,
             "actual pinned SDK supports the four selected host capabilities");

  lf_status create_status = lf_create("synthetic-v1", NULL, &instance);
  tap_assert(create_status == LF_OK && instance != NULL,
             "actual pinned SDK creates its synthetic control instance");
  lf_load_request load_request = {
      .struct_size = sizeof(load_request),
      .content_data = "LFT1",
      .content_size_bytes = 4u,
  };
  lf_load_result load_result = {.struct_size = sizeof(load_result)};
  lf_status load_status = instance == NULL ? LF_RESOURCE_EXHAUSTED :
      lf_load(instance, &load_request, &load_result);
  tap_assert(load_status == LF_OK && load_result.loaded == 1u &&
                 load_result.content_size_bytes == 4u &&
                 load_result.effective_configuration_id != NULL &&
                 strcmp(load_result.effective_configuration_id,
                        "synthetic-default") == 0,
             "actual pinned SDK loads the documented four-byte LFT1 control");

  lf_input input = {.struct_size = sizeof(input), .buttons = 3u};
  lf_status input_status = instance == NULL ? LF_RESOURCE_EXHAUSTED :
      lf_set_input(instance, &input);
  lf_run_request run_request = {
      .struct_size = sizeof(run_request),
      .work_units = 4u,
      .video_data = video,
      .video_capacity_bytes = sizeof(video),
      .video_stride_bytes = 2u,
      .audio_data = audio,
      .audio_capacity_samples =
          sizeof(audio) / sizeof(audio[0]),
  };
  lf_run_result run_result = {.struct_size = sizeof(run_result)};
  lf_status advance_status = instance == NULL ? LF_RESOURCE_EXHAUSTED :
      lf_advance(instance, &run_request, &run_result);
  tap_assert(input_status == LF_OK && advance_status == LF_OK &&
                 run_result.requested_units == 4u &&
                 run_result.actual_units == 4u &&
                 run_result.cumulative_units == 4u &&
                 run_result.sampled_buttons == 3u &&
                 run_result.overshoot_units == 0u &&
                 run_result.video_format == LF_VIDEO_GRAY8 &&
                 run_result.video_extent_bytes == 4u &&
                 run_result.audio_produced_samples == 8u &&
                 video[0] == 4u && video[1] == 16u &&
                 video[2] == 3u && video[3] == 20u &&
                 audio[0] == 64 && audio[1] == -64 &&
                 audio[6] == 256 && audio[7] == -256,
             "actual pinned SDK accounts bounded work and emits Gray8/S16 bytes");

  lf_profile rejected_profile = {.struct_size = sizeof(rejected_profile)};
  lf_status unknown_profile = lf_get_profile(
      BALLERCADE_FIT_PROFILE_ID, NULL, &rejected_profile);
  uint32_t supported = UINT32_MAX;
  lf_status unknown_capability = lf_get_capability(
      BALLERCADE_FIT_PROFILE_ID, NULL, LF_CAP_SOFTWARE_VIDEO, &supported);
  lf_instance *rejected_instance = NULL;
  lf_status rejected_create = lf_create(
      BALLERCADE_FIT_PROFILE_ID, NULL, &rejected_instance);
  tap_assert(unknown_profile == LF_INVALID_ARGUMENT &&
                 unknown_capability == LF_INVALID_ARGUMENT &&
                 supported == 0u && rejected_create == LF_INVALID_ARGUMENT &&
                 rejected_instance == NULL,
             "actual SDK rejects the proposed Ballercade profile identifier");
  lf_profile bad_configuration = {.struct_size = sizeof(bad_configuration)};
  lf_status rejected_configuration = lf_get_profile(
      "synthetic-v1", "synthetic-default", &bad_configuration);
  tap_assert(unknown_profile == LF_INVALID_ARGUMENT &&
                 rejected_configuration == LF_UNSUPPORTED &&
                 bad_configuration.profile_id == NULL,
             "an absent profile differs from a rejected existing-profile configuration");
  (void)lf_destroy(&instance);
}

static void test_sdk_boundaries(void) {
  lf_profile profile = {.struct_size = sizeof(profile)};
  lf_status null_profile = lf_get_profile(NULL, NULL, &profile);
  lf_status unknown_profile =
      lf_get_profile("missing-profile-v1", NULL, &profile);
  tap_assert(null_profile == LF_INVALID_ARGUMENT &&
                 unknown_profile == LF_INVALID_ARGUMENT &&
                 profile.profile_id == NULL,
             "pinned SDK rejects null and absent profile identifiers");
  lf_status rejected_configuration = lf_get_profile(
      "synthetic-v1", "missing-configuration-v1", &profile);
  tap_assert(rejected_configuration == LF_UNSUPPORTED &&
                 profile.profile_id == NULL,
             "pinned SDK distinguishes an unsupported configuration");

  uint32_t supported = UINT32_MAX;
  lf_status absent_capability = lf_get_capability(
      "missing-profile-v1", NULL, LF_CAP_SOFTWARE_VIDEO, &supported);
  tap_assert(absent_capability == LF_INVALID_ARGUMENT && supported == 0u,
             "pinned capability lookup clears support for an absent profile");
  supported = UINT32_MAX;
  lf_status unsupported_capability = lf_get_capability(
      "synthetic-v1", NULL, LF_CAP_SNAPSHOT, &supported);
  tap_assert(unsupported_capability == LF_UNSUPPORTED && supported == 0u,
             "pinned SDK reports an unsupported capability as unavailable");
  supported = UINT32_MAX;
  lf_status bad_capability = lf_get_capability(
      "synthetic-v1", NULL, (lf_capability)99, &supported);
  tap_assert(bad_capability == LF_INVALID_ARGUMENT && supported == 0u,
             "pinned SDK rejects an unknown capability enum");

  lf_instance *instance = NULL;
  lf_status create_status = lf_create("synthetic-v1", NULL, &instance);
  const uint8_t lft1[4] = {'L', 'F', 'T', '1'};
  lf_load_request load_request = {
      .struct_size = sizeof(load_request),
      .content_data = lft1,
      .content_size_bytes = sizeof(lft1),
  };
  lf_load_result load_result = {.struct_size = sizeof(load_result)};
  lf_status load_status = instance == NULL ? LF_RESOURCE_EXHAUSTED :
      lf_load(instance, &load_request, &load_result);
  tap_assert(create_status == LF_OK && instance != NULL &&
                 load_status == LF_OK && load_result.loaded == 1u,
             "pinned boundary control creates and loads synthetic-v1");

  uint8_t video[4];
  int16_t audio[8];
  memset(video, 0xa5, sizeof(video));
  for (size_t index = 0u; index < 8u; ++index) audio[index] = 1234;
  lf_run_request run = {
      .struct_size = sizeof(run),
      .work_units = 0u,
  };
  lf_run_result result = {.struct_size = sizeof(result)};
  lf_status status = instance == NULL ? LF_RESOURCE_EXHAUSTED :
      lf_advance(instance, &run, &result);
  tap_assert(status == LF_OK && result.requested_units == 0u &&
                 result.actual_units == 0u && result.cumulative_units == 0u &&
                 result.stop_reason == LF_STOP_BUDGET_REACHED,
             "pinned SDK accepts zero work without output buffers");

  run.work_units = 4u;
  run.video_data = video;
  run.video_capacity_bytes = sizeof(video) - 1u;
  run.video_stride_bytes = 2u;
  run.audio_data = audio;
  run.audio_capacity_samples = sizeof(audio) / sizeof(audio[0]);
  result = (lf_run_result){.struct_size = sizeof(result)};
  status = instance == NULL ? LF_RESOURCE_EXHAUSTED :
      lf_advance(instance, &run, &result);
  tap_assert(status == LF_BUFFER_TOO_SMALL && result.cumulative_units == 0u &&
                 video[0] == 0xa5u && audio[0] == 1234,
             "pinned SDK rejects one-byte-short Gray8 output transactionally");

  run.video_capacity_bytes = sizeof(video);
  run.audio_capacity_samples = 7u;
  result = (lf_run_result){.struct_size = sizeof(result)};
  status = instance == NULL ? LF_RESOURCE_EXHAUSTED :
      lf_advance(instance, &run, &result);
  tap_assert(status == LF_BUFFER_TOO_SMALL && result.cumulative_units == 0u &&
                 video[0] == 0xa5u && audio[0] == 1234,
             "pinned SDK rejects one-sample-short S16 output transactionally");

  run.audio_capacity_samples = sizeof(audio) / sizeof(audio[0]);
  result = (lf_run_result){.struct_size = sizeof(result)};
  status = instance == NULL ? LF_RESOURCE_EXHAUSTED :
      lf_advance(instance, &run, &result);
  tap_assert(status == LF_OK && result.requested_units == 4u &&
                 result.actual_units == 4u && result.cumulative_units == 4u &&
                 result.video_format == LF_VIDEO_GRAY8 &&
                 result.video_extent_bytes == sizeof(video) &&
                 result.audio_encoding == LF_AUDIO_S16_NATIVE &&
                 result.audio_produced_samples == 8u,
             "pinned SDK accepts exact Gray8/S16 extents at its call limit");

  run.work_units = 5u;
  result = (lf_run_result){.struct_size = sizeof(result)};
  status = instance == NULL ? LF_RESOURCE_EXHAUSTED :
      lf_advance(instance, &run, &result);
  tap_assert(status == LF_LIMIT_EXCEEDED && result.cumulative_units == 4u,
             "pinned SDK rejects work one above its per-call maximum");

  run.work_units = 4u;
  result = (lf_run_result){.struct_size = sizeof(result)};
  status = instance == NULL ? LF_RESOURCE_EXHAUSTED :
      lf_advance(instance, &run, &result);
  tap_assert(status == LF_OK && result.cumulative_units == 8u,
             "pinned SDK reaches its cumulative synthetic work bound");
  run.work_units = 1u;
  result = (lf_run_result){.struct_size = sizeof(result)};
  status = instance == NULL ? LF_RESOURCE_EXHAUSTED :
      lf_advance(instance, &run, &result);
  tap_assert(status == LF_LIMIT_EXCEEDED && result.cumulative_units == 8u,
             "pinned SDK refuses positive work beyond its cumulative bound");
  (void)lf_destroy(&instance);
}

static void test_projection_happy_path(const char *boot_path,
                                       const char *cart_path) {
  uint8_t firmware[FIXTURE_BYTES];
  uint8_t cart[FIXTURE_BYTES];
  int fixtures_ok = read_fixture(boot_path, firmware) &&
                    read_fixture(cart_path, cart);
  tap_assert(fixtures_ok,
             "generated firmware and cart are separate exact 8 KiB spans");
  uint8_t *envelope = fixtures_ok ? make_envelope(firmware, cart) : NULL;
  tap_assert(envelope != NULL,
             "reference projection receives a generated BCF1 envelope");

  ballercade_fit_instance *instance = NULL;
  ballercade_fit_status create_status = ballercade_fit_create(
      BALLERCADE_FIT_PROFILE_ID, &instance);
  tap_assert(create_status == BALLERCADE_FIT_OK && instance != NULL,
             "reference projection creates its separately named profile");
  ballercade_fit_profile profile = {0};
  ballercade_fit_status profile_status = ballercade_fit_get_profile(
      BALLERCADE_FIT_PROFILE_ID, &profile);
  tap_assert(profile_status == BALLERCADE_FIT_OK &&
                 profile.profile_id != NULL &&
                 strcmp(profile.profile_id, BALLERCADE_FIT_PROFILE_ID) == 0 &&
                 profile.video_width == BALLERCADE_VIDEO_WIDTH &&
                 profile.video_height == BALLERCADE_VIDEO_HEIGHT &&
                 profile.audio_rate_numerator == BALLERCADE_AUDIO_RATE &&
                 profile.audio_channels == 1u && profile.max_work_units == 1u &&
                 profile.max_guest_units == 8u &&
                 profile.max_overshoot_units == 0u &&
                 profile.time_unit == LF_TIME_FRAME &&
                 profile.input_sampling == LF_INPUT_AT_ADVANCE_START &&
                 profile.video_format == LF_VIDEO_RGB24 &&
                 profile.audio_encoding == LF_AUDIO_S16_NATIVE &&
                 profile.audio_layout == LF_AUDIO_INTERLEAVED &&
                 profile.audio_rate_denominator == 1u &&
                 profile.frame_rate_numerator == 14318181u &&
                 profile.frame_rate_denominator == 238420u &&
                 profile.min_video_stride_bytes == BALLERCADE_VIDEO_STRIDE &&
                 profile.max_audio_samples_per_call ==
                     FIT_NATIVE_AUDIO_CAPACITY,
             "reference profile declares the bounded RGB24/S16 frame mapping");
  ballercade_fit_status load_status =
      instance != NULL && envelope != NULL ?
          ballercade_fit_load(instance, envelope,
                              BALLERCADE_FIT_ENVELOPE_BYTES) :
          BALLERCADE_FIT_INVALID_ARGUMENT;
  tap_assert(load_status == BALLERCADE_FIT_OK,
             "reference projection accepts generated BCF1 firmware then cart envelope");

  uint8_t projected_video[BALLERCADE_VIDEO_BYTES];
  uint8_t native_video[BALLERCADE_VIDEO_BYTES];
  int16_t projected_audio[FIT_NATIVE_AUDIO_CAPACITY];
  int16_t native_audio[FIT_NATIVE_AUDIO_CAPACITY];
  ballercade_fit_request fit_request = {
      .struct_size = sizeof(fit_request),
      .work_units = 1u,
      .buttons = BALLERCADE_FIT_BUTTON_RIGHT | BALLERCADE_FIT_BUTTON_TRIGGER,
      .video_data = projected_video,
      .video_capacity_bytes = sizeof(projected_video),
      .video_stride_bytes = BALLERCADE_VIDEO_STRIDE,
      .audio_data = projected_audio,
      .audio_capacity_samples =
          sizeof(projected_audio) / sizeof(projected_audio[0]),
  };
  ballercade_fit_result fit_result = ballercade_fit_advance(instance,
                                                             &fit_request);
  tap_assert(fit_result.status == BALLERCADE_FIT_OK &&
                 fit_result.requested_units == 1u &&
                 fit_result.actual_units == 1u &&
                 fit_result.overshoot_units == 0u &&
                 fit_result.sampled_buttons == fit_request.buttons &&
                 fit_result.cumulative_units == 1u &&
                 fit_result.core_ticks_valid == 0u &&
                 fit_result.cumulative_core_ticks == 0u &&
                 fit_result.time_unit == LF_TIME_FRAME &&
                 fit_result.stop_reason == LF_STOP_BUDGET_REACHED &&
                 fit_result.video_valid == 1u && fit_result.audio_valid == 1u &&
                 fit_result.video_format == LF_VIDEO_RGB24 &&
                 fit_result.video_width == BALLERCADE_VIDEO_WIDTH &&
                 fit_result.video_height == BALLERCADE_VIDEO_HEIGHT &&
                 fit_result.video_stride_bytes == BALLERCADE_VIDEO_STRIDE &&
                 fit_result.video_extent_bytes == BALLERCADE_VIDEO_BYTES &&
                 fit_result.audio_encoding == LF_AUDIO_S16_NATIVE &&
                 fit_result.audio_layout == LF_AUDIO_INTERLEAVED &&
                 fit_result.audio_rate_numerator == BALLERCADE_AUDIO_RATE &&
                 fit_result.audio_rate_denominator == 1u &&
                 fit_result.audio_channels == 1u,
             "reference projection returns one bounded frame with no tick-unit claim");

  ballercade_machine *native_machine = ballercade_create();
  ballercade_span firmware_span = {firmware, FIXTURE_BYTES};
  ballercade_span cart_span = {cart, FIXTURE_BYTES};
  ballercade_status native_load_status = native_machine == NULL ?
      BALLERCADE_ALLOCATION_FAILURE :
      ballercade_load(native_machine, BALLERCADE_PROFILE_ID, firmware_span,
                      cart_span);
  ballercade_input native_input = {0};
  native_input.ports[0] = BALLERCADE_PLAYER_RIGHT | BALLERCADE_PLAYER_TRIGGER;
  for (size_t port = 0u; port < 4u; ++port) native_input.rotary[port] = 128u;
  ballercade_advance_request native_request = {
      .tstates = BALLERCADE_MAX_ADVANCE_TSTATES,
      .input = &native_input,
      .rgb24 = native_video,
      .rgb24_capacity = sizeof(native_video),
      .mono_s16 = native_audio,
      .mono_s16_capacity =
          sizeof(native_audio) / sizeof(native_audio[0]),
  };
  ballercade_advance_result native_result = native_machine == NULL ?
      (ballercade_advance_result){.status = BALLERCADE_ALLOCATION_FAILURE} :
      ballercade_advance(native_machine, &native_request);
  tap_assert(native_load_status == BALLERCADE_OK &&
                 native_result.status == BALLERCADE_OK &&
                 native_result.frame_complete &&
                 native_result.complete_frames == 1u &&
                 native_result.actual_tstates == 29803u,
             "independent native instance completes the same first raster frame");
  tap_assert(fit_result.audio_produced_samples == native_result.audio_samples &&
                 memcmp(projected_video, native_video,
                        BALLERCADE_VIDEO_BYTES) == 0 &&
                 memcmp(projected_audio, native_audio,
                        native_result.audio_samples * sizeof(native_audio[0])) == 0,
             "reference RGB24 and S16 bytes match a separately driven native instance");
  ballercade_destroy(native_machine);

  ballercade_fit_destroy(&instance);
  free(envelope);
}

static void test_projection_boundaries(const char *boot_path,
                                       const char *cart_path) {
  uint8_t firmware[FIXTURE_BYTES];
  uint8_t cart[FIXTURE_BYTES];
  int fixtures_ok = read_fixture(boot_path, firmware) &&
                    read_fixture(cart_path, cart);
  uint8_t *envelope = fixtures_ok ? make_envelope(firmware, cart) : NULL;
  uint8_t *bad = calloc(BALLERCADE_FIT_ENVELOPE_BYTES + 1u, 1u);
  tap_assert(fixtures_ok && envelope != NULL && bad != NULL,
             "boundary test has complete generated inputs and mutation storage");
  if (!fixtures_ok || envelope == NULL || bad == NULL) {
    free(envelope);
    free(bad);
    return;
  }
  tap_assert(memcmp(envelope + BALLERCADE_FIT_ENVELOPE_HEADER_BYTES,
                    firmware, FIXTURE_BYTES) == 0 &&
                 memcmp(envelope + BALLERCADE_FIT_ENVELOPE_HEADER_BYTES +
                            FIXTURE_BYTES,
                        cart, FIXTURE_BYTES) == 0,
             "BCF1 slot order independently matches generated firmware and cart bytes");

  ballercade_fit_instance *instance = NULL;
  ballercade_fit_status create_status = ballercade_fit_create(
      BALLERCADE_FIT_PROFILE_ID, &instance);
  ballercade_fit_status load_status = create_status == BALLERCADE_FIT_OK ?
      ballercade_fit_load(instance, envelope, BALLERCADE_FIT_ENVELOPE_BYTES) :
      BALLERCADE_FIT_RESOURCE_EXHAUSTED;
  tap_assert(create_status == BALLERCADE_FIT_OK &&
                 load_status == BALLERCADE_FIT_OK,
             "boundary projection loads the valid adjacent-slot envelope");

  ballercade_fit_profile profile = {0};
  ballercade_fit_instance *absent_instance = NULL;
  ballercade_fit_status null_profile_status = ballercade_fit_get_profile(
      NULL, &profile);
  ballercade_fit_status absent_profile_status = ballercade_fit_get_profile(
      "missing-profile-v1", &profile);
  ballercade_fit_status absent_create_status = ballercade_fit_create(
      "missing-profile-v1", &absent_instance);
  tap_assert(null_profile_status == BALLERCADE_FIT_INVALID_ARGUMENT &&
                 absent_profile_status == BALLERCADE_FIT_UNSUPPORTED_PROFILE &&
                 absent_create_status == BALLERCADE_FIT_UNSUPPORTED_PROFILE &&
                 absent_instance == NULL,
             "reference lookup distinguishes null arguments from absent profiles");

  const uint32_t active_buttons =
      BALLERCADE_FIT_BUTTON_RIGHT | BALLERCADE_FIT_BUTTON_TRIGGER;
  const size_t stride = (size_t)BALLERCADE_VIDEO_STRIDE + 8u;
  const size_t video_extent =
      ((size_t)BALLERCADE_VIDEO_HEIGHT - 1u) * stride +
      BALLERCADE_VIDEO_STRIDE;
  const size_t expected_audio_samples =
      (size_t)(((uint64_t)29803u * UINT64_C(384000)) /
               BALLERCADE_CPU_CLOCK_NUMERATOR);
  const size_t guard_bytes = 16u;
  const size_t audio_bytes = FIT_NATIVE_AUDIO_CAPACITY * sizeof(int16_t);
  const size_t allocation_bytes = guard_bytes + video_extent + audio_bytes +
                                  guard_bytes;
  uint8_t *buffer = malloc(allocation_bytes);
  uint8_t native_video[BALLERCADE_VIDEO_BYTES];
  int16_t native_audio[FIT_NATIVE_AUDIO_CAPACITY];
  ballercade_machine *native_machine = ballercade_create();
  ballercade_span firmware_span = {firmware, FIXTURE_BYTES};
  ballercade_span cart_span = {cart, FIXTURE_BYTES};
  ballercade_status native_load_status = native_machine == NULL ?
      BALLERCADE_ALLOCATION_FAILURE :
      ballercade_load(native_machine, BALLERCADE_PROFILE_ID, firmware_span,
                      cart_span);
  ballercade_input native_input = {0};
  native_input.ports[0] = BALLERCADE_PLAYER_RIGHT | BALLERCADE_PLAYER_TRIGGER;
  for (size_t port = 0u; port < 4u; ++port) native_input.rotary[port] = 128u;
  tap_assert(buffer != NULL && native_load_status == BALLERCADE_OK,
             "adjacent output allocation and independent native baseline are ready");
  if (buffer == NULL || instance == NULL || native_machine == NULL ||
      native_load_status != BALLERCADE_OK) {
    free(buffer);
    ballercade_destroy(native_machine);
    ballercade_fit_destroy(&instance);
    free(envelope);
    free(bad);
    return;
  }

  uint8_t *video = buffer + guard_bytes;
  int16_t *audio = (int16_t *)(void *)(video + video_extent);
  ballercade_fit_result result = {0};
  memset(buffer, 0xa5, allocation_bytes);
  run_fit_request(instance, 0u, 0u, NULL, 0u, 0u, NULL, 0u, &result);
  tap_assert(result.status == BALLERCADE_FIT_OK &&
                 result.actual_units == 0u && result.cumulative_units == 0u,
             "reference projection accepts zero work without output buffers");
  run_fit_request(instance, 2u, active_buttons, video, video_extent, stride,
                  audio, expected_audio_samples, &result);
  tap_assert(result.status == BALLERCADE_FIT_WORK_LIMIT &&
                 result.cumulative_units == 0u &&
                 all_bytes_are(buffer, allocation_bytes, 0xa5u),
             "reference projection refuses two frames above its per-call maximum");
  run_fit_request(instance, 1u, active_buttons | UINT32_C(0x04), video,
                  video_extent, stride, audio, expected_audio_samples, &result);
  tap_assert(result.status == BALLERCADE_FIT_INVALID_ARGUMENT &&
                 result.cumulative_units == 0u &&
                 all_bytes_are(buffer, allocation_bytes, 0xa5u),
             "reference projection rejects an unsupported digital input bit");
  run_fit_request(instance, 1u, active_buttons, video, video_extent - 1u,
                  stride, audio, expected_audio_samples, &result);
  tap_assert(result.status == BALLERCADE_FIT_INSUFFICIENT_CAPACITY &&
                 result.cumulative_units == 0u &&
                 all_bytes_are(buffer, allocation_bytes, 0xa5u),
             "reference projection rejects a one-byte-short padded video span");
  run_fit_request(instance, 1u, active_buttons, video, video_extent, SIZE_MAX,
                  audio, expected_audio_samples, &result);
  tap_assert(result.status == BALLERCADE_FIT_INVALID_ARGUMENT &&
                 result.cumulative_units == 0u &&
                 all_bytes_are(buffer, allocation_bytes, 0xa5u),
             "reference projection rejects an overflow-sized video stride");
  run_fit_request(instance, 1u, active_buttons, video, video_extent, stride,
                  audio, expected_audio_samples - 1u, &result);
  tap_assert(result.status == BALLERCADE_FIT_INSUFFICIENT_CAPACITY &&
                 result.cumulative_units == 0u &&
                 all_bytes_are(buffer, allocation_bytes, 0xa5u),
             "reference projection rejects one S16 sample below first-frame need");

  run_fit_request(instance, 1u, active_buttons, video, video_extent, stride,
                  audio, expected_audio_samples, &result);
  ballercade_advance_result native_result = run_native_frame(
      native_machine, &native_input, native_video, native_audio);
  tap_assert(result.status == BALLERCADE_FIT_OK && result.actual_units == 1u &&
                 result.cumulative_units == 1u && result.overshoot_units == 0u &&
                 result.audio_produced_samples == expected_audio_samples &&
                 native_result.status == BALLERCADE_OK &&
                 native_result.audio_samples == expected_audio_samples &&
                 padded_video_matches(video, stride, native_video) &&
                 memcmp(audio, native_audio,
                        expected_audio_samples * sizeof(audio[0])) == 0 &&
                 ((const uint8_t *)(const void *)audio)[
                     expected_audio_samples * sizeof(audio[0])] == 0xa5u &&
                 ((const uint8_t *)(const void *)audio)[
                     expected_audio_samples * sizeof(audio[0]) + 1u] == 0xa5u &&
                 (uintptr_t)audio == (uintptr_t)(video + video_extent) &&
                 (uintptr_t)audio % _Alignof(int16_t) == 0u &&
                 all_bytes_are(buffer, guard_bytes, 0xa5u) &&
                 all_bytes_are(buffer + allocation_bytes - guard_bytes,
                               guard_bytes, 0xa5u),
             "adjacent aligned padded RGB24 and exact S16 buffers match native output");

  size_t refusal_count = 0u;
  ballercade_fit_status refusal = ballercade_fit_load(
      NULL, envelope, BALLERCADE_FIT_ENVELOPE_BYTES);
  if (refusal != BALLERCADE_FIT_INVALID_ARGUMENT) refusal_count++;
  refusal = ballercade_fit_load(instance, NULL, 0u);
  if (refusal != BALLERCADE_FIT_INVALID_ARGUMENT) refusal_count++;
  refusal = ballercade_fit_load(instance, NULL, BALLERCADE_FIT_ENVELOPE_BYTES);
  if (refusal != BALLERCADE_FIT_INVALID_ARGUMENT) refusal_count++;
  refusal = ballercade_fit_load(instance, envelope,
                                BALLERCADE_FIT_ENVELOPE_HEADER_BYTES - 1u);
  if (refusal != BALLERCADE_FIT_INVALID_ARGUMENT) refusal_count++;
  refusal = ballercade_fit_load(instance, envelope,
                                BALLERCADE_FIT_ENVELOPE_BYTES - 1u);
  if (refusal != BALLERCADE_FIT_INVALID_ARGUMENT) refusal_count++;
  memcpy(bad, envelope, BALLERCADE_FIT_ENVELOPE_BYTES);
  refusal = ballercade_fit_load(instance, bad,
                                BALLERCADE_FIT_ENVELOPE_BYTES + 1u);
  if (refusal != BALLERCADE_FIT_INVALID_ARGUMENT) refusal_count++;
  memcpy(bad, envelope, BALLERCADE_FIT_ENVELOPE_BYTES);
  bad[0] = 'X';
  refusal = ballercade_fit_load(instance, bad,
                                BALLERCADE_FIT_ENVELOPE_BYTES);
  if (refusal != BALLERCADE_FIT_INVALID_ARGUMENT) refusal_count++;
  memcpy(bad, envelope, BALLERCADE_FIT_ENVELOPE_BYTES);
  memcpy(bad + 4u, "CA00", 4u);
  memcpy(bad + 12u, "FW00", 4u);
  refusal = ballercade_fit_load(instance, bad,
                                BALLERCADE_FIT_ENVELOPE_BYTES);
  if (refusal != BALLERCADE_FIT_INVALID_ARGUMENT) refusal_count++;
  memcpy(bad, envelope, BALLERCADE_FIT_ENVELOPE_BYTES);
  memset(bad + 8u, 0, 4u);
  refusal = ballercade_fit_load(instance, bad,
                                BALLERCADE_FIT_ENVELOPE_BYTES);
  if (refusal != BALLERCADE_FIT_INVALID_ARGUMENT) refusal_count++;
  memcpy(bad, envelope, BALLERCADE_FIT_ENVELOPE_BYTES);
  memset(bad + 16u, 0, 4u);
  refusal = ballercade_fit_load(instance, bad,
                                BALLERCADE_FIT_ENVELOPE_BYTES);
  if (refusal != BALLERCADE_FIT_INVALID_ARGUMENT) refusal_count++;
  memcpy(bad, envelope, BALLERCADE_FIT_ENVELOPE_BYTES);
  write_u32_le(bad + 8u, UINT32_MAX);
  refusal = ballercade_fit_load(instance, bad,
                                BALLERCADE_FIT_ENVELOPE_BYTES);
  if (refusal != BALLERCADE_FIT_INVALID_ARGUMENT) refusal_count++;
  memcpy(bad, envelope, BALLERCADE_FIT_ENVELOPE_BYTES);
  write_u32_le(bad + 8u, 8191u);
  refusal = ballercade_fit_load(instance, bad,
                                BALLERCADE_FIT_ENVELOPE_BYTES);
  if (refusal != BALLERCADE_FIT_INVALID_ARGUMENT) refusal_count++;
  memcpy(bad, envelope, BALLERCADE_FIT_ENVELOPE_BYTES);
  write_u32_le(bad + 8u, 8193u);
  refusal = ballercade_fit_load(instance, bad,
                                BALLERCADE_FIT_ENVELOPE_BYTES);
  if (refusal != BALLERCADE_FIT_INVALID_ARGUMENT) refusal_count++;
  tap_assert(refusal_count == 0u,
             "reference projection refuses null, short, oversized, reordered, zero and invalid slot extents");

  run_fit_request(instance, 0u, 0u, NULL, 0u, 0u, NULL, 0u, &result);
  tap_assert(result.status == BALLERCADE_FIT_OK &&
                 result.cumulative_units == 1u,
             "zero-work calls preserve availability after envelope refusals");
  memset(buffer, 0xa5, allocation_bytes);
  run_fit_request(instance, 1u, active_buttons, video, video_extent, stride,
                  audio, expected_audio_samples, &result);
  native_result = run_native_frame(native_machine, &native_input, native_video,
                                   native_audio);
  tap_assert(result.status == BALLERCADE_FIT_OK &&
                 result.cumulative_units == 2u &&
                 native_result.status == BALLERCADE_OK &&
                 native_result.complete_frames == 2u &&
                 padded_video_matches(video, stride, native_video) &&
                 result.audio_produced_samples == native_result.audio_samples &&
                 memcmp(audio, native_audio,
                        native_result.audio_samples * sizeof(audio[0])) == 0,
             "next frame matches native output after malformed-load refusals");

  int cap_ok = 1;
  for (uint64_t frame = 3u; frame <= 8u; ++frame) {
    memset(buffer, 0xa5, allocation_bytes);
    run_fit_request(instance, 1u, active_buttons, video, video_extent, stride,
                    audio, FIT_NATIVE_AUDIO_CAPACITY, &result);
    native_result = run_native_frame(native_machine, &native_input, native_video,
                                     native_audio);
    if (result.status != BALLERCADE_FIT_OK ||
        result.cumulative_units != frame ||
        native_result.status != BALLERCADE_OK ||
        native_result.complete_frames != frame ||
        !padded_video_matches(video, stride, native_video) ||
        result.audio_produced_samples != native_result.audio_samples ||
        memcmp(audio, native_audio,
               native_result.audio_samples * sizeof(audio[0])) != 0) {
      cap_ok = 0;
    }
  }
  tap_assert(cap_ok,
             "native comparison reaches the projection eight-frame cumulative cap");
  run_fit_request(instance, 1u, active_buttons, video, video_extent, stride,
                  audio, FIT_NATIVE_AUDIO_CAPACITY, &result);
  tap_assert(result.status == BALLERCADE_FIT_WORK_LIMIT &&
                 result.cumulative_units == 8u,
             "reference projection refuses positive work at its cumulative frame cap");

  free(buffer);
  ballercade_destroy(native_machine);
  ballercade_fit_destroy(&instance);
  free(envelope);
  free(bad);
}

int main(int argc, char **argv) {
  if (argc != 4 ||
      (strcmp(argv[1], "fit") != 0 && strcmp(argv[1], "boundaries") != 0)) {
    (void)fprintf(stderr,
                  "usage: %s fit|boundaries GENERATED_BOOT.bin GENERATED_CART.bin\n",
                  argv[0]);
    return 2;
  }
  assertions = 0u;
  all_passed = 1;
  (void)puts("TAP version 13");
  (void)puts("# pinned SDK control and Ballercade reference projection");
  if (strcmp(argv[1], "fit") == 0) {
    test_sdk_control();
    test_projection_happy_path(argv[2], argv[3]);
  } else {
    test_sdk_boundaries();
    test_projection_boundaries(argv[2], argv[3]);
  }
  (void)printf("1..%zu\n", assertions);
  return all_passed ? 0 : 1;
}
