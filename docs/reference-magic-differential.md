# Magic graphics reference comparison

Eight generated cartridges exercised all 128 combinations of shift amount,
rotate, expand, flop and the two blend flags. Each case uses asymmetric input,
prefills destinations and checks the results of two successive collision reads.
The sequence exercises all eight rotate phases, wraps into a new group, and
rewrites the Magic control register partway through a group. The harness used
generated firmware and joined both engines at the cartridge's completion
marker. The candidate and the pinned MAME matched byte for byte on the final
corpus. [Reference tools and pin](../tools/reference/README.md)

| Evidence | Classification | Outcome |
| --- | --- | --- |
| The generated cases with rotate clear matched before and after the change. | Equal | All stored screen bytes, palette bytes and guest collision reads agreed. |
| Before the change, the rotate cases differed at destinations and collision samples affected by the deferred transform. | Deliberate divergence | The candidate now collects four rows, emits four clockwise-rotated rows and restarts on a control write. The generated comparisons agree after the change. |
| The documented clockwise vector moves a single colored pixel from the upper-left to the upper-right. | Reference agreement | MAME produced that result and preserved the prefilled destinations during collection. |
| Two local cartridge starts provided ten sparse screen and palette checkpoints. Three agreed and seven had screen differences. All ten palettes agreed. | Timing and startup state unresolved | Boot-relative ordinals can sample different guest states. The captures do not isolate a candidate Magic defect. No machine change was based on these differences. |

Neither engine saw a title startup write with the rotate bit set during the
bounded captures. Across the sampled frames, traces recorded either
untransformed Magic writes or no Magic writes. These startup checks did not
exercise shift, flop or rotate at the compared points.

Rotate is MAME-matched and hardware-unverified. The Bally manual restricts
rotate to commercial mode. The generated comparison confirms the behavior of
the pinned home driver. It leaves physical hardware behavior, audio and
interrupt timing outside the claim.
[Bally System Description, pp. 98–99](https://ballyalley.com/ml/ml_docs/Bally_System_Description-Searchable.pdf#page=18)
