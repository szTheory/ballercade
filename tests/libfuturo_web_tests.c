/* Contract tests of the web module's adapter: the twelve public lf_* functions
   on success, refusal and boundary paths. All content is built in memory, so
   the program takes no arguments and reads no files.

   Expectations are written by hand from the documented profile. The witness
   cartridge puts every input port on screen, and frames are also compared with
   a direct ballercade_machine given hand-written ballercade_input values, so
   the adapter's own decode is never the oracle. */
#include "ballercade.h"
#include "ballercade_cadence.h"
#include "libfuturo_web_witness.h"

#include <libfuturo/libfuturo.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef LF_BUILD_ID
#error "LF_BUILD_ID must be the one the adapter was compiled with"
#endif

/* The public names a host records. */
#define PROFILE "ballercade-astrocade-home-web-v1"
#define CONFIGURATION "ballercade-home-default"

enum {
  HEADER_BYTES = 16,
  FIRMWARE_BYTES = 8192,
  CART_2K = 2048,
  CART_4K = 4096,
  CART_8K = 8192,
  CONTENT_2K = HEADER_BYTES + FIRMWARE_BYTES + CART_2K,
  CONTENT_8K = HEADER_BYTES + FIRMWARE_BYTES + CART_8K,
  /* Room for the longest container any case claims. */
  IMAGE_CAPACITY = HEADER_BYTES + FIRMWARE_BYTES + 1 + 16384,
  MAX_SAMPLES = 800,
  SENTINEL = 0xa5,
  /* Where the witness shows each port: stick at 0, keypad columns from 4,
     knobs from 8. */
  SCREEN_STICK = 0,
  SCREEN_KEYPAD = 4,
  SCREEN_KNOB = 8,
  KNOB_DOWN = 0x20,
  KNOB_UP = 0x40,
  PRINTED_FAILURES = 40
};

static unsigned checks;
static unsigned failures;
static const char *case_name = "";

static int check_at(int passed, const char *message, int line) {
  checks++;
  if (!passed) {
    failures++;
    if (failures <= PRINTED_FAILURES) {
      (void)fprintf(stderr, "FAIL line %d [%s]: %s\n", line, case_name,
                    message);
    }
  }
  return passed;
}

#define CHECK(condition, message) \
  check_at((condition) != 0, (message), __LINE__)

/* A setup step that every later check depends on. */
#define REQUIRE(condition, message)            \
  do {                                         \
    if (!CHECK(condition, message)) exit(1);   \
  } while (0)

/* ---- Content ------------------------------------------------------------ */

typedef struct content_spec {
  const char *name;
  const char *magic;
  uint32_t version;
  uint32_t firmware_bytes; /* The length the header claims. */
  uint32_t cart_bytes;     /* The length the header claims. */
  size_t size;             /* The length actually supplied. */
  lf_status status;
} content_spec;

typedef struct content {
  uint8_t *block;
  const uint8_t *data;
  size_t size;
} content;

static content_spec valid_spec(uint32_t cart_bytes) {
  const content_spec spec = {
      "valid", "BCPK", 1U, FIRMWARE_BYTES, cart_bytes,
      (size_t)HEADER_BYTES + FIRMWARE_BYTES + cart_bytes, LF_OK};
  return spec;
}

static void write_u32_le(uint8_t *destination, uint32_t value) {
  destination[0] = (uint8_t)value;
  destination[1] = (uint8_t)(value >> 8U);
  destination[2] = (uint8_t)(value >> 16U);
  destination[3] = (uint8_t)(value >> 24U);
}

/* The container is allocated at exactly the supplied length, so a read past its
   end is visible to the address sanitizer. */
static content make_content(const content_spec *spec) {
  static uint8_t image[IMAGE_CAPACITY];
  content made;
  memset(image, 0, sizeof(image));
  memcpy(image, spec->magic, 4U);
  write_u32_le(image + 4, spec->version);
  write_u32_le(image + 8, spec->firmware_bytes);
  write_u32_le(image + 12, spec->cart_bytes);
  libfuturo_web_witness_boot(image + HEADER_BYTES);
  if (spec->firmware_bytes == FIRMWARE_BYTES &&
      (spec->cart_bytes == CART_2K || spec->cart_bytes == CART_4K ||
       spec->cart_bytes == CART_8K)) {
    REQUIRE(libfuturo_web_witness_cart(image + HEADER_BYTES + FIRMWARE_BYTES,
                                       spec->cart_bytes),
            "the witness cartridge builds");
  }
  REQUIRE(spec->size <= sizeof(image), "the container fits its scratch image");
  made.block = malloc(spec->size == 0U ? 1U : spec->size);
  REQUIRE(made.block != NULL, "content allocation");
  memcpy(made.block, image, spec->size);
  /* An empty span still needs a non-NULL pointer with no readable byte. */
  made.data = spec->size == 0U ? made.block + 1 : made.block;
  made.size = spec->size;
  return made;
}

/* ---- Adapter and direct machine ----------------------------------------- */

typedef struct frame {
  uint8_t video[BALLERCADE_VIDEO_BYTES];
  int16_t audio[MAX_SAMPLES];
  lf_run_result result;
} frame;

typedef struct direct_frame {
  uint8_t video[BALLERCADE_VIDEO_BYTES];
  int16_t audio[MAX_SAMPLES];
  size_t samples;
} direct_frame;

static lf_instance *create_instance(void) {
  lf_instance *instance = NULL;
  REQUIRE(lf_create(PROFILE, NULL, &instance) == LF_OK && instance != NULL,
          "create an instance");
  return instance;
}

static void destroy_instance(lf_instance *instance) {
  CHECK(lf_destroy(&instance) == LF_OK && instance == NULL,
        "destroy clears the handle");
}

static lf_status load_bytes(lf_instance *instance, const void *data,
                            size_t size, const char *configuration,
                            lf_load_result *result) {
  const lf_load_request request = {.struct_size = sizeof(request),
                                   .content_data = data,
                                   .content_size_bytes = size,
                                   .configuration_id = configuration};
  memset(result, 0xff, sizeof(*result));
  result->struct_size = sizeof(*result);
  return lf_load(instance, &request, result);
}

static lf_instance *create_loaded(uint32_t cart_bytes) {
  lf_instance *instance = create_instance();
  const content_spec spec = valid_spec(cart_bytes);
  content made = make_content(&spec);
  lf_load_result result;
  REQUIRE(load_bytes(instance, made.data, made.size, NULL, &result) == LF_OK,
          "load the witness");
  free(made.block);
  return instance;
}

static ballercade_machine *direct_loaded(uint32_t cart_bytes) {
  static uint8_t firmware[FIRMWARE_BYTES];
  static uint8_t cart[CART_8K];
  ballercade_machine *machine = ballercade_create();
  REQUIRE(machine != NULL, "create the direct machine");
  libfuturo_web_witness_boot(firmware);
  REQUIRE(libfuturo_web_witness_cart(cart, cart_bytes), "direct witness cart");
  REQUIRE(ballercade_load(machine, BALLERCADE_PROFILE_ID,
                          (ballercade_span){firmware, sizeof(firmware)},
                          (ballercade_span){cart, cart_bytes}) == BALLERCADE_OK,
          "load the direct machine");
  return machine;
}

static lf_status set_buttons(lf_instance *instance, uint32_t buttons) {
  const lf_input input = {.struct_size = sizeof(input), .buttons = buttons};
  return lf_set_input(instance, &input);
}

static lf_run_request full_request(uint8_t *video, int16_t *audio) {
  const lf_run_request request = {
      .struct_size = sizeof(request),
      .work_units = 1U,
      .video_data = video,
      .video_capacity_bytes = BALLERCADE_VIDEO_BYTES,
      .video_stride_bytes = BALLERCADE_VIDEO_STRIDE,
      .audio_data = audio,
      .audio_capacity_samples = MAX_SAMPLES};
  return request;
}

/* Sentinels first, so output the adapter did not copy cannot look right. */
static lf_status advance(lf_instance *instance, frame *out) {
  const lf_run_request request = full_request(out->video, out->audio);
  memset(out->video, SENTINEL, sizeof(out->video));
  memset(out->audio, SENTINEL, sizeof(out->audio));
  out->result = (lf_run_result){.struct_size = sizeof(out->result)};
  return lf_advance(instance, &request, &out->result);
}

static ballercade_input hand_input(uint8_t stick, uint32_t keypad,
                                   uint8_t knob) {
  ballercade_input input = {0};
  input.ports[0] = stick;
  input.rotary[0] = knob;
  input.rotary[1] = 128U;
  input.rotary[2] = 128U;
  input.rotary[3] = 128U;
  input.keypad = keypad;
  return input;
}

static void advance_direct(ballercade_machine *machine,
                           const ballercade_input *input, direct_frame *out) {
  ballercade_advance_request request = {0};
  ballercade_advance_result result;
  request.tstates = BALLERCADE_MAX_ADVANCE_TSTATES;
  request.input = input;
  request.rgb24 = out->video;
  request.rgb24_capacity = sizeof(out->video);
  request.mono_s16 = out->audio;
  request.mono_s16_capacity = MAX_SAMPLES;
  result = ballercade_advance(machine, &request);
  REQUIRE(result.status == BALLERCADE_OK && result.frame_complete &&
              result.audio_samples <= MAX_SAMPLES,
          "the direct machine completes a frame");
  out->samples = result.audio_samples;
}

static void check_same_as_direct(const frame *adapter,
                                 const direct_frame *direct) {
  CHECK(adapter->result.audio_produced_samples == direct->samples,
        "audio sample count differs from the direct machine");
  CHECK(memcmp(adapter->video, direct->video, sizeof(direct->video)) == 0,
        "video differs from the direct machine");
  CHECK(memcmp(adapter->audio, direct->audio,
               direct->samples * sizeof(direct->audio[0])) == 0,
        "audio differs from the direct machine");
}

static void check_same_frames(const frame *tried, const frame *control) {
  CHECK(memcmp(tried->video, control->video, sizeof(control->video)) == 0,
        "video differs from the control instance");
  CHECK(memcmp(tried->audio, control->audio, sizeof(control->audio)) == 0,
        "audio differs from the control instance");
  CHECK(tried->result.audio_produced_samples ==
            control->result.audio_produced_samples,
        "audio sample count differs from the control instance");
  CHECK(tried->result.cumulative_units == control->result.cumulative_units,
        "cumulative frames differ from the control instance");
}

/* The byte the witness stored at screen offset `offset`, read back from the
   four pixels it covers in the top row. The witness palette is grey levels 0,
   2, 4 and 7 of 7. A pixel of any other colour gives a value no port holds. */
static unsigned screen_byte(const uint8_t *video, unsigned offset) {
  static const uint8_t grey[4] = {0U, 73U, 146U, 255U};
  unsigned value = 0U;
  for (unsigned pixel = 0U; pixel < 4U; pixel++) {
    const uint8_t level = video[(size_t)(offset * 4U + pixel) * 3U];
    unsigned index = 0U;
    while (index < 4U && grey[index] != level) index++;
    if (index == 4U) return 0x100U;
    value = (value << 2U) | index;
  }
  return value;
}

static int untouched(const void *buffer, size_t bytes) {
  const uint8_t *at = buffer;
  for (size_t index = 0U; index < bytes; index++) {
    if (at[index] != SENTINEL) return 0;
  }
  return 1;
}

/* ---- Profile and capabilities ------------------------------------------- */

static void check_profile_values(const lf_profile *p) {
  REQUIRE(p->profile_id != NULL && p->core_id != NULL && p->build_id != NULL &&
              p->effective_configuration_id != NULL,
          "the profile names are present");
  CHECK(p->struct_size == sizeof(*p), "struct_size");
  CHECK(strcmp(p->profile_id, PROFILE) == 0, "profile_id");
  CHECK(strcmp(p->core_id, "ballercade") == 0, "core_id");
  CHECK(strcmp(p->build_id, "web-ballercade-1.8.0-dev-v1") == 0,
        "build_id is the public one");
  CHECK(strcmp(p->build_id, LF_BUILD_ID) == 0,
        "build_id is the one the build passed in");
  CHECK(strcmp(p->effective_configuration_id, CONFIGURATION) == 0,
        "effective_configuration_id");
  CHECK(p->api_revision == 1U, "api_revision");
  CHECK(p->behavior_revision == 1U, "behavior_revision");
  CHECK(p->input_mask == UINT32_C(0xffffff7f), "input_mask");
  CHECK(p->max_work_units == 1U, "max_work_units");
  CHECK(p->max_guest_units == UINT32_MAX, "max_guest_units");
  CHECK(p->atomic_quantum_units == 1U, "atomic_quantum_units");
  CHECK(p->max_overshoot_units == 0U, "max_overshoot_units");
  CHECK(p->time_unit == LF_TIME_FRAME, "time_unit");
  CHECK(p->input_sampling == LF_INPUT_AT_ADVANCE_START, "input_sampling");
  CHECK(p->video_format == LF_VIDEO_RGB24, "video_format");
  CHECK(p->audio_encoding == LF_AUDIO_S16_NATIVE, "audio_encoding");
  CHECK(p->audio_layout == LF_AUDIO_INTERLEAVED, "audio_layout");
  CHECK(p->video_width == 160U, "video_width");
  CHECK(p->video_height == 102U, "video_height");
  CHECK(p->video_bytes_per_pixel == 3U, "video_bytes_per_pixel");
  CHECK(p->audio_rate_numerator == 48000U, "audio_rate_numerator");
  CHECK(p->audio_rate_denominator == 1U, "audio_rate_denominator");
  CHECK(p->audio_channels == 1U, "audio_channels");
  CHECK(p->min_video_stride_bytes == 480U, "min_video_stride_bytes");
  CHECK(p->max_audio_samples_per_call == 800U, "max_audio_samples_per_call");
  CHECK(p->media_extent_bytes == 0U, "media_extent_bytes");
  CHECK(p->max_content_bytes == 16400U, "max_content_bytes");
  CHECK(p->frame_rate_numerator == 14318181U, "frame_rate_numerator");
  CHECK(p->frame_rate_denominator == 238420U, "frame_rate_denominator");
  CHECK(p->pixel_aspect_numerator == 1U, "pixel_aspect_numerator");
  CHECK(p->pixel_aspect_denominator == 1U, "pixel_aspect_denominator");
}

static void poison_profile(lf_profile *profile) {
  memset(profile, 0xff, sizeof(*profile));
  profile->struct_size = sizeof(*profile);
}

static int profile_is_empty(const lf_profile *profile) {
  return profile->struct_size == sizeof(*profile) &&
         profile->profile_id == NULL && profile->build_id == NULL &&
         profile->input_mask == 0U && profile->video_width == 0U;
}

static void test_profile(void) {
  lf_profile profile;
  case_name = "profile with the default configuration";
  poison_profile(&profile);
  REQUIRE(lf_get_profile(PROFILE, NULL, &profile) == LF_OK, "query succeeds");
  check_profile_values(&profile);

  case_name = "profile with the named configuration";
  poison_profile(&profile);
  REQUIRE(lf_get_profile(PROFILE, CONFIGURATION, &profile) == LF_OK,
          "query succeeds");
  check_profile_values(&profile);

  case_name = "profile refusals";
  poison_profile(&profile);
  CHECK(lf_get_profile("ballercade-astrocade-home-v1", NULL, &profile) ==
            LF_INVALID_ARGUMENT,
        "an unknown profile is an invalid argument");
  CHECK(profile_is_empty(&profile), "a refused query leaves an empty record");
  poison_profile(&profile);
  CHECK(lf_get_profile(NULL, NULL, &profile) == LF_INVALID_ARGUMENT,
        "a NULL profile is an invalid argument");
  poison_profile(&profile);
  CHECK(lf_get_profile(PROFILE, "other", &profile) == LF_UNSUPPORTED,
        "an unknown configuration is unsupported");
  CHECK(profile_is_empty(&profile), "a refused query leaves an empty record");
  poison_profile(&profile);
  profile.struct_size = sizeof(profile) - 1U;
  CHECK(lf_get_profile(PROFILE, NULL, &profile) == LF_INVALID_ARGUMENT,
        "a wrong struct_size is an invalid argument");
  CHECK(profile.input_mask == UINT32_MAX,
        "a record of the wrong size is not written");
  CHECK(lf_get_profile(PROFILE, NULL, NULL) == LF_INVALID_ARGUMENT,
        "a NULL record is an invalid argument");
}

static void test_capabilities(void) {
  static const struct {
    const char *name;
    lf_capability capability;
    lf_status status;
    uint32_t supported;
  } cases[] = {
      {"logical input", LF_CAP_LOGICAL_INPUT, LF_OK, 1U},
      {"bounded execution", LF_CAP_BOUNDED_EXECUTION, LF_OK, 1U},
      {"software video", LF_CAP_SOFTWARE_VIDEO, LF_OK, 1U},
      {"audio", LF_CAP_AUDIO, LF_OK, 1U},
      {"media copy", LF_CAP_IN_MEMORY_MEDIA_COPY, LF_UNSUPPORTED, 0U},
      {"snapshot", LF_CAP_SNAPSHOT, LF_UNSUPPORTED, 0U},
      {"hardware video", LF_CAP_HARDWARE_VIDEO, LF_UNSUPPORTED, 0U},
      {"concurrent use", LF_CAP_CONCURRENT_USE, LF_UNSUPPORTED, 0U},
      {"below the range", (lf_capability)0, LF_INVALID_ARGUMENT, 0U},
      {"above the range", (lf_capability)9, LF_INVALID_ARGUMENT, 0U}};
  uint32_t supported;
  for (size_t index = 0U; index < sizeof(cases) / sizeof(cases[0]); index++) {
    case_name = cases[index].name;
    supported = 7U;
    CHECK(lf_get_capability(PROFILE, NULL, cases[index].capability,
                            &supported) == cases[index].status,
          "capability status");
    CHECK(supported == cases[index].supported, "capability answer");
    supported = 7U;
    CHECK(lf_get_capability(PROFILE, CONFIGURATION, cases[index].capability,
                            &supported) == cases[index].status,
          "capability status with the named configuration");
    CHECK(supported == cases[index].supported,
          "capability answer with the named configuration");
  }
  case_name = "capability refusals";
  supported = 7U;
  CHECK(lf_get_capability("other", NULL, LF_CAP_AUDIO, &supported) ==
                LF_INVALID_ARGUMENT &&
            supported == 0U,
        "an unknown profile is an invalid argument");
  supported = 7U;
  CHECK(lf_get_capability(PROFILE, "other", LF_CAP_AUDIO, &supported) ==
                LF_UNSUPPORTED &&
            supported == 0U,
        "an unknown configuration is unsupported");
  CHECK(lf_get_capability(PROFILE, NULL, LF_CAP_AUDIO, NULL) ==
            LF_INVALID_ARGUMENT,
        "a NULL answer is an invalid argument");
}

/* ---- Lifetime and allocation -------------------------------------------- */

typedef struct heap {
  unsigned calls;
  unsigned fail_at;
  unsigned live;
} heap;

static void *counting_allocate(void *context, size_t bytes) {
  heap *counts = context;
  void *allocation;
  counts->calls++;
  if (counts->calls == counts->fail_at) return NULL;
  allocation = malloc(bytes);
  if (allocation != NULL) counts->live++;
  return allocation;
}

static void counting_deallocate(void *context, void *allocation) {
  heap *counts = context;
  if (allocation != NULL) counts->live--;
  free(allocation);
}

static void test_lifetime_and_allocation(void) {
  heap counts = {0U, 0U, 0U};
  lf_create_options options = {.struct_size = sizeof(options),
                               .allocate = counting_allocate,
                               .deallocate = counting_deallocate,
                               .allocator_context = &counts};
  lf_instance *instance = NULL;
  lf_status status = LF_RESOURCE_EXHAUSTED;
  unsigned failed = 0U;

  case_name = "allocation failure";
  for (unsigned fail_at = 1U; fail_at <= 16U; fail_at++) {
    counts = (heap){0U, fail_at, 0U};
    /* A stale value the call has to clear. */
    instance = (lf_instance *)(void *)&counts;
    status = lf_create(PROFILE, &options, &instance);
    if (status == LF_OK) break;
    failed++;
    CHECK(status == LF_RESOURCE_EXHAUSTED, "a failed allocation is reported");
    CHECK(instance == NULL, "a failed create leaves no handle");
    CHECK(counts.live == 0U, "a failed create leaks nothing");
  }
  CHECK(failed >= 2U, "the instance and the machine allocations both failed");
  REQUIRE(status == LF_OK && instance != NULL, "create succeeds afterwards");
  CHECK(counts.live == failed, "every allocation is still live");
  CHECK(lf_destroy(&instance) == LF_OK && instance == NULL,
        "destroy clears the handle");
  CHECK(counts.live == 0U, "destroy releases every allocation");

  case_name = "create and destroy arguments";
  counts = (heap){0U, 0U, 0U};
  CHECK(lf_create(PROFILE, &options, NULL) == LF_INVALID_ARGUMENT,
        "a NULL handle pointer is an invalid argument");
  instance = (lf_instance *)(void *)&counts;
  CHECK(lf_create("other", &options, &instance) == LF_INVALID_ARGUMENT &&
            instance == NULL,
        "an unknown profile is an invalid argument");
  options.struct_size = sizeof(options) - 1U;
  CHECK(lf_create(PROFILE, &options, &instance) == LF_INVALID_ARGUMENT &&
            instance == NULL,
        "options of the wrong size are refused");
  options.struct_size = sizeof(options);
  options.deallocate = NULL;
  CHECK(lf_create(PROFILE, &options, &instance) == LF_INVALID_ARGUMENT &&
            instance == NULL,
        "an allocator without a deallocator is refused");
  options.allocate = NULL;
  options.deallocate = counting_deallocate;
  CHECK(lf_create(PROFILE, &options, &instance) == LF_INVALID_ARGUMENT &&
            instance == NULL,
        "a deallocator without an allocator is refused");
  CHECK(counts.calls == 0U, "a refused create allocates nothing");
  options.deallocate = NULL;
  CHECK(lf_create(PROFILE, &options, &instance) == LF_OK && instance != NULL,
        "options without callbacks use the default allocator");
  CHECK(lf_destroy(&instance) == LF_OK, "destroy the default instance");
  CHECK(lf_destroy(&instance) == LF_OK, "destroying no instance is harmless");
  CHECK(lf_destroy(NULL) == LF_INVALID_ARGUMENT,
        "a NULL handle pointer is an invalid argument");
}

/* ---- Content and refused loads ------------------------------------------ */

static const content_spec refusals[] = {
    {"size 0", "BCPK", 1U, 8192U, 2048U, 0U, LF_INVALID_ARGUMENT},
    {"size 3", "BCPK", 1U, 8192U, 2048U, 3U, LF_INVALID_ARGUMENT},
    {"size 15", "BCPK", 1U, 8192U, 2048U, 15U, LF_INVALID_ARGUMENT},
    {"wrong magic", "BCPX", 1U, 8192U, 2048U, CONTENT_2K, LF_INVALID_ARGUMENT},
    {"version 0", "BCPK", 0U, 8192U, 2048U, CONTENT_2K, LF_UNSUPPORTED},
    {"version 2", "BCPK", 2U, 8192U, 2048U, CONTENT_2K, LF_UNSUPPORTED},
    {"firmware 8191", "BCPK", 1U, 8191U, 2048U, CONTENT_2K - 1,
     LF_UNSUPPORTED},
    {"firmware 8193", "BCPK", 1U, 8193U, 2048U, CONTENT_2K + 1,
     LF_UNSUPPORTED},
    {"firmware length of all ones", "BCPK", 1U, UINT32_MAX, 2048U, CONTENT_2K,
     LF_UNSUPPORTED},
    {"cart 0", "BCPK", 1U, 8192U, 0U, HEADER_BYTES + FIRMWARE_BYTES,
     LF_UNSUPPORTED},
    {"cart 3000", "BCPK", 1U, 8192U, 3000U,
     HEADER_BYTES + FIRMWARE_BYTES + 3000, LF_UNSUPPORTED},
    {"cart 16384 claimed", "BCPK", 1U, 8192U, 16384U, CONTENT_2K,
     LF_UNSUPPORTED},
    {"cart 16384 supplied", "BCPK", 1U, 8192U, 16384U,
     HEADER_BYTES + FIRMWARE_BYTES + 16384, LF_LIMIT_EXCEEDED},
    {"cart length of all ones", "BCPK", 1U, 8192U, UINT32_MAX, CONTENT_2K,
     LF_UNSUPPORTED},
    {"2 KiB one byte short", "BCPK", 1U, 8192U, 2048U, CONTENT_2K - 1,
     LF_INVALID_ARGUMENT},
    {"2 KiB one byte long", "BCPK", 1U, 8192U, 2048U, CONTENT_2K + 1,
     LF_INVALID_ARGUMENT},
    {"8 KiB one byte short", "BCPK", 1U, 8192U, 8192U, CONTENT_8K - 1,
     LF_INVALID_ARGUMENT},
    {"16401 bytes", "BCPK", 1U, 8192U, 8192U, CONTENT_8K + 1,
     LF_LIMIT_EXCEEDED}};

enum { REFUSAL_COUNT = sizeof(refusals) / sizeof(refusals[0]) };

static int is_refused_record(const lf_load_result *result) {
  return result->struct_size == sizeof(*result) && result->loaded == 0U &&
         result->content_size_bytes == 0U &&
         result->effective_configuration_id == NULL;
}

static void refuse_content(lf_instance *instance, const content_spec *spec) {
  content made = make_content(spec);
  lf_load_result result;
  CHECK(load_bytes(instance, made.data, made.size, NULL, &result) ==
            spec->status,
        "refusal status");
  CHECK(is_refused_record(&result), "refusal result record");
  free(made.block);
}

/* Loads that are refused for their arguments, with otherwise valid content. */
enum {
  NO_REQUEST,
  REQUEST_SIZE,
  NO_CONTENT,
  OTHER_CONFIGURATION,
  RESULT_SIZE,
  NO_RESULT,
  ARGUMENT_COUNT
};

static const char *const argument_names[ARGUMENT_COUNT] = {
    "NULL request",          "wrong request struct_size", "NULL content",
    "unknown configuration", "wrong result struct_size",  "NULL result"};

static void refuse_argument(lf_instance *instance, int which) {
  const content_spec spec = valid_spec(CART_4K);
  content made = make_content(&spec);
  lf_load_request request = {.struct_size = sizeof(request),
                             .content_data = made.data,
                             .content_size_bytes = made.size,
                             .configuration_id = NULL};
  lf_load_result result;
  memset(&result, 0xff, sizeof(result));
  result.struct_size = sizeof(result);
  if (which == REQUEST_SIZE) request.struct_size = sizeof(request) - 1U;
  if (which == NO_CONTENT) request.content_data = NULL;
  if (which == OTHER_CONFIGURATION) request.configuration_id = "other";
  if (which == RESULT_SIZE) result.struct_size = sizeof(result) - 1U;
  CHECK(lf_load(instance, which == NO_REQUEST ? NULL : &request,
                which == NO_RESULT ? NULL : &result) ==
            (which == OTHER_CONFIGURATION ? LF_UNSUPPORTED
                                          : LF_INVALID_ARGUMENT),
        "refusal status");
  if (which == RESULT_SIZE) {
    CHECK(result.loaded == UINT32_MAX,
          "a record of the wrong size is not written");
  } else if (which != NO_RESULT) {
    CHECK(is_refused_record(&result), "refusal result record");
  }
  free(made.block);
}

static void test_accepted_content(void) {
  static const struct {
    const char *name;
    uint32_t cart_bytes;
    const char *configuration;
  } sizes[] = {{"2 KiB cartridge", CART_2K, NULL},
               {"4 KiB cartridge", CART_4K, CONFIGURATION},
               {"8 KiB cartridge", CART_8K, NULL}};
  static frame shown;
  static direct_frame expected;
  for (size_t index = 0U; index < sizeof(sizes) / sizeof(sizes[0]); index++) {
    const content_spec spec = valid_spec(sizes[index].cart_bytes);
    content made = make_content(&spec);
    lf_instance *instance = create_instance();
    ballercade_machine *machine = direct_loaded(sizes[index].cart_bytes);
    const ballercade_input input =
        hand_input(BALLERCADE_PLAYER_RIGHT, 0U, 128U);
    lf_load_result result;
    case_name = sizes[index].name;
    REQUIRE(load_bytes(instance, made.data, made.size,
                       sizes[index].configuration, &result) == LF_OK,
            "the container loads");
    CHECK(result.struct_size == sizeof(result) && result.loaded == 1U,
          "result reports loaded");
    CHECK(result.content_size_bytes == spec.size, "result content size");
    CHECK(result.effective_configuration_id != NULL &&
              strcmp(result.effective_configuration_id, CONFIGURATION) == 0,
          "result configuration");
    /* The content span is borrowed only for the call. */
    memset(made.block, 0xff, made.size);
    free(made.block);
    CHECK(set_buttons(instance, 0x08U) == LF_OK, "hold right");
    for (unsigned held = 0U; held < 3U; held++) {
      CHECK(advance(instance, &shown) == LF_OK, "advance");
      advance_direct(machine, &input, &expected);
      check_same_as_direct(&shown, &expected);
    }
    CHECK(screen_byte(shown.video, SCREEN_STICK) == 0x08U,
          "the guest reads the stick");
    CHECK(screen_byte(shown.video, INPUT_WITNESS_DONE_OFFSET) ==
              INPUT_WITNESS_DONE_VALUE,
          "the guest reads the last cartridge byte");
    ballercade_destroy(machine);
    destroy_instance(instance);
  }
}

static void test_refused_content(void) {
  static frame shown;
  for (int index = 0; index < REFUSAL_COUNT + ARGUMENT_COUNT; index++) {
    lf_instance *instance = create_instance();
    if (index < REFUSAL_COUNT) {
      case_name = refusals[index].name;
      refuse_content(instance, &refusals[index]);
    } else {
      case_name = argument_names[index - REFUSAL_COUNT];
      refuse_argument(instance, index - REFUSAL_COUNT);
    }
    CHECK(advance(instance, &shown) == LF_INVALID_ARGUMENT,
          "a refused first load leaves nothing loaded");
    destroy_instance(instance);
  }
  case_name = "load without an instance";
  refuse_argument(NULL, ARGUMENT_COUNT);
}

/* This holds at lf_load. The browser bridge unloads before it loads, so it is
   no promise about the module. */
static void test_refused_loads_keep_the_session(void) {
  static frame tried_frame;
  static frame control_frame;
  for (int index = 0; index < REFUSAL_COUNT + ARGUMENT_COUNT; index++) {
    lf_instance *tried = create_loaded(CART_2K);
    lf_instance *control = create_loaded(CART_2K);
    case_name = index < REFUSAL_COUNT ? refusals[index].name
                                      : argument_names[index - REFUSAL_COUNT];
    CHECK(set_buttons(tried, KNOB_UP | 0x08U) == LF_OK &&
              set_buttons(control, KNOB_UP | 0x08U) == LF_OK,
          "hold input");
    CHECK(advance(tried, &tried_frame) == LF_OK &&
              advance(control, &control_frame) == LF_OK,
          "first frame");
    if (index < REFUSAL_COUNT) {
      refuse_content(tried, &refusals[index]);
    } else {
      refuse_argument(tried, index - REFUSAL_COUNT);
    }
    CHECK(advance(tried, &tried_frame) == LF_OK &&
              advance(control, &control_frame) == LF_OK,
          "the running game still advances");
    check_same_frames(&tried_frame, &control_frame);
    CHECK(tried_frame.result.cumulative_units == 2U, "the frame count goes on");
    CHECK(tried_frame.result.sampled_buttons == (KNOB_UP | 0x08U),
          "the pending input survives");
    CHECK(screen_byte(tried_frame.video, SCREEN_KNOB) == 132U,
          "the knob goes on");
    destroy_instance(control);
    destroy_instance(tried);
  }
}

/* ---- Input -------------------------------------------------------------- */

static const struct {
  unsigned bit;
  uint8_t stick;
  uint32_t keypad;
} single_inputs[] = {
    {0U, BALLERCADE_PLAYER_UP, 0x000000U},
    {1U, BALLERCADE_PLAYER_DOWN, 0x000000U},
    {2U, BALLERCADE_PLAYER_LEFT, 0x000000U},
    {3U, BALLERCADE_PLAYER_RIGHT, 0x000000U},
    {4U, BALLERCADE_PLAYER_TRIGGER, 0x000000U},
    {8U, 0U, 0x000001U},  {9U, 0U, 0x000002U},  {10U, 0U, 0x000004U},
    {11U, 0U, 0x000008U}, {12U, 0U, 0x000010U}, {13U, 0U, 0x000020U},
    {14U, 0U, 0x000040U}, {15U, 0U, 0x000080U}, {16U, 0U, 0x000100U},
    {17U, 0U, 0x000200U}, {18U, 0U, 0x000400U}, {19U, 0U, 0x000800U},
    {20U, 0U, 0x001000U}, {21U, 0U, 0x002000U}, {22U, 0U, 0x004000U},
    {23U, 0U, 0x008000U}, {24U, 0U, 0x010000U}, {25U, 0U, 0x020000U},
    {26U, 0U, 0x040000U}, {27U, 0U, 0x080000U}, {28U, 0U, 0x100000U},
    {29U, 0U, 0x200000U}, {30U, 0U, 0x400000U}, {31U, 0U, 0x800000U}};

/* Holds a mask for three frames and compares each with the direct machine,
   then reads the guest's view of every port. */
static void check_held_input(lf_instance *instance, ballercade_machine *machine,
                             uint32_t buttons, uint8_t stick,
                             uint32_t keypad) {
  static frame shown;
  static direct_frame expected;
  const ballercade_input input = hand_input(stick, keypad, 128U);
  CHECK(set_buttons(instance, buttons) == LF_OK, "the mask is accepted");
  for (unsigned held = 0U; held < 3U; held++) {
    CHECK(advance(instance, &shown) == LF_OK, "advance");
    advance_direct(machine, &input, &expected);
    check_same_as_direct(&shown, &expected);
  }
  CHECK(shown.result.sampled_buttons == buttons, "sampled_buttons");
  CHECK(screen_byte(shown.video, SCREEN_STICK) == stick,
        "the guest reads exactly these stick bits");
  for (unsigned column = 0U; column < 4U; column++) {
    CHECK(screen_byte(shown.video, SCREEN_KEYPAD + column) ==
              ((keypad >> (column * 6U)) & 0x3fU),
          "the guest reads exactly these keys");
  }
  for (unsigned other = 1U; other < 4U; other++) {
    CHECK(screen_byte(shown.video, SCREEN_STICK + other) == 0U,
          "the other players' ports stay clear");
  }
  for (unsigned knob = 0U; knob < 4U; knob++) {
    CHECK(screen_byte(shown.video, SCREEN_KNOB + knob) == 128U,
          "the knobs stay at rest");
  }
}

static void test_input(void) {
  static frame shown;
  lf_instance *instance = create_loaded(CART_2K);
  ballercade_machine *machine = direct_loaded(CART_2K);
  char name[32];
  for (size_t index = 0U;
       index < sizeof(single_inputs) / sizeof(single_inputs[0]); index++) {
    (void)snprintf(name, sizeof(name), "input bit %u",
                   single_inputs[index].bit);
    case_name = name;
    check_held_input(instance, machine,
                     UINT32_C(1) << single_inputs[index].bit,
                     single_inputs[index].stick, single_inputs[index].keypad);
  }
  case_name = "every stick and key bit at once";
  check_held_input(instance, machine, UINT32_C(0xffffff1f), 0x1fU, 0xffffffU);
  case_name = "released";
  check_held_input(instance, machine, 0U, 0U, 0U);

  case_name = "refused input";
  {
    lf_input input = {.struct_size = sizeof(input), .buttons = 0x02U};
    CHECK(set_buttons(instance, 0x01U) == LF_OK, "hold up");
    CHECK(set_buttons(instance, 0x80U) == LF_INVALID_ARGUMENT,
          "bit 7 is refused");
    CHECK(set_buttons(instance, 0x88U) == LF_INVALID_ARGUMENT,
          "bit 7 is refused with other bits");
    CHECK(set_buttons(instance, UINT32_MAX) == LF_INVALID_ARGUMENT,
          "bit 7 is refused with every bit");
    input.struct_size = sizeof(input) - 1U;
    CHECK(lf_set_input(instance, &input) == LF_INVALID_ARGUMENT,
          "a short struct_size is refused");
    input.struct_size = sizeof(input) + 1U;
    CHECK(lf_set_input(instance, &input) == LF_INVALID_ARGUMENT,
          "a long struct_size is refused");
    CHECK(lf_set_input(instance, NULL) == LF_INVALID_ARGUMENT,
          "a NULL input is refused");
    CHECK(set_buttons(NULL, 0x02U) == LF_INVALID_ARGUMENT,
          "a NULL instance is refused");
    CHECK(advance(instance, &shown) == LF_OK, "advance");
    CHECK(shown.result.sampled_buttons == 0x01U &&
              screen_byte(shown.video, SCREEN_STICK) == 0x01U,
          "a refused input leaves the pending one");
  }
  ballercade_destroy(machine);
  destroy_instance(instance);

  case_name = "input before a load";
  {
    const content_spec spec = valid_spec(CART_2K);
    content made = make_content(&spec);
    lf_load_result result;
    instance = create_instance();
    CHECK(set_buttons(instance, 0x10U) == LF_OK, "input is accepted unloaded");
    REQUIRE(load_bytes(instance, made.data, made.size, NULL, &result) == LF_OK,
            "load");
    CHECK(advance(instance, &shown) == LF_OK, "advance");
    CHECK(shown.result.sampled_buttons == 0U &&
              screen_byte(shown.video, SCREEN_STICK) == 0U,
          "a load clears the pending input");
    free(made.block);
    destroy_instance(instance);
  }
}

/* ---- Knob --------------------------------------------------------------- */

static void expect_knob(lf_instance *instance, uint32_t buttons,
                        unsigned position, const char *message) {
  static frame shown;
  CHECK(set_buttons(instance, buttons) == LF_OK, "hold");
  CHECK(advance(instance, &shown) == LF_OK, "advance");
  CHECK(screen_byte(shown.video, SCREEN_KNOB) == position, message);
  for (unsigned other = 1U; other < 4U; other++) {
    CHECK(screen_byte(shown.video, SCREEN_KNOB + other) == 128U,
          "the other knobs stay at rest");
  }
}

static void test_knob(void) {
  static uint8_t video[BALLERCADE_VIDEO_BYTES];
  static int16_t audio[MAX_SAMPLES];
  lf_instance *instance = create_loaded(CART_2K);
  lf_run_request request = full_request(video, audio);
  lf_run_result result = {.struct_size = sizeof(result)};
  const content_spec spec = valid_spec(CART_2K);
  content made;
  lf_load_result load_result;

  case_name = "knob steps";
  expect_knob(instance, 0U, 128U, "rest is 128");
  expect_knob(instance, KNOB_UP, 130U, "one frame up");
  expect_knob(instance, KNOB_UP, 132U, "two frames up");

  case_name = "knob without progress";
  CHECK(set_buttons(instance, KNOB_UP) == LF_OK &&
            set_buttons(instance, KNOB_DOWN) == LF_OK &&
            set_buttons(instance, KNOB_UP) == LF_OK,
        "input alone");
  request.work_units = 0U;
  CHECK(lf_advance(instance, &request, &result) == LF_OK, "zero work");
  request.work_units = 1U;
  request.audio_capacity_samples = 0U;
  CHECK(lf_advance(instance, &request, &result) == LF_BUFFER_TOO_SMALL,
        "rejected advance");
  expect_knob(instance, 0U, 132U,
              "input, zero work and a rejection move nothing");

  case_name = "knob down to the stop";
  /* From 132 the stop is 66 frames away. */
  for (unsigned held = 1U; held <= 70U; held++) {
    expect_knob(instance, KNOB_DOWN, held < 66U ? 132U - 2U * held : 0U,
                "down by 2 and clamped at 0");
  }
  case_name = "both knob bits at the bottom stop";
  for (unsigned held = 0U; held < 3U; held++) {
    expect_knob(instance, KNOB_DOWN | KNOB_UP, 2U,
                "down then up leaves 2");
  }
  case_name = "knob up to the stop";
  expect_knob(instance, KNOB_DOWN, 0U, "back to 0");
  /* From 0 the stop is 128 frames away, the last step only 1. */
  for (unsigned held = 1U; held <= 131U; held++) {
    expect_knob(instance, KNOB_UP, held < 128U ? 2U * held : 255U,
                "up by 2 and clamped at 255");
  }
  case_name = "both knob bits at the top stop";
  expect_knob(instance, KNOB_DOWN | KNOB_UP, 255U, "down then up stays at 255");
  expect_knob(instance, KNOB_DOWN, 253U, "one frame down from the top");
  expect_knob(instance, KNOB_DOWN | KNOB_UP, 253U, "both away from the stops");

  /* The top stop is odd, so coming down from it passes through 1. */
  case_name = "both knob bits just above the bottom stop";
  for (unsigned held = 1U; held <= 126U; held++) {
    expect_knob(instance, KNOB_DOWN, 253U - 2U * held, "down towards 1");
  }
  expect_knob(instance, KNOB_DOWN | KNOB_UP, 2U, "from 1, down then up is 2");

  case_name = "knob after a reload";
  made = make_content(&spec);
  CHECK(set_buttons(instance, KNOB_DOWN) == LF_OK, "pending input");
  REQUIRE(load_bytes(instance, made.data, made.size, NULL, &load_result) ==
              LF_OK,
          "reload");
  {
    static frame shown;
    CHECK(advance(instance, &shown) == LF_OK, "advance");
    CHECK(screen_byte(shown.video, SCREEN_KNOB) == 128U,
          "a successful load returns the knob to 128");
    CHECK(shown.result.cumulative_units == 1U,
          "a successful load restarts the frame count");
  }
  free(made.block);
  destroy_instance(instance);
}

/* ---- Bounds ------------------------------------------------------------- */

static void expect_no_advance(lf_instance *instance,
                              const lf_run_request *request, lf_status status,
                              uint64_t cumulative, uint8_t *video,
                              int16_t *audio) {
  lf_run_result result;
  memset(video, SENTINEL, BALLERCADE_VIDEO_BYTES);
  memset(audio, SENTINEL, MAX_SAMPLES * sizeof(*audio));
  memset(&result, 0xff, sizeof(result));
  result.struct_size = sizeof(result);
  CHECK(lf_advance(instance, request, &result) == status, "advance status");
  CHECK(result.actual_units == 0U && result.video_valid == 0U &&
            result.audio_valid == 0U && result.video_extent_bytes == 0U &&
            result.audio_produced_samples == 0U,
        "no progress or output is reported");
  CHECK(result.cumulative_units == cumulative, "cumulative frames");
  CHECK(result.stop_reason ==
            (status == LF_OK ? LF_STOP_BUDGET_REACHED : LF_STOP_REJECTED),
        "stop reason");
  CHECK(untouched(video, BALLERCADE_VIDEO_BYTES), "video was written");
  CHECK(untouched(audio, MAX_SAMPLES * sizeof(*audio)), "audio was written");
}

static void test_rejected_advances(void) {
  static uint8_t video[BALLERCADE_VIDEO_BYTES];
  static int16_t audio[MAX_SAMPLES];
  static frame tried_frame;
  static frame control_frame;
  lf_instance *tried = create_loaded(CART_2K);
  lf_instance *control = create_loaded(CART_2K);
  lf_instance *unloaded = create_instance();
  const lf_run_request base = full_request(video, audio);
  const size_t next_samples = lf_ballercade_frame_audio_samples(1U);
  lf_run_request request;
  lf_run_result result;

  case_name = "first frame";
  CHECK(set_buttons(tried, KNOB_UP) == LF_OK &&
            set_buttons(control, KNOB_UP) == LF_OK,
        "hold the knob up");
  CHECK(advance(tried, &tried_frame) == LF_OK &&
            advance(control, &control_frame) == LF_OK,
        "advance");

  case_name = "zero work";
  request = base;
  request.work_units = 0U;
  expect_no_advance(tried, &request, LF_OK, 1U, video, audio);
  case_name = "two work units";
  request.work_units = 2U;
  expect_no_advance(tried, &request, LF_LIMIT_EXCEEDED, 1U, video, audio);
  case_name = "stride 479";
  request = base;
  request.video_stride_bytes = 479U;
  expect_no_advance(tried, &request, LF_INVALID_ARGUMENT, 1U, video, audio);
  case_name = "a stride whose extent overflows";
  request.video_stride_bytes = SIZE_MAX;
  expect_no_advance(tried, &request, LF_LIMIT_EXCEEDED, 1U, video, audio);
  case_name = "video one byte short";
  request = base;
  request.video_capacity_bytes = BALLERCADE_VIDEO_BYTES - 1U;
  expect_no_advance(tried, &request, LF_BUFFER_TOO_SMALL, 1U, video, audio);
  case_name = "audio one sample short";
  request = base;
  request.audio_capacity_samples = next_samples - 1U;
  expect_no_advance(tried, &request, LF_BUFFER_TOO_SMALL, 1U, video, audio);
  case_name = "no video buffer";
  request = base;
  request.video_data = NULL;
  expect_no_advance(tried, &request, LF_INVALID_ARGUMENT, 1U, video, audio);
  case_name = "no audio buffer";
  request = base;
  request.audio_data = NULL;
  expect_no_advance(tried, &request, LF_INVALID_ARGUMENT, 1U, video, audio);
  case_name = "wrong request struct_size";
  request = base;
  request.struct_size = sizeof(request) - 1U;
  expect_no_advance(tried, &request, LF_INVALID_ARGUMENT, 1U, video, audio);
  case_name = "NULL request";
  expect_no_advance(tried, NULL, LF_INVALID_ARGUMENT, 1U, video, audio);
  case_name = "NULL instance";
  expect_no_advance(NULL, &base, LF_INVALID_ARGUMENT, 0U, video, audio);
  case_name = "unloaded instance";
  expect_no_advance(unloaded, &base, LF_INVALID_ARGUMENT, 0U, video, audio);

  case_name = "result record refusals";
  memset(&result, 0xff, sizeof(result));
  result.struct_size = sizeof(result) - 1U;
  CHECK(lf_advance(tried, &base, &result) == LF_INVALID_ARGUMENT,
        "a wrong struct_size is an invalid argument");
  CHECK(result.actual_units == UINT32_MAX,
        "a record of the wrong size is not written");
  CHECK(lf_advance(tried, &base, NULL) == LF_INVALID_ARGUMENT,
        "a NULL record is an invalid argument");

  case_name = "after the rejections";
  CHECK(set_buttons(tried, 0U) == LF_OK && set_buttons(control, 0U) == LF_OK,
        "release");
  CHECK(advance(tried, &tried_frame) == LF_OK &&
            advance(control, &control_frame) == LF_OK,
        "advance");
  check_same_frames(&tried_frame, &control_frame);
  CHECK(tried_frame.result.cumulative_units == 2U, "no rejection advanced");
  CHECK(screen_byte(tried_frame.video, SCREEN_KNOB) == 130U,
        "no rejection moved the knob");

  case_name = "exactly enough capacity";
  request = base;
  request.audio_capacity_samples = lf_ballercade_frame_audio_samples(2U);
  result = (lf_run_result){.struct_size = sizeof(result)};
  CHECK(lf_advance(tried, &request, &result) == LF_OK, "advance");
  CHECK(advance(control, &control_frame) == LF_OK, "control advance");

  case_name = "a wider stride";
  {
    const size_t stride = 500U;
    const size_t extent =
        (BALLERCADE_VIDEO_HEIGHT - 1U) * stride + BALLERCADE_VIDEO_STRIDE;
    uint8_t *wide = malloc(extent);
    int rows_match = 1;
    int padding_kept = 1;
    REQUIRE(wide != NULL, "allocation");
    memset(wide, SENTINEL, extent);
    request = base;
    request.video_data = wide;
    request.video_stride_bytes = stride;
    request.video_capacity_bytes = extent - 1U;
    result = (lf_run_result){.struct_size = sizeof(result)};
    CHECK(lf_advance(tried, &request, &result) == LF_BUFFER_TOO_SMALL,
          "one byte short of the wider extent");
    CHECK(untouched(wide, extent), "video was written");
    request.video_capacity_bytes = extent;
    result = (lf_run_result){.struct_size = sizeof(result)};
    CHECK(lf_advance(tried, &request, &result) == LF_OK, "advance");
    CHECK(advance(control, &control_frame) == LF_OK, "control advance");
    CHECK(result.video_stride_bytes == stride &&
              result.video_extent_bytes == extent,
          "result stride and extent");
    for (size_t row = 0U; row < BALLERCADE_VIDEO_HEIGHT; row++) {
      if (memcmp(wide + row * stride,
                 control_frame.video + row * BALLERCADE_VIDEO_STRIDE,
                 BALLERCADE_VIDEO_STRIDE) != 0) {
        rows_match = 0;
      }
      if (row + 1U < BALLERCADE_VIDEO_HEIGHT &&
          !untouched(wide + row * stride + BALLERCADE_VIDEO_STRIDE,
                     stride - BALLERCADE_VIDEO_STRIDE)) {
        padding_kept = 0;
      }
    }
    CHECK(rows_match, "every row is copied at its stride");
    CHECK(padding_kept, "row padding is left alone");
    free(wide);
  }
  destroy_instance(unloaded);
  destroy_instance(control);
  destroy_instance(tried);
}

static void test_cadence_and_results(void) {
  static frame shown;
  static direct_frame expected;
  lf_instance *instance = create_loaded(CART_2K);
  ballercade_machine *machine = direct_loaded(CART_2K);
  const ballercade_input input = hand_input(0U, 0U, 128U);
  unsigned shorter = 0U;
  unsigned longer = 0U;

  case_name = "cadence";
  for (uint64_t index = 0U; index < 600U; index++) {
    size_t samples;
    CHECK(advance(instance, &shown) == LF_OK, "advance");
    advance_direct(machine, &input, &expected);
    check_same_as_direct(&shown, &expected);
    samples = shown.result.audio_produced_samples;
    CHECK(samples == lf_ballercade_frame_audio_samples(index),
          "the cadence gives the sample count");
    CHECK(shown.result.cumulative_units == index + 1U, "cumulative frames");
    if (samples == 799U) shorter++;
    if (samples == 800U) longer++;
    CHECK(samples <= MAX_SAMPLES &&
              untouched(shown.audio + samples,
                        (MAX_SAMPLES - samples) * sizeof(shown.audio[0])),
          "audio past the produced samples is left alone");
    if (index == 0U) {
      const lf_run_result *r = &shown.result;
      CHECK(r->struct_size == sizeof(*r), "result struct_size");
      CHECK(r->requested_units == 1U && r->actual_units == 1U &&
                r->overshoot_units == 0U,
            "result units");
      CHECK(r->video_valid == 1U && r->audio_valid == 1U, "result validity");
      CHECK(r->stop_reason == LF_STOP_BUDGET_REACHED, "result stop reason");
      CHECK(r->time_unit == LF_TIME_FRAME && r->core_ticks_valid == 0U,
            "result time unit");
      CHECK(r->video_format == LF_VIDEO_RGB24 && r->video_width == 160U &&
                r->video_height == 102U && r->video_stride_bytes == 480U &&
                r->video_extent_bytes == 48960U,
            "result video layout");
      CHECK(r->audio_encoding == LF_AUDIO_S16_NATIVE &&
                r->audio_layout == LF_AUDIO_INTERLEAVED &&
                r->audio_rate_numerator == 48000U &&
                r->audio_rate_denominator == 1U && r->audio_channels == 1U,
            "result audio layout");
    }
  }
  CHECK(shorter + longer == 600U, "every frame is 799 or 800 samples");
  CHECK(shorter > 0U && longer > 0U, "both frame lengths occur");
  ballercade_destroy(machine);
  destroy_instance(instance);
}

/* ---- Media and snapshots ------------------------------------------------ */

static void check_malformed_media_calls(lf_instance *instance) {
  static uint8_t buffer[16];
  lf_media_info info = {.struct_size = sizeof(info)};
  size_t required = 0U;
  CHECK(lf_copy_media(instance, NULL, sizeof(buffer), &info) ==
            LF_INVALID_ARGUMENT,
        "copy without a destination");
  CHECK(lf_copy_media(instance, buffer, sizeof(buffer), NULL) ==
            LF_INVALID_ARGUMENT,
        "copy without a record");
  info.struct_size = sizeof(info) - 1U;
  CHECK(lf_copy_media(instance, buffer, sizeof(buffer), &info) ==
            LF_INVALID_ARGUMENT,
        "copy with a record of the wrong size");
  CHECK(lf_import_media(instance, NULL, buffer, sizeof(buffer)) ==
            LF_INVALID_ARGUMENT,
        "import without an identity");
  CHECK(lf_import_media(instance, "", buffer, sizeof(buffer)) ==
            LF_INVALID_ARGUMENT,
        "import with an empty identity");
  CHECK(lf_import_media(instance, "save", NULL, sizeof(buffer)) ==
            LF_INVALID_ARGUMENT,
        "import without a source");
  CHECK(lf_import_media(instance, "save", buffer, 0U) == LF_INVALID_ARGUMENT,
        "import of nothing");
  CHECK(lf_get_snapshot_size(instance, NULL) == LF_INVALID_ARGUMENT,
        "snapshot size without a destination");
  CHECK(lf_capture_snapshot(instance, NULL, sizeof(buffer)) ==
            LF_INVALID_ARGUMENT,
        "capture without a destination");
  CHECK(lf_restore_snapshot(instance, NULL, sizeof(buffer)) ==
            LF_INVALID_ARGUMENT,
        "restore without a source");
  CHECK(lf_restore_snapshot(instance, buffer, 0U) == LF_INVALID_ARGUMENT,
        "restore of nothing");
  CHECK(required == 0U, "nothing reported a size");
}

/* Every well-formed call, which only a loaded instance can accept. */
static void check_media_calls(lf_instance *instance, lf_status other,
                              lf_status empty_capture) {
  static uint8_t buffer[16];
  lf_media_info info = {.struct_size = sizeof(info)};
  size_t required = 0U;
  memset(buffer, SENTINEL, sizeof(buffer));
  CHECK(lf_copy_media(instance, buffer, sizeof(buffer), &info) == other,
        "media copy");
  CHECK(lf_copy_media(instance, buffer, 0U, &info) == other,
        "media copy with no room");
  CHECK(lf_import_media(instance, "save", buffer, sizeof(buffer)) == other,
        "media import");
  CHECK(lf_get_snapshot_size(instance, &required) == other, "snapshot size");
  CHECK(lf_capture_snapshot(instance, buffer, 0U) == empty_capture,
        "snapshot capture with no room");
  CHECK(lf_capture_snapshot(instance, buffer, sizeof(buffer)) == other,
        "snapshot capture");
  CHECK(lf_restore_snapshot(instance, buffer, sizeof(buffer)) == other,
        "snapshot restore");
  CHECK(untouched(buffer, sizeof(buffer)), "a destination was written");
}

static void test_media_and_snapshots(void) {
  lf_instance *unloaded = create_instance();
  lf_instance *loaded = create_loaded(CART_2K);

  case_name = "media without an instance";
  check_media_calls(NULL, LF_INVALID_ARGUMENT, LF_INVALID_ARGUMENT);
  check_malformed_media_calls(NULL);
  case_name = "media before a load";
  check_media_calls(unloaded, LF_INVALID_ARGUMENT, LF_INVALID_ARGUMENT);
  check_malformed_media_calls(unloaded);
  case_name = "media on loaded content";
  check_media_calls(loaded, LF_UNSUPPORTED, LF_BUFFER_TOO_SMALL);
  check_malformed_media_calls(loaded);

  destroy_instance(loaded);
  destroy_instance(unloaded);
}

int main(void) {
  test_profile();
  test_capabilities();
  test_lifetime_and_allocation();
  test_accepted_content();
  test_refused_content();
  test_refused_loads_keep_the_session();
  test_input();
  test_knob();
  test_rejected_advances();
  test_cadence_and_results();
  test_media_and_snapshots();
  (void)printf("web adapter: %u checks, %u failed\n", checks, failures);
  return failures == 0U ? 0 : 1;
}
