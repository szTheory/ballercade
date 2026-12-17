#include "libfuturo_projection.h"

#include "ballercade.h"

#include <libfuturo/libfuturo.h>

#include <stdlib.h>
#include <string.h>

struct ballercade_fit_instance {
  ballercade_machine *machine;
  uint64_t cumulative_frames;
  int loaded;
};

static const ballercade_fit_profile fit_profile = {
    .profile_id = BALLERCADE_FIT_PROFILE_ID,
    .configuration_id = "ballercade-home-default",
    .max_work_units = 1u,
    .max_guest_units = 8u,
    .max_overshoot_units = 0u,
    .video_width = BALLERCADE_VIDEO_WIDTH,
    .video_height = BALLERCADE_VIDEO_HEIGHT,
    .audio_rate_numerator = BALLERCADE_AUDIO_RATE,
    .audio_rate_denominator = 1u,
    .audio_channels = 1u,
    .frame_rate_numerator = BALLERCADE_CPU_CLOCK_NUMERATOR,
    .frame_rate_denominator = 238420u,
    .min_video_stride_bytes = BALLERCADE_VIDEO_STRIDE,
    .max_audio_samples_per_call =
        ((size_t)BALLERCADE_MAX_ADVANCE_TSTATES * 384000u) /
            BALLERCADE_CPU_CLOCK_NUMERATOR + 1u,
    .time_unit = LF_TIME_FRAME,
    .input_sampling = LF_INPUT_AT_ADVANCE_START,
    .video_format = LF_VIDEO_RGB24,
    .audio_encoding = LF_AUDIO_S16_NATIVE,
    .audio_layout = LF_AUDIO_INTERLEAVED,
};

static ballercade_fit_status map_native_status(ballercade_status status) {
  switch (status) {
    case BALLERCADE_OK: return BALLERCADE_FIT_OK;
    case BALLERCADE_INVALID_ARGUMENT: return BALLERCADE_FIT_INVALID_ARGUMENT;
    case BALLERCADE_UNSUPPORTED_PROFILE:
    case BALLERCADE_UNSUPPORTED_EXTENT:
      return BALLERCADE_FIT_UNSUPPORTED_PROFILE;
    case BALLERCADE_INSUFFICIENT_CAPACITY:
      return BALLERCADE_FIT_INSUFFICIENT_CAPACITY;
    case BALLERCADE_ALLOCATION_FAILURE:
      return BALLERCADE_FIT_RESOURCE_EXHAUSTED;
    case BALLERCADE_UNLOADED: return BALLERCADE_FIT_UNLOADED;
    case BALLERCADE_WORK_LIMIT:
    case BALLERCADE_COUNTER_OVERFLOW:
      return BALLERCADE_FIT_WORK_LIMIT;
  }
  return BALLERCADE_FIT_INVALID_ARGUMENT;
}

static int checked_video_extent(size_t stride, size_t *extent) {
  const size_t row_bytes = (size_t)BALLERCADE_VIDEO_STRIDE;
  const size_t rows_before_last = (size_t)BALLERCADE_VIDEO_HEIGHT - 1u;
  if (extent == NULL || stride < row_bytes ||
      (rows_before_last != 0u &&
       stride > (SIZE_MAX - row_bytes) / rows_before_last)) {
    return 0;
  }
  *extent = rows_before_last * stride + row_bytes;
  return 1;
}

static uint32_t read_u32_le(const uint8_t *source) {
  return (uint32_t)source[0] | ((uint32_t)source[1] << 8u) |
         ((uint32_t)source[2] << 16u) | ((uint32_t)source[3] << 24u);
}

ballercade_fit_status ballercade_fit_get_profile(
    const char *profile_id, ballercade_fit_profile *out) {
  if (profile_id == NULL || out == NULL) {
    return BALLERCADE_FIT_INVALID_ARGUMENT;
  }
  *out = (ballercade_fit_profile){0};
  if (strcmp(profile_id, BALLERCADE_FIT_PROFILE_ID) != 0) {
    return BALLERCADE_FIT_UNSUPPORTED_PROFILE;
  }
  *out = fit_profile;
  return BALLERCADE_FIT_OK;
}

ballercade_fit_status ballercade_fit_create(
    const char *profile_id, ballercade_fit_instance **out) {
  if (out == NULL) return BALLERCADE_FIT_INVALID_ARGUMENT;
  *out = NULL;
  if (profile_id == NULL) return BALLERCADE_FIT_INVALID_ARGUMENT;
  if (strcmp(profile_id, BALLERCADE_FIT_PROFILE_ID) != 0)
    return BALLERCADE_FIT_UNSUPPORTED_PROFILE;
  *out = calloc(1u, sizeof(**out));
  if (*out == NULL) return BALLERCADE_FIT_RESOURCE_EXHAUSTED;
  (*out)->machine = ballercade_create();
  if ((*out)->machine == NULL) {
    free(*out);
    *out = NULL;
    return BALLERCADE_FIT_RESOURCE_EXHAUSTED;
  }
  return BALLERCADE_FIT_OK;
}

void ballercade_fit_destroy(ballercade_fit_instance **owned) {
  if (owned == NULL) return;
  if (*owned != NULL) ballercade_destroy((*owned)->machine);
  free(*owned);
  *owned = NULL;
}

ballercade_fit_status ballercade_fit_load(
    ballercade_fit_instance *instance, const uint8_t *envelope,
    size_t envelope_size) {
  const size_t firmware_size = 8192u;
  const size_t cart_size = 8192u;
  if (instance == NULL || envelope == NULL ||
      envelope_size != BALLERCADE_FIT_ENVELOPE_BYTES) {
    return BALLERCADE_FIT_INVALID_ARGUMENT;
  }
  if (memcmp(envelope, "BCF1FW00", 8u) != 0 ||
      read_u32_le(envelope + 8u) != firmware_size ||
      memcmp(envelope + 12u, "CA00", 4u) != 0 ||
      read_u32_le(envelope + 16u) != cart_size ||
      firmware_size > SIZE_MAX - BALLERCADE_FIT_ENVELOPE_HEADER_BYTES ||
      cart_size > SIZE_MAX - BALLERCADE_FIT_ENVELOPE_HEADER_BYTES -
                      firmware_size ||
      BALLERCADE_FIT_ENVELOPE_HEADER_BYTES + firmware_size + cart_size !=
          envelope_size) {
    return BALLERCADE_FIT_INVALID_ARGUMENT;
  }
  const ballercade_span firmware = {
      .data = envelope + BALLERCADE_FIT_ENVELOPE_HEADER_BYTES,
      .size = firmware_size,
  };
  const ballercade_span cart = {
      .data = envelope + BALLERCADE_FIT_ENVELOPE_HEADER_BYTES + firmware_size,
      .size = cart_size,
  };
  ballercade_status status = ballercade_load(
      instance->machine, BALLERCADE_FIT_PROFILE_ID, firmware, cart);
  if (status != BALLERCADE_OK) return map_native_status(status);
  instance->cumulative_frames = 0u;
  instance->loaded = 1;
  return BALLERCADE_FIT_OK;
}

ballercade_fit_result ballercade_fit_advance(
    ballercade_fit_instance *instance,
    const ballercade_fit_request *request) {
  ballercade_fit_result result = {
      .status = BALLERCADE_FIT_INVALID_ARGUMENT,
      .stop_reason = LF_STOP_REJECTED,
      .time_unit = LF_TIME_FRAME,
      .video_format = LF_VIDEO_RGB24,
      .audio_encoding = LF_AUDIO_S16_NATIVE,
      .audio_layout = LF_AUDIO_INTERLEAVED,
      .video_width = BALLERCADE_VIDEO_WIDTH,
      .video_height = BALLERCADE_VIDEO_HEIGHT,
      .audio_rate_numerator = BALLERCADE_AUDIO_RATE,
      .audio_rate_denominator = 1u,
      .audio_channels = 1u,
  };
  if (instance == NULL || request == NULL ||
      request->struct_size != sizeof(*request)) {
    return result;
  }
  result.requested_units = request->work_units;
  result.cumulative_units = instance->cumulative_frames;
  result.sampled_buttons = request->buttons;
  result.video_stride_bytes = request->video_stride_bytes;
  if ((request->buttons & ~BALLERCADE_FIT_INPUT_MASK) != 0u) return result;
  if (request->work_units == 0u) {
    result.status = BALLERCADE_FIT_OK;
    result.stop_reason = LF_STOP_BUDGET_REACHED;
    return result;
  }
  if (request->work_units > fit_profile.max_work_units) {
    result.status = BALLERCADE_FIT_WORK_LIMIT;
    return result;
  }
  if (!instance->loaded) {
    result.status = BALLERCADE_FIT_UNLOADED;
    return result;
  }
  if (instance->cumulative_frames > fit_profile.max_guest_units ||
      (uint64_t)request->work_units >
          (uint64_t)fit_profile.max_guest_units -
              instance->cumulative_frames) {
    result.status = BALLERCADE_FIT_WORK_LIMIT;
    return result;
  }
  size_t video_extent = 0u;
  if (!checked_video_extent(request->video_stride_bytes, &video_extent)) {
    result.status = BALLERCADE_FIT_INVALID_ARGUMENT;
    return result;
  }
  if (request->video_data == NULL || request->audio_data == NULL ||
      request->video_capacity_bytes < video_extent) {
    result.status = BALLERCADE_FIT_INSUFFICIENT_CAPACITY;
    return result;
  }

  uint8_t *packed_video = malloc(BALLERCADE_VIDEO_BYTES);
  if (packed_video == NULL) {
    result.status = BALLERCADE_FIT_RESOURCE_EXHAUSTED;
    return result;
  }

  ballercade_input input = {0};
  for (size_t port = 0u; port < 4u; ++port) input.rotary[port] = 128u;
  if ((request->buttons & BALLERCADE_FIT_BUTTON_RIGHT) != 0u)
    input.ports[0] |= BALLERCADE_PLAYER_RIGHT;
  if ((request->buttons & BALLERCADE_FIT_BUTTON_TRIGGER) != 0u)
    input.ports[0] |= BALLERCADE_PLAYER_TRIGGER;
  ballercade_advance_request native_request = {
      .tstates = BALLERCADE_MAX_ADVANCE_TSTATES,
      .input = &input,
      .rgb24 = packed_video,
      .rgb24_capacity = BALLERCADE_VIDEO_BYTES,
      .mono_s16 = request->audio_data,
      .mono_s16_capacity = request->audio_capacity_samples,
      .trace = NULL,
      .trace_capacity = 0u,
  };
  ballercade_advance_result native_result = ballercade_advance(
      instance->machine, &native_request);
  result.status = map_native_status(native_result.status);
  result.stop_reason = native_result.status == BALLERCADE_OK &&
                               native_result.frame_complete ?
                           LF_STOP_BUDGET_REACHED : LF_STOP_REJECTED;
  result.cumulative_units = native_result.complete_frames;
  if (native_result.status != BALLERCADE_OK || !native_result.frame_complete ||
      native_result.actual_tstates == 0u ||
      native_result.complete_frames != instance->cumulative_frames + 1u) {
    free(packed_video);
    if (result.status == BALLERCADE_FIT_OK)
      result.status = BALLERCADE_FIT_WORK_LIMIT;
    return result;
  }
  instance->cumulative_frames = native_result.complete_frames;
  result.actual_units = 1u;
  result.overshoot_units = 0u;
  result.video_valid = 1u;
  result.audio_valid = 1u;
  result.core_ticks_valid = 0u;
  result.cumulative_core_ticks = 0u;
  result.video_extent_bytes = video_extent;
  result.audio_produced_samples = native_result.audio_samples;
  for (size_t row = 0u; row < (size_t)BALLERCADE_VIDEO_HEIGHT; ++row) {
    memcpy(request->video_data + row * request->video_stride_bytes,
           packed_video + row * (size_t)BALLERCADE_VIDEO_STRIDE,
           BALLERCADE_VIDEO_STRIDE);
  }
  free(packed_video);
  return result;
}
