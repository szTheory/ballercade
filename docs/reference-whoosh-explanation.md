# Music Maker startup whoosh: explanation and falsifiable bar

This note explains the measured difference between the candidate's Music Maker
startup whoosh and the reference whoosh. It is an explanation, not a claim
record, and it does not assert agreement between the two.

Evidence identifier: the Music Maker startup whoosh comparison of 2026-12-18.
That comparison measured one 4.995458 s cold-boot clip on both sides,
239782 samples at 48 kHz mono, ending before the first key.

## Observation

The candidate whoosh is present at the reference level, but it is not a close
waveform or envelope match. These are candidate/reference values over that
clip:

| Measurement | Value |
| --- | --- |
| Full-clip spectrum correlation, 40-2000 Hz | 0.7696 |
| Aligned 5 ms envelope correlation | 0.6198 |
| Raw waveform correlation | 0.1622 |
| 700-1500 Hz band energy ratio | 1.3192 |

The 40-120 Hz band carries 0.8257 of the reference energy and the 700-1500 Hz
band carries 1.3192, so the 700-1500 Hz band has 32% more energy than the
reference while the overall level stays within 0.91-1.12 per segment. The
detailed spectrum diverges most at 1.0 s, 3.0 s and 4.2-4.8 s.

Onset timing is a separate difference from the envelope and spectrum. In the
first 0.2 s the best envelope correlation is 0.665 at +21 ms but only 0.095 at
zero lag, and the 20 ms RMS ratio swings from about 0.13 to 3.4 between 0.06 s
and 0.18 s. Across the clip the envelope is anti-correlated at zero lag in 21 of
24 segments, so the amplitude-modulation pattern is out of phase as well as
shifted; after a local +/-100 ms search the best envelope correlation reaches
only 0.22-0.67. The onset gap and the envelope and spectrum gaps are therefore
read separately below.

## Cause of the 700-1500 Hz excess

The cause that survives the sound-register evidence is the output path, not the
register stream. Within the first 300 frames the candidate and the reference
write the same sound registers at a one-frame offset. After that offset, only
two of about 1591 register/value entries differ, both by one count at frame 155
(register 7: 126 against 127, then register 0: 128 against 129); the remaining
early differences are boundary ordering at frame 299. The register stream is
therefore not the source of the spectral excess.

With the register writes equal, the surviving difference is how each side turns
those writes into samples. The candidate averages each output sample: it sums
the sound level over each sample's T-states and divides by the count, a boxcar
average over the downsampling span. MAME filters as it resamples, a filtered
resampling rather than an average. The comparison tool smooths both sides over
the same six-sample span before correlating, because that narrows the difference
on wideband noise; see the smoothing comment in
`tools/reference/compare-audio.py`. A boxcar average and a filtered resampler
have different frequency responses, and a boxcar average passes more energy
just below the band edge, which is consistent with the 700-1500 Hz excess.

## What would disprove this

The output-path explanation is disproved if a noise-only segment with identical
register writes gives a candidate/reference 700-1500 Hz band energy ratio within
0.9 to 1.1. In that case two different output paths would agree on noise, and
the excess would need another cause.

The onset difference has its own falsifier, separate from the envelope and
spectrum: a matched cold boot whose first sound-register write lands within
one frame of the reference. If that holds, the onset gap is not a timing cause.

## Unclaimed

This note does not claim audio accuracy, retail interrupt timing or hardware
behaviour. It explains one measured divergence and states the measurements that
would disprove the explanation. The document does not assert agreement between
the candidate and the reference whoosh, and it is not a whoosh-match claim.
