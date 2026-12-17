#include <libfuturo/libfuturo.h>

#include <inttypes.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "graphics_cart.h"

enum {
  FIXTURE_BYTES = 8192,
  ENVELOPE_HEADER_BYTES = 20,
  ENVELOPE_BYTES = 16404,
  VIDEO_WIDTH = 160,
  VIDEO_HEIGHT = 102,
  VIDEO_STRIDE = 480,
  VIDEO_BYTES = VIDEO_WIDTH * VIDEO_HEIGHT * 3,
  PADDED_STRIDE = 484,
  PADDED_EXTENT = (VIDEO_HEIGHT - 1) * PADDED_STRIDE + VIDEO_STRIDE,
  MAX_AUDIO_SAMPLES = 800,
  SAMPLE_RATE_NUMERATOR = 384000,
  CPU_CLOCK_NUMERATOR = 14318181
};

_Static_assert(GRAPHICS_CART_BYTES == FIXTURE_BYTES,
               "shared graphics cart matches the fixture size");

#define BALLERCADE_PROFILE_ID "ballercade-astrocade-home-v1"
#define BALLERCADE_CONFIGURATION_ID "ballercade-home-default"
#define SYNTHETIC_PROFILE_ID "synthetic-v1"

typedef struct frame_capture {
  char name[40];
  uint32_t buttons;
  uint64_t frame_number;
  uint32_t actual_units;
  uint64_t cumulative_units;
  size_t video_stride;
  size_t video_extent;
  size_t audio_count;
  uint8_t video[VIDEO_BYTES];
  int16_t audio[MAX_AUDIO_SAMPLES];
} frame_capture;

typedef struct allocator_counter {
  size_t attempts;
  size_t allocations;
  size_t releases;
  size_t live;
  size_t fail_at;
} allocator_counter;

static size_t assertion_count;
static size_t failed_assertions;
static char report_trace[65536];
static size_t report_trace_used;
static frame_capture captures[24];
static size_t capture_count;
static uint8_t boot_image[FIXTURE_BYTES];
static uint8_t cart_image[FIXTURE_BYTES];
static uint8_t envelope[ENVELOPE_BYTES];

static int expect(int condition, const char *description) {
  assertion_count++;
  if (condition) {
    (void)printf("ok %zu - %s\n", assertion_count, description);
    return 1;
  }
  failed_assertions++;
  (void)printf("not ok %zu - %s\n", assertion_count, description);
  return 0;
}

#define EXPECT(condition, description) \
  do { if (!expect((condition), (description))) ok = 0; } while (0)

static const char *status_name(lf_status status) {
  switch (status) {
    case LF_OK: return "LF_OK";
    case LF_INVALID_ARGUMENT: return "LF_INVALID_ARGUMENT";
    case LF_UNSUPPORTED: return "LF_UNSUPPORTED";
    case LF_LIMIT_EXCEEDED: return "LF_LIMIT_EXCEEDED";
    case LF_BUFFER_TOO_SMALL: return "LF_BUFFER_TOO_SMALL";
    case LF_RESOURCE_EXHAUSTED: return "LF_RESOURCE_EXHAUSTED";
    default: return "LF_UNKNOWN";
  }
}

static void trace_line(const char *format, ...) {
  va_list arguments;
  int written = 0;
  if (report_trace_used >= sizeof(report_trace)) return;
  va_start(arguments, format);
  written = vsnprintf(report_trace + report_trace_used,
                      sizeof(report_trace) - report_trace_used,
                      format, arguments);
  va_end(arguments);
  if (written > 0) {
    const size_t length = (size_t)written;
    if (length < sizeof(report_trace) - report_trace_used) {
      report_trace_used += length;
    } else {
      report_trace_used = sizeof(report_trace);
    }
  }
}

static void trace_status(const char *case_name, lf_status status) {
  trace_line("case.%s.status=%s\n", case_name, status_name(status));
}

static int read_exact_file(const char *path, uint8_t *destination,
                           size_t expected_bytes) {
  FILE *file = fopen(path, "rb");
  size_t count = 0U;
  int valid = 0;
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

static void make_envelope(void) {
  memcpy(envelope, "BCF1FW00", 8U);
  write_u32_le(envelope + 8U, FIXTURE_BYTES);
  memcpy(envelope + 12U, "CA00", 4U);
  write_u32_le(envelope + 16U, FIXTURE_BYTES);
  memcpy(envelope + ENVELOPE_HEADER_BYTES, boot_image, FIXTURE_BYTES);
  memcpy(envelope + ENVELOPE_HEADER_BYTES + FIXTURE_BYTES, cart_image,
         FIXTURE_BYTES);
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

static uint8_t rgb_component(uint8_t color_register) {
  return (uint8_t)(((uint16_t)(color_register & 7U) * 255U + 3U) / 7U);
}

static void make_expected_video(uint32_t buttons,
                                uint8_t expected[VIDEO_BYTES]) {
  static const uint8_t palette[4] = {0U, 2U, 4U, 7U};
  static const uint8_t screen_values[4] = {0x00U, 0xc0U, 0x30U, 0xf0U};
  const uint8_t input_byte = screen_values[buttons & 3U];
  for (unsigned y = 0U; y < VIDEO_HEIGHT; ++y) {
    for (unsigned x = 0U; x < VIDEO_WIDTH; ++x) {
      uint8_t screen_byte = 0U;
      if (y == 0U && x < 4U) screen_byte = 0xa5U;
      else if (y == 0U && x < 8U) screen_byte = 0xffU;
      else if (y == 0U && x < 12U) screen_byte = input_byte;
      const unsigned shift = (3U - (x % 4U)) * 2U;
      const unsigned pixel = (screen_byte >> shift) & 3U;
      const uint8_t component = rgb_component(palette[pixel]);
      const size_t offset = ((size_t)y * VIDEO_WIDTH + x) * 3U;
      expected[offset] = component;
      expected[offset + 1U] = component;
      expected[offset + 2U] = component;
    }
  }
}

static int video_matches(const uint8_t *video, size_t stride,
                         uint32_t buttons, uint8_t padding_value) {
  static uint8_t expected[VIDEO_BYTES];
  make_expected_video(buttons, expected);
  for (size_t row = 0U; row < VIDEO_HEIGHT; ++row) {
    if (memcmp(video + row * stride,
               expected + row * VIDEO_STRIDE,
               VIDEO_STRIDE) != 0) {
      return 0;
    }
    if (row + 1U < VIDEO_HEIGHT) {
      for (size_t column = VIDEO_STRIDE; column < stride; ++column) {
        if (video[row * stride + column] != padding_value) return 0;
      }
    }
  }
  return 1;
}

static uint64_t expected_sample_tick(uint64_t sample_index) {
  return (sample_index * CPU_CLOCK_NUMERATOR + SAMPLE_RATE_NUMERATOR - 1U) /
         SAMPLE_RATE_NUMERATOR;
}

/* Tone A rises at 8416 T and toggles every 128 T. A sample is the mean level
   over the T-states since the previous one. */
static int16_t expected_audio_sample(uint64_t sample_index) {
  const uint64_t first = expected_sample_tick(sample_index - 1U) + 1U;
  const uint64_t last = expected_sample_tick(sample_index);
  uint64_t high = 0U;
  for (uint64_t tick = first; tick <= last; ++tick) {
    if (tick >= 8416U && ((tick - 8416U) / 128U & 1U) == 0U) ++high;
  }
  return (int16_t)(high * 8190U / (last - first + 1U));
}

static int audio_matches(const int16_t *audio, size_t count,
                         uint64_t frame_number) {
  const size_t expected_count = expected_samples_for_frame(frame_number);
  const size_t first_sample = expected_cumulative_samples(frame_number - 1U);
  if (count != expected_count) return 0;
  for (size_t index = 0U; index < count; ++index) {
    if (audio[index] != expected_audio_sample(first_sample + index + 1U)) {
      return 0;
    }
  }
  return 1;
}

static void capture_outputs(frame_capture *capture, const char *name,
                            uint32_t buttons, uint64_t frame_number,
                            const lf_run_result *result,
                            const uint8_t *padded_video, size_t stride,
                            const int16_t *audio) {
  if (capture == NULL) return;
  memset(capture, 0, sizeof(*capture));
  (void)snprintf(capture->name, sizeof(capture->name), "%s", name);
  capture->buttons = buttons;
  capture->frame_number = frame_number;
  capture->actual_units = result->actual_units;
  capture->cumulative_units = result->cumulative_units;
  capture->video_stride = result->video_stride_bytes;
  capture->video_extent = result->video_extent_bytes;
  capture->audio_count = result->audio_produced_samples;
  for (size_t row = 0U; row < VIDEO_HEIGHT; ++row) {
    memcpy(capture->video + row * VIDEO_STRIDE,
           padded_video + row * stride, VIDEO_STRIDE);
  }
  memcpy(capture->audio, audio,
         result->audio_produced_samples * sizeof(*audio));
}

static int advance_one(lf_instance *instance, uint32_t buttons,
                       int submit_input, uint64_t frame_number, size_t stride,
                       frame_capture *capture, const char *case_name) {
  const size_t extent = (VIDEO_HEIGHT - 1U) * stride + VIDEO_STRIDE;
  const size_t audio_count = expected_samples_for_frame(frame_number);
  const size_t allocation_size = 16U + extent + audio_count * sizeof(int16_t) + 16U;
  uint8_t *allocation = malloc(allocation_size);
  uint8_t *video = NULL;
  int16_t *audio = NULL;
  lf_input input = {.struct_size = sizeof(input), .buttons = buttons};
  lf_run_request request = {0};
  lf_run_result result = {.struct_size = sizeof(result)};
  lf_status status = LF_RESOURCE_EXHAUSTED;
  int ok = 1;
  if (allocation == NULL) {
    (void)expect(0, "allocate guarded adjacent LF outputs");
    return 0;
  }
  memset(allocation, 0xc7, allocation_size);
  video = allocation + 16U;
  audio = (int16_t *)(void *)(video + extent);
  if (((uintptr_t)(void *)audio % _Alignof(int16_t)) != 0U) {
    (void)expect(0, "audio output starts at a valid scalar alignment");
    free(allocation);
    return 0;
  }
  if (submit_input) {
    status = lf_set_input(instance, &input);
    trace_line("case.%s.input.status=%s\n", case_name, status_name(status));
    EXPECT(status == LF_OK, "accept supported sampled input");
  } else {
    trace_line("case.%s.input=retained\n", case_name);
  }
  request = (lf_run_request){
      .struct_size = sizeof(request),
      .work_units = 1U,
      .video_data = video,
      .video_capacity_bytes = extent,
      .video_stride_bytes = stride,
      .audio_data = audio,
      .audio_capacity_samples = audio_count,
  };
  status = lf_advance(instance, &request, &result);
  trace_line("case.%s.advance.status=%s\n", case_name, status_name(status));
  EXPECT(status == LF_OK, "complete one requested Ballercade frame");
  if (status == LF_OK) {
    EXPECT(result.requested_units == 1U && result.actual_units == 1U &&
               result.overshoot_units == 0U && result.cumulative_units == frame_number,
           "report exact bounded frame work");
    EXPECT(result.sampled_buttons == buttons && result.video_valid == 1U &&
               result.audio_valid == 1U && result.core_ticks_valid == 0U &&
               result.cumulative_core_ticks == 0U,
           "report sampled input and invalid generic core ticks");
    EXPECT(result.time_unit == LF_TIME_FRAME &&
               result.video_format == LF_VIDEO_RGB24 &&
               result.audio_encoding == LF_AUDIO_S16_NATIVE &&
               result.audio_layout == LF_AUDIO_INTERLEAVED &&
               result.video_width == VIDEO_WIDTH && result.video_height == VIDEO_HEIGHT &&
               result.audio_rate_numerator == 48000U &&
               result.audio_rate_denominator == 1U && result.audio_channels == 1U,
           "report frame, RGB24 and mono S16 formats");
    EXPECT(result.video_stride_bytes == stride && result.video_extent_bytes == extent &&
               result.audio_produced_samples == audio_count,
           "report exact padded extent and scalar sample count");
    trace_line("case.%s.result.requested=%u\ncase.%s.result.actual=%u\n"
               "case.%s.result.cumulative=%" PRIu64 "\n"
               "case.%s.result.sampled_buttons=%u\n"
               "case.%s.result.video_extent=%zu\n"
               "case.%s.result.audio_scalars=%zu\n",
               case_name, result.requested_units, case_name, result.actual_units,
               case_name, result.cumulative_units, case_name,
               result.sampled_buttons, case_name, result.video_extent_bytes,
               case_name, result.audio_produced_samples);
    EXPECT(video_matches(video, stride, buttons, 0xc7U),
           "match independent full-frame RGB24 oracle and row padding");
    EXPECT(audio_matches(audio, audio_count, frame_number),
           "match independent Tone A S16 clock oracle");
    for (size_t index = 0U; index < 16U; ++index) {
      if (allocation[index] != 0xc7U ||
          allocation[allocation_size - 16U + index] != 0xc7U) {
        EXPECT(0, "preserve canaries around adjacent video and audio spans");
        ok = 0;
        break;
      }
    }
    capture_outputs(capture, case_name, buttons, frame_number, &result,
                    video, stride, audio);
  }
  free(allocation);
  return ok;
}

static lf_instance *create_ballercade(const lf_create_options *options,
                                      lf_status *status) {
  lf_instance *instance = NULL;
  *status = lf_create(BALLERCADE_PROFILE_ID, options, &instance);
  return instance;
}

static lf_status load_ballercade(lf_instance *instance, const void *bytes,
                                 size_t extent, const char *configuration,
                                 lf_load_result *result) {
  const lf_load_request request = {
      .struct_size = sizeof(request),
      .content_data = bytes,
      .content_size_bytes = extent,
      .configuration_id = configuration,
  };
  result->struct_size = sizeof(*result);
  return lf_load(instance, &request, result);
}

static void *counting_allocate(void *context, size_t bytes) {
  allocator_counter *counter = context;
  void *allocation = NULL;
  counter->attempts++;
  if (counter->fail_at != 0U && counter->attempts == counter->fail_at) {
    return NULL;
  }
  allocation = malloc(bytes);
  if (allocation != NULL) {
    counter->allocations++;
    counter->live++;
  }
  return allocation;
}

static void counting_deallocate(void *context, void *allocation) {
  allocator_counter *counter = context;
  if (allocation == NULL) return;
  counter->releases++;
  if (counter->live > 0U) counter->live--;
  free(allocation);
}

static int test_profile_and_capabilities(void) {
  int ok = 1;
  lf_profile default_profile = {.struct_size = sizeof(default_profile)};
  lf_profile explicit_profile = {.struct_size = sizeof(explicit_profile)};
  lf_status status = lf_get_profile(BALLERCADE_PROFILE_ID, NULL,
                                    &default_profile);
  trace_status("profile.default", status);
  EXPECT(status == LF_OK, "discover Ballercade by default profile lookup");
  status = lf_get_profile(BALLERCADE_PROFILE_ID,
                          BALLERCADE_CONFIGURATION_ID, &explicit_profile);
  trace_status("profile.explicit", status);
  EXPECT(status == LF_OK, "discover Ballercade by explicit configuration");
  EXPECT(default_profile.profile_id != NULL &&
             strcmp(default_profile.profile_id, BALLERCADE_PROFILE_ID) == 0 &&
             default_profile.core_id != NULL &&
             strcmp(default_profile.core_id, "ballercade") == 0 &&
             default_profile.build_id != NULL && default_profile.build_id[0] != '\0',
         "report profile, core and real SDK build identity");
  EXPECT(default_profile.effective_configuration_id != NULL &&
             strcmp(default_profile.effective_configuration_id,
                    BALLERCADE_CONFIGURATION_ID) == 0 &&
             explicit_profile.effective_configuration_id != NULL &&
             strcmp(explicit_profile.effective_configuration_id,
                    default_profile.effective_configuration_id) == 0,
         "default and explicit lookup resolve the same configuration");
  EXPECT(default_profile.api_revision == 1U &&
             default_profile.behavior_revision == 5U &&
             default_profile.input_mask == 3U &&
             default_profile.max_work_units == 1U &&
             default_profile.max_guest_units == 8U &&
             default_profile.max_overshoot_units == 0U &&
             default_profile.atomic_quantum_units == 1U,
         "report exact revisions, input and work bounds");
  EXPECT(default_profile.time_unit == LF_TIME_FRAME &&
             default_profile.input_sampling == LF_INPUT_AT_ADVANCE_START &&
             default_profile.frame_rate_numerator == 14318181U &&
             default_profile.frame_rate_denominator == 238420U,
         "report exact rational frame cadence and input sampling");
  EXPECT(default_profile.video_format == LF_VIDEO_RGB24 &&
             default_profile.video_width == VIDEO_WIDTH &&
             default_profile.video_height == VIDEO_HEIGHT &&
             default_profile.video_bytes_per_pixel == 3U &&
             default_profile.min_video_stride_bytes == VIDEO_STRIDE,
         "report RGB24 video shape and minimum stride");
  EXPECT(default_profile.audio_encoding == LF_AUDIO_S16_NATIVE &&
             default_profile.audio_layout == LF_AUDIO_INTERLEAVED &&
             default_profile.audio_rate_numerator == 48000U &&
             default_profile.audio_rate_denominator == 1U &&
             default_profile.audio_channels == 1U &&
             default_profile.max_audio_samples_per_call == MAX_AUDIO_SAMPLES,
         "report mono S16 rate and scalar capacity");
  EXPECT(default_profile.media_extent_bytes == 0U &&
             default_profile.max_content_bytes == ENVELOPE_BYTES,
         "report no persistent media and the exact BCF1 input extent");

  {
    lf_profile invalid = {.struct_size = sizeof(invalid)};
    status = lf_get_profile(BALLERCADE_PROFILE_ID, "wrong-configuration", &invalid);
    trace_status("profile.wrong_configuration", status);
    EXPECT(status == LF_UNSUPPORTED && invalid.profile_id == NULL &&
               invalid.build_id == NULL,
           "reject unknown configuration and clear profile output");
    invalid.struct_size = sizeof(invalid);
    status = lf_get_profile("unknown-profile", NULL, &invalid);
    trace_status("profile.unknown", status);
    EXPECT(status == LF_INVALID_ARGUMENT && invalid.profile_id == NULL,
           "reject unknown profile and clear profile output");
  }

  {
    static const lf_capability supported_caps[] = {
        LF_CAP_LOGICAL_INPUT, LF_CAP_BOUNDED_EXECUTION,
        LF_CAP_SOFTWARE_VIDEO, LF_CAP_AUDIO};
    static const lf_capability unsupported_caps[] = {
        LF_CAP_IN_MEMORY_MEDIA_COPY, LF_CAP_SNAPSHOT,
        LF_CAP_HARDWARE_VIDEO, LF_CAP_CONCURRENT_USE};
    for (size_t index = 0U;
         index < sizeof(supported_caps) / sizeof(supported_caps[0]); ++index) {
      uint32_t supported = 0U;
      status = lf_get_capability(BALLERCADE_PROFILE_ID, NULL,
                                 supported_caps[index], &supported);
      trace_line("case.capability.available.%u.status=%s\n",
                 (unsigned)supported_caps[index], status_name(status));
      EXPECT(status == LF_OK && supported == 1U,
             "report each implemented host capability");
    }
    for (size_t index = 0U;
         index < sizeof(unsupported_caps) / sizeof(unsupported_caps[0]); ++index) {
      uint32_t supported = 99U;
      status = lf_get_capability(BALLERCADE_PROFILE_ID,
                                 BALLERCADE_CONFIGURATION_ID,
                                 unsupported_caps[index], &supported);
      trace_line("case.capability.unavailable.%u.status=%s\n",
                 (unsigned)unsupported_caps[index], status_name(status));
      EXPECT(status == LF_UNSUPPORTED && supported == 0U,
             "report each unavailable host capability as unsupported");
    }
    {
      uint32_t supported = 99U;
      status = lf_get_capability(BALLERCADE_PROFILE_ID, NULL,
                                 (lf_capability)99, &supported);
      trace_status("capability.unknown", status);
      EXPECT(status == LF_INVALID_ARGUMENT && supported == 0U,
             "reject unknown capability and clear support");
      supported = 99U;
      status = lf_get_capability(BALLERCADE_PROFILE_ID, "wrong-configuration",
                                 LF_CAP_AUDIO, &supported);
      trace_status("capability.wrong_configuration", status);
      EXPECT(status == LF_UNSUPPORTED && supported == 0U,
             "reject unsupported capability configuration and clear support");
      status = lf_get_capability("unknown-profile", NULL,
                                 LF_CAP_AUDIO, &supported);
      trace_status("capability.unknown_profile", status);
      EXPECT(status == LF_INVALID_ARGUMENT && supported == 0U,
             "reject capability lookup for unknown profile");
    }
  }
  trace_line("profile.id=%s\nprofile.core=ballercade\nprofile.configuration=%s\n",
             BALLERCADE_PROFILE_ID, BALLERCADE_CONFIGURATION_ID);
  trace_line("profile.build_id=%s\nprofile.api_revision=%u\nprofile.behavior_revision=%u\n",
             default_profile.build_id == NULL ? "" : default_profile.build_id,
             default_profile.api_revision, default_profile.behavior_revision);
  return ok;
}

static int test_allocator_pairing(void) {
  int ok = 1;
  for (size_t failure_depth = 1U; failure_depth <= 5U; ++failure_depth) {
    allocator_counter counter = {.fail_at = failure_depth};
    lf_create_options options = {
        .struct_size = sizeof(options),
        .allocate = counting_allocate,
        .deallocate = counting_deallocate,
        .allocator_context = &counter,
    };
    lf_instance *instance = (lf_instance *)(uintptr_t)1U;
    const lf_status status = lf_create(BALLERCADE_PROFILE_ID, &options,
                                       &instance);
    trace_line("case.allocator.fail_%zu.status=%s\n",
               failure_depth, status_name(status));
    EXPECT(status == LF_RESOURCE_EXHAUSTED && instance == NULL &&
               counter.live == 0U && counter.releases == counter.allocations,
           "release every earlier allocation after injected create failure");
  }
  {
    allocator_counter counter = {0};
    lf_create_options options = {
        .struct_size = sizeof(options),
        .allocate = counting_allocate,
        .deallocate = counting_deallocate,
        .allocator_context = &counter,
    };
    lf_instance *instance = NULL;
    lf_status status = lf_create(BALLERCADE_PROFILE_ID, &options, &instance);
    lf_load_result load_result = {.struct_size = sizeof(load_result)};
    trace_status("allocator.create", status);
    EXPECT(status == LF_OK && instance != NULL && counter.live == 5U,
           "create Ballercade with the SDK allocator pair");
    if (instance != NULL) {
      status = load_ballercade(instance, envelope, ENVELOPE_BYTES, NULL,
                               &load_result);
      trace_status("allocator.load", status);
      EXPECT(status == LF_OK, "load with the SDK allocator pair");
      {
        const size_t attempts_before_advance = counter.attempts;
        int advanced = 0;
        if (capture_count < sizeof(captures) / sizeof(captures[0])) {
          advanced = advance_one(instance, 3U, 1, 1U, VIDEO_STRIDE,
                                 &captures[capture_count], "allocator.advance");
          if (advanced) capture_count++;
        }
        EXPECT(advanced,
               "advance successfully with SDK-owned packed buffers");
        EXPECT(counter.attempts == attempts_before_advance,
               "advance performs no additional SDK allocations");
      }
      status = lf_destroy(&instance);
      trace_status("allocator.destroy", status);
      EXPECT(status == LF_OK && instance == NULL && counter.live == 0U &&
                 counter.releases == counter.allocations,
             "destroy clears the owner and pairs every allocation");
      EXPECT(lf_destroy(&instance) == LF_OK,
             "destroy accepts an already-cleared owner");
    }
    EXPECT(lf_destroy(NULL) == LF_INVALID_ARGUMENT,
           "reject null owner pointer on destroy");
  }
  {
    lf_create_options invalid_options = {.struct_size = 0U};
    lf_instance *instance = (lf_instance *)(uintptr_t)1U;
    const lf_status status = lf_create(BALLERCADE_PROFILE_ID,
                                       &invalid_options, &instance);
    trace_status("allocator.bad_options_size", status);
    EXPECT(status == LF_INVALID_ARGUMENT && instance == NULL,
           "reject malformed create options and clear the handle");
  }
  {
    allocator_counter counter = {0};
    lf_create_options mismatched_pair = {
        .struct_size = sizeof(mismatched_pair),
        .allocate = counting_allocate,
        .deallocate = NULL,
        .allocator_context = &counter,
    };
    lf_instance *instance = (lf_instance *)(uintptr_t)1U;
    const lf_status status = lf_create(BALLERCADE_PROFILE_ID,
                                       &mismatched_pair, &instance);
    trace_status("allocator.mismatched_pair", status);
    EXPECT(status == LF_INVALID_ARGUMENT && instance == NULL &&
               counter.attempts == 0U,
           "reject an unpaired SDK allocator without allocating");
  }
  return ok;
}

static int test_synthetic_owner(void) {
  int ok = 1;
  static const int16_t expected_audio[8] = {
      64, -64, 128, -128, 192, -192, 256, -256};
  const uint8_t content[4] = {'L', 'F', 'T', '1'};
  uint8_t video[4] = {0};
  int16_t audio[8] = {0};
  lf_instance *instance = NULL;
  lf_load_request load_request = {
      .struct_size = sizeof(load_request),
      .content_data = content,
      .content_size_bytes = sizeof(content),
      .configuration_id = NULL,
  };
  lf_load_result load_result = {.struct_size = sizeof(load_result)};
  lf_input input = {.struct_size = sizeof(input), .buttons = 3U};
  lf_run_request run_request = {
      .struct_size = sizeof(run_request),
      .work_units = 4U,
      .video_data = video,
      .video_capacity_bytes = sizeof(video),
      .video_stride_bytes = 2U,
      .audio_data = audio,
      .audio_capacity_samples = 8U,
  };
  lf_run_result run_result = {.struct_size = sizeof(run_result)};
  lf_status status = lf_create(SYNTHETIC_PROFILE_ID, NULL, &instance);
  trace_status("synthetic.create", status);
  EXPECT(status == LF_OK && instance != NULL,
         "keep the SDK synthetic-v1 owner discoverable");
  if (instance == NULL) return 0;
  status = lf_load(instance, &load_request, &load_result);
  trace_status("synthetic.load", status);
  EXPECT(status == LF_OK && load_result.loaded == 1U,
         "load existing synthetic-v1 content");
  status = lf_set_input(instance, &input);
  trace_status("synthetic.input", status);
  EXPECT(status == LF_OK, "set existing synthetic-v1 buttons");
  status = lf_advance(instance, &run_request, &run_result);
  trace_status("synthetic.advance", status);
  EXPECT(status == LF_OK && run_result.actual_units == 4U &&
             run_result.audio_produced_samples == 8U,
         "advance existing synthetic-v1 profile through public LF calls");
  EXPECT(video[0] == 4U && video[1] == 16U && video[2] == 3U && video[3] == 20U,
         "preserve exact synthetic-v1 Gray8 witness");
  EXPECT(memcmp(audio, expected_audio, sizeof(audio)) == 0,
         "preserve exact synthetic-v1 S16 witness");
  if (instance != NULL) (void)lf_destroy(&instance);
  return ok;
}

static int test_zero_work_and_unsupported_operations(void) {
  int ok = 1;
  lf_status status = LF_INVALID_ARGUMENT;
  lf_instance *instance = create_ballercade(NULL, &status);
  lf_run_request request = {
      .struct_size = sizeof(request), .work_units = 0U,
      .video_data = NULL, .video_capacity_bytes = 0U,
      .video_stride_bytes = 0U, .audio_data = NULL,
      .audio_capacity_samples = 0U,
  };
  lf_run_result result = {.struct_size = sizeof(result)};
  uint8_t content[ENVELOPE_BYTES + 1U];
  uint8_t snapshot[16] = {0};
  uint8_t copy_buffer[16] = {0};
  lf_media_info media = {.struct_size = sizeof(media)};
  size_t snapshot_size = 99U;
  EXPECT(status == LF_OK && instance != NULL,
         "create an unloaded Ballercade instance");
  if (instance == NULL) return 0;
  {
    uint8_t output[VIDEO_BYTES];
    int16_t samples[MAX_AUDIO_SAMPLES];
    lf_run_request positive = {
        .struct_size = sizeof(positive), .work_units = 1U,
        .video_data = output, .video_capacity_bytes = sizeof(output),
        .video_stride_bytes = VIDEO_STRIDE, .audio_data = samples,
        .audio_capacity_samples = MAX_AUDIO_SAMPLES};
    lf_run_result positive_result = {.struct_size = sizeof(positive_result)};
    memset(output, 0x91, sizeof(output));
    memset(samples, 0x29, sizeof(samples));
    status = lf_advance(instance, &positive, &positive_result);
    trace_status("advance.positive_before_load", status);
    EXPECT(status == LF_INVALID_ARGUMENT && output[0] == 0x91U &&
               samples[0] == (int16_t)0x2929,
           "reject positive work before load without writing outputs");
  }
  status = lf_advance(instance, &request, &result);
  trace_status("advance.zero_before_load", status);
  EXPECT(status == LF_OK && result.actual_units == 0U &&
             result.cumulative_units == 0U && result.video_valid == 0U &&
             result.audio_valid == 0U,
         "zero work succeeds before load without output buffers");
  status = lf_copy_media(instance, copy_buffer, sizeof(copy_buffer), &media);
  trace_status("media.copy_before_load", status);
  EXPECT(status == LF_UNSUPPORTED,
         "refuse media copy on a valid unloaded provider handle");
  status = lf_import_media(instance, "media", copy_buffer, sizeof(copy_buffer));
  trace_status("media.import_before_load", status);
  EXPECT(status == LF_UNSUPPORTED,
         "refuse media import on a valid unloaded provider handle");
  status = lf_get_snapshot_size(instance, &snapshot_size);
  trace_status("snapshot.size_before_load", status);
  EXPECT(status == LF_UNSUPPORTED && snapshot_size == 0U,
         "refuse snapshot size before load with cleared extent");
  status = lf_capture_snapshot(instance, snapshot, sizeof(snapshot));
  trace_status("snapshot.capture_before_load", status);
  EXPECT(status == LF_UNSUPPORTED,
         "refuse snapshot capture before load");
  status = lf_restore_snapshot(instance, snapshot, sizeof(snapshot));
  trace_status("snapshot.restore_before_load", status);
  EXPECT(status == LF_UNSUPPORTED,
         "refuse snapshot restore before load");

  make_envelope();
  memcpy(content, envelope, ENVELOPE_BYTES);
  content[ENVELOPE_BYTES] = 0U;
  {
    lf_load_result load_result = {.struct_size = sizeof(load_result)};
    status = load_ballercade(instance, content, ENVELOPE_BYTES, NULL,
                             &load_result);
    trace_status("load.valid", status);
    EXPECT(status == LF_OK && load_result.loaded == 1U &&
               load_result.content_size_bytes == ENVELOPE_BYTES &&
               strcmp(load_result.effective_configuration_id,
                      BALLERCADE_CONFIGURATION_ID) == 0,
           "load the exact generated BCF1 firmware and cart pair");
  }
  status = lf_advance(instance, &request, &result);
  trace_status("advance.zero_after_load", status);
  EXPECT(status == LF_OK && result.actual_units == 0U &&
             result.cumulative_units == 0U,
         "zero work after load preserves frame progress");
  EXPECT(lf_destroy(&instance) == LF_OK && instance == NULL,
         "release unloaded or loaded provider instance");
  return ok;
}

static lf_status malformed_load(lf_instance *instance, const void *data,
                                size_t bytes, const char *configuration,
                                const char *case_name) {
  lf_load_result result = {.struct_size = sizeof(result)};
  const lf_status status =
      load_ballercade(instance, data, bytes, configuration, &result);
  trace_status(case_name, status);
  return status;
}

static int test_load_transactionality(void) {
  int ok = 1;
  lf_status status = LF_INVALID_ARGUMENT;
  lf_instance *instance = create_ballercade(NULL, &status);
  uint8_t mutated[ENVELOPE_BYTES + 1U];
  uint8_t temp[ENVELOPE_BYTES + 1U];
  lf_input input = {.struct_size = sizeof(input), .buttons = 1U};
  lf_load_result load_result = {.struct_size = sizeof(load_result)};
  EXPECT(status == LF_OK && instance != NULL,
         "create instance for BCF1 transaction tests");
  if (instance == NULL) return 0;
  make_envelope();
  memcpy(mutated, envelope, ENVELOPE_BYTES);
  status = load_ballercade(instance, mutated, ENVELOPE_BYTES, NULL,
                           &load_result);
  trace_status("load.borrowed_bytes", status);
  EXPECT(status == LF_OK, "accept exact borrowed BCF1 content");
  mutated[0] ^= 0xffU;
  mutated[ENVELOPE_HEADER_BYTES] ^= 0xffU;
  status = lf_set_input(instance, &input);
  trace_status("load.pending_input", status);
  EXPECT(status == LF_OK, "record valid input before rejected loads");
  status = lf_set_input(instance,
      &(lf_input){.struct_size = sizeof(lf_input), .buttons = 4U});
  trace_status("load.invalid_input", status);
  EXPECT(status == LF_INVALID_ARGUMENT,
         "reject unsupported input bits");

  memset(temp, 0, sizeof(temp));
  memcpy(temp, envelope, ENVELOPE_BYTES);
  EXPECT(malformed_load(instance, NULL, ENVELOPE_BYTES, NULL, "load.null") ==
             LF_INVALID_ARGUMENT,
         "reject null BCF1 bytes");
  EXPECT(malformed_load(instance, temp, 0U, NULL, "load.empty") == LF_INVALID_ARGUMENT,
         "reject empty BCF1 content");
  EXPECT(malformed_load(instance, temp, ENVELOPE_BYTES - 1U, NULL,
                        "load.truncated") ==
             LF_INVALID_ARGUMENT,
         "reject truncated BCF1 content");
  EXPECT(malformed_load(instance, temp, ENVELOPE_BYTES + 1U, NULL,
                        "load.oversized") ==
             LF_INVALID_ARGUMENT,
         "reject BCF1 trailing byte");
  temp[0] = 'X';
  EXPECT(malformed_load(instance, temp, ENVELOPE_BYTES, NULL,
                        "load.wrong_magic") ==
             LF_INVALID_ARGUMENT,
         "reject BCF1 wrong magic");
  memcpy(temp, envelope, ENVELOPE_BYTES);
  memcpy(temp + 4U, "CA00", 4U);
  memcpy(temp + 12U, "FW00", 4U);
  EXPECT(malformed_load(instance, temp, ENVELOPE_BYTES, NULL,
                        "load.reversed_descriptors") ==
             LF_INVALID_ARGUMENT,
         "reject reversed BCF1 descriptors");
  memcpy(temp, envelope, ENVELOPE_BYTES);
  write_u32_le(temp + 8U, FIXTURE_BYTES - 1U);
  EXPECT(malformed_load(instance, temp, ENVELOPE_BYTES, NULL,
                        "load.wrong_length") ==
             LF_INVALID_ARGUMENT,
         "reject BCF1 descriptor with wrong image length");
  memcpy(temp, envelope, ENVELOPE_BYTES);
  write_u32_le(temp + 16U, 4096U);
  EXPECT(malformed_load(instance, temp, ENVELOPE_BYTES - 4096U, NULL,
                        "load.short_cartridge") == LF_INVALID_ARGUMENT,
         "reject compact BCF1 with a 4 KiB cartridge");
  EXPECT(malformed_load(instance, temp, ENVELOPE_BYTES, NULL,
                        "load.short_cartridge_descriptor") == LF_INVALID_ARGUMENT,
         "reject the 4 KiB cartridge descriptor at the fixed BCF1 envelope size");
  memcpy(temp, envelope, ENVELOPE_BYTES);
  EXPECT(malformed_load(instance, temp, ENVELOPE_BYTES,
                        "wrong-configuration", "load.wrong_configuration") ==
             LF_UNSUPPORTED,
         "reject unsupported BCF1 configuration");

  {
    lf_load_request request = {
        .struct_size = sizeof(request), .content_data = envelope,
        .content_size_bytes = ENVELOPE_BYTES, .configuration_id = NULL};
    lf_load_result malformed_result = {
        .struct_size = sizeof(lf_load_result) - 1U, .loaded = 0x55U,
        .content_size_bytes = 0x1234U,
        .effective_configuration_id = (const char *)(uintptr_t)1U};
    const lf_load_result before = malformed_result;
    status = lf_load(instance, &request, &malformed_result);
    trace_status("load.bad_result_size", status);
    EXPECT(status == LF_INVALID_ARGUMENT &&
               memcmp(&malformed_result, &before, sizeof(before)) == 0,
           "reject malformed load result without writing it");
  }

  if (capture_count < sizeof(captures) / sizeof(captures[0])) {
    if (advance_one(instance, 1U, 0, 1U, PADDED_STRIDE,
                    &captures[capture_count], "transaction.right")) {
      capture_count++;
    } else {
      ok = 0;
    }
  }
  input.buttons = 2U;
  status = lf_set_input(instance, &input);
  trace_status("load.pending_before_reload", status);
  EXPECT(status == LF_OK, "set pending input before the successful reload");
  make_envelope();
  status = load_ballercade(instance, envelope, ENVELOPE_BYTES, NULL,
                           &load_result);
  trace_status("load.cold_replay", status);
  EXPECT(status == LF_OK && load_result.loaded == 1U,
         "reload valid content after refused replacements");
  if (status == LF_OK && capture_count < sizeof(captures) / sizeof(captures[0])) {
    if (advance_one(instance, 0U, 0, 1U, VIDEO_STRIDE,
                    &captures[capture_count], "transaction.cold_replay")) {
      capture_count++;
    } else {
      ok = 0;
    }
  }
  (void)lf_destroy(&instance);
  return ok;
}

static int test_advance_boundaries(void) {
  int ok = 1;
  lf_status status = LF_INVALID_ARGUMENT;
  lf_instance *instance = create_ballercade(NULL, &status);
  uint8_t video[PADDED_EXTENT + 1U];
  int16_t audio[MAX_AUDIO_SAMPLES + 1U];
  uint8_t before_video[sizeof(video)];
  int16_t before_audio[sizeof(audio) / sizeof(audio[0])];
  lf_run_request request = {.struct_size = sizeof(request), .work_units = 1U,
      .video_data = video, .video_capacity_bytes = PADDED_EXTENT,
      .video_stride_bytes = PADDED_STRIDE, .audio_data = audio,
      .audio_capacity_samples = MAX_AUDIO_SAMPLES};
  lf_run_result result = {.struct_size = sizeof(result)};
  lf_load_result load_result = {.struct_size = sizeof(load_result)};
  EXPECT(status == LF_OK && instance != NULL,
         "create instance for output boundary tests");
  if (instance == NULL) return 0;
  make_envelope();
  status = load_ballercade(instance, envelope, ENVELOPE_BYTES, NULL,
                           &load_result);
  trace_status("boundary.load", status);
  EXPECT(status == LF_OK, "load fixture for output boundary tests");
  status = lf_advance(instance,
      &(lf_run_request){.struct_size = sizeof(lf_run_request), .work_units = 0U},
      &(lf_run_result){.struct_size = sizeof(lf_run_result)});
  trace_status("boundary.zero_no_buffers", status);
  EXPECT(status == LF_OK, "zero work ignores absent outputs after load");

  memset(video, 0xa5, sizeof(video));
  memset(audio, 0x5a, sizeof(audio));
  memcpy(before_video, video, sizeof(video));
  memcpy(before_audio, audio, sizeof(audio));
  request.video_capacity_bytes = PADDED_EXTENT - 1U;
  status = lf_advance(instance, &request, &result);
  trace_status("boundary.short_video", status);
  EXPECT(status == LF_BUFFER_TOO_SMALL &&
             memcmp(video, before_video, sizeof(video)) == 0 &&
             memcmp(audio, before_audio, sizeof(audio)) == 0,
         "reject one-byte-short video without writing either output");
  request.video_capacity_bytes = PADDED_EXTENT;
  request.audio_capacity_samples = expected_samples_for_frame(1U) - 1U;
  status = lf_advance(instance, &request, &result);
  trace_status("boundary.short_audio", status);
  EXPECT(status == LF_BUFFER_TOO_SMALL &&
             memcmp(video, before_video, sizeof(video)) == 0 &&
             memcmp(audio, before_audio, sizeof(audio)) == 0,
         "reject one-sample-short audio without writing either output");
  request.audio_capacity_samples = MAX_AUDIO_SAMPLES;
  request.video_data = NULL;
  status = lf_advance(instance, &request, &result);
  trace_status("boundary.absent_video", status);
  EXPECT(status == LF_BUFFER_TOO_SMALL,
         "report absent positive-call video output as short buffer");
  request.video_data = video;
  request.video_stride_bytes = VIDEO_STRIDE - 1U;
  status = lf_advance(instance, &request, &result);
  trace_status("boundary.invalid_stride", status);
  EXPECT(status == LF_INVALID_ARGUMENT,
         "reject video stride below the minimum");
  request.video_stride_bytes = SIZE_MAX;
  request.video_capacity_bytes = SIZE_MAX;
  status = lf_advance(instance, &request, &result);
  trace_status("boundary.overflow_stride", status);
  EXPECT(status == LF_LIMIT_EXCEEDED,
         "reject overflowing padded video extent before output access");
  request.video_stride_bytes = PADDED_STRIDE;
  request.video_capacity_bytes = PADDED_EXTENT;
  request.work_units = 2U;
  request.video_data = NULL;
  request.audio_data = NULL;
  status = lf_advance(instance, &request, &result);
  trace_status("boundary.work_before_buffers", status);
  EXPECT(status == LF_LIMIT_EXCEEDED,
         "check per-call work bounds before unusable output buffers");
  {
    lf_run_result bad_result = {.struct_size = sizeof(lf_run_result) - 1U,
                                .requested_units = 0x12345678U};
    const lf_run_result before = bad_result;
    request.work_units = 1U;
    status = lf_advance(instance, &request, &bad_result);
    trace_status("boundary.bad_result_size", status);
    EXPECT(status == LF_INVALID_ARGUMENT &&
               memcmp(&bad_result, &before, sizeof(before)) == 0,
           "reject malformed run result without writing it");
  }
  request = (lf_run_request){
      .struct_size = sizeof(request), .work_units = 1U,
      .video_data = video, .video_capacity_bytes = VIDEO_BYTES,
      .video_stride_bytes = VIDEO_STRIDE, .audio_data = audio,
      .audio_capacity_samples = expected_samples_for_frame(1U)};
  if (capture_count < sizeof(captures) / sizeof(captures[0])) {
    if (advance_one(instance, 2U, 1, 1U, VIDEO_STRIDE,
                    &captures[capture_count], "boundary.exact_capacity")) {
      capture_count++;
    } else {
      ok = 0;
    }
  }
  (void)lf_destroy(&instance);
  return ok;
}

static int test_independent_instances_and_session_limit(void) {
  int ok = 1;
  lf_status status_a = LF_INVALID_ARGUMENT;
  lf_status status_b = LF_INVALID_ARGUMENT;
  lf_instance *a = create_ballercade(NULL, &status_a);
  lf_instance *b = create_ballercade(NULL, &status_b);
  lf_load_result load_a = {.struct_size = sizeof(load_a)};
  lf_load_result load_b = {.struct_size = sizeof(load_b)};
  EXPECT(status_a == LF_OK && status_b == LF_OK && a != NULL && b != NULL,
         "create two independent Ballercade owner instances");
  if (a == NULL || b == NULL) {
    if (a != NULL) (void)lf_destroy(&a);
    if (b != NULL) (void)lf_destroy(&b);
    return 0;
  }
  make_envelope();
  status_a = load_ballercade(a, envelope, ENVELOPE_BYTES, NULL, &load_a);
  status_b = load_ballercade(b, envelope, ENVELOPE_BYTES, NULL, &load_b);
  trace_status("instances.load_a", status_a);
  trace_status("instances.load_b", status_b);
  EXPECT(status_a == LF_OK && status_b == LF_OK,
         "load the same generated pair into both instances");
  for (uint32_t combination = 0U; combination < 4U; ++combination) {
    const uint32_t other_buttons = 3U - combination;
    char name_a[40];
    char name_b[40];
    (void)snprintf(name_a, sizeof(name_a), "interleave.a_%u", combination);
    (void)snprintf(name_b, sizeof(name_b), "interleave.b_%u", combination);
    if (capture_count < sizeof(captures) / sizeof(captures[0])) {
      if (advance_one(a, combination, 1, (uint64_t)combination + 1U,
                      PADDED_STRIDE, &captures[capture_count], name_a)) {
        capture_count++;
      } else {
        ok = 0;
      }
    }
    if (capture_count < sizeof(captures) / sizeof(captures[0])) {
      if (advance_one(b, other_buttons, 1, (uint64_t)combination + 1U,
                      PADDED_STRIDE, &captures[capture_count], name_b)) {
        capture_count++;
      } else {
        ok = 0;
      }
    }
  }
  {
    lf_run_request request = {
        .struct_size = sizeof(request), .work_units = 2U,
        .video_data = NULL, .video_capacity_bytes = 0U,
        .video_stride_bytes = 0U, .audio_data = NULL,
        .audio_capacity_samples = 0U,
    };
    lf_run_result result = {.struct_size = sizeof(result)};
    status_a = lf_advance(a, &request, &result);
    trace_status("session.eighth_two_units", status_a);
    EXPECT(status_a == LF_LIMIT_EXCEEDED && result.cumulative_units == 4U,
           "refuse over-bound work before output buffers on an active session");
  }
  (void)lf_destroy(&a);
  (void)lf_destroy(&b);

  {
    lf_instance *limited = create_ballercade(NULL, &status_a);
    lf_load_result load_result = {.struct_size = sizeof(load_result)};
    uint8_t video[PADDED_EXTENT];
    int16_t audio[MAX_AUDIO_SAMPLES];
    lf_run_request request = {0};
    lf_run_result result = {.struct_size = sizeof(result)};
    if (limited == NULL) {
      EXPECT(0, "create instance for eight-frame limit test");
      return 0;
    }
    status_a = load_ballercade(limited, envelope, ENVELOPE_BYTES, NULL,
                               &load_result);
    trace_status("session.limit_load", status_a);
    EXPECT(status_a == LF_OK, "load instance for cumulative frame bound");
    for (uint64_t frame = 1U; frame <= 8U; ++frame) {
      char frame_case[40];
      (void)snprintf(frame_case, sizeof(frame_case), "session.frame_%" PRIu64,
                     frame);
      if (capture_count < sizeof(captures) / sizeof(captures[0]) &&
          advance_one(limited, (uint32_t)(frame & 3U), 1, frame,
                      PADDED_STRIDE, &captures[capture_count], frame_case)) {
        capture_count++;
      } else {
        ok = 0;
      }
    }
    memset(video, 0x6a, sizeof(video));
    memset(audio, 0x7b, sizeof(audio));
    request = (lf_run_request){
        .struct_size = sizeof(request), .work_units = 1U,
        .video_data = video, .video_capacity_bytes = sizeof(video),
        .video_stride_bytes = PADDED_STRIDE, .audio_data = audio,
        .audio_capacity_samples = MAX_AUDIO_SAMPLES,
    };
    result = (lf_run_result){.struct_size = sizeof(result)};
    status_a = lf_advance(limited, &request, &result);
    trace_status("session.ninth_frame", status_a);
    EXPECT(status_a == LF_LIMIT_EXCEEDED && result.cumulative_units == 8U &&
               video[0] == 0x6aU && audio[0] == (int16_t)0x7b7b,
           "refuse ninth session frame without changing outputs or progress");
    request.work_units = 0U;
    request.video_data = NULL;
    request.video_capacity_bytes = 0U;
    request.audio_data = NULL;
    request.audio_capacity_samples = 0U;
    status_a = lf_advance(limited, &request, &result);
    trace_status("session.zero_after_limit", status_a);
    EXPECT(status_a == LF_OK && result.cumulative_units == 8U &&
               result.actual_units == 0U,
           "allow zero work after the session limit without progress");
    (void)lf_destroy(&limited);
  }
  return ok;
}

static void write_hex(FILE *file, const uint8_t *bytes, size_t count) {
  static const char digits[] = "0123456789abcdef";
  for (size_t index = 0U; index < count; ++index) {
    (void)fputc(digits[bytes[index] >> 4U], file);
    (void)fputc(digits[bytes[index] & 0x0fU], file);
  }
}

static int write_report(const char *path, const lf_profile *profile) {
  FILE *file = fopen(path, "wb");
  int valid = 1;
  if (file == NULL) return 0;
  (void)fprintf(file,
      "format=ballercade-libfuturo-source-v1\nsource_commit=%s\n"
      "profile=%s\nconfiguration=%s\ncore=%s\nbuild_id=%s\n"
      "api_revision=%u\nbehavior_revision=%u\n"
      "frame_rate=%u/%u\nvideo=RGB24:%ux%u:stride=%u\n"
      "audio=S16-native:interleaved:48000/1:mono:max_scalars=%u\n"
      "canonical_trace_bytes=%zu\n",
      BALLERCADE_LIBFUTURO_COMMIT, profile->profile_id,
      profile->effective_configuration_id, profile->core_id, profile->build_id,
      profile->api_revision, profile->behavior_revision,
      profile->frame_rate_numerator, profile->frame_rate_denominator,
      profile->video_width, profile->video_height,
      (unsigned)profile->min_video_stride_bytes,
      (unsigned)profile->max_audio_samples_per_call, report_trace_used);
  if (report_trace_used != 0U &&
      fwrite(report_trace, 1U, report_trace_used, file) != report_trace_used) {
    valid = 0;
  }
  for (size_t index = 0U; index < capture_count; ++index) {
    const frame_capture *capture = &captures[index];
    (void)fprintf(file,
        "frame.%zu.name=%s\nframe.%zu.buttons=%u\n"
        "frame.%zu.frame_number=%" PRIu64 "\n"
        "frame.%zu.actual_units=%u\nframe.%zu.cumulative_units=%" PRIu64 "\n"
        "frame.%zu.video_stride=%zu\nframe.%zu.video_extent=%zu\n"
        "frame.%zu.video_bytes=%zu\nframe.%zu.rgb24.packed.hex=",
        index, capture->name, index, capture->buttons,
        index, capture->frame_number, index, capture->actual_units,
        index, capture->cumulative_units, index, capture->video_stride,
        index, capture->video_extent, index, (size_t)VIDEO_BYTES, index);
    write_hex(file, capture->video, VIDEO_BYTES);
    (void)fprintf(file, "\nframe.%zu.audio_scalar_count=%zu\n"
                       "frame.%zu.s16le.hex=",
                  index, capture->audio_count, index);
    for (size_t sample = 0U; sample < capture->audio_count; ++sample) {
      const uint16_t value = (uint16_t)capture->audio[sample];
      const uint8_t encoded[2] = {
          (uint8_t)value, (uint8_t)(value >> 8U)};
      write_hex(file, encoded, sizeof(encoded));
    }
    (void)fputc('\n', file);
  }
  if (fclose(file) != 0) valid = 0;
  return valid;
}

static int test_shared_graphics_cart(void) {
  static const unsigned checked_bytes[] = {
      0U, 1U, 2U, GRAPHICS_COUNTER_ADDRESS - GRAPHICS_SCREEN_BASE,
      GRAPHICS_COLLISION_ADDRESS - GRAPHICS_SCREEN_BASE};
  static const uint8_t palette[4] = {0U, 2U, 4U, 7U};
  static uint8_t local_cart[FIXTURE_BYTES];
  static uint8_t local_envelope[ENVELOPE_BYTES];
  static uint8_t video[VIDEO_BYTES];
  static int16_t audio[MAX_AUDIO_SAMPLES];
  lf_status status = LF_INVALID_ARGUMENT;
  lf_load_result load = {.struct_size = sizeof(load)};
  lf_instance *instance = create_ballercade(NULL, &status);
  int ok = 1;
  EXPECT(status == LF_OK && instance != NULL,
         "create an instance for the shared graphics cart");
  if (instance == NULL) return 0;
  graphics_cart_build(local_cart);
  memcpy(local_envelope, "BCF1FW00", 8U);
  write_u32_le(local_envelope + 8U, FIXTURE_BYTES);
  memcpy(local_envelope + 12U, "CA00", 4U);
  write_u32_le(local_envelope + 16U, FIXTURE_BYTES);
  memcpy(local_envelope + ENVELOPE_HEADER_BYTES, boot_image, FIXTURE_BYTES);
  memcpy(local_envelope + ENVELOPE_HEADER_BYTES + FIXTURE_BYTES, local_cart,
         FIXTURE_BYTES);
  status = load_ballercade(instance, local_envelope, ENVELOPE_BYTES, NULL,
                           &load);
  EXPECT(status == LF_OK, "load the shared graphics cart through the provider");
  for (unsigned frame = 1U; status == LF_OK && frame <= GRAPHICS_FRAMES;
       ++frame) {
    const size_t audio_count = expected_samples_for_frame(frame);
    lf_run_request request = {
        .struct_size = sizeof(request),
        .work_units = 1U,
        .video_data = video,
        .video_capacity_bytes = sizeof(video),
        .video_stride_bytes = VIDEO_STRIDE,
        .audio_data = audio,
        .audio_capacity_samples = audio_count,
    };
    lf_run_result result = {.struct_size = sizeof(result)};
    status = lf_advance(instance, &request, &result);
    EXPECT(status == LF_OK && result.actual_units == 1U && result.video_valid == 1U,
           "complete a shared graphics frame");
    if (!ok) break;
    for (size_t check = 0U; check < sizeof(checked_bytes) / sizeof(checked_bytes[0]); ++check) {
      const unsigned offset = checked_bytes[check];
      const uint8_t expected = graphics_cart_expected_byte(frame, offset);
      int matches = 1;
      for (unsigned pixel = 0U; pixel < 4U; ++pixel) {
        const uint8_t index = (uint8_t)((expected >> ((3U - pixel) * 2U)) & 3U);
        const uint8_t component = rgb_component(palette[index]);
        const uint8_t *rgb = video + (offset * 4U + pixel) * 3U;
        if (rgb[0] != component || rgb[1] != component ||
            rgb[2] != component) {
          matches = 0;
        }
      }
      EXPECT(matches, "match literal shift, flop, collision and interrupt pixels");
    }
    trace_line("case.graphics.frame.%u.literal_pixels=%s\n", frame,
               ok ? "matched" : "difference");
  }
  status = lf_destroy(&instance);
  EXPECT(status == LF_OK, "destroy the shared graphics cart instance");
  return ok;
}

int main(int argc, char **argv) {
  int ok = 1;
  lf_profile profile = {.struct_size = sizeof(profile)};
  lf_status status = LF_INVALID_ARGUMENT;
  if (argc != 4) {
    (void)fprintf(stderr,
        "usage: ballercade_libfuturo_provider_consumer BOOT.bin CART.bin REPORT\n");
    return 2;
  }
  EXPECT(read_exact_file(argv[1], boot_image, sizeof(boot_image)),
         "read generated firmware fixture exactly");
  EXPECT(read_exact_file(argv[2], cart_image, sizeof(cart_image)),
         "read generated cart fixture exactly");
  if (failed_assertions != 0U) return 1;
  make_envelope();
  ok &= test_profile_and_capabilities();
  ok &= test_allocator_pairing();
  ok &= test_synthetic_owner();
  ok &= test_zero_work_and_unsupported_operations();
  ok &= test_load_transactionality();
  ok &= test_advance_boundaries();
  ok &= test_independent_instances_and_session_limit();
  ok &= test_shared_graphics_cart();
  status = lf_get_profile(BALLERCADE_PROFILE_ID, NULL, &profile);
  if (!expect(status == LF_OK && profile.build_id != NULL,
              "read final profile identity for the deterministic report")) {
    ok = 0;
  }
  trace_status("profile.final", status);
  EXPECT(capture_count == 20U,
         "capture every positive LF frame's canonical RGB24 and S16 output");
  EXPECT(report_trace_used < sizeof(report_trace),
         "retain complete deterministic LF call trace");
  (void)printf("1..%zu\n", assertion_count);
  if (ok && failed_assertions == 0U) {
    if (!write_report(argv[3], &profile)) {
      (void)expect(0, "write deterministic provider route report");
      return 1;
    }
    return 0;
  }
  return 1;
}
