# LibFuturo contract v2 proposal

Status: proposal for upstream review. This document is the design of record for
the additive API revision 2 contract. It changes no code by itself; the
Ballercade provider implements it behind its existing provider option and
proves the v1 promise with a v1-sized caller.

The proposal is written against the pinned LibFuturo v0.4.0 source tree,
commit `3fa087b6faada31427d9fd0e1e80ccf378391a80`. The v0.4.0 public header is
unchanged from v0.1.0, so every type named here is the type a v1 consumer
already compiles against.

## Motivation and scope

API revision 1 has three gaps that block a real native host:

- **Input topology.** `lf_input.buttons` is one flat 32-bit mask. A host cannot
  describe per-port digital masks, absolute axis values or a keypad-style
  bitmap, and the SDK cannot report what a profile accepts.
- **Content shape.** `lf_load_request` carries one borrowed span. A host that
  owns separate firmware and cartridge images must serialize them into an
  adapter-owned envelope, and the profile cannot declare accepted extents.
- **Guest time.** `lf_run_result` already has `core_ticks_valid`,
  `cumulative_core_ticks` and `core_tick_time_unit`, but there is no generic
  guest-tick unit, so providers leave those fields invalid.

Revision 2 closes those gaps additively. It appends to the two input structs,
adds three new output structs behind three new queries, adds one time unit and
three capability values, and leaves every existing output struct at its v0.4.0
size. Every existing provider's `lf_input` and `lf_load_request` dispatch check
changes only to accept the v1 prefix; no provider reads an appended field.

Out of scope: a stable binary ABI beyond an exact-version static archive, a
dynamic provider or plugin loader, and a second content envelope.

## Compatibility promise for API revision 1

A caller compiled against the v0.4.0 header keeps working unchanged:

1. **Prefix reads.** Providers read only the fields the caller's `struct_size`
   covers, using `struct_size >= offsetof(field) + sizeof(field)`. The v1
   prefix of every struct keeps its v0.4.0 offset.
2. **Appended fields are gated.** A provider reads an appended field only when
   `struct_size` covers it. A 16-byte `lf_input` and a 32-byte
   `lf_load_request` are valid inputs and select v1 behavior. Every provider's
   dispatch check accepts the v1 prefix (`struct_size >= LF_INPUT_V1_SIZE` and
   `struct_size >= LF_LOAD_REQUEST_V1_SIZE`), so a v1-sized caller works on
   every profile, not only profiles that opt in to revision 2.
3. **Writers never write beyond the caller's size.** A provider that writes an
   output struct copies at most `min(out->struct_size, sizeof(local))` bytes
   from a local. It never assigns a whole struct into a caller buffer that may
   be smaller.
4. **The v1 envelope stays byte-identical.** The Ballercade `BCF1` load
   envelope keeps its 20-byte header, both little-endian 8192 lengths and its
   16,404-byte total. Every refusal case stays a refusal.
5. **The v1 profile values are unchanged.** `ballercade-astrocade-home-v1`
   keeps `api_revision=1`, `behavior_revision=5`, `max_guest_units=8`, a flat
   two-bit input mask, `LF_TIME_FRAME`, and invalid core ticks.

The three new queries are the only new entry points. A v1 caller never calls
them, and their absence from an older header is a compile-time break for a v2
consumer, not a runtime one.

## SDK header additions

This section is the complete, console-neutral SDK contract. It contains no
console-specific field names; device ids, slot ids and tick ids are profile
data, documented in the reference-profile section below.

### Appended enumerators

Append to the existing `lf_time_unit` enum; the existing values 1 to 3 do not
change:

```c
typedef enum lf_time_unit {
  LF_TIME_SYNTHETIC_STEP = 1,
  LF_TIME_FRAME = 2,
  LF_TIME_NES_HALF_MASTER_TICK = 3,
  LF_TIME_GUEST_TICK = 4
} lf_time_unit;
```

Append to the existing `lf_capability` enum; the existing values 1 to 8 do not
change:

```c
typedef enum lf_capability {
  /* values 1 to 8 unchanged */
  LF_CAP_DEVICE_INPUT = 9,
  LF_CAP_MEDIA_SLOTS = 10,
  LF_CAP_GUEST_TICKS = 11
} lf_capability;
```

### Input devices

```c
typedef enum lf_input_device_kind {
  LF_INPUT_DEVICE_DIGITAL_MASK = 1, /* value_count words; each word is one
                                       logical port's digital bitmask */
  LF_INPUT_DEVICE_ABSOLUTE = 2,     /* value_count channels, each 0..value_max */
  LF_INPUT_DEVICE_BITMAP = 3        /* value_count words; the low value_max
                                       bits are meaningful */
} lf_input_device_kind;

typedef struct lf_input_device {
  size_t struct_size;
  uint32_t device_id;       /* nonzero, stable within the profile */
  lf_input_device_kind kind;
  uint32_t value_count;     /* words or channels the host supplies */
  uint32_t value_max;       /* ABSOLUTE: inclusive max; masks: meaningful bits */
  uint32_t neutral;         /* value for "no input"; 0 for masks */
} lf_input_device;

typedef struct lf_input_value {
  size_t struct_size;
  uint32_t device_id;
  uint32_t value_count;     /* must equal the topology value_count */
  const uint32_t *values;   /* borrowed for this call; provider copies */
} lf_input_value;
```

`lf_input` grows by an appended tail. The v1 prefix is bytes 0 to 15:

```c
typedef struct lf_input {
  size_t struct_size;
  uint32_t buttons;
  /* API revision 2 tail; read only when struct_size covers it. */
  size_t value_count;
  const lf_input_value *values;
} lf_input;
```

The topology query returns one `lf_input_device` per accepted device. The host
supplies one `lf_input_value` per device it drives. A provider validates every
value before committing any of them, so a rejected call changes no input state.
A valid call replaces the whole pending device state: a device omitted from
`values`, and every device when `value_count == 0`, is reset to its topology
`neutral` value. A host that drives one device per call must therefore include
the other devices' current values in each call.

### Media slots

```c
typedef struct lf_media_slot {
  size_t struct_size;
  const char *slot_id;      /* profile-defined stable id */
  const void *data;         /* borrowed for this call; provider copies */
  size_t size_bytes;
} lf_media_slot;

typedef struct lf_media_slot_info {
  size_t struct_size;
  const char *slot_id;
  uint32_t required;        /* 1 = required for a successful load */
  uint32_t copy_on_load;    /* 1 = provider copies before returning */
  size_t extent_count;      /* number of accepted exact extents */
  const size_t *extents;    /* provider-owned; valid until library unload */
} lf_media_slot_info;
```

`lf_load_request` grows by an appended tail. The v1 prefix is bytes 0 to 31:

```c
typedef struct lf_load_request {
  size_t struct_size;
  const void *content_data;
  size_t content_size_bytes;
  const char *configuration_id;
  /* API revision 2 tail; read only when struct_size covers it. */
  size_t slot_count;
  const lf_media_slot *slots;
} lf_load_request;
```

A typed load carries exactly one entry per declared slot. The typed path and
the single-span path are mutually exclusive: a request with a non-NULL
`content_data` or a nonzero `content_size_bytes` plus a nonzero `slot_count` is
`LF_INVALID_ARGUMENT`.

### Time information

```c
typedef struct lf_time_info {
  size_t struct_size;
  lf_time_unit work_unit;              /* work reported per positive call */
  lf_time_unit core_tick_unit;         /* LF_TIME_GUEST_TICK, or 0 for none */
  const char *core_tick_id;            /* profile-defined, stable */
  uint32_t core_tick_rate_numerator;   /* ticks per second numerator */
  uint32_t core_tick_rate_denominator; /* ticks per second denominator */
} lf_time_info;
```

When `core_tick_unit` is `LF_TIME_GUEST_TICK`, a provider sets
`core_ticks_valid=1`, `core_tick_time_unit=LF_TIME_GUEST_TICK` and
`cumulative_core_ticks` in every successful `lf_run_result`. The rate is the
exact rational rate of the profile's guest clock; `core_tick_id` names the
counter so a host can compare it with a trace.

### Query declarations

```c
lf_status lf_get_input_devices(const char *profile_id,
                               const char *configuration_id,
                               lf_input_device *devices,
                               size_t capacity,
                               size_t *required);
lf_status lf_get_media_slots(const char *profile_id,
                             const char *configuration_id,
                             lf_media_slot_info *slots,
                             size_t capacity,
                             size_t *required);
lf_status lf_get_time_info(const char *profile_id,
                           const char *configuration_id,
                           lf_time_info *out);
```

`lf_get_input_devices` and `lf_get_media_slots` share one counting rule. A call
with `capacity == 0` is a count query: it writes `*required` and nothing else.
A nonzero capacity smaller than the count is `LF_BUFFER_TOO_SMALL` with
`*required` set and no element written. A sufficient capacity fills the array
and sets `*required`. Each element's `struct_size` is set by the caller; the
library writes at most `min(element.struct_size, sizeof(element_type))` bytes
per element and rejects an element below the minimum size.

`lf_get_time_info` fills one caller-provided `lf_time_info`. The private
descriptor table gains three callbacks (`input_devices`, `media_slots`,
`time_info`); a NULL callback returns `LF_UNSUPPORTED`. That is a private
change in the dispatch source, not a public ABI change.

## Verified sizes and offsets

Measured by compiling a probe against the v0.4.0 header plus these additions on
LP64 (macOS arm64, Apple clang, C17). These sizes are part of the contract.

| Struct | `sizeof` | Key offsets |
| --- | ---: | --- |
| `lf_input_device` | 32 | `struct_size` 0, `device_id` 8, `kind` 12, `value_count` 16, `value_max` 20, `neutral` 24 |
| `lf_input_value` | 24 | `struct_size` 0, `device_id` 8, `value_count` 12, `values` 16 |
| `lf_media_slot` | 32 | `struct_size` 0, `slot_id` 8, `data` 16, `size_bytes` 24 |
| `lf_media_slot_info` | 40 | `struct_size` 0, `slot_id` 8, `required` 16, `copy_on_load` 20, `extent_count` 24, `extents` 32 |
| `lf_time_info` | 32 | `struct_size` 0, `work_unit` 8, `core_tick_unit` 12, `core_tick_id` 16, numerator 24, denominator 28 |
| `lf_input` (v2) | 32 | `struct_size` 0, `buttons` 8, `value_count` 16, `values` 24 |
| `lf_load_request` (v2) | 48 | `struct_size` 0, `content_data` 8, `content_size_bytes` 16, `configuration_id` 24, `slot_count` 32, `slots` 40 |

The v1 prefixes are named once and asserted at compile time:

```c
enum {
  LF_INPUT_V1_SIZE = 16,
  LF_LOAD_REQUEST_V1_SIZE = 32
};
```

These structs keep their v0.4.0 size and their exact `struct_size != sizeof`
dispatcher checks:

| Struct | `sizeof` |
| --- | ---: |
| `lf_profile` | 152 |
| `lf_run_result` | 128 |
| `lf_load_result` | 32 |
| `lf_media_info` | 32 |
| `lf_create_options` | 32 |
| `lf_run_request` | 56 |

Because no output struct grows, every existing provider's full-struct writer
stays correct and no cross-provider writer audit is needed.

## Status matrix

No new `lf_status` enumerator is proposed. The six existing values cover every
new condition, and adding one would force every v1 consumer's switch to grow
without adding expressiveness.

`lf_get_input_devices` and `lf_get_media_slots`:

| Condition | Status | Postcondition |
| --- | --- | --- |
| `required == NULL` | `LF_INVALID_ARGUMENT` | no writes |
| Unknown profile | `LF_INVALID_ARGUMENT` | `*required = 0` |
| Known profile, unknown configuration | `LF_UNSUPPORTED` | `*required = 0` |
| Profile does not support this topology | `LF_UNSUPPORTED` | `*required = 0` |
| `capacity > 0 && out == NULL` | `LF_INVALID_ARGUMENT` | no element writes; `*required = 0` |
| `capacity == 0` | `LF_OK` | `*required` = count |
| `capacity < *required` | `LF_BUFFER_TOO_SMALL` | `*required` set, no element writes |
| `capacity >= *required` | `LF_OK` | fill, `*required` set |
| Element `struct_size` below the minimum | `LF_INVALID_ARGUMENT` | no element writes |

`lf_get_time_info`:

| Condition | Status | Postcondition |
| --- | --- | --- |
| `out == NULL` or `out->struct_size < sizeof(lf_time_info)` | `LF_INVALID_ARGUMENT` | no writes |
| Unknown profile | `LF_INVALID_ARGUMENT` | no writes |
| Known profile, unknown configuration | `LF_UNSUPPORTED` | no writes |
| Profile without a guest tick | `LF_UNSUPPORTED` | no writes |
| Profile with a guest tick | `LF_OK` | fills work unit, core tick unit/id/rate |

`lf_set_input` with the v2 tail present:

| Condition | Status |
| --- | --- |
| `struct_size < LF_INPUT_V1_SIZE` | `LF_INVALID_ARGUMENT` |
| A legacy button bit outside the profile mask | `LF_INVALID_ARGUMENT` |
| Tail present but `value_count > 0 && values == NULL` | `LF_INVALID_ARGUMENT` |
| Unknown or duplicate device id; `value_count` mismatch | `LF_INVALID_ARGUMENT` |
| Absolute value above `value_max`; mask bit above `value_max` | `LF_INVALID_ARGUMENT` |
| Valid | `LF_OK`; copies values; no advance |

`lf_load` on the typed path:

| Condition | Status |
| --- | --- |
| Mixed single span and slots | `LF_INVALID_ARGUMENT` |
| `slot_count > 0 && slots == NULL`, or `slot_count == 0 && slots != NULL` | `LF_INVALID_ARGUMENT` |
| Unknown or duplicate slot id, NULL data, zero size | `LF_INVALID_ARGUMENT` |
| Known slot with an extent the profile does not accept | `LF_UNSUPPORTED` |
| Missing required slot | `LF_INVALID_ARGUMENT` |
| Valid | `LF_OK`; provider copies; `content_size_bytes` = sum of extents |

## Versioning rule

- API revision 1 is the v0.4.0 contract. Its profile keeps
  `api_revision=1` and `behavior_revision=5`.
- API revision 2 is this contract. Its profile declares `api_revision=2` and
  `behavior_revision=6`, and is selected by its own profile id.
- The revision is carried by the profile, not by a header macro. There is no
  `LF_API_VERSION` macro today and none is added.
- An appended field is readable only through the caller's `struct_size`; a new
  enum value is appended, never inserted.
- No new `lf_status` enumerator.

## Reference profile data: Ballercade

This section is profile data, not SDK header content. The SDK contract above
stays console-neutral; the names here belong to the Ballercade profile only.

The v2 profile id is `ballercade-astrocade-home-v2`. The v1 profile id
`ballercade-astrocade-home-v1` keeps its exact v1 behavior.

| Field | v1 profile | v2 profile |
| --- | --- | --- |
| `profile_id` | `ballercade-astrocade-home-v1` | `ballercade-astrocade-home-v2` |
| `api_revision` | 1 | 2 |
| `behavior_revision` | 5 | 6 |
| `input_mask` | 3 | 3 (legacy bits 0-1 remain valid) |
| `max_work_units` | 1 | 1 |
| `max_guest_units` | 8 | `UINT32_MAX` |
| `time_unit` | `LF_TIME_FRAME` | `LF_TIME_FRAME` |
| Frame rate | 14318181/238420 | 14318181/238420 |
| Core tick | invalid (`core_ticks_valid=0`) | `LF_TIME_GUEST_TICK`, 14318181/8 |
| Devices | `LF_UNSUPPORTED` | ids 1, 2 and 3 (below) |
| Media slots | `LF_UNSUPPORTED` | ids `firmware` and `cart` (below) |
| Load path | single-span envelope only | single-span envelope (legacy) and typed slots |

Device ids for v2:

| Device id | Kind | `value_count` | `value_max` | `neutral` |
| ---: | --- | ---: | ---: | ---: |
| 1 | `LF_INPUT_DEVICE_DIGITAL_MASK` | 4 | 5 | 0 |
| 2 | `LF_INPUT_DEVICE_ABSOLUTE` | 4 | 255 | 128 |
| 3 | `LF_INPUT_DEVICE_BITMAP` | 1 | 24 | 0 |

Device id 1 words map one-to-one to the machine's four digital ports with the
existing five-bit order. Device id 2 values are the four absolute axis values.
Device id 3's low 24 bits are the keypad bitmap, whose bit `b` addresses port
`0x14 + b/6`, bit `b%6`.

Media slots for v2:

| Slot id | Required | `copy_on_load` | Accepted extents |
| --- | ---: | ---: | --- |
| `firmware` | 1 | 1 | 8192 |
| `cart` | 1 | 1 | 2048, 4096, 8192 |

The guest tick id is `z80-tstate`; its rate is the machine's exact CPU clock,
14318181/8 ticks per second. The v2 profile removes the eight-frame cumulative
cap while `max_work_units` stays 1, so per-call work remains one frame. The v1
profile keeps its eight-frame behavior.

## Report delta at the v0.4.0 pin

Re-pinning the SDK changes two lines of the provider report: `source_commit`
names the new commit and `build_id` is produced by the new SDK build. The frame
bytes, statuses, canonical trace and `behavior_revision` line do not change.
A report comparison across two pins must therefore exclude those two identity
lines; a comparison within one pin stays byte-identical.

## Upstream adoption path

1. Review this document for the exact ABI, the status matrix and the v1
   promise.
2. Append the header section to `include/libfuturo/libfuturo.h` and add the
   three query callbacks to the private descriptor table.
3. Add one descriptor row per profile id. No existing row changes.
4. Land the v1-sized-caller proof: a 16-byte input, a 32-byte load request and
   a 152-byte profile compiled against the new header, with canaries around
   each object and a byte-identical v1 envelope.
5. Land the v2 consumer: device kinds, typed slots with 2, 4 and 8 KiB carts,
   the topology and time queries, guest ticks, and every refusal in the status
   matrix.

Until upstream accepts the contract, the packaged Ballercade overlay is the
consumer contract; the proposal does not depend on acceptance to ship.
