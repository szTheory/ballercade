#include <libfuturo/libfuturo.h>

#include "ballercade_cadence.h"
#include "libfuturo_internal.h"
#include "machine/machine_internal.h"

#include <limits.h>
#include <stddef.h>
#include <string.h>

/* The pinned v1 sizes are the 64-bit layout. A 32-bit build shrinks the pointer
   fields, which silently rejects every v1 caller and misreads the v2 tail, so
   refuse it at compile time beside the offsets the dispatch below relies on. */
_Static_assert(sizeof(size_t) == 8U, "the v1 contract assumes a 64-bit size_t");
_Static_assert(sizeof(void *) == 8U, "the v1 contract assumes 64-bit pointers");
_Static_assert(offsetof(lf_input, value_count) == LF_INPUT_V1_SIZE,
               "lf_input's v1 size must end where its appended tail begins");
_Static_assert(offsetof(lf_load_request, slot_count) == LF_LOAD_REQUEST_V1_SIZE,
               "lf_load_request's v1 size must end where its appended tail begins");

#ifndef LF_BUILD_ID
#define LF_BUILD_ID "unversioned"
#endif

enum {
  LF_BALLERCADE_MAX_WORK = 1U,
  LF_BALLERCADE_MAX_FRAMES = 8U,
  LF_BALLERCADE_ENVELOPE_BYTES = 16404U,
  LF_BALLERCADE_ENVELOPE_HEADER_BYTES = 20U,
  LF_BALLERCADE_AUDIO_RATE_NUMERATOR = 48000U,
  LF_BALLERCADE_FRAME_RATE_DENOMINATOR = 238420U,
  LF_BALLERCADE_INPUT_MASK = 3U,
  LF_BALLERCADE_MAX_AUDIO_SAMPLES = 800U,
  LF_BALLERCADE_DEVICE_DIGITAL_MASK = 1U,
  LF_BALLERCADE_DEVICE_ABSOLUTE = 2U,
  LF_BALLERCADE_DEVICE_BITMAP = 3U,
  LF_BALLERCADE_DIGITAL_BITS = 5U,
  LF_BALLERCADE_ABSOLUTE_MAX = 255U,
  LF_BALLERCADE_BITMAP_BITS = 24U,
  LF_BALLERCADE_NEUTRAL_ROTARY = 128U
};

static const char k_ballercade_profile_id[] =
    "ballercade-astrocade-home-v1";
static const char k_ballercade_profile_id_v2[] =
    "ballercade-astrocade-home-v2";
static const char k_ballercade_core_id[] = "ballercade";
static const char k_ballercade_configuration_id[] = "ballercade-home-default";

struct lf_ballercade_state {
  lf_allocate_fn allocate;
  lf_deallocate_fn deallocate;
  void *allocator_context;
  ballercade_machine *machine;
  uint8_t *packed_rgb24;
  int16_t *packed_audio;
  uint32_t pending_buttons;
  uint8_t pending_ports[4];
  uint8_t pending_rotary[4];
  uint32_t pending_keypad;
  uint64_t frames;
  uint64_t max_frames;
  int loaded;
  int v2;
};

static int valid_configuration(const char *configuration_id) {
  return configuration_id == NULL ||
         strcmp(configuration_id, k_ballercade_configuration_id) == 0;
}

static int ballercade_profile_is_v2(const char *profile_id) {
  return profile_id != NULL &&
         strcmp(profile_id, k_ballercade_profile_id_v2) == 0;
}

static int ballercade_profile_supported(const char *profile_id) {
  return profile_id != NULL &&
         (strcmp(profile_id, k_ballercade_profile_id) == 0 ||
          strcmp(profile_id, k_ballercade_profile_id_v2) == 0);
}

/* Returns 1 when the caller's object covers [offset, offset + field_size). */
static int lf_field_present(size_t struct_size, size_t offset,
                            size_t field_size) {
  return struct_size >= offset && struct_size - offset >= field_size;
}

/* Copies the caller-declared prefix, never more than the local capacity. */
static size_t lf_prefix_size(size_t struct_size, size_t capacity) {
  return struct_size < capacity ? struct_size : capacity;
}

static uint32_t read_u32_le(const uint8_t *bytes) {
  return (uint32_t)bytes[0] | ((uint32_t)bytes[1] << 8U) |
         ((uint32_t)bytes[2] << 16U) | ((uint32_t)bytes[3] << 24U);
}

static lf_status map_machine_status(ballercade_status status) {
  switch (status) {
    case BALLERCADE_OK: return LF_OK;
    case BALLERCADE_INVALID_ARGUMENT: return LF_INVALID_ARGUMENT;
    case BALLERCADE_UNSUPPORTED_PROFILE:
    case BALLERCADE_UNSUPPORTED_EXTENT: return LF_UNSUPPORTED;
    case BALLERCADE_INSUFFICIENT_CAPACITY: return LF_BUFFER_TOO_SMALL;
    case BALLERCADE_WORK_LIMIT:
    case BALLERCADE_COUNTER_OVERFLOW: return LF_LIMIT_EXCEEDED;
    case BALLERCADE_UNLOADED: return LF_INVALID_ARGUMENT;
    case BALLERCADE_ALLOCATION_FAILURE: return LF_RESOURCE_EXHAUSTED;
    default: return LF_INVALID_ARGUMENT;
  }
}

lf_status lf_ballercade_query_profile(const char *profile_id,
                                      const char *configuration_id,
                                      lf_profile *out) {
  if (out == NULL || out->struct_size != sizeof(*out)) {
    return LF_INVALID_ARGUMENT;
  }
  *out = (lf_profile){.struct_size = sizeof(*out)};
  if (!ballercade_profile_supported(profile_id)) {
    return LF_UNSUPPORTED;
  }
  if (!valid_configuration(configuration_id)) {
    return LF_UNSUPPORTED;
  }
  {
    const int v2 = ballercade_profile_is_v2(profile_id);
    *out = (lf_profile){
        .struct_size = sizeof(*out),
        .profile_id = v2 ? k_ballercade_profile_id_v2 : k_ballercade_profile_id,
        .core_id = k_ballercade_core_id,
        .build_id = LF_BUILD_ID,
        .api_revision = v2 ? 2U : 1U,
        .behavior_revision = v2 ? 6U : 5U,
        .input_mask = LF_BALLERCADE_INPUT_MASK,
        .max_work_units = LF_BALLERCADE_MAX_WORK,
        .max_guest_units = v2 ? UINT32_MAX : LF_BALLERCADE_MAX_FRAMES,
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
        .audio_rate_numerator = LF_BALLERCADE_AUDIO_RATE_NUMERATOR,
        .audio_rate_denominator = 1U,
        .audio_channels = 1U,
        .min_video_stride_bytes = BALLERCADE_VIDEO_STRIDE,
        .max_audio_samples_per_call = LF_BALLERCADE_MAX_AUDIO_SAMPLES,
        .media_extent_bytes = 0U,
        .max_content_bytes = LF_BALLERCADE_ENVELOPE_BYTES,
        .effective_configuration_id = k_ballercade_configuration_id,
        .frame_rate_numerator = BALLERCADE_CPU_CLOCK_NUMERATOR,
        .frame_rate_denominator = LF_BALLERCADE_FRAME_RATE_DENOMINATOR,
    };
  }
  return LF_OK;
}

lf_status lf_ballercade_get_capability(const char *profile_id,
                                       const char *configuration_id,
                                       lf_capability capability,
                                       uint32_t *supported) {
  if (supported == NULL) {
    return LF_INVALID_ARGUMENT;
  }
  *supported = 0U;
  if (!ballercade_profile_supported(profile_id)) {
    return LF_INVALID_ARGUMENT;
  }
  if (!valid_configuration(configuration_id)) {
    return LF_UNSUPPORTED;
  }
  switch (capability) {
    case LF_CAP_LOGICAL_INPUT:
    case LF_CAP_BOUNDED_EXECUTION:
    case LF_CAP_SOFTWARE_VIDEO:
    case LF_CAP_AUDIO:
      *supported = 1U;
      return LF_OK;
    case LF_CAP_DEVICE_INPUT:
    case LF_CAP_MEDIA_SLOTS:
    case LF_CAP_GUEST_TICKS:
      if (ballercade_profile_is_v2(profile_id)) {
        *supported = 1U;
        return LF_OK;
      }
      return LF_UNSUPPORTED;
    case LF_CAP_IN_MEMORY_MEDIA_COPY:
    case LF_CAP_SNAPSHOT:
    case LF_CAP_HARDWARE_VIDEO:
    case LF_CAP_CONCURRENT_USE:
      return LF_UNSUPPORTED;
    default:
      return LF_INVALID_ARGUMENT;
  }
}

lf_status lf_ballercade_get_input_devices(const char *profile_id,
                                          const char *configuration_id,
                                          lf_input_device *devices,
                                          size_t capacity, size_t *required) {
  enum { DEVICE_COUNT = 3 };
  if (required == NULL) {
    return LF_INVALID_ARGUMENT;
  }
  *required = 0U;
  if (!ballercade_profile_supported(profile_id)) {
    return LF_INVALID_ARGUMENT;
  }
  if (!valid_configuration(configuration_id)) {
    return LF_UNSUPPORTED;
  }
  if (!ballercade_profile_is_v2(profile_id)) {
    return LF_UNSUPPORTED;
  }
  *required = (size_t)DEVICE_COUNT;
  if (capacity == 0U) {
    return LF_OK;
  }
  if (devices == NULL) {
    return LF_INVALID_ARGUMENT;
  }
  if (capacity < (size_t)DEVICE_COUNT) {
    return LF_BUFFER_TOO_SMALL;
  }
  for (size_t index = 0U; index < (size_t)DEVICE_COUNT; ++index) {
    if (devices[index].struct_size < sizeof(lf_input_device)) {
      return LF_INVALID_ARGUMENT;
    }
  }
  {
    const lf_input_device topology[DEVICE_COUNT] = {
        {
            .struct_size = sizeof(lf_input_device),
            .device_id = LF_BALLERCADE_DEVICE_DIGITAL_MASK,
            .kind = LF_INPUT_DEVICE_DIGITAL_MASK,
            .value_count = 4U,
            .value_max = LF_BALLERCADE_DIGITAL_BITS,
            .neutral = 0U,
        },
        {
            .struct_size = sizeof(lf_input_device),
            .device_id = LF_BALLERCADE_DEVICE_ABSOLUTE,
            .kind = LF_INPUT_DEVICE_ABSOLUTE,
            .value_count = 4U,
            .value_max = LF_BALLERCADE_ABSOLUTE_MAX,
            .neutral = LF_BALLERCADE_NEUTRAL_ROTARY,
        },
        {
            .struct_size = sizeof(lf_input_device),
            .device_id = LF_BALLERCADE_DEVICE_BITMAP,
            .kind = LF_INPUT_DEVICE_BITMAP,
            .value_count = 1U,
            .value_max = LF_BALLERCADE_BITMAP_BITS,
            .neutral = 0U,
        },
    };
    for (size_t index = 0U; index < (size_t)DEVICE_COUNT; ++index) {
      memcpy(&devices[index], &topology[index],
             lf_prefix_size(devices[index].struct_size, sizeof(topology[0])));
    }
  }
  *required = (size_t)DEVICE_COUNT;
  return LF_OK;
}

lf_status lf_ballercade_get_media_slots(const char *profile_id,
                                        const char *configuration_id,
                                        lf_media_slot_info *slots,
                                        size_t capacity, size_t *required) {
  static const size_t firmware_extents[] = {BALLERCADE_FIRMWARE_BYTES};
  static const size_t cart_extents[] = {BALLERCADE_CART_2K_BYTES,
                                        BALLERCADE_CART_4K_BYTES,
                                        BALLERCADE_CART_BYTES};
  enum { SLOT_COUNT = 2 };
  if (required == NULL) {
    return LF_INVALID_ARGUMENT;
  }
  *required = 0U;
  if (!ballercade_profile_supported(profile_id)) {
    return LF_INVALID_ARGUMENT;
  }
  if (!valid_configuration(configuration_id)) {
    return LF_UNSUPPORTED;
  }
  if (!ballercade_profile_is_v2(profile_id)) {
    return LF_UNSUPPORTED;
  }
  *required = (size_t)SLOT_COUNT;
  if (capacity == 0U) {
    return LF_OK;
  }
  if (slots == NULL) {
    return LF_INVALID_ARGUMENT;
  }
  if (capacity < (size_t)SLOT_COUNT) {
    return LF_BUFFER_TOO_SMALL;
  }
  for (size_t index = 0U; index < (size_t)SLOT_COUNT; ++index) {
    if (slots[index].struct_size < sizeof(lf_media_slot_info)) {
      return LF_INVALID_ARGUMENT;
    }
  }
  {
    const lf_media_slot_info topology[SLOT_COUNT] = {
        {
            .struct_size = sizeof(lf_media_slot_info),
            .slot_id = "firmware",
            .required = 1U,
            .copy_on_load = 1U,
            .extent_count = 1U,
            .extents = firmware_extents,
        },
        {
            .struct_size = sizeof(lf_media_slot_info),
            .slot_id = "cart",
            .required = 1U,
            .copy_on_load = 1U,
            .extent_count = 3U,
            .extents = cart_extents,
        },
    };
    for (size_t index = 0U; index < (size_t)SLOT_COUNT; ++index) {
      memcpy(&slots[index], &topology[index],
             lf_prefix_size(slots[index].struct_size, sizeof(topology[0])));
    }
  }
  *required = (size_t)SLOT_COUNT;
  return LF_OK;
}

lf_status lf_ballercade_get_time_info(const char *profile_id,
                                      const char *configuration_id,
                                      lf_time_info *out) {
  lf_time_info local = {0};
  if (out == NULL || out->struct_size < sizeof(*out)) {
    return LF_INVALID_ARGUMENT;
  }
  if (!ballercade_profile_supported(profile_id)) {
    return LF_INVALID_ARGUMENT;
  }
  if (!valid_configuration(configuration_id)) {
    return LF_UNSUPPORTED;
  }
  if (!ballercade_profile_is_v2(profile_id)) {
    return LF_UNSUPPORTED;
  }
  local.struct_size = sizeof(local);
  local.work_unit = LF_TIME_FRAME;
  local.core_tick_unit = LF_TIME_GUEST_TICK;
  local.core_tick_id = "z80-tstate";
  local.core_tick_rate_numerator = BALLERCADE_CPU_CLOCK_NUMERATOR;
  local.core_tick_rate_denominator = BALLERCADE_CPU_CLOCK_DENOMINATOR;
  memcpy(out, &local, lf_prefix_size(out->struct_size, sizeof(local)));
  return LF_OK;
}

lf_status lf_ballercade_create(const char *profile_id,
                               lf_allocate_fn allocate,
                               lf_deallocate_fn deallocate,
                               void *allocator_context,
                               lf_ballercade_state **out) {
  lf_ballercade_state *state = NULL;
  if (out == NULL || allocate == NULL || deallocate == NULL) {
    return LF_INVALID_ARGUMENT;
  }
  *out = NULL;
  if (!ballercade_profile_supported(profile_id)) {
    return LF_UNSUPPORTED;
  }
  state = allocate(allocator_context, sizeof(*state));
  if (state == NULL) {
    return LF_RESOURCE_EXHAUSTED;
  }
  memset(state, 0, sizeof(*state));
  state->allocate = allocate;
  state->deallocate = deallocate;
  state->allocator_context = allocator_context;
  state->v2 = ballercade_profile_is_v2(profile_id) ? 1 : 0;
  state->max_frames =
      state->v2 ? (uint64_t)UINT32_MAX : (uint64_t)LF_BALLERCADE_MAX_FRAMES;
  for (size_t port = 0U; port < 4U; ++port) {
    state->pending_rotary[port] = (uint8_t)LF_BALLERCADE_NEUTRAL_ROTARY;
  }

  state->machine = ballercade_machine_create_with_allocator(
      allocate, deallocate, allocator_context);
  if (state->machine == NULL) {
    deallocate(allocator_context, state);
    return LF_RESOURCE_EXHAUSTED;
  }
  state->packed_rgb24 =
      allocate(allocator_context, BALLERCADE_VIDEO_BYTES);
  if (state->packed_rgb24 == NULL) {
    ballercade_machine_destroy_with_allocator(&state->machine);
    deallocate(allocator_context, state);
    return LF_RESOURCE_EXHAUSTED;
  }
  state->packed_audio = allocate(
      allocator_context, LF_BALLERCADE_MAX_AUDIO_SAMPLES * sizeof(int16_t));
  if (state->packed_audio == NULL) {
    deallocate(allocator_context, state->packed_rgb24);
    ballercade_machine_destroy_with_allocator(&state->machine);
    deallocate(allocator_context, state);
    return LF_RESOURCE_EXHAUSTED;
  }
  *out = state;
  return LF_OK;
}

void lf_ballercade_destroy(lf_ballercade_state **owned) {
  lf_ballercade_state *state = NULL;
  if (owned == NULL || *owned == NULL) {
    return;
  }
  state = *owned;
  *owned = NULL;
  state->deallocate(state->allocator_context, state->packed_audio);
  state->deallocate(state->allocator_context, state->packed_rgb24);
  ballercade_machine_destroy_with_allocator(&state->machine);
  state->deallocate(state->allocator_context, state);
}

lf_status lf_ballercade_set_input(lf_ballercade_state *state,
                                  const lf_input *input) {
  lf_input local = {0};
  uint8_t next_ports[4] = {0};
  uint8_t next_rotary[4] = {
      (uint8_t)LF_BALLERCADE_NEUTRAL_ROTARY,
      (uint8_t)LF_BALLERCADE_NEUTRAL_ROTARY,
      (uint8_t)LF_BALLERCADE_NEUTRAL_ROTARY,
      (uint8_t)LF_BALLERCADE_NEUTRAL_ROTARY};
  uint32_t next_keypad = 0U;
  int digital_seen = 0;
  int absolute_seen = 0;
  int bitmap_seen = 0;
  int have_values = 0;
  int have_tail = 0;
  if (state == NULL || input == NULL || input->struct_size < LF_INPUT_V1_SIZE) {
    return LF_INVALID_ARGUMENT;
  }
  memcpy(&local, input, lf_prefix_size(input->struct_size, sizeof(local)));
  if ((local.buttons & ~LF_BALLERCADE_INPUT_MASK) != 0U) {
    return LF_INVALID_ARGUMENT;
  }
  /* The appended field is one unit: a count whose values pointer is not fully
     covered by struct_size must never reach the loop below. */
  have_values = lf_field_present(input->struct_size,
                                 offsetof(lf_input, values),
                                 sizeof(local.values));
  have_tail = have_values &&
              lf_field_present(input->struct_size,
                               offsetof(lf_input, value_count),
                               sizeof(local.value_count));
  if (local.value_count != 0U && !have_values) {
    return LF_INVALID_ARGUMENT;
  }
  if (!state->v2) {
    /* A v1 profile rejects a nonzero device tail rather than dropping it. */
    if (have_tail && (local.value_count != 0U || local.values != NULL)) {
      return LF_INVALID_ARGUMENT;
    }
    state->pending_buttons = local.buttons;
    return LF_OK;
  }
  if (have_tail) {
    /* The profile declares exactly three devices; a larger count is a
       malformed tail, not a request to read further. */
    if (local.value_count > 3U) {
      return LF_INVALID_ARGUMENT;
    }
    if (local.value_count > 0U && local.values == NULL) {
      return LF_INVALID_ARGUMENT;
    }
    for (size_t index = 0U; index < local.value_count; ++index) {
      const lf_input_value *value = &local.values[index];
      if (value->struct_size < sizeof(*value) || value->values == NULL) {
        return LF_INVALID_ARGUMENT;
      }
      if (value->device_id == LF_BALLERCADE_DEVICE_DIGITAL_MASK) {
        if (digital_seen != 0 || value->value_count != 4U) {
          return LF_INVALID_ARGUMENT;
        }
        digital_seen = 1;
        for (size_t port = 0U; port < 4U; ++port) {
          if ((value->values[port] &
               ~((UINT32_C(1) << LF_BALLERCADE_DIGITAL_BITS) - 1U)) != 0U) {
            return LF_INVALID_ARGUMENT;
          }
          next_ports[port] = (uint8_t)value->values[port];
        }
      } else if (value->device_id == LF_BALLERCADE_DEVICE_ABSOLUTE) {
        if (absolute_seen != 0 || value->value_count != 4U) {
          return LF_INVALID_ARGUMENT;
        }
        absolute_seen = 1;
        for (size_t port = 0U; port < 4U; ++port) {
          if (value->values[port] > LF_BALLERCADE_ABSOLUTE_MAX) {
            return LF_INVALID_ARGUMENT;
          }
          next_rotary[port] = (uint8_t)value->values[port];
        }
      } else if (value->device_id == LF_BALLERCADE_DEVICE_BITMAP) {
        if (bitmap_seen != 0 || value->value_count != 1U ||
            value->values[0] >
                ((UINT32_C(1) << LF_BALLERCADE_BITMAP_BITS) - 1U)) {
          return LF_INVALID_ARGUMENT;
        }
        bitmap_seen = 1;
        next_keypad = value->values[0];
      } else {
        return LF_INVALID_ARGUMENT;
      }
    }
  }
  memcpy(state->pending_ports, next_ports, sizeof(state->pending_ports));
  memcpy(state->pending_rotary, next_rotary, sizeof(state->pending_rotary));
  state->pending_keypad = next_keypad;
  state->pending_buttons = local.buttons;
  return LF_OK;
}

static void reset_pending_input(lf_ballercade_state *state) {
  state->pending_buttons = 0U;
  for (size_t port = 0U; port < 4U; ++port) {
    state->pending_ports[port] = 0U;
    state->pending_rotary[port] = (uint8_t)LF_BALLERCADE_NEUTRAL_ROTARY;
  }
  state->pending_keypad = 0U;
}

static lf_status load_envelope(lf_ballercade_state *state,
                               const lf_load_request *request,
                               lf_load_result *out) {
  const uint8_t *envelope = NULL;
  ballercade_span firmware = {0};
  ballercade_span cart = {0};
  ballercade_status machine_status = BALLERCADE_INVALID_ARGUMENT;
  if (request->content_data == NULL ||
      request->content_size_bytes != LF_BALLERCADE_ENVELOPE_BYTES) {
    return LF_INVALID_ARGUMENT;
  }
  envelope = request->content_data;
  if (memcmp(envelope, "BCF1FW00", 8U) != 0 ||
      read_u32_le(envelope + 8U) != BALLERCADE_FIRMWARE_BYTES ||
      memcmp(envelope + 12U, "CA00", 4U) != 0 ||
      read_u32_le(envelope + 16U) != BALLERCADE_CART_BYTES) {
    return LF_INVALID_ARGUMENT;
  }
  firmware.data = envelope + LF_BALLERCADE_ENVELOPE_HEADER_BYTES;
  firmware.size = BALLERCADE_FIRMWARE_BYTES;
  cart.data = firmware.data + firmware.size;
  cart.size = BALLERCADE_CART_BYTES;
  machine_status = ballercade_load(state->machine, BALLERCADE_PROFILE_ID,
                                   firmware, cart);
  if (machine_status != BALLERCADE_OK) {
    return map_machine_status(machine_status);
  }
  reset_pending_input(state);
  state->frames = 0U;
  state->loaded = 1;
  *out = (lf_load_result){
      .struct_size = sizeof(*out),
      .loaded = 1U,
      .content_size_bytes = LF_BALLERCADE_ENVELOPE_BYTES,
      .effective_configuration_id = k_ballercade_configuration_id,
  };
  return LF_OK;
}

static lf_status load_typed_slots(lf_ballercade_state *state,
                                  const lf_load_request *request,
                                  lf_load_result *out) {
  ballercade_span firmware = {0};
  ballercade_span cart = {0};
  ballercade_status machine_status = BALLERCADE_INVALID_ARGUMENT;
  int firmware_seen = 0;
  int cart_seen = 0;
  if (request->content_data != NULL || request->content_size_bytes != 0U) {
    return LF_INVALID_ARGUMENT;
  }
  if (request->slot_count == 0U || request->slots == NULL) {
    return LF_INVALID_ARGUMENT;
  }
  /* The profile declares exactly two slots; a larger count is a malformed
     tail, not a request to read further. */
  if (request->slot_count > 2U) {
    return LF_INVALID_ARGUMENT;
  }
  for (size_t index = 0U; index < request->slot_count; ++index) {
    const lf_media_slot *slot = &request->slots[index];
    if (slot->struct_size < sizeof(*slot) || slot->slot_id == NULL ||
        slot->data == NULL || slot->size_bytes == 0U) {
      return LF_INVALID_ARGUMENT;
    }
    if (strcmp(slot->slot_id, "firmware") == 0) {
      if (firmware_seen != 0) {
        return LF_INVALID_ARGUMENT;
      }
      firmware_seen = 1;
      firmware.data = slot->data;
      firmware.size = slot->size_bytes;
    } else if (strcmp(slot->slot_id, "cart") == 0) {
      if (cart_seen != 0) {
        return LF_INVALID_ARGUMENT;
      }
      cart_seen = 1;
      cart.data = slot->data;
      cart.size = slot->size_bytes;
    } else {
      return LF_INVALID_ARGUMENT;
    }
  }
  if (firmware_seen == 0 || cart_seen == 0) {
    return LF_INVALID_ARGUMENT;
  }
  if (firmware.size != BALLERCADE_FIRMWARE_BYTES) {
    return LF_UNSUPPORTED;
  }
  if (cart.size != BALLERCADE_CART_2K_BYTES &&
      cart.size != BALLERCADE_CART_4K_BYTES &&
      cart.size != BALLERCADE_CART_BYTES) {
    return LF_UNSUPPORTED;
  }
  machine_status = ballercade_load(state->machine, BALLERCADE_PROFILE_ID,
                                   firmware, cart);
  if (machine_status != BALLERCADE_OK) {
    return map_machine_status(machine_status);
  }
  reset_pending_input(state);
  state->frames = 0U;
  state->loaded = 1;
  *out = (lf_load_result){
      .struct_size = sizeof(*out),
      .loaded = 1U,
      .content_size_bytes = BALLERCADE_FIRMWARE_BYTES + cart.size,
      .effective_configuration_id = k_ballercade_configuration_id,
  };
  return LF_OK;
}

lf_status lf_ballercade_load(lf_ballercade_state *state,
                             const lf_load_request *request,
                             lf_load_result *out) {
  lf_load_request local = {0};
  int have_slots = 0;
  int have_tail = 0;
  if (out == NULL || out->struct_size != sizeof(*out)) {
    return LF_INVALID_ARGUMENT;
  }
  *out = (lf_load_result){.struct_size = sizeof(*out)};
  if (state == NULL || request == NULL ||
      request->struct_size < LF_LOAD_REQUEST_V1_SIZE) {
    return LF_INVALID_ARGUMENT;
  }
  memcpy(&local, request, lf_prefix_size(request->struct_size, sizeof(local)));
  if (!valid_configuration(local.configuration_id)) {
    return LF_UNSUPPORTED;
  }
  /* The appended field is one unit: a count whose slots pointer is not fully
     covered by struct_size must never reach the typed path. */
  have_slots = lf_field_present(request->struct_size,
                                offsetof(lf_load_request, slots),
                                sizeof(local.slots));
  have_tail = have_slots &&
              lf_field_present(request->struct_size,
                               offsetof(lf_load_request, slot_count),
                               sizeof(local.slot_count));
  if (local.slot_count != 0U && !have_slots) {
    return LF_INVALID_ARGUMENT;
  }
  if (!have_tail || (local.slot_count == 0U && local.slots == NULL)) {
    if (have_tail && local.slots != NULL) {
      return LF_INVALID_ARGUMENT;
    }
    return load_envelope(state, &local, out);
  }
  if (!state->v2) {
    /* A v1 profile rejects a nonzero slot tail rather than dropping it. */
    return LF_INVALID_ARGUMENT;
  }
  return load_typed_slots(state, &local, out);
}

static void initialize_run_result(lf_run_result *out,
                                  const lf_ballercade_state *state) {
  *out = (lf_run_result){
      .struct_size = sizeof(*out),
      .stop_reason = LF_STOP_REJECTED,
      .time_unit = LF_TIME_FRAME,
      .video_format = LF_VIDEO_RGB24,
      .audio_encoding = LF_AUDIO_S16_NATIVE,
      .audio_layout = LF_AUDIO_INTERLEAVED,
      .video_width = BALLERCADE_VIDEO_WIDTH,
      .video_height = BALLERCADE_VIDEO_HEIGHT,
      .audio_rate_numerator = LF_BALLERCADE_AUDIO_RATE_NUMERATOR,
      .audio_rate_denominator = 1U,
      .audio_channels = 1U,
      .cumulative_units = state == NULL ? 0U : state->frames,
      .core_ticks_valid = 0U,
      .cumulative_core_ticks = 0U,
      .core_tick_time_unit =
          (state != NULL && state->v2) ? LF_TIME_GUEST_TICK : 0,
  };
}

lf_status lf_ballercade_advance(lf_ballercade_state *state,
                               const lf_run_request *request,
                               lf_run_result *out) {
  lf_run_result result = {0};
  ballercade_input input = {0};
  ballercade_advance_request machine_request = {0};
  ballercade_advance_result machine_result = {0};
  size_t video_extent = 0U;
  size_t audio_samples = 0U;
  const size_t rows_before_last = BALLERCADE_VIDEO_HEIGHT - 1U;
  if (out == NULL || out->struct_size != sizeof(*out)) {
    return LF_INVALID_ARGUMENT;
  }
  initialize_run_result(out, state);
  if (state == NULL || request == NULL ||
      request->struct_size != sizeof(*request)) {
    return LF_INVALID_ARGUMENT;
  }
  initialize_run_result(&result, state);
  result.requested_units = request->work_units;
  if (request->work_units == 0U) {
    result.stop_reason = LF_STOP_BUDGET_REACHED;
    *out = result;
    return LF_OK;
  }
  if (request->work_units > LF_BALLERCADE_MAX_WORK ||
      state->frames >= state->max_frames ||
      (uint64_t)request->work_units > state->max_frames - state->frames) {
    *out = result;
    return LF_LIMIT_EXCEEDED;
  }
  if (!state->loaded) {
    *out = result;
    return LF_INVALID_ARGUMENT;
  }
  if (request->video_stride_bytes < BALLERCADE_VIDEO_STRIDE) {
    *out = result;
    return LF_INVALID_ARGUMENT;
  }
  if (request->video_stride_bytes >
      (SIZE_MAX - BALLERCADE_VIDEO_STRIDE) / rows_before_last) {
    *out = result;
    return LF_LIMIT_EXCEEDED;
  }
  video_extent = rows_before_last * request->video_stride_bytes +
                 BALLERCADE_VIDEO_STRIDE;
  audio_samples = lf_ballercade_frame_audio_samples(state->frames);
  if (request->video_data == NULL || request->audio_data == NULL ||
      request->video_capacity_bytes < video_extent ||
      request->audio_capacity_samples < audio_samples) {
    *out = result;
    return LF_BUFFER_TOO_SMALL;
  }

  for (size_t port = 0U; port < 4U; ++port) {
    input.ports[port] = state->pending_ports[port];
    input.rotary[port] = state->pending_rotary[port];
  }
  input.keypad = state->pending_keypad;
  if ((state->pending_buttons & 1U) != 0U) {
    input.ports[0] |= BALLERCADE_PLAYER_RIGHT;
  }
  if ((state->pending_buttons & 2U) != 0U) {
    input.ports[0] |= BALLERCADE_PLAYER_TRIGGER;
  }
  machine_request.tstates = BALLERCADE_MAX_ADVANCE_TSTATES;
  machine_request.input = &input;
  machine_request.rgb24 = state->packed_rgb24;
  machine_request.rgb24_capacity = BALLERCADE_VIDEO_BYTES;
  machine_request.mono_s16 = state->packed_audio;
  machine_request.mono_s16_capacity = LF_BALLERCADE_MAX_AUDIO_SAMPLES;
  machine_result = ballercade_advance(state->machine, &machine_request);
  if (machine_result.status != BALLERCADE_OK) {
    *out = result;
    return map_machine_status(machine_result.status);
  }
  if (!machine_result.frame_complete ||
      machine_result.audio_samples != audio_samples) {
    /* With BALLERCADE_MAX_ADVANCE_TSTATES the machine always completes exactly
       one frame (ticks_to_frame is at most 29803) and its sample accumulator
       matches the frame formula, so the current cadence cannot reach this
       path. If a future cadence change does, take progress from the machine's
       own completed-frame counter so the frame index and the machine cannot
       desynchronize. */
    state->frames = machine_result.complete_frames;
    result.cumulative_units = state->frames;
    *out = result;
    return LF_LIMIT_EXCEEDED;
  }

  for (size_t row = 0U; row < BALLERCADE_VIDEO_HEIGHT; ++row) {
    memcpy(request->video_data + row * request->video_stride_bytes,
           state->packed_rgb24 + row * BALLERCADE_VIDEO_STRIDE,
           BALLERCADE_VIDEO_STRIDE);
  }
  memcpy(request->audio_data, state->packed_audio,
         audio_samples * sizeof(*state->packed_audio));
  state->frames++;
  result.actual_units = 1U;
  result.overshoot_units = 0U;
  result.sampled_buttons = state->pending_buttons;
  result.video_valid = 1U;
  result.audio_valid = 1U;
  result.cumulative_units = state->frames;
  if (state->v2) {
    result.core_ticks_valid = 1U;
    result.core_tick_time_unit = LF_TIME_GUEST_TICK;
    result.cumulative_core_ticks = ballercade_total_tstates(state->machine);
  }
  result.stop_reason = LF_STOP_BUDGET_REACHED;
  result.video_stride_bytes = request->video_stride_bytes;
  result.video_extent_bytes = video_extent;
  result.audio_produced_samples = audio_samples;
  *out = result;
  return LF_OK;
}

lf_status lf_ballercade_copy_media(lf_ballercade_state *state,
                                   uint8_t *destination,
                                   size_t capacity_bytes,
                                   lf_media_info *out) {
  (void)destination;
  (void)capacity_bytes;
  if (state == NULL || out == NULL || out->struct_size != sizeof(*out)) {
    return LF_INVALID_ARGUMENT;
  }
  *out = (lf_media_info){.struct_size = sizeof(*out)};
  return LF_UNSUPPORTED;
}

lf_status lf_ballercade_import_media(lf_ballercade_state *state,
                                     const char *identity,
                                     const uint8_t *source,
                                     size_t extent_bytes) {
  if (state == NULL || identity == NULL || identity[0] == '\0' ||
      source == NULL || extent_bytes == 0U) {
    return LF_INVALID_ARGUMENT;
  }
  return LF_UNSUPPORTED;
}

lf_status lf_ballercade_get_snapshot_size(lf_ballercade_state *state,
                                          size_t *required_bytes) {
  if (state == NULL || required_bytes == NULL) {
    return LF_INVALID_ARGUMENT;
  }
  *required_bytes = 0U;
  return LF_UNSUPPORTED;
}

lf_status lf_ballercade_capture_snapshot(lf_ballercade_state *state,
                                         uint8_t *destination,
                                         size_t capacity_bytes) {
  (void)capacity_bytes;
  if (state == NULL || destination == NULL) {
    return LF_INVALID_ARGUMENT;
  }
  return LF_UNSUPPORTED;
}

lf_status lf_ballercade_restore_snapshot(lf_ballercade_state *state,
                                         const uint8_t *source,
                                         size_t extent_bytes) {
  if (state == NULL || source == NULL || extent_bytes == 0U) {
    return LF_INVALID_ARGUMENT;
  }
  return LF_UNSUPPORTED;
}
