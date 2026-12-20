# Reference oracle spike

This note records a smoke spike of the local reference oracle. It is not a
claim record.

Oracle: MAME at commit bb68346ee05ff4a68122459a8704ed89fff862b0

Superseded note: this spike was first recorded at MAME commit
148ff819fe7d13dde7a208f65566f4e747b5f3c5. That pin is retained only as the
negative control; it never delivers a programmed interrupt vector.

| N | result | what was observed | fallback |
|---|--------|-------------------|----------|
| 1 | pass | the pinned build links with only the Astrocade driver and runs | none needed |
| 2 | pass | with video off the per-frame notifier still fires and startup continues | none needed |
| 3 | pass | Lua taps see program and port writes, and Lua-driven writes go through the Magic handler | none needed |
| 4 | pass | the screen RAM share and screen tags are reachable and 4096 bytes long | none needed |
| 5 | pass | the done marker is first seen on a known frame; the boot offset is one frame | none needed |

Firmware: generated

A public checkout can regenerate this firmware, so the run is reproducible
without owner files.

Decision: GO

Liveness: demonstrated

A candidate with one deliberately wrong Magic rule (exclusive-or replaced by
or), built outside the repository, was rejected by the comparison, which
reported the first differing screen address (0x4000, candidate 0xc8,
reference 0x48, matching the hand derivation). An unmodified control was not
rejected, and the liveness command exits 7 for it.

In the single run of the polled graphics cart, the candidate and the reference
were equal (one record, aligned on the done marker). This is an observation
from one run and input to Phase 12, not a claim. Capture validity and
agreement with the hand derivation were judged separately, and any recorded
disagreement is a Phase 12 finding; none was recorded.

Interrupt finding: the pinned MAME home driver delivers the interrupt vector a cart programs through register 0x0D via the Z80 IRQ acknowledge callback, so interrupt-driven carts can be compared at this pin. The superseded pin does not deliver that vector, so an interrupt cart run against it yields no alignment.

Unclaimed: audio, retail interrupt timing, hardware, owner titles, and any
difference found.
