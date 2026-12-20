# Reference evidence records

A claim record binds a reference-comparison result to the exact generated
program, candidate bytes, machine source and reference registry row. The Magic
corpus record covers one cartridge from the eight-cartridge run. Port `0x08`
equality refers to the guest's stored reads at the completion marker. The MAME
snapshot's pending field is derived after those reads. Hosted Deck packaging has
its own manifest and staged checksums. [Magic graphics comparison](../reference-magic-differential.md)

Validate a record with `python3 -I tools/reference/check-claim.py [--repo DIR] [--candidate FILE] [--program FILE] [--artifacts DIR] RECORD`.
Write a record from real artifacts with `python3 -I tools/reference/write-claim.py`
(run it with `--help` for the flags); it refuses to write a record the validator
rejects.

## Record format

A record is a plain text file of exactly 15 lines. Each line is `key=value` and
ends in a single line feed. There are no blank lines and no carriage returns,
and the text is ASCII only. The keys appear in this order:

| Key | Value |
|---|---|
| format | `ballercade-claim-2` |
| claim_kind | `magic-corpus` or `interrupt-comparison` |
| source_sha | 40 lowercase hex digits |
| source_state | `clean` |
| candidate_kind | `native-build` or `libretro-core` |
| candidate_sha256 | 64 lowercase hex digits |
| reference_name | 1 to 32 letters, digits, dot, underscore or hyphen |
| reference_commit | 40 lowercase hex digits |
| program | `graphics-cart`, or `generated-` followed by lowercase letters, digits, hyphen, underscore, starting with a letter or digit; up to 64 characters; no dots |
| program_sha256 | 64 lowercase hex digits |
| frames | positive decimal integer, no leading zero, up to 6 digits |
| alignment | `frame`, or `marker:` followed by `0x` and four lowercase hex digits |
| result | `equal` |
| scope | the fixed sentence for the record's `claim_kind` |
| exclusions | the fixed list below |

The two fixed scope sentences and the exclusions line, byte for byte. A record
carries exactly one scope line, selected by its `claim_kind`:

```
scope=Reference-verified only: screen RAM, palette and port 0x08 value equal the pinned reference at the compared points of the named generated program.
scope=Reference-verified only: the interrupt counter at screen address 0x4003 and the screen RAM and palette equal the pinned reference at the compared points of the shared graphics cart.
exclusions=audio,retail-interrupt-timing,hardware
```

`magic-corpus` uses the first sentence and names a generated program.
`interrupt-comparison` uses the second and names the shared `graphics-cart`.

Only a result of `equal` is a claim. Differences and no-alignment results belong
in the phase ledger, not in a record.

The file name is `<program>-<first 7 characters of source_sha>.claim`, and it
must match the record's own program and source_sha.

The program rule is an allow-list, not a deny-list: only a generated program
(`generated-...`) or the shared synthetic cart (`graphics-cart`) can be named.
A retail title cannot be recognised by pattern, so it is refused by shape. The
public-tree guard applies the same allow-list to record file names.

## Reference registry

Reference identity comes from `tools/reference/references.tsv`, a
tab-separated table with the header `name`, `commit`, `delivers`, `limits`.
A record's `reference_name` must match a row exactly, and `reference_commit`
must equal that row's commit; an undeclared name or a mismatched commit is
refused. The registry and `data/mame/PIN.txt` are the only places a reference
commit is stated.

- `mame-bb68346` is the current pin. It delivers a programmed interrupt vector
  through the Z80 IRQ acknowledge callback, scanline and lightpen interrupts,
  and the shipped CC0 software list. Its limits: no retail interrupt timing, no
  audio comparison and no hardware verification.
- `mame-148ff81` is the superseded pin. It delivers the shipped CC0 software
  list and straight-line (polled) comparisons, but it never delivers a
  programmed interrupt vector, so interrupt-driven carts cannot align against
  it. It also has no audio comparison.

## Digests and what they prove

Both digests are verified against artifacts; a well-shaped hex value alone is
not accepted.

- `program_sha256` names the generated program. The public gate regenerates the
  program and verifies the committed digest against it, refusing a mismatch. A
  committed record therefore proves its program digest.
- `candidate_sha256` names a local build that is not shipped. The writer
  verifies it when the record is created, and the validator verifies it
  whenever a candidate artifact is supplied (`--candidate`, or the `candidate`
  file in an `--artifacts` directory). A committed record cannot re-verify that
  digest without the artifact.

## Wording rule

A record, or any text quoting it, says reference-verified, never
hardware-verified, and may not drop the exclusions. The validator refuses any
record containing hardware-verified or hardware verified in any letter case.

## Validity rule

A record is valid only for the clean source head it names. source_sha is the
last commit that changed `src/machine/` or `include/` when the claim was made;
a record cannot cite the commit that contains it. With `--repo` the validator
runs four checks, in order:

1. source_sha is a commit in the repository.
2. source_sha is HEAD or an ancestor of HEAD.
3. The contents of `src/machine` and `include` are identical between source_sha
   and the working tree, so a committed, staged or unstaged edit makes the
   record stale.
4. No untracked files exist under those two paths, or the record is stale.

Content decides, not history: a machine change that is later reverted leaves
the record valid again. Changes to documents, tests and tools do not make a
record stale, because the record names the program by program_sha256 and the
claim is about the machine sources. The maintainer re-runs the validator with
`--repo` immediately before quoting a record.

## What never appears in a record

Raw dumps, logs, firmware, titles and local paths never appear in a record.
`tools/check-public-tree.sh` refuses a record or file name here that holds a
slash, backslash, tilde, a reserved private directory name, a ROM-style
extension, a parenthesized year, or a parenthesized region, prototype,
revision or comma-separated tag. These patterns are a second line behind the
program allow-list above and cannot be exhaustive. Only this README
and `.claim` files may be committed in this directory.
