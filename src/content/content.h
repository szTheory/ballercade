#ifndef BALLERCADE_CONTENT_H
#define BALLERCADE_CONTENT_H

/* Pure host-side content module: cart identity and the generated control
   table. Includes the public contract only; no IO, no allocation, no
   libretro/libfuturo symbols. */

#include "ballercade.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define BALLERCADE_SHA1_BYTES 20
#define BALLERCADE_SHA1_HEX_CHARS 40

typedef struct ballercade_cart_identity {
    uint32_t size;
    uint8_t sha1[BALLERCADE_SHA1_BYTES];
} ballercade_cart_identity;

typedef struct ballercade_control_row {
    uint32_t size;
    const char *sha1_hex;
    const char *shortname;
    const char *description;
    const char *preset_id;
    const char *cloneof;
    const char *provenance;
} ballercade_control_row;

void ballercade_sha1(const uint8_t *data, size_t size,
                     uint8_t digest[BALLERCADE_SHA1_BYTES]);
bool ballercade_identity_compute(ballercade_span cart,
                                 ballercade_cart_identity *out);
void ballercade_identity_hex(const ballercade_cart_identity *identity,
                             char hex[BALLERCADE_SHA1_HEX_CHARS + 1]);
bool ballercade_identity_equal(const ballercade_cart_identity *left,
                               const ballercade_cart_identity *right);
const ballercade_control_row *ballercade_control_lookup(
    const ballercade_cart_identity *identity);
const ballercade_control_row *ballercade_control_find_shortname(
    const char *shortname);
size_t ballercade_control_row_count(void);
const ballercade_control_row *ballercade_control_row_at(size_t index);

#endif
