#include "content.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sha1_vectors.inc"

#undef NDEBUG
#define REQUIRE(condition) do { if (!(condition)) { \
    fprintf(stderr, "ASSERTION: %s:%d: %s\n", __FILE__, __LINE__, #condition); \
    return false; \
} } while (0)

enum {
    IMAGE_2K_BYTES = 2048,
    IMAGE_4K_BYTES = 4096,
    IMAGE_8K_BYTES = 8192,
    TABLE_ROWS = 110
};

static bool read_exact(const char *path, uint8_t *buffer, size_t expected) {
    FILE *file = fopen(path, "rb");
    if (file == NULL) return false;
    size_t length = fread(buffer, 1, expected, file);
    bool ok = ferror(file) == 0 && length == expected;
    if (fclose(file) != 0) ok = false;
    return ok;
}

static void fill_pattern(uint8_t *buffer, size_t size) {
    for (size_t i = 0; i < size; i++) buffer[i] = (uint8_t)(i & 0xffu);
}

static bool is_lower_hex(const char *text, size_t length) {
    if (strlen(text) != length) return false;
    for (size_t i = 0; i < length; i++) {
        char character = text[i];
        if (!((character >= '0' && character <= '9') ||
              (character >= 'a' && character <= 'f')))
            return false;
    }
    return true;
}

static void digest_hex(const uint8_t digest[BALLERCADE_SHA1_BYTES],
                       char hex[BALLERCADE_SHA1_HEX_CHARS + 1]) {
    static const char digits[] = "0123456789abcdef";
    for (size_t i = 0; i < BALLERCADE_SHA1_BYTES; i++) {
        hex[i * 2u] = digits[digest[i] >> 4u];
        hex[i * 2u + 1u] = digits[digest[i] & 0x0fu];
    }
    hex[BALLERCADE_SHA1_HEX_CHARS] = '\0';
}

static bool sha1_case(const char *cart_path) {
    uint8_t digest[BALLERCADE_SHA1_BYTES];
    char hex[BALLERCADE_SHA1_HEX_CHARS + 1];

    size_t vector_count = sizeof(sha1_vectors) / sizeof(sha1_vectors[0]);
    for (size_t i = 0; i < vector_count; i++) {
        const sha1_vector *vector = &sha1_vectors[i];
        ballercade_sha1((const uint8_t *)vector->message, vector->size, digest);
        digest_hex(digest, hex);
        REQUIRE(strcmp(hex, vector->hex) == 0);
    }

    uint8_t *million = malloc(1000000u);
    REQUIRE(million != NULL);
    memset(million, 'a', 1000000u);
    ballercade_sha1(million, 1000000u, digest);
    free(million);
    digest_hex(digest, hex);
    REQUIRE(strcmp(hex, SHA1_MILLION_A_HEX) == 0);

    uint8_t cart[IMAGE_8K_BYTES];
    REQUIRE(read_exact(cart_path, cart, sizeof(cart)));
    ballercade_sha1(cart, sizeof(cart), digest);
    digest_hex(digest, hex);
    const ballercade_control_row *row = ballercade_control_find_shortname("generated-cart-v1");
    REQUIRE(row != NULL);
    REQUIRE(strcmp(hex, row->sha1_hex) == 0);
    return true;
}

static bool identity_case(void) {
    ballercade_cart_identity identity;
    REQUIRE(!ballercade_identity_compute((ballercade_span){NULL, 0}, NULL));
    REQUIRE(!ballercade_identity_compute((ballercade_span){NULL, 1}, &identity));
    if (sizeof(size_t) > sizeof(uint32_t)) {
        uint8_t byte = 0;
        REQUIRE(!ballercade_identity_compute(
            (ballercade_span){&byte, (size_t)UINT32_MAX + 1u}, &identity));
    }

    REQUIRE(ballercade_identity_compute((ballercade_span){NULL, 0}, &identity));
    REQUIRE(identity.size == 0);
    char hex[BALLERCADE_SHA1_HEX_CHARS + 1];
    ballercade_identity_hex(&identity, hex);
    REQUIRE(is_lower_hex(hex, BALLERCADE_SHA1_HEX_CHARS));
    REQUIRE(strcmp(hex, sha1_vectors[0].hex) == 0);

    uint8_t bytes[64];
    fill_pattern(bytes, sizeof(bytes));
    ballercade_cart_identity same;
    ballercade_cart_identity shorter;
    REQUIRE(ballercade_identity_compute((ballercade_span){bytes, sizeof(bytes)},
                                        &identity));
    REQUIRE(ballercade_identity_compute((ballercade_span){bytes, sizeof(bytes)},
                                        &same));
    REQUIRE(ballercade_identity_equal(&identity, &same));
    REQUIRE(ballercade_identity_compute(
        (ballercade_span){bytes, sizeof(bytes) - 1u}, &shorter));
    REQUIRE(!ballercade_identity_equal(&identity, &shorter));
    REQUIRE(identity.size != shorter.size);
    REQUIRE(!ballercade_identity_equal(NULL, &identity));
    REQUIRE(!ballercade_identity_equal(&identity, NULL));
    return true;
}

static bool table_provenance(void) {
    size_t count = ballercade_control_row_count();
    REQUIRE(count == TABLE_ROWS);
    size_t clone_rows = 0;
    size_t generated_rows = 0;
    for (size_t i = 0; i < count; i++) {
        const ballercade_control_row *row = ballercade_control_row_at(i);
        REQUIRE(row != NULL);
        REQUIRE(is_lower_hex(row->sha1_hex, BALLERCADE_SHA1_HEX_CHARS));
        REQUIRE(row->shortname != NULL && row->shortname[0] != '\0');
        REQUIRE(row->preset_id != NULL && strcmp(row->preset_id, "default") == 0);
        REQUIRE(row->provenance != NULL && row->provenance[0] != '\0');
        if (strncmp(row->provenance, "mame:148ff819:", 14) == 0) {
            REQUIRE(strstr(row->provenance, ";assign:") != NULL);
            if (row->cloneof != NULL) {
                REQUIRE(row->cloneof[0] != '\0');
                clone_rows++;
            }
        } else if (strncmp(row->provenance, "generated:", 10) == 0) {
            REQUIRE(row->cloneof == NULL);
            generated_rows++;
        } else {
            REQUIRE(false);
        }
        for (size_t j = i + 1u; j < count; j++) {
            const ballercade_control_row *other = ballercade_control_row_at(j);
            REQUIRE(other != NULL);
            REQUIRE(!(row->size == other->size &&
                      strcmp(row->sha1_hex, other->sha1_hex) == 0));
        }
    }
    /* One of the 26 supported clones, musicmakp2, is an odd-size entry and is
       filtered out, so the table carries 25 clone rows. */
    REQUIRE(clone_rows == 25);
    REQUIRE(generated_rows == 4);

    const ballercade_control_row *zzap = ballercade_control_find_shortname("280zzap");
    REQUIRE(zzap != NULL);
    REQUIRE(zzap->size == IMAGE_2K_BYTES);
    REQUIRE(strncmp(zzap->provenance, "mame:148ff819:", 14) == 0);
    REQUIRE(ballercade_control_find_shortname("no-such-cart") == NULL);
    REQUIRE(ballercade_control_find_shortname(NULL) == NULL);
    return true;
}

static bool identity_fixtures(const char *cart_path) {
    uint8_t cart[IMAGE_8K_BYTES];
    REQUIRE(read_exact(cart_path, cart, sizeof(cart)));

    ballercade_cart_identity cart_identity;
    REQUIRE(ballercade_identity_compute((ballercade_span){cart, sizeof(cart)},
                                        &cart_identity));
    const ballercade_control_row *cart_row = ballercade_control_lookup(&cart_identity);
    REQUIRE(cart_row != NULL);
    REQUIRE(strcmp(cart_row->shortname, "generated-cart-v1") == 0);
    REQUIRE(cart_row->size == IMAGE_8K_BYTES);
    REQUIRE(strcmp(cart_row->preset_id, "default") == 0);

    uint8_t image_2k[IMAGE_2K_BYTES];
    uint8_t image_4k[IMAGE_4K_BYTES];
    uint8_t image_8k_prefix[IMAGE_8K_BYTES];
    uint8_t image_8k_padded[IMAGE_8K_BYTES];
    fill_pattern(image_2k, sizeof(image_2k));
    fill_pattern(image_4k, sizeof(image_4k));
    fill_pattern(image_8k_prefix, IMAGE_4K_BYTES);
    memset(image_8k_prefix + IMAGE_4K_BYTES, 0, IMAGE_4K_BYTES);
    fill_pattern(image_8k_padded, IMAGE_2K_BYTES);
    memset(image_8k_padded + IMAGE_2K_BYTES, 0xff, IMAGE_8K_BYTES - IMAGE_2K_BYTES);

    ballercade_cart_identity id_2k;
    ballercade_cart_identity id_4k;
    ballercade_cart_identity id_8k;
    ballercade_cart_identity id_padded;
    REQUIRE(ballercade_identity_compute((ballercade_span){image_2k, sizeof(image_2k)},
                                        &id_2k));
    REQUIRE(ballercade_identity_compute((ballercade_span){image_4k, sizeof(image_4k)},
                                        &id_4k));
    REQUIRE(ballercade_identity_compute(
        (ballercade_span){image_8k_prefix, sizeof(image_8k_prefix)}, &id_8k));
    REQUIRE(ballercade_identity_compute(
        (ballercade_span){image_8k_padded, sizeof(image_8k_padded)}, &id_padded));

    const ballercade_control_row *row_2k = ballercade_control_lookup(&id_2k);
    const ballercade_control_row *row_4k = ballercade_control_lookup(&id_4k);
    const ballercade_control_row *row_8k = ballercade_control_lookup(&id_8k);
    REQUIRE(row_2k != NULL && row_4k != NULL && row_8k != NULL);
    REQUIRE(strcmp(row_2k->shortname, "generated-cart-2k") == 0);
    REQUIRE(strcmp(row_4k->shortname, "generated-cart-4k") == 0);
    REQUIRE(strcmp(row_8k->shortname, "generated-cart-4k-prefix-8k") == 0);

    /* The 4 KiB and shared-prefix 8 KiB images agree for 4,096 bytes but are
       distinct identities with distinct rows because size is in the key. */
    REQUIRE(memcmp(image_4k, image_8k_prefix, IMAGE_4K_BYTES) == 0);
    REQUIRE(!ballercade_identity_equal(&id_4k, &id_8k));
    REQUIRE(row_4k != row_8k);

    /* Padding a 2 KiB image to 8 KiB must not resolve to the 2 KiB row. */
    REQUIRE(ballercade_control_lookup(&id_padded) == NULL);

    size_t count = ballercade_control_row_count();
    REQUIRE(count == TABLE_ROWS);
    REQUIRE(ballercade_control_row_at(count) == NULL);
    for (size_t i = 0; i < count; i++) {
        const ballercade_control_row *left = ballercade_control_row_at(i);
        REQUIRE(left != NULL);
        REQUIRE(strlen(left->sha1_hex) == BALLERCADE_SHA1_HEX_CHARS);
        for (size_t j = i + 1u; j < count; j++) {
            const ballercade_control_row *right = ballercade_control_row_at(j);
            REQUIRE(right != NULL);
            REQUIRE(!(left->size == right->size &&
                      strcmp(left->sha1_hex, right->sha1_hex) == 0));
        }
    }
    return true;
}

int main(int argc, char **argv) {
    const char *case_name = NULL;
    const char *cart_path = NULL;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--case") == 0 && i + 1 < argc) case_name = argv[++i];
        else if (strcmp(argv[i], "--cart") == 0 && i + 1 < argc) cart_path = argv[++i];
        else { fprintf(stderr, "unknown test argument\n"); return 2; }
    }
    if (case_name == NULL || cart_path == NULL) {
        fprintf(stderr, "test requires --case and --cart\n");
        return 2;
    }
    bool ok = false;
    if (strcmp(case_name, "sha1") == 0) ok = sha1_case(cart_path);
    else if (strcmp(case_name, "identity") == 0) ok = identity_case();
    else if (strcmp(case_name, "identity_fixtures") == 0) ok = identity_fixtures(cart_path);
    else if (strcmp(case_name, "table_provenance") == 0) ok = table_provenance();
    else { fprintf(stderr, "unknown test case\n"); return 2; }
    if (!ok) return 1;
    printf("%s: passed\n", case_name);
    return 0;
}
