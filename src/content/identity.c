#include "content.h"

#include <string.h>

bool ballercade_identity_compute(ballercade_span cart,
                                 ballercade_cart_identity *out) {
    if (out == NULL) return false;
    if (cart.data == NULL && cart.size != 0) return false;
    if (cart.size > UINT32_MAX) return false;
    out->size = (uint32_t)cart.size;
    ballercade_sha1(cart.data, cart.size, out->sha1);
    return true;
}

void ballercade_identity_hex(const ballercade_cart_identity *identity,
                             char hex[BALLERCADE_SHA1_HEX_CHARS + 1]) {
    static const char digits[] = "0123456789abcdef";
    for (size_t i = 0; i < BALLERCADE_SHA1_BYTES; i++) {
        hex[i * 2u] = digits[identity->sha1[i] >> 4u];
        hex[i * 2u + 1u] = digits[identity->sha1[i] & 0x0fu];
    }
    hex[BALLERCADE_SHA1_HEX_CHARS] = '\0';
}

bool ballercade_identity_equal(const ballercade_cart_identity *left,
                               const ballercade_cart_identity *right) {
    if (left == NULL || right == NULL) return false;
    return left->size == right->size &&
           memcmp(left->sha1, right->sha1, BALLERCADE_SHA1_BYTES) == 0;
}
