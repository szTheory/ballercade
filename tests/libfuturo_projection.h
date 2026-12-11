#ifndef BALLERCADE_LIBFUTURO_PROJECTION_H
#define BALLERCADE_LIBFUTURO_PROJECTION_H

#include <stddef.h>
#include <stdint.h>

#include <libfuturo/libfuturo.h>

#define BALLERCADE_FIT_PROFILE_ID "ballercade-astrocade-home-v1"
#define BALLERCADE_FIT_ENVELOPE_BYTES 16404u
#define BALLERCADE_FIT_ENVELOPE_HEADER_BYTES 20u
#define BALLERCADE_FIT_BUTTON_RIGHT UINT32_C(0x01)
#define BALLERCADE_FIT_BUTTON_TRIGGER UINT32_C(0x02)
#define BALLERCADE_FIT_INPUT_MASK \
  (BALLERCADE_FIT_BUTTON_RIGHT | BALLERCADE_FIT_BUTTON_TRIGGER)

typedef struct ballercade_fit_instance ballercade_fit_instance;

typedef enum ballercade_fit_status {
  BALLERCADE_FIT_OK = 0,
  BALLERCADE_FIT_INVALID_ARGUMENT,
  BALLERCADE_FIT_UNSUPPORTED_PROFILE,
  BALLERCADE_FIT_INSUFFICIENT_CAPACITY,
  BALLERCADE_FIT_WORK_LIMIT,
  BALLERCADE_FIT_UNLOADED,
  BALLERCADE_FIT_RESOURCE_EXHAUSTED
} ballercade_fit_status;

typedef struct ballercade_fit_profile {
  const char *profile_id;
  const char *configuration_id;
  uint32_t max_work_units;
  uint32_t max_guest_units;
  uint32_t max_overshoot_units;
  uint32_t video_width;
  uint32_t video_height;
  uint32_t audio_rate_numerator;
  uint32_t audio_rate_denominator;
  uint32_t audio_channels;
  uint32_t frame_rate_numerator;
  uint32_t frame_rate_denominator;
  size_t min_video_stride_bytes;
  size_t max_audio_samples_per_call;
  lf_time_unit time_unit;
  lf_input_sampling input_sampling;
  lf_video_format video_format;
  lf_audio_encoding audio_encoding;
  lf_audio_layout audio_layout;
} ballercade_fit_profile;

typedef struct ballercade_fit_request {
  size_t struct_size;
  uint32_t work_units;
  uint32_t buttons;
  uint8_t *video_data;
  size_t video_capacity_bytes;
  size_t video_stride_bytes;
  int16_t *audio_data;
  size_t audio_capacity_samples;
} ballercade_fit_request;

typedef struct ballercade_fit_result {
  ballercade_fit_status status;
  uint32_t requested_units;
  uint32_t actual_units;
  uint32_t overshoot_units;
  uint32_t sampled_buttons;
  lf_stop_reason stop_reason;
  uint32_t video_valid;
  uint32_t audio_valid;
  uint64_t cumulative_units;
  uint32_t core_ticks_valid;
  uint64_t cumulative_core_ticks;
  lf_time_unit time_unit;
  uint32_t video_width;
  uint32_t video_height;
  lf_video_format video_format;
  size_t video_stride_bytes;
  size_t video_extent_bytes;
  lf_audio_encoding audio_encoding;
  lf_audio_layout audio_layout;
  uint32_t audio_rate_numerator;
  uint32_t audio_rate_denominator;
  uint32_t audio_channels;
  size_t audio_produced_samples;
} ballercade_fit_result;

ballercade_fit_status ballercade_fit_get_profile(
    const char *profile_id, ballercade_fit_profile *out);
ballercade_fit_status ballercade_fit_create(
    const char *profile_id, ballercade_fit_instance **out);
void ballercade_fit_destroy(ballercade_fit_instance **owned);
ballercade_fit_status ballercade_fit_load(
    ballercade_fit_instance *instance, const uint8_t *envelope,
    size_t envelope_size);
ballercade_fit_result ballercade_fit_advance(
    ballercade_fit_instance *instance,
    const ballercade_fit_request *request);

#endif
