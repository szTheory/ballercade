# Reference comparison tools

## State dump format

Format name: `ballercade-state-dump-1`. The file name is free.

- The first line is `format=ballercade-state-dump-1`.
- Then one block per frame of exactly five key lines in this fixed order:
  1. `frame=<decimal>`: the number of complete frames when the dump was taken.
  2. `screen=<8192 hex digits>`: the 4096 bytes at CPU addresses 0x4000 to
     0x4FFF; screen byte `i` is the byte at address 0x4000 plus `i`.
  3. `screen_fnv1a64=<16 hex digits>`: FNV-1a 64-bit over those 4096 bytes
     (offset basis 0xcbf29ce484222325, prime 0x100000001b3).
  4. `palette=<16 hex digits>`: palette registers 0 to 7, one byte each.
  5. `port08=<2 hex digits>`: the pending Magic collision flags.
- All hex is lowercase. Every line ends in one LF. Blocks have no terminator
  and there are no blank lines.

The dump is taken between frames from a read-only snapshot. The dump path never
reads port 0x08 as a guest would: the guest's own `IN` of port 0x08 is the only
thing that clears the flags, so a dump never changes what the program sees. A
reference-side writer (Phase 11) must produce this same format.

Raw dumps from owner content belong only in `.local/` and are never committed.
Dumps from the generated carts live in the build tree.

## Runner invocation

    ballercade-run --firmware FILE --cart FILE --frames N [--dump-state FILE]

`N` is 1 to 10000. On success the runner prints one line,
`frames=<N> cumulative_tstates=<T> complete_frames=<N>`, and exits 0.
Exit 1, with a message beginning `ballercade-run:` and no dump file left
behind, for: `--frames` with `--ticks` or `--trace`, `--dump-state` without
`--frames`, `N` outside the range, unavailable inputs, a dump path that cannot
be created or written, or a frame that does not complete.

The existing `--ticks N [--trace]` mode is unchanged.

## Comparator

    python3 -I tools/reference/compare.py [--align frame|marker:0xADDR] [--at N]
        [--max-differences N] CANDIDATE REFERENCE

The first path is the candidate and the second the reference. The comparator is
Python 3 standard library only, never links or runs the machine, and never
writes a claim record (records are written with
`tools/reference/write-claim.py` and checked with
`tools/reference/check-claim.py`). Each dump is parsed strictly, including the
screen digest, so an edited dump with a stale digest is malformed, not a
difference. Exactly one verdict is printed:

    verdict=equal records=3 align=frame
    verdict=difference records=3 align=frame differences_total=1
    difference key=2 field=screen address=0x4123 candidate=0x00 reference=0x5a
    verdict=no-alignment reason=reference lacks key 3

Exit codes: 0 equal, 1 difference, 2 malformed input or usage (message on
stderr beginning `compare:`, no verdict), 3 no-alignment.

Alignment. `frame` (default) pairs records by frame number. `marker:0x4004`
pairs records by the value of that screen byte; 0x4004 is the polled cart's
done marker (value 0xa5), so runs whose frame numbers differ still pair marker
with marker. `marker:0x4003` is the interrupt cart's per-interrupt counter. `--at N` restricts the comparison to the one record keyed N.
Before any byte is compared, a dump with no records, a duplicate key, or a key
present on one side only gives no-alignment. No-alignment is never a pass, and
malformed input is never a pass.

Differences are ordered by key, then screen address, then palette register,
then port 0x08. At most 16 are printed (`--max-differences`); the total is
always printed. Screen addresses are 0x4000 plus the byte offset; palette
addresses are the register index; port08 is 0x08.

The self-test, `tests/test_reference_compare.py` (ctest
`ballercade_reference_compare`), uses fabricated dumps and real runner dumps.
Its expected values come from hand derivation, never from candidate output.

## Sound comparison (local only)

`generate-sound-cart.py` writes a straight-line cart that holds each voice and
modulation mode for about half a second. It needs no interrupt, so the pinned
MAME can run it. Capture both sides and compare:

    python3 -I tools/reference/generate-sound-cart.py DIR/cart.bin
    ballercade-run --firmware astro.bin --cart DIR/cart.bin --frames 450 --dump-audio DIR/candidate.s16
    balcade astrocde -rompath roms -cart DIR/cart.bin -video none -sound none -wavwrite DIR/reference.wav -seconds_to_run 9
    python3 -I tools/reference/compare-audio.py DIR/candidate.s16 DIR/reference.wav

`astro.bin` is the generated firmware, as for the screen comparison. The tool
finds one alignment on the noise segment, averages both captures over six
samples and prints a correlation and a level per segment. Levels are RMS around
the mean, relative to the first tone, so overall gain and DC offset are not
compared. It exits 1 if a correlation is below 0.9 or two levels differ by more
than 0.1; the above-Nyquist tone and the silent segment are judged on level
only. `tests/test_compare_audio.py` checks the comparator itself in CI. CI never
runs MAME.

## Reference oracle (local only)

The reference is MAME, named here by identity only: MAME built at commit
bb68346ee05ff4a68122459a8704ed89fff862b0. A differently built MAME, including
the older Homebrew release, is refused.

`--reference NAME` selects a row in `tools/reference/references.tsv`. The
default is the current pin, `mame-bb68346`. The selected row supplies the
commit the local pin note must match, an undeclared name is refused before any
run, and `run-info.txt` records the selected reference as its `reference=` line.

The one command is `sh tools/run-reference-compare.sh`. In order it: finds the
ignored local reference directory and refuses an unsafe one; checks the pin
(commit, binary digest and version line against a local pin note, before the
binary is ever run); builds the candidate; prepares the firmware; runs the
candidate and dumps its state; runs MAME headless with a capture script that
writes a dump in the format above; and runs the comparator. Without local
configuration it prints SKIPPED and exits 4. The public gate, tests, CMake and
the hosted workflow never call it.

Exit codes: 0 equal, 1 difference, 2 usage or unsafe directory, 3 no-alignment,
4 SKIPPED, 5 REFUSED (not the pinned build), 6 harness error, 7 not live.

Firmware: a generated 8192-byte `astro.bin` built from public inputs is used
first, and the spike ran with it (MAME accepts it with a checksum warning
only). An owner BIOS is only an explicit fallback (`--firmware owner`); results
from owner firmware are local-only and not reproducible from a public checkout.

Isolation: each run gets its own directory under the ignored local directory,
with no config read, explicit config, nvram, snapshot and home directories,
video and sound off, no throttle and a time guard. Inputs, logs and raw dumps
stay local.

Alignment is on the polled cart's done marker, `marker:0x4004` (value 0xa5),
with one block per dump. The recorded boot offset between the two sides is one
frame (MAME frame 0, candidate frame 1). No-alignment is never a pass.

`--cart interrupt` is accepted for every declared reference. The current pin
delivers the interrupt vector a cart programs through register 0x0D via the Z80
IRQ acknowledge callback and aligns on the cart's counter at `marker:0x4003`;
the superseded row runs the same cart and must return the no-alignment result.
An undeclared reference is still refused. The default comparison uses the
polled cart (`--cart polled`).

For the full Magic corpus, generate the carts and their control/address map
into a local directory, then run the oracle for each cart.

    python3 -I tools/reference/generate-magic-corpus.py .local/magic-corpus
    sh tools/run-reference-compare.sh --generated-cart .local/magic-corpus/magic-00.bin

The generated cartridges use the same completion marker at `0x4004` and the
comparator requires its value to be `0xa5` in both dumps. Every differing byte
is reported. The control/address manifest maps each case to the screen bytes
that record the write outputs and the guest's collision reads. Each case
exercises a full eight-write sequence, a new sequence, and a control rewrite
partway through that sequence.
[Magic graphics comparison and divergence record](../../docs/reference-magic-differential.md)

With maintainer authorization, `--firmware owner --owner-cart FILE` captures
bounded neutral-input startup runs using owner firmware. It compares screen
RAM and palette at sparse boot-relative frame ordinals. Same ordinals
can sample different game states when the timing or interrupt models differ.
The MAME capture has no direct observation of pending port `0x08`.
The candidate's `--dump-magic FILE` and the MAME tap record frame-level
counts of port `0x0c` writes, writes setting bit 2, Magic memory writes and
which transforms were active during those writes. Mode bits 0, 1 and 2 in
the trace mean shift, flop and rotate. An owner comparison exits 1 if any
checkpoint differs and 6 if a capture is missing or invalid. Keep owner
inputs, trace counts by frame, snapshots and raw reports local.

Port 0x08: the MAME capture never reads that port. The dump's port field is the
derived constant 00, labeled derived and not observed. The value the program
read is evidenced by its stored copy at 0x4028 in screen RAM, compared as
ordinary screen bytes. The palette field on the MAME side comes from a shadow
of port writes; the spike observed that this works and records the expected
palette registers.

`--mame-script PATH` runs a private capture or probe script instead of the
default one and skips the comparison.

`--prove-live` shows the oracle can fail: it runs the normal comparison, builds
the committed tree with one deliberately wrong Magic rule (exclusive-or
replaced by or) in a scratch directory outside the repository using
`tools/reference/build-wrong-candidate.sh`, compares that candidate, and
requires a new difference (exit 0, `LIVE:` line) or else prints `NOT LIVE` and
exits 7. Setting `BALLERCADE_WRONG_RULE=none` builds an unmodified control that
must exit 7. The helper never edits a tracked file and refuses a scratch
directory inside the repository.

The pin note is self-attested: it is written by whoever built the binary, so
the digest check detects substitution of a different build, not a dishonest
first build. `tools/reference/test-oracle-guards.sh` is a local-only test of
these guards.

Nothing in this section is a claim record. Results are reference-verified at
most, never anything stronger.
