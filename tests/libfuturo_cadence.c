#include "ballercade_cadence.h"

#include <stdint.h>
#include <stdio.h>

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

/* Independent reference: split the tick count before scaling so the product
   never leaves uint64. Mathematically identical to ticks * N / D. */
static uint64_t cumulative_samples(uint64_t ticks) {
  const uint64_t quotient = ticks / (uint64_t)BALLERCADE_CPU_CLOCK_NUMERATOR;
  const uint64_t remainder = ticks % (uint64_t)BALLERCADE_CPU_CLOCK_NUMERATOR;
  return quotient * UINT64_C(384000) +
         (remainder * UINT64_C(384000)) /
             (uint64_t)BALLERCADE_CPU_CLOCK_NUMERATOR;
}

/* The direct formula the provider used before the fix. It is only valid while
   ticks * 384000 fits uint64. */
static uint64_t direct_samples(uint64_t ticks) {
  return (ticks * UINT64_C(384000)) / (uint64_t)BALLERCADE_CPU_CLOCK_NUMERATOR;
}

int main(void) {
  static const uint64_t frames[] = {
      1U,
      2U,
      9U,
      3603U,
      UINT64_C(1000000),
      UINT64_C(1600000000),
      (uint64_t)UINT32_MAX - 1U,
  };
  for (size_t index = 0U; index < sizeof(frames) / sizeof(frames[0]);
       ++index) {
    const uint64_t frame = frames[index];
    const uint64_t ticks_before = lf_ballercade_frame_ticks(frame);
    const uint64_t ticks_after = lf_ballercade_frame_ticks(frame + 1U);
    const size_t expected =
        (size_t)(cumulative_samples(ticks_after) -
                 cumulative_samples(ticks_before));
    const size_t actual = lf_ballercade_frame_audio_samples(frame);
    char description[128];

    (void)snprintf(description, sizeof(description),
                   "frame %llu matches the overflow-safe reference",
                   (unsigned long long)frame);
    check(actual == expected, description);
    (void)snprintf(description, sizeof(description),
                   "frame %llu stays within the audio capacity",
                   (unsigned long long)frame);
    check(actual > 0U && actual <= 800U, description);
    if (frame <= UINT64_C(1000000000)) {
      const size_t direct =
          (size_t)(direct_samples(ticks_after) -
                   direct_samples(ticks_before));
      (void)snprintf(description, sizeof(description),
                     "frame %llu agrees with the direct formula below the "
                     "overflow boundary",
                     (unsigned long long)frame);
      check(actual == direct, description);
    }
  }

  {
    const uint64_t last_frame = (uint64_t)UINT32_MAX - 1U;
    const uint64_t ticks = lf_ballercade_frame_ticks(last_frame);
    check(ticks > UINT64_MAX / UINT64_C(384000),
          "the last supported frame exceeds the direct product boundary");
  }

  (void)printf("1..%zu\n", assertion_count);
  return failed_assertions == 0U ? 0 : 1;
}
