/* Standalone LibFuturo provider for the web module. It implements the public
   lf_* functions of the header pinned in cmake/WebModulePins.cmake, so
   LibFuturo's unmodified browser bridge links against Ballercade directly.
   The native route in libfuturo.c targets a patched header and needs 64-bit
   pointers; this file must also compile for wasm32. */
#include <libfuturo/libfuturo.h>

#include "ballercade_cadence.h"
#include "machine_internal.h"

#include <stdlib.h>
#include <string.h>

#ifndef LF_BUILD_ID
#error "LF_BUILD_ID must be defined; cmake/WebModulePins.cmake is its source"
#endif

/* Public identifiers. A host records these when it registers the module, so a
   later change needs coordination. The build script reads the first two. */
#define WEB_PROFILE_ID "ballercade-astrocade-home-web-v1"
#define WEB_CONFIGURATION_ID "ballercade-home-default"
#define WEB_CORE_ID "ballercade"
#define WEB_API_REVISION 1U
#define WEB_BEHAVIOR_REVISION 1U

/* Input layout: bits 0-4 are player one's stick and trigger (native port 0),
   bits 5 and 6 turn the knob, bit 7 is reserved, bits 8-31 are the 24 keys. */
#define WEB_INPUT_MASK UINT32_C(0xffffff7f)
#define WEB_PORT0_MASK UINT32_C(0x1f)
#define WEB_KNOB_DOWN UINT32_C(0x20)
#define WEB_KNOB_UP UINT32_C(0x40)
#define WEB_KEYPAD_SHIFT 8U

#define WEB_KNOB_STEP 2U
#define WEB_KNOB_REST 128U
#define WEB_KNOB_MAX 255U

/* Content container "BCPK": magic, then u32le version, firmware length and
   cartridge length, then the two images. */
#define WEB_HEADER_BYTES 16U
#define WEB_CONTENT_VERSION 1U
#define WEB_MAX_CONTENT_BYTES \
  (WEB_HEADER_BYTES + BALLERCADE_FIRMWARE_BYTES + BALLERCADE_CART_BYTES)

#define WEB_MAX_WORK_UNITS 1U
#define WEB_MAX_AUDIO_SAMPLES 800U
/* One frame lasts 59605 / 2 CPU ticks, so the frame rate is the CPU clock
   numerator over 8 * 59605 / 2. */
#define WEB_FRAME_RATE_DENOMINATOR 238420U

struct lf_instance {
  lf_deallocate_fn deallocate;
  void *allocator_context;
  ballercade_machine *machine;
  uint64_t frames;
  uint32_t pending_buttons;
  uint8_t knob;
  int loaded;
  /* The machine renders here; the caller's buffers change only on success. */
  uint8_t video[BALLERCADE_VIDEO_BYTES];
  int16_t audio[WEB_MAX_AUDIO_SAMPLES];
};

static void *default_allocate(void *context, size_t bytes) {
  (void)context;
  return malloc(bytes);
}

static void default_deallocate(void *context, void *allocation) {
  (void)context;
  free(allocation);
}

static int supported_profile(const char *profile_id) {
  return profile_id != NULL && strcmp(profile_id, WEB_PROFILE_ID) == 0;
}

/* NULL selects the default configuration, which is also the only one. */
static int supported_configuration(const char *configuration_id) {
  return configuration_id == NULL ||
         strcmp(configuration_id, WEB_CONFIGURATION_ID) == 0;
}

static int has_content(const lf_instance *instance) {
  return instance != NULL && instance->loaded;
}

static lf_status map_machine_status(ballercade_status status) {
  switch (status) {
    case BALLERCADE_OK: return LF_OK;
    case BALLERCADE_UNSUPPORTED_PROFILE:
    case BALLERCADE_UNSUPPORTED_EXTENT: return LF_UNSUPPORTED;
    case BALLERCADE_INSUFFICIENT_CAPACITY: return LF_BUFFER_TOO_SMALL;
    case BALLERCADE_WORK_LIMIT:
    case BALLERCADE_COUNTER_OVERFLOW: return LF_LIMIT_EXCEEDED;
    case BALLERCADE_ALLOCATION_FAILURE: return LF_RESOURCE_EXHAUSTED;
    case BALLERCADE_INVALID_ARGUMENT:
    case BALLERCADE_UNLOADED: return LF_INVALID_ARGUMENT;
  }
  return LF_INVALID_ARGUMENT;
}

lf_status lf_get_profile(const char *profile_id, const char *configuration_id,
                         lf_profile *out) {
  if (out == NULL || out->struct_size != sizeof(*out)) {
    return LF_INVALID_ARGUMENT;
  }
  *out = (lf_profile){.struct_size = sizeof(*out)};
  if (!supported_profile(profile_id)) {
    return LF_INVALID_ARGUMENT;
  }
  if (!supported_configuration(configuration_id)) {
    return LF_UNSUPPORTED;
  }
  *out = (lf_profile){
      .struct_size = sizeof(*out),
      .profile_id = WEB_PROFILE_ID,
      .core_id = WEB_CORE_ID,
      .build_id = LF_BUILD_ID,
      .api_revision = WEB_API_REVISION,
      .behavior_revision = WEB_BEHAVIOR_REVISION,
      .input_mask = WEB_INPUT_MASK,
      .max_work_units = WEB_MAX_WORK_UNITS,
      .max_guest_units = UINT32_MAX,
      .atomic_quantum_units = 1U,
      .max_overshoot_units = 0U,
      .time_unit = LF_TIME_FRAME,
      .input_sampling = LF_INPUT_AT_ADVANCE_START,
      .video_format = LF_VIDEO_RGB24,
      .audio_encoding = LF_AUDIO_S16_NATIVE,
      .audio_layout = LF_AUDIO_INTERLEAVED,
      .video_width = BALLERCADE_VIDEO_WIDTH,
      .video_height = BALLERCADE_VIDEO_HEIGHT,
      .video_bytes_per_pixel = 3U,
      .audio_rate_numerator = BALLERCADE_AUDIO_RATE,
      .audio_rate_denominator = 1U,
      .audio_channels = 1U,
      .min_video_stride_bytes = BALLERCADE_VIDEO_STRIDE,
      .max_audio_samples_per_call = WEB_MAX_AUDIO_SAMPLES,
      .media_extent_bytes = 0U,
      .max_content_bytes = WEB_MAX_CONTENT_BYTES,
      .effective_configuration_id = WEB_CONFIGURATION_ID,
      .frame_rate_numerator = BALLERCADE_CPU_CLOCK_NUMERATOR,
      .frame_rate_denominator = WEB_FRAME_RATE_DENOMINATOR,
      .pixel_aspect_numerator = 1U,
      .pixel_aspect_denominator = 1U,
  };
  return LF_OK;
}

lf_status lf_get_capability(const char *profile_id,
                            const char *configuration_id,
                            lf_capability capability, uint32_t *supported) {
  if (supported == NULL) {
    return LF_INVALID_ARGUMENT;
  }
  *supported = 0U;
  if (!supported_profile(profile_id)) {
    return LF_INVALID_ARGUMENT;
  }
  if (!supported_configuration(configuration_id)) {
    return LF_UNSUPPORTED;
  }
  switch (capability) {
    case LF_CAP_LOGICAL_INPUT:
    case LF_CAP_BOUNDED_EXECUTION:
    case LF_CAP_SOFTWARE_VIDEO:
    case LF_CAP_AUDIO:
      *supported = 1U;
      return LF_OK;
    case LF_CAP_IN_MEMORY_MEDIA_COPY:
    case LF_CAP_SNAPSHOT:
    case LF_CAP_HARDWARE_VIDEO:
    case LF_CAP_CONCURRENT_USE:
      return LF_UNSUPPORTED;
  }
  return LF_INVALID_ARGUMENT;
}

lf_status lf_create(const char *profile_id, const lf_create_options *options,
                    lf_instance **out) {
  lf_allocate_fn allocate = default_allocate;
  lf_deallocate_fn deallocate = default_deallocate;
  void *allocator_context = NULL;
  lf_instance *instance;
  if (out == NULL) {
    return LF_INVALID_ARGUMENT;
  }
  *out = NULL;
  if (!supported_profile(profile_id)) {
    return LF_INVALID_ARGUMENT;
  }
  if (options != NULL) {
    if (options->struct_size != sizeof(*options) ||
        (options->allocate == NULL) != (options->deallocate == NULL)) {
      return LF_INVALID_ARGUMENT;
    }
    if (options->allocate != NULL) {
      allocate = options->allocate;
      deallocate = options->deallocate;
      allocator_context = options->allocator_context;
    }
  }
  instance = allocate(allocator_context, sizeof(*instance));
  if (instance == NULL) {
    return LF_RESOURCE_EXHAUSTED;
  }
  memset(instance, 0, sizeof(*instance));
  instance->deallocate = deallocate;
  instance->allocator_context = allocator_context;
  instance->knob = WEB_KNOB_REST;
  instance->machine = ballercade_machine_create_with_allocator(
      allocate, deallocate, allocator_context);
  if (instance->machine == NULL) {
    deallocate(allocator_context, instance);
    return LF_RESOURCE_EXHAUSTED;
  }
  *out = instance;
  return LF_OK;
}

lf_status lf_destroy(lf_instance **owned) {
  lf_instance *instance;
  if (owned == NULL) {
    return LF_INVALID_ARGUMENT;
  }
  instance = *owned;
  if (instance == NULL) {
    return LF_OK;
  }
  *owned = NULL;
  ballercade_machine_destroy_with_allocator(&instance->machine);
  instance->deallocate(instance->allocator_context, instance);
  return LF_OK;
}

lf_status lf_set_input(lf_instance *instance, const lf_input *input) {
  if (instance == NULL || input == NULL ||
      input->struct_size != sizeof(*input) ||
      (input->buttons & ~WEB_INPUT_MASK) != 0U) {
    return LF_INVALID_ARGUMENT;
  }
  instance->pending_buttons = input->buttons;
  return LF_OK;
}

static uint32_t read_u32_le(const uint8_t *bytes) {
  return (uint32_t)bytes[0] | ((uint32_t)bytes[1] << 8U) |
         ((uint32_t)bytes[2] << 16U) | ((uint32_t)bytes[3] << 24U);
}

/* Splits a BCPK container into its two images without touching any state. Both
   lengths are bounded before they are added. */
static lf_status parse_content(const uint8_t *data, size_t size,
                               ballercade_span *firmware,
                               ballercade_span *cart) {
  uint32_t firmware_bytes;
  uint32_t cart_bytes;
  if (size > WEB_MAX_CONTENT_BYTES) {
    return LF_LIMIT_EXCEEDED;
  }
  if (size < WEB_HEADER_BYTES || memcmp(data, "BCPK", 4U) != 0) {
    return LF_INVALID_ARGUMENT;
  }
  if (read_u32_le(data + 4) != WEB_CONTENT_VERSION) {
    return LF_UNSUPPORTED;
  }
  firmware_bytes = read_u32_le(data + 8);
  cart_bytes = read_u32_le(data + 12);
  if (firmware_bytes != BALLERCADE_FIRMWARE_BYTES ||
      (cart_bytes != BALLERCADE_CART_2K_BYTES &&
       cart_bytes != BALLERCADE_CART_4K_BYTES &&
       cart_bytes != BALLERCADE_CART_BYTES)) {
    return LF_UNSUPPORTED;
  }
  if (size != (size_t)WEB_HEADER_BYTES + firmware_bytes + cart_bytes) {
    return LF_INVALID_ARGUMENT;
  }
  *firmware = (ballercade_span){data + WEB_HEADER_BYTES, firmware_bytes};
  *cart = (ballercade_span){data + WEB_HEADER_BYTES + firmware_bytes,
                            cart_bytes};
  return LF_OK;
}

lf_status lf_load(lf_instance *instance, const lf_load_request *request,
                  lf_load_result *out) {
  ballercade_span firmware = {NULL, 0U};
  ballercade_span cart = {NULL, 0U};
  lf_status status;
  if (out == NULL || out->struct_size != sizeof(*out)) {
    return LF_INVALID_ARGUMENT;
  }
  *out = (lf_load_result){.struct_size = sizeof(*out)};
  if (instance == NULL || request == NULL ||
      request->struct_size != sizeof(*request) ||
      request->content_data == NULL) {
    return LF_INVALID_ARGUMENT;
  }
  if (!supported_configuration(request->configuration_id)) {
    return LF_UNSUPPORTED;
  }
  status = parse_content(request->content_data, request->content_size_bytes,
                         &firmware, &cart);
  if (status != LF_OK) {
    return status;
  }
  /* A refusal above leaves the running game as it was. */
  status = map_machine_status(ballercade_load(
      instance->machine, BALLERCADE_PROFILE_ID, firmware, cart));
  if (status != LF_OK) {
    return status;
  }
  instance->frames = 0U;
  instance->pending_buttons = 0U;
  instance->knob = WEB_KNOB_REST;
  instance->loaded = 1;
  out->loaded = 1U;
  out->content_size_bytes = request->content_size_bytes;
  out->effective_configuration_id = WEB_CONFIGURATION_ID;
  return LF_OK;
}

/* Down is applied before up, each clamped, so holding both differs from holding
   neither only near the bottom stop: a knob at 0 or 1 goes to 2. */
static uint8_t next_knob(uint8_t knob, uint32_t buttons) {
  if ((buttons & WEB_KNOB_DOWN) != 0U) {
    knob = (uint8_t)(knob >= WEB_KNOB_STEP ? knob - WEB_KNOB_STEP : 0U);
  }
  if ((buttons & WEB_KNOB_UP) != 0U) {
    knob = (uint8_t)(knob <= WEB_KNOB_MAX - WEB_KNOB_STEP
                         ? knob + WEB_KNOB_STEP
                         : WEB_KNOB_MAX);
  }
  return knob;
}

static void initialize_run_result(lf_run_result *out,
                                  const lf_instance *instance) {
  *out = (lf_run_result){
      .struct_size = sizeof(*out),
      .cumulative_units = instance == NULL ? 0U : instance->frames,
      .time_unit = LF_TIME_FRAME,
      .stop_reason = LF_STOP_REJECTED,
      .video_format = LF_VIDEO_RGB24,
      .audio_encoding = LF_AUDIO_S16_NATIVE,
      .audio_layout = LF_AUDIO_INTERLEAVED,
      .video_width = BALLERCADE_VIDEO_WIDTH,
      .video_height = BALLERCADE_VIDEO_HEIGHT,
      .audio_rate_numerator = BALLERCADE_AUDIO_RATE,
      .audio_rate_denominator = 1U,
      .audio_channels = 1U,
  };
}

lf_status lf_advance(lf_instance *instance, const lf_run_request *request,
                     lf_run_result *out) {
  const size_t rows_before_last = BALLERCADE_VIDEO_HEIGHT - 1U;
  ballercade_input input = {0};
  ballercade_advance_request machine_request = {0};
  ballercade_advance_result machine_result;
  size_t video_extent;
  size_t audio_samples;
  uint8_t knob;
  if (out == NULL || out->struct_size != sizeof(*out)) {
    return LF_INVALID_ARGUMENT;
  }
  initialize_run_result(out, instance);
  if (instance == NULL || request == NULL ||
      request->struct_size != sizeof(*request)) {
    return LF_INVALID_ARGUMENT;
  }
  out->requested_units = request->work_units;
  out->video_stride_bytes = request->video_stride_bytes;
  if (request->work_units == 0U) {
    out->stop_reason = LF_STOP_BUDGET_REACHED;
    return LF_OK;
  }
  if (request->work_units > WEB_MAX_WORK_UNITS ||
      instance->frames >= UINT32_MAX) {
    return LF_LIMIT_EXCEEDED;
  }
  if (!instance->loaded || request->video_data == NULL ||
      request->audio_data == NULL ||
      request->video_stride_bytes < BALLERCADE_VIDEO_STRIDE) {
    return LF_INVALID_ARGUMENT;
  }
  if (request->video_stride_bytes >
      (SIZE_MAX - BALLERCADE_VIDEO_STRIDE) / rows_before_last) {
    return LF_LIMIT_EXCEEDED;
  }
  video_extent = rows_before_last * request->video_stride_bytes +
                 BALLERCADE_VIDEO_STRIDE;
  audio_samples = lf_ballercade_frame_audio_samples(instance->frames);
  if (request->video_capacity_bytes < video_extent ||
      request->audio_capacity_samples < audio_samples) {
    return LF_BUFFER_TOO_SMALL;
  }

  /* The knob is committed only with a completed frame. */
  knob = next_knob(instance->knob, instance->pending_buttons);
  input.ports[0] = (uint8_t)(instance->pending_buttons & WEB_PORT0_MASK);
  input.rotary[0] = knob;
  input.rotary[1] = WEB_KNOB_REST;
  input.rotary[2] = WEB_KNOB_REST;
  input.rotary[3] = WEB_KNOB_REST;
  input.keypad = instance->pending_buttons >> WEB_KEYPAD_SHIFT;
  machine_request.tstates = BALLERCADE_MAX_ADVANCE_TSTATES;
  machine_request.input = &input;
  machine_request.rgb24 = instance->video;
  machine_request.rgb24_capacity = sizeof(instance->video);
  machine_request.mono_s16 = instance->audio;
  machine_request.mono_s16_capacity = WEB_MAX_AUDIO_SAMPLES;
  machine_result = ballercade_advance(instance->machine, &machine_request);
  if (machine_result.status != BALLERCADE_OK) {
    return map_machine_status(machine_result.status);
  }
  if (!machine_result.frame_complete ||
      machine_result.audio_samples != audio_samples) {
    /* Unreachable with the current cadence: one maximum advance completes one
       frame. If that changes, keep the frame index in step with the machine. */
    instance->frames = machine_result.complete_frames;
    out->cumulative_units = instance->frames;
    return LF_LIMIT_EXCEEDED;
  }

  for (size_t row = 0U; row < BALLERCADE_VIDEO_HEIGHT; ++row) {
    memcpy(request->video_data + row * request->video_stride_bytes,
           instance->video + row * BALLERCADE_VIDEO_STRIDE,
           BALLERCADE_VIDEO_STRIDE);
  }
  memcpy(request->audio_data, instance->audio,
         audio_samples * sizeof(*instance->audio));
  instance->knob = knob;
  instance->frames++;
  out->actual_units = 1U;
  out->sampled_buttons = instance->pending_buttons;
  out->video_valid = 1U;
  out->audio_valid = 1U;
  out->cumulative_units = instance->frames;
  out->stop_reason = LF_STOP_BUDGET_REACHED;
  out->video_extent_bytes = video_extent;
  out->audio_produced_samples = audio_samples;
  return LF_OK;
}

/* This profile has no persistent media and no snapshots. A well-formed call on
   loaded content is unsupported; anything else is an invalid argument. */
lf_status lf_copy_media(lf_instance *instance, uint8_t *destination,
                        size_t capacity_bytes, lf_media_info *out) {
  (void)capacity_bytes;
  if (!has_content(instance) || destination == NULL || out == NULL ||
      out->struct_size != sizeof(*out)) {
    return LF_INVALID_ARGUMENT;
  }
  return LF_UNSUPPORTED;
}

lf_status lf_import_media(lf_instance *instance, const char *identity,
                          const uint8_t *source, size_t extent_bytes) {
  if (!has_content(instance) || identity == NULL || identity[0] == '\0' ||
      source == NULL || extent_bytes == 0U) {
    return LF_INVALID_ARGUMENT;
  }
  return LF_UNSUPPORTED;
}

lf_status lf_get_snapshot_size(lf_instance *instance, size_t *required_bytes) {
  if (!has_content(instance) || required_bytes == NULL) {
    return LF_INVALID_ARGUMENT;
  }
  return LF_UNSUPPORTED;
}

lf_status lf_capture_snapshot(lf_instance *instance, uint8_t *destination,
                              size_t capacity_bytes) {
  if (!has_content(instance) || destination == NULL) {
    return LF_INVALID_ARGUMENT;
  }
  /* There is no snapshot extent, so only a zero capacity is short. */
  if (capacity_bytes == 0U) {
    return LF_BUFFER_TOO_SMALL;
  }
  return LF_UNSUPPORTED;
}

lf_status lf_restore_snapshot(lf_instance *instance, const uint8_t *source,
                              size_t extent_bytes) {
  if (!has_content(instance) || source == NULL || extent_bytes == 0U) {
    return LF_INVALID_ARGUMENT;
  }
  return LF_UNSUPPORTED;
}
