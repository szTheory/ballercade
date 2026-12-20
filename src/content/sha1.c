#include "content.h"

#include <string.h>

enum {
    SHA1_BLOCK_BYTES = 64,
    SHA1_TAIL_BYTES = 128,
    SHA1_WORDS = 80
};

static uint32_t rotl32(uint32_t value, unsigned bits) {
    return (value << bits) | (value >> (32u - bits));
}

static uint32_t load_be32(const uint8_t *bytes) {
    return ((uint32_t)bytes[0] << 24u) | ((uint32_t)bytes[1] << 16u) |
           ((uint32_t)bytes[2] << 8u) | (uint32_t)bytes[3];
}

static void store_be32(uint8_t *bytes, uint32_t value) {
    bytes[0] = (uint8_t)(value >> 24u);
    bytes[1] = (uint8_t)(value >> 16u);
    bytes[2] = (uint8_t)(value >> 8u);
    bytes[3] = (uint8_t)value;
}

static void sha1_blocks(uint32_t state[5], const uint8_t *blocks, size_t count) {
    uint32_t w[SHA1_WORDS];
    for (size_t block = 0; block < count; block++) {
        const uint8_t *bytes = blocks + block * SHA1_BLOCK_BYTES;
        for (size_t t = 0; t < 16u; t++) w[t] = load_be32(bytes + t * 4u);
        for (size_t t = 16u; t < SHA1_WORDS; t++)
            w[t] = rotl32(w[t - 3u] ^ w[t - 8u] ^ w[t - 14u] ^ w[t - 16u], 1u);

        uint32_t a = state[0];
        uint32_t b = state[1];
        uint32_t c = state[2];
        uint32_t d = state[3];
        uint32_t e = state[4];
        for (size_t t = 0; t < SHA1_WORDS; t++) {
            uint32_t f;
            uint32_t k;
            if (t < 20u) {
                f = (b & c) | (~b & d);
                k = 0x5a827999u;
            } else if (t < 40u) {
                f = b ^ c ^ d;
                k = 0x6ed9eba1u;
            } else if (t < 60u) {
                f = (b & c) | (b & d) | (c & d);
                k = 0x8f1bbcdcu;
            } else {
                f = b ^ c ^ d;
                k = 0xca62c1d6u;
            }
            uint32_t temp = rotl32(a, 5u) + f + e + k + w[t];
            e = d;
            d = c;
            c = rotl32(b, 30u);
            b = a;
            a = temp;
        }
        state[0] += a;
        state[1] += b;
        state[2] += c;
        state[3] += d;
        state[4] += e;
    }
}

void ballercade_sha1(const uint8_t *data, size_t size,
                     uint8_t digest[BALLERCADE_SHA1_BYTES]) {
    uint32_t state[5] = {0x67452301u, 0xefcdab89u, 0x98badcfeu,
                         0x10325476u, 0xc3d2e1f0u};
    uint64_t bits = (uint64_t)size * 8u;
    size_t full_blocks = size / SHA1_BLOCK_BYTES;

    sha1_blocks(state, data, full_blocks);

    size_t tail_len = size % SHA1_BLOCK_BYTES;
    uint8_t tail[SHA1_TAIL_BYTES];
    memset(tail, 0, sizeof(tail));
    if (tail_len != 0)
        memcpy(tail, data + full_blocks * SHA1_BLOCK_BYTES, tail_len);
    tail[tail_len] = 0x80u;

    size_t tail_blocks = (tail_len + 1u + 8u <= SHA1_BLOCK_BYTES) ? 1u : 2u;
    size_t length_offset = tail_blocks * SHA1_BLOCK_BYTES - 8u;
    store_be32(tail + length_offset, (uint32_t)(bits >> 32u));
    store_be32(tail + length_offset + 4u, (uint32_t)bits);
    sha1_blocks(state, tail, tail_blocks);

    for (size_t i = 0; i < 5u; i++)
        store_be32(digest + i * 4u, state[i]);
}
