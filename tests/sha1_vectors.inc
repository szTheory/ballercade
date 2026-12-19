/* Public FIPS 180-4 / NIST SHA-1 vectors. This is the one test data file the
   public gate allow-lists for 40-hex values. */

#ifndef BALLERCADE_SHA1_VECTORS_INC
#define BALLERCADE_SHA1_VECTORS_INC

#include <stddef.h>

typedef struct sha1_vector {
    const char *message;
    size_t size;
    const char *hex;
} sha1_vector;

/* 65 repetitions of 'a'; the 55/56/63/64/65 vectors share this prefix. */
static const char sha1_a_run[] =
    "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";

static const sha1_vector sha1_vectors[] = {
    {"", 0, "da39a3ee5e6b4b0d3255bfef95601890afd80709"},
    {"abc", 3, "a9993e364706816aba3e25717850c26c9cd0d89d"},
    {"abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq", 56,
     "84983e441c3bd26ebaae4aa1f95129e5e54670f1"},
    {"abcdefghbcdefghicdefghijdefghijkefghijklfghijklmghijklmnhijklmnoijklmnopjklmnopqklmnopqrlmnopqrsmnopqrstnopqrstu", 112,
     "a49b2446a02c645bf419f995b67091253a04a259"},
    {sha1_a_run, 55, "c1c8bbdc22796e28c0e15163d20899b65621d65a"},
    {sha1_a_run, 56, "c2db330f6083854c99d4b5bfb6e8f29f201be699"},
    {sha1_a_run, 63, "03f09f5b158a7a8cdad920bddc29b81c18a551f5"},
    {sha1_a_run, 64, "0098ba824b5c16427bd7a1122a5a442a25ec644d"},
    {sha1_a_run, 65, "11655326c708d70319be2610e8a57d9a5b959d3b"},
};

#define SHA1_MILLION_A_HEX "34aa973cd4c4daa4f61eeb2bdbad27316534016f"

#endif
