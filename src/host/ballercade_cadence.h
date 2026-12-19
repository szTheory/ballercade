#ifndef BALLERCADE_CADENCE_H
#define BALLERCADE_CADENCE_H

#include "ballercade.h"

#include <stddef.h>
#include <stdint.h>

/* Audio-capacity cadence for the Ballercade provider. Kept in a header so the
   arithmetic that runs at every advance can also be exercised at its frame
   boundary by a focused unit test without exporting provider symbols. */

enum { LF_BALLERCADE_SAMPLE_RATE_NUMERATOR = 384000U };

/* The provider's frame interval in guest CPU ticks. */
static inline uint64_t lf_ballercade_frame_ticks(uint64_t frames) {
  return (frames * UINT64_C(59605) + 1U) / 2U;
}

/* Audio samples produced by frame `frame`. The direct cumulative formula
   (ticks * 384000 / 14318181) overflows uint64 before the v2 UINT32_MAX frame
   budget ends, so scale only each tick count's remainder modulo the CPU clock:
   for T = q * D + r, floor((T + d) * N / D) - floor(T * N / D) equals
   floor((r + d) * N / D) - floor(r * N / D), and r + d is bounded by the
   clock plus one frame interval. */
static inline size_t lf_ballercade_frame_audio_samples(uint64_t frame) {
  const uint64_t ticks_before = lf_ballercade_frame_ticks(frame);
  const uint64_t ticks_after = lf_ballercade_frame_ticks(frame + 1U);
  const uint64_t remainder_before =
      ticks_before % (uint64_t)BALLERCADE_CPU_CLOCK_NUMERATOR;
  const uint64_t remainder_after =
      remainder_before + (ticks_after - ticks_before);
  const uint64_t samples_before =
      (remainder_before * LF_BALLERCADE_SAMPLE_RATE_NUMERATOR) /
      BALLERCADE_CPU_CLOCK_NUMERATOR;
  const uint64_t samples_after =
      (remainder_after * LF_BALLERCADE_SAMPLE_RATE_NUMERATOR) /
      BALLERCADE_CPU_CLOCK_NUMERATOR;
  return (size_t)(samples_after - samples_before);
}

_Static_assert((UINT64_C(1) * BALLERCADE_CPU_CLOCK_NUMERATOR +
                UINT64_C(59605)) *
                       (uint64_t)LF_BALLERCADE_SAMPLE_RATE_NUMERATOR <=
                   UINT64_MAX,
               "cadence remainder arithmetic must fit uint64");

#endif
