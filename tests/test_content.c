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

/* A marked assertion names the control rule it guards, so the mutation harness
   can tell an intended kill from an unrelated crash. */
#define REQUIRE_MARKED(marker, condition) do { if (!(condition)) { \
    fprintf(stderr, "ASSERTION: " #marker " %s:%d: %s\n", __FILE__, __LINE__, #condition); \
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

/* Synthetic 40-hex identities are built at runtime so the public tree never
   carries an unprovenanced literal. */
static void make_hex(char hex[BALLERCADE_SHA1_HEX_CHARS + 1], unsigned seed) {
    uint8_t digest[BALLERCADE_SHA1_BYTES];
    for (size_t i = 0; i < sizeof(digest); i++)
        digest[i] = (uint8_t)(seed + (unsigned)i);
    digest_hex(digest, hex);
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

/* The provenance prefix is derived from the pin record, never hardcoded, so a
   pin move updates the table and this test together. */
static bool pin_prefix(const char *pin_path, char prefix[15]) {
    FILE *file = fopen(pin_path, "r");
    if (file == NULL) return false;
    char line[256];
    bool found = false;
    while (fgets(line, sizeof(line), file) != NULL) {
        if (strncmp(line, "mame_commit: ", 13) == 0) {
            snprintf(prefix, 15, "mame:%.8s:", line + 13); /* 5 + 8 + 1 */
            found = true;
            break;
        }
    }
    if (fclose(file) != 0) found = false;
    return found;
}

static bool table_provenance(const char *pin_path) {
    char prefix[15];
    REQUIRE(pin_prefix(pin_path, prefix));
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
        if (strncmp(row->provenance, prefix, 14) == 0) {
            REQUIRE(strstr(row->provenance, ";assign:") != NULL);
            if (row->cloneof != NULL) {
                REQUIRE(row->cloneof[0] != '\0');
                /* A clone alias resolves to the same shipped preset as its
                   parent, so alias coverage is the default preset. */
                REQUIRE(strcmp(row->preset_id, BALLERCADE_PRESET_DEFAULT_ID) == 0);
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
    REQUIRE(strncmp(zzap->provenance, prefix, 14) == 0);
    REQUIRE(ballercade_control_find_shortname("no-such-cart") == NULL);
    REQUIRE(ballercade_control_find_shortname(NULL) == NULL);
    return true;
}

static bool identity_fixtures(const char *cart_path) {
    uint8_t cart[IMAGE_8K_BYTES];
    REQUIRE(read_exact(cart_path, cart, sizeof(cart)));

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

    ballercade_cart_identity cart_identity;
    ballercade_cart_identity id_2k;
    ballercade_cart_identity id_4k;
    ballercade_cart_identity id_8k;
    ballercade_cart_identity id_padded;
    REQUIRE(ballercade_identity_compute((ballercade_span){cart, sizeof(cart)},
                                        &cart_identity));
    REQUIRE(ballercade_identity_compute((ballercade_span){image_2k, sizeof(image_2k)},
                                        &id_2k));
    REQUIRE(ballercade_identity_compute((ballercade_span){image_4k, sizeof(image_4k)},
                                        &id_4k));
    REQUIRE(ballercade_identity_compute(
        (ballercade_span){image_8k_prefix, sizeof(image_8k_prefix)}, &id_8k));
    REQUIRE(ballercade_identity_compute(
        (ballercade_span){image_8k_padded, sizeof(image_8k_padded)}, &id_padded));

    /* Padding a 2 KiB image to 8 KiB must not resolve to the 2 KiB row. This
       marked lookup is the first table assertion on purpose: a size-only match
       would hit the first 8 KiB row here and fail with the intended marker. */
    REQUIRE_MARKED(CONTROL_HASH_ORACLE, ballercade_control_lookup(&id_padded) == NULL);

    const ballercade_control_row *cart_row = ballercade_control_lookup(&cart_identity);
    REQUIRE(cart_row != NULL);
    REQUIRE(strcmp(cart_row->shortname, "generated-cart-v1") == 0);
    REQUIRE(cart_row->size == IMAGE_8K_BYTES);
    REQUIRE(strcmp(cart_row->preset_id, "default") == 0);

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

static uint32_t pad_bit(ballercade_pad pad) {
    return UINT32_C(1) << (unsigned)pad;
}

static bool check_preset(const ballercade_preset *preset, uint32_t held,
                         uint8_t start0, uint8_t start1,
                         uint8_t port0, uint32_t keypad,
                         uint8_t expected0, uint8_t expected1) {
    ballercade_input input = {{0u, 0u, 0u, 0u}, {start0, start1, 128u, 128u}, 0u};
    ballercade_preset_apply(preset, held, &input);
    ballercade_input expected = {{0u, 0u, 0u, 0u}, {expected0, expected1, 128u, 128u}, 0u};
    expected.ports[0] = port0;
    expected.keypad = keypad;
    REQUIRE(memcmp(&input, &expected, sizeof(input)) == 0);
    return true;
}

static bool check_rest(const ballercade_preset *preset, uint32_t held,
                       uint8_t port0, uint32_t keypad) {
    return check_preset(preset, held, 128u, 128u, port0, keypad, 128u, 128u);
}

/* The default preset must reproduce the alpha.4 ballercade_input bytes for the
   full unbanked, numbers-bank, functions-bank, precedence, rotary and
   no-latch matrix. */
static bool preset_default_case(void) {
    const ballercade_preset *preset = ballercade_preset_default();
    REQUIRE(preset != NULL);
    REQUIRE(preset->version == BALLERCADE_PRESET_VERSION);
    REQUIRE(strcmp(preset->id, BALLERCADE_PRESET_DEFAULT_ID) == 0);
    REQUIRE(ballercade_preset_validate(preset));

    /* The X alias is keypad 1 (bit 22). This marked check is the first
       assertion the keypad-bit mutant trips. */
    ballercade_input alias_input = {{0u, 0u, 0u, 0u}, {128u, 128u, 128u, 128u}, 0u};
    ballercade_preset_apply(preset, pad_bit(BALLERCADE_PAD_X), &alias_input);
    REQUIRE_MARKED(CONTROL_KEYPAD_ORACLE, alias_input.keypad == (UINT32_C(1) << 22));

    /* Unbanked play and keypad aliases. */
    REQUIRE(check_rest(preset, pad_bit(BALLERCADE_PAD_UP), 0x01u, 0u));
    REQUIRE(check_rest(preset, pad_bit(BALLERCADE_PAD_DOWN), 0x02u, 0u));
    REQUIRE(check_rest(preset, pad_bit(BALLERCADE_PAD_LEFT), 0x04u, 0u));
    REQUIRE(check_rest(preset, pad_bit(BALLERCADE_PAD_RIGHT), 0x08u, 0u));
    REQUIRE(check_rest(preset, pad_bit(BALLERCADE_PAD_A), 0x10u, 0u));
    REQUIRE(check_rest(preset, pad_bit(BALLERCADE_PAD_X), 0u, UINT32_C(1) << 22));
    REQUIRE(check_rest(preset, pad_bit(BALLERCADE_PAD_Y), 0u, UINT32_C(1) << 16));
    REQUIRE(check_rest(preset, pad_bit(BALLERCADE_PAD_B), 0u, UINT32_C(1) << 10));

    const uint32_t start = pad_bit(BALLERCADE_PAD_START);
    const uint32_t l3 = pad_bit(BALLERCADE_PAD_L3);
    const uint32_t r3 = pad_bit(BALLERCADE_PAD_R3);
    const uint32_t up = pad_bit(BALLERCADE_PAD_UP);
    const uint32_t down = pad_bit(BALLERCADE_PAD_DOWN);
    const uint32_t left = pad_bit(BALLERCADE_PAD_LEFT);
    const uint32_t right = pad_bit(BALLERCADE_PAD_RIGHT);
    const uint32_t a = pad_bit(BALLERCADE_PAD_A);
    const uint32_t b = pad_bit(BALLERCADE_PAD_B);
    const uint32_t x = pad_bit(BALLERCADE_PAD_X);
    const uint32_t y = pad_bit(BALLERCADE_PAD_Y);

    /* Numbers bank directions and faces. */
    REQUIRE(check_rest(preset, start | up | left, 0u, UINT32_C(1) << 22));
    REQUIRE(check_rest(preset, start | up | right, 0u, UINT32_C(1) << 10));
    REQUIRE(check_rest(preset, start | down | left, 0u, UINT32_C(1) << 20));
    REQUIRE(check_rest(preset, start | down | right, 0u, UINT32_C(1) << 8));
    REQUIRE(check_rest(preset, start | up, 0u, UINT32_C(1) << 16));
    REQUIRE(check_rest(preset, start | down, 0u, UINT32_C(1) << 14));
    REQUIRE(check_rest(preset, start | left, 0u, UINT32_C(1) << 21));
    REQUIRE(check_rest(preset, start | right, 0u, UINT32_C(1) << 9));
    REQUIRE(check_rest(preset, start | a, 0u, UINT32_C(1) << 15));
    REQUIRE(check_rest(preset, start | b, 0u, UINT32_C(1) << 17));
    REQUIRE(check_rest(preset, start | x, 0u, UINT32_C(1) << 11));
    REQUIRE(check_rest(preset, start | y, 0u, UINT32_C(1) << 5));
    /* L3 is the alternate numbers modifier. */
    REQUIRE(check_rest(preset, l3 | up, 0u, UINT32_C(1) << 16));

    /* Functions bank directions and faces. */
    REQUIRE(check_rest(preset, r3 | up | left, 0u, UINT32_C(1) << 0));
    REQUIRE(check_rest(preset, r3 | up | right, 0u, UINT32_C(1) << 2));
    REQUIRE(check_rest(preset, r3 | down | left, 0u, UINT32_C(1) << 23));
    REQUIRE(check_rest(preset, r3 | down | right, 0u, UINT32_C(1) << 13));
    REQUIRE(check_rest(preset, r3 | up, 0u, UINT32_C(1) << 1));
    REQUIRE(check_rest(preset, r3 | down, 0u, UINT32_C(1) << 19));
    REQUIRE(check_rest(preset, r3 | left, 0u, UINT32_C(1) << 3));
    REQUIRE(check_rest(preset, r3 | right, 0u, UINT32_C(1) << 18));
    REQUIRE(check_rest(preset, r3 | a, 0u, UINT32_C(1) << 4));
    REQUIRE(check_rest(preset, r3 | b, 0u, UINT32_C(1) << 7));
    REQUIRE(check_rest(preset, r3 | x, 0u, UINT32_C(1) << 12));
    REQUIRE(check_rest(preset, r3 | y, 0u, UINT32_C(1) << 6));

    /* Numbers wins when both banks are held. */
    REQUIRE(check_rest(preset, start | l3 | up, 0u, UINT32_C(1) << 16));
    REQUIRE(check_rest(preset, start | r3 | up, 0u, UINT32_C(1) << 16));
    REQUIRE(check_rest(preset, l3 | r3 | up, 0u, UINT32_C(1) << 16));

    /* A modifier alone, three directions and an opposite pair produce no key. */
    REQUIRE(check_rest(preset, start, 0u, 0u));
    REQUIRE(check_rest(preset, l3, 0u, 0u));
    REQUIRE(check_rest(preset, r3, 0u, 0u));
    REQUIRE(check_rest(preset, start | up | left | right, 0u, 0u));
    REQUIRE(check_rest(preset, r3 | up | down | left, 0u, 0u));
    REQUIRE(check_rest(preset, start | up | down, 0u, 0u));
    REQUIRE(check_rest(preset, r3 | left | right, 0u, 0u));

    /* Rotary: L/R turn player one, L2/R2 player two, clamped to 0..255. */
    REQUIRE(check_preset(preset, pad_bit(BALLERCADE_PAD_L), 128u, 128u,
                         0u, 0u, 126u, 128u));
    REQUIRE(check_preset(preset, pad_bit(BALLERCADE_PAD_R), 128u, 128u,
                         0u, 0u, 130u, 128u));
    REQUIRE(check_preset(preset, pad_bit(BALLERCADE_PAD_L2), 128u, 128u,
                         0u, 0u, 128u, 126u));
    REQUIRE(check_preset(preset, pad_bit(BALLERCADE_PAD_R2), 128u, 128u,
                         0u, 0u, 128u, 130u));
    REQUIRE(check_preset(preset, pad_bit(BALLERCADE_PAD_L), 0u, 128u,
                         0u, 0u, 0u, 128u));
    REQUIRE(check_preset(preset, pad_bit(BALLERCADE_PAD_R), 255u, 128u,
                         0u, 0u, 255u, 128u));
    /* Rotary also applies while a bank is held. */
    REQUIRE(check_preset(preset, start | up | pad_bit(BALLERCADE_PAD_L), 128u, 128u,
                         0u, UINT32_C(1) << 16, 126u, 128u));
    REQUIRE(check_preset(preset, r3 | a | pad_bit(BALLERCADE_PAD_R2), 128u, 128u,
                         0u, UINT32_C(1) << 4, 128u, 130u));

    /* Nothing latches: a fresh neutral call produces no key or switch. */
    ballercade_input first = {{0u, 0u, 0u, 0u}, {128u, 128u, 128u, 128u}, 0u};
    ballercade_preset_apply(preset, start | up, &first);
    REQUIRE(first.keypad == (UINT32_C(1) << 16));
    ballercade_input second = {{0u, 0u, 0u, 0u}, {128u, 128u, 128u, 128u}, 0u};
    ballercade_preset_apply(preset, 0u, &second);
    REQUIRE(second.keypad == 0u && second.ports[0] == 0u);

    /* Only the default preset ships: every table row resolves to it. */
    for (size_t i = 0; i < ballercade_control_row_count(); i++) {
        const ballercade_control_row *row = ballercade_control_row_at(i);
        REQUIRE(row != NULL);
        REQUIRE(strcmp(row->preset_id, preset->id) == 0);
    }
    return true;
}

static ballercade_input neutral_input(void) {
    ballercade_input input = {{0u, 0u, 0u, 0u}, {128u, 128u, 128u, 128u}, 0u};
    return input;
}

/* Player two drives guest ports 1..3 under the same preset, never player one's
   port or the shared rotary, and an out-of-range port is a no-op. */
static bool preset_port_case(void) {
    const ballercade_preset *preset = ballercade_preset_default();
    REQUIRE(preset != NULL);

    /* Player one keeps port 0 and the dials. */
    ballercade_input input = neutral_input();
    ballercade_preset_apply_for_port(preset, pad_bit(BALLERCADE_PAD_UP), 0u, &input);
    REQUIRE(input.ports[0] == 0x01u);
    for (unsigned port = 1u; port < 4u; port++) REQUIRE(input.ports[port] == 0u);
    input = neutral_input();
    ballercade_preset_apply_for_port(preset, pad_bit(BALLERCADE_PAD_L), 0u, &input);
    REQUIRE(input.rotary[0] == 126u);

    /* Each player-two direction and the trigger reach only the requested
       guest port and leave player one's port alone. */
    static const struct {
        ballercade_pad pad;
        uint8_t guest_bits;
    } direct[] = {
        {BALLERCADE_PAD_UP, 0x01u},
        {BALLERCADE_PAD_DOWN, 0x02u},
        {BALLERCADE_PAD_LEFT, 0x04u},
        {BALLERCADE_PAD_RIGHT, 0x08u},
        {BALLERCADE_PAD_A, 0x10u}
    };
    for (unsigned port = 1u; port <= 3u; port++) {
        for (size_t i = 0; i < sizeof(direct) / sizeof(direct[0]); i++) {
            input = neutral_input();
            ballercade_preset_apply_for_port(preset, pad_bit(direct[i].pad), port,
                                             &input);
            REQUIRE(input.ports[0] == 0u);
            REQUIRE(input.ports[port] == direct[i].guest_bits);
            for (unsigned other = 1u; other < 4u; other++)
                if (other != port) REQUIRE(input.ports[other] == 0u);
        }
    }

    /* A player-two pad cannot move the shared dials. */
    for (unsigned port = 1u; port <= 3u; port++) {
        input = neutral_input();
        ballercade_preset_apply_for_port(preset, pad_bit(BALLERCADE_PAD_L), port,
                                         &input);
        REQUIRE(input.rotary[0] == 128u && input.rotary[1] == 128u);
        input = neutral_input();
        ballercade_preset_apply_for_port(preset, pad_bit(BALLERCADE_PAD_R2), port,
                                         &input);
        REQUIRE(input.rotary[0] == 128u && input.rotary[1] == 128u);
    }

    /* The shared keypad and bank aliases work from any pad and never write a
       guest port while a bank is held. */
    input = neutral_input();
    ballercade_preset_apply_for_port(preset, pad_bit(BALLERCADE_PAD_X), 2u, &input);
    REQUIRE(input.keypad == (UINT32_C(1) << 22));
    REQUIRE(input.ports[0] == 0u && input.ports[2] == 0u);
    input = neutral_input();
    ballercade_preset_apply_for_port(preset,
                                     pad_bit(BALLERCADE_PAD_START) |
                                         pad_bit(BALLERCADE_PAD_UP),
                                     1u, &input);
    REQUIRE(input.keypad == (UINT32_C(1) << 16));
    REQUIRE(input.ports[0] == 0u && input.ports[1] == 0u);

    /* A port of 4 or more, and a null preset or input, change nothing. */
    input = neutral_input();
    ballercade_preset_apply_for_port(preset, pad_bit(BALLERCADE_PAD_UP), 4u, &input);
    REQUIRE(memcmp(&input, &(ballercade_input){{0u, 0u, 0u, 0u},
                                               {128u, 128u, 128u, 128u}, 0u},
                   sizeof(input)) == 0);
    input = neutral_input();
    ballercade_preset_apply_for_port(NULL, pad_bit(BALLERCADE_PAD_UP), 1u, &input);
    REQUIRE(input.ports[1] == 0u);
    ballercade_preset_apply_for_port(preset, pad_bit(BALLERCADE_PAD_UP), 1u, NULL);
    return true;
}

static const ballercade_binding full_coverage[] = {
    {BALLERCADE_PAD_UP, BALLERCADE_BINDING_DIRECT, 0u, BALLERCADE_PLAYER_UP, 0u, 0},
    {BALLERCADE_PAD_DOWN, BALLERCADE_BINDING_DIRECT, 0u, BALLERCADE_PLAYER_DOWN, 0u, 0},
    {BALLERCADE_PAD_LEFT, BALLERCADE_BINDING_DIRECT, 0u, BALLERCADE_PLAYER_LEFT, 0u, 0},
    {BALLERCADE_PAD_RIGHT, BALLERCADE_BINDING_DIRECT, 0u, BALLERCADE_PLAYER_RIGHT, 0u, 0},
    {BALLERCADE_PAD_A, BALLERCADE_BINDING_DIRECT, 0u, BALLERCADE_PLAYER_TRIGGER, 0u, 0}
};

static const ballercade_binding out_of_range_index[] = {
    {BALLERCADE_PAD_UP, BALLERCADE_BINDING_DIRECT, 0u, BALLERCADE_PLAYER_UP, 0u, 0},
    {BALLERCADE_PAD_DOWN, BALLERCADE_BINDING_DIRECT, 0u, BALLERCADE_PLAYER_DOWN, 0u, 0},
    {BALLERCADE_PAD_LEFT, BALLERCADE_BINDING_DIRECT, 0u, BALLERCADE_PLAYER_LEFT, 0u, 0},
    {BALLERCADE_PAD_RIGHT, BALLERCADE_BINDING_DIRECT, 0u, BALLERCADE_PLAYER_RIGHT, 0u, 0},
    {BALLERCADE_PAD_A, BALLERCADE_BINDING_DIRECT, 0u, BALLERCADE_PLAYER_TRIGGER, 0u, 0},
    {BALLERCADE_PAD_X, BALLERCADE_BINDING_DIRECT, 200u, 0u, 0u, 0}
};

static const ballercade_binding out_of_range_pad[] = {
    {BALLERCADE_PAD_UP, BALLERCADE_BINDING_DIRECT, 0u, BALLERCADE_PLAYER_UP, 0u, 0},
    {BALLERCADE_PAD_DOWN, BALLERCADE_BINDING_DIRECT, 0u, BALLERCADE_PLAYER_DOWN, 0u, 0},
    {BALLERCADE_PAD_LEFT, BALLERCADE_BINDING_DIRECT, 0u, BALLERCADE_PLAYER_LEFT, 0u, 0},
    {BALLERCADE_PAD_RIGHT, BALLERCADE_BINDING_DIRECT, 0u, BALLERCADE_PLAYER_RIGHT, 0u, 0},
    {BALLERCADE_PAD_A, BALLERCADE_BINDING_DIRECT, 0u, BALLERCADE_PLAYER_TRIGGER, 0u, 0},
    {(ballercade_pad)200, BALLERCADE_BINDING_KEYPAD_ALIAS, 0u, 0u, 0u, 0}
};

static const ballercade_binding out_of_range_keypad_bit[] = {
    {BALLERCADE_PAD_UP, BALLERCADE_BINDING_DIRECT, 0u, BALLERCADE_PLAYER_UP, 0u, 0},
    {BALLERCADE_PAD_DOWN, BALLERCADE_BINDING_DIRECT, 0u, BALLERCADE_PLAYER_DOWN, 0u, 0},
    {BALLERCADE_PAD_LEFT, BALLERCADE_BINDING_DIRECT, 0u, BALLERCADE_PLAYER_LEFT, 0u, 0},
    {BALLERCADE_PAD_RIGHT, BALLERCADE_BINDING_DIRECT, 0u, BALLERCADE_PLAYER_RIGHT, 0u, 0},
    {BALLERCADE_PAD_A, BALLERCADE_BINDING_DIRECT, 0u, BALLERCADE_PLAYER_TRIGGER, 0u, 0},
    {BALLERCADE_PAD_X, BALLERCADE_BINDING_KEYPAD_ALIAS, 0u, 0u, 24u, 0}
};

static const ballercade_binding out_of_range_rotary[] = {
    {BALLERCADE_PAD_UP, BALLERCADE_BINDING_DIRECT, 0u, BALLERCADE_PLAYER_UP, 0u, 0},
    {BALLERCADE_PAD_DOWN, BALLERCADE_BINDING_DIRECT, 0u, BALLERCADE_PLAYER_DOWN, 0u, 0},
    {BALLERCADE_PAD_LEFT, BALLERCADE_BINDING_DIRECT, 0u, BALLERCADE_PLAYER_LEFT, 0u, 0},
    {BALLERCADE_PAD_RIGHT, BALLERCADE_BINDING_DIRECT, 0u, BALLERCADE_PLAYER_RIGHT, 0u, 0},
    {BALLERCADE_PAD_A, BALLERCADE_BINDING_DIRECT, 0u, BALLERCADE_PLAYER_TRIGGER, 0u, 0},
    {BALLERCADE_PAD_L, BALLERCADE_BINDING_ROTARY, 200u, 0u, 0u, 2}
};

static const ballercade_bank_entry out_of_range_bank_keypad[] = {
    {(uint8_t)BALLERCADE_DIRECTION_UP, 24u}
};

static const ballercade_bank_entry empty_bank_mask[] = {
    {0u, 1u}
};

static const ballercade_binding missing_right[] = {
    {BALLERCADE_PAD_UP, BALLERCADE_BINDING_DIRECT, 0u, BALLERCADE_PLAYER_UP, 0u, 0},
    {BALLERCADE_PAD_DOWN, BALLERCADE_BINDING_DIRECT, 0u, BALLERCADE_PLAYER_DOWN, 0u, 0},
    {BALLERCADE_PAD_LEFT, BALLERCADE_BINDING_DIRECT, 0u, BALLERCADE_PLAYER_LEFT, 0u, 0},
    {BALLERCADE_PAD_A, BALLERCADE_BINDING_DIRECT, 0u, BALLERCADE_PLAYER_TRIGGER, 0u, 0}
};

static const ballercade_binding missing_trigger[] = {
    {BALLERCADE_PAD_UP, BALLERCADE_BINDING_DIRECT, 0u, BALLERCADE_PLAYER_UP, 0u, 0},
    {BALLERCADE_PAD_DOWN, BALLERCADE_BINDING_DIRECT, 0u, BALLERCADE_PLAYER_DOWN, 0u, 0},
    {BALLERCADE_PAD_LEFT, BALLERCADE_BINDING_DIRECT, 0u, BALLERCADE_PLAYER_LEFT, 0u, 0},
    {BALLERCADE_PAD_RIGHT, BALLERCADE_BINDING_DIRECT, 0u, BALLERCADE_PLAYER_RIGHT, 0u, 0}
};

static bool preset_validate_case(void) {
    REQUIRE(ballercade_preset_validate(ballercade_preset_default()));
    REQUIRE(!ballercade_preset_validate(NULL));

    ballercade_preset preset = {0};
    preset.id = "test";
    preset.version = BALLERCADE_PRESET_VERSION;

    preset.bindings = full_coverage;
    preset.binding_count = sizeof(full_coverage) / sizeof(full_coverage[0]);
    REQUIRE(ballercade_preset_validate(&preset));

    preset.bindings = missing_right;
    preset.binding_count = sizeof(missing_right) / sizeof(missing_right[0]);
    REQUIRE(!ballercade_preset_validate(&preset));

    preset.bindings = missing_trigger;
    preset.binding_count = sizeof(missing_trigger) / sizeof(missing_trigger[0]);
    REQUIRE(!ballercade_preset_validate(&preset));

    preset.bindings = NULL;
    preset.binding_count = 0u;
    REQUIRE(!ballercade_preset_validate(&preset));

    preset.bindings = full_coverage;
    preset.binding_count = sizeof(full_coverage) / sizeof(full_coverage[0]);
    REQUIRE(ballercade_preset_validate(&preset));

    /* Every field the evaluator uses as an index, shift count or held-button
       bit must be bounded, or a malformed preset reaches out-of-bounds state. */
    preset.bindings = out_of_range_index;
    preset.binding_count = sizeof(out_of_range_index) / sizeof(out_of_range_index[0]);
    REQUIRE(!ballercade_preset_validate(&preset));

    preset.bindings = out_of_range_pad;
    preset.binding_count = sizeof(out_of_range_pad) / sizeof(out_of_range_pad[0]);
    REQUIRE(!ballercade_preset_validate(&preset));

    preset.bindings = out_of_range_keypad_bit;
    preset.binding_count = sizeof(out_of_range_keypad_bit) / sizeof(out_of_range_keypad_bit[0]);
    REQUIRE(!ballercade_preset_validate(&preset));

    preset.bindings = out_of_range_rotary;
    preset.binding_count = sizeof(out_of_range_rotary) / sizeof(out_of_range_rotary[0]);
    REQUIRE(!ballercade_preset_validate(&preset));

    preset.bindings = full_coverage;
    preset.binding_count = sizeof(full_coverage) / sizeof(full_coverage[0]);
    preset.numbers_directions = out_of_range_bank_keypad;
    preset.numbers_direction_count = 1u;
    REQUIRE(!ballercade_preset_validate(&preset));
    preset.numbers_directions = NULL;
    preset.numbers_direction_count = 0u;

    preset.numbers_faces = out_of_range_bank_keypad;
    preset.numbers_face_count = 1u;
    REQUIRE(!ballercade_preset_validate(&preset));
    preset.numbers_faces = empty_bank_mask;
    REQUIRE(!ballercade_preset_validate(&preset));
    preset.numbers_faces = NULL;
    preset.numbers_face_count = 0u;

    preset.functions_directions = empty_bank_mask;
    preset.functions_direction_count = 1u;
    REQUIRE(!ballercade_preset_validate(&preset));
    preset.functions_directions = NULL;
    preset.functions_direction_count = 0u;

    preset.numbers_modifiers = UINT32_C(1) << BALLERCADE_PAD_COUNT;
    REQUIRE(!ballercade_preset_validate(&preset));
    preset.numbers_modifiers = 0u;
    REQUIRE(ballercade_preset_validate(&preset));

    preset.version = (uint16_t)(BALLERCADE_PRESET_VERSION + 1u);
    REQUIRE(!ballercade_preset_validate(&preset));
    return true;
}

static bool control_map_parse_case(void) {
    char hex_a[BALLERCADE_SHA1_HEX_CHARS + 1];
    char hex_b[BALLERCADE_SHA1_HEX_CHARS + 1];
    make_hex(hex_a, 1u);
    make_hex(hex_b, 2u);

    /* Comments, blank lines and CRLF are tolerated; duplicates are kept and
       the last one wins at resolution. */
    char text[1024];
    int written = snprintf(text, sizeof(text),
                           "# comment line\n"
                           "\n"
                           "sha1 %s default\r\n"
                           "   sha1\t%s   default   \n"
                           "sha1 %s default\n",
                           hex_a, hex_a, hex_b);
    REQUIRE(written > 0 && (size_t)written < sizeof(text));
    size_t length = (size_t)written;

    ballercade_control_map_entry entries[8];
    size_t rejected = 99u;
    size_t stored = ballercade_control_map_parse(text, length, entries, 8u, &rejected);
    REQUIRE(stored == 3u);
    REQUIRE(rejected == 0u);
    REQUIRE(strcmp(entries[0].sha1_hex, hex_a) == 0);
    REQUIRE(strcmp(entries[0].preset_id, "default") == 0);
    REQUIRE(strcmp(entries[1].sha1_hex, hex_a) == 0);
    REQUIRE(strcmp(entries[1].preset_id, "default") == 0);
    REQUIRE(strcmp(entries[2].sha1_hex, hex_b) == 0);
    REQUIRE(strcmp(entries[2].preset_id, "default") == 0);

    /* A comment-only map stores nothing and rejects nothing. */
    char comments[] = "# one\n# two\n\n";
    stored = ballercade_control_map_parse(comments, sizeof(comments) - 1u, entries, 8u,
                                          &rejected);
    REQUIRE(stored == 0u && rejected == 0u);

    /* Valid lines dropped after capacity are counted as rejected. */
    char repeat[512];
    written = snprintf(repeat, sizeof(repeat), "sha1 %s default\nsha1 %s default\n",
                       hex_a, hex_b);
    REQUIRE(written > 0 && (size_t)written < sizeof(repeat));
    stored = ballercade_control_map_parse(repeat, (size_t)written, entries, 1u, &rejected);
    REQUIRE(stored == 1u && rejected == 1u);

    /* A NULL buffer is a no-op and a NULL rejected pointer is allowed. */
    stored = ballercade_control_map_parse(NULL, 0u, entries, 8u, &rejected);
    REQUIRE(stored == 0u && rejected == 0u);
    stored = ballercade_control_map_parse(comments, sizeof(comments) - 1u, entries, 8u, NULL);
    REQUIRE(stored == 0u);

    /* A NULL entries pointer stores nothing and counts valid lines as
       rejected instead of dereferencing it. */
    char one[128];
    written = snprintf(one, sizeof(one), "sha1 %s default\n", hex_a);
    REQUIRE(written > 0 && (size_t)written < sizeof(one));
    stored = ballercade_control_map_parse(one, (size_t)written, NULL, 8u, &rejected);
    REQUIRE(stored == 0u && rejected == 1u);
    return true;
}

static bool rejects_one(const char *line) {
    char buffer[1024];
    size_t length = strlen(line);
    REQUIRE(length < sizeof(buffer));
    memcpy(buffer, line, length + 1u);
    ballercade_control_map_entry entries[4];
    size_t rejected = 0u;
    size_t stored = ballercade_control_map_parse(buffer, length, entries, 4u, &rejected);
    REQUIRE(stored == 0u);
    REQUIRE(rejected == 1u);
    return true;
}

static bool control_map_reject_case(void) {
    char hex[BALLERCADE_SHA1_HEX_CHARS + 1];
    make_hex(hex, 3u);
    char short_hash[20];
    memcpy(short_hash, hex, sizeof(short_hash) - 1u);
    short_hash[sizeof(short_hash) - 1u] = '\0';
    char non_hex[BALLERCADE_SHA1_HEX_CHARS + 1];
    memcpy(non_hex, hex, sizeof(non_hex));
    non_hex[0] = 'g';
    char upper_hex[BALLERCADE_SHA1_HEX_CHARS + 1];
    memcpy(upper_hex, hex, sizeof(upper_hex));
    upper_hex[0] = 'A';

    char line[1024];
    int written;

    written = snprintf(line, sizeof(line), "sha1 %s nope\n", hex);
    REQUIRE(written > 0 && (size_t)written < sizeof(line));
    REQUIRE(rejects_one(line));

    written = snprintf(line, sizeof(line), "sha1 %s default\n", short_hash);
    REQUIRE(written > 0 && (size_t)written < sizeof(line));
    REQUIRE(rejects_one(line));

    written = snprintf(line, sizeof(line), "sha1 %s default\n", non_hex);
    REQUIRE(written > 0 && (size_t)written < sizeof(line));
    REQUIRE(rejects_one(line));

    written = snprintf(line, sizeof(line), "sha1 %s default\n", upper_hex);
    REQUIRE(written > 0 && (size_t)written < sizeof(line));
    REQUIRE(rejects_one(line));

    written = snprintf(line, sizeof(line), "SHA1 %s default\n", hex);
    REQUIRE(written > 0 && (size_t)written < sizeof(line));
    REQUIRE(rejects_one(line));

    written = snprintf(line, sizeof(line), "sha1 %s\n", hex);
    REQUIRE(written > 0 && (size_t)written < sizeof(line));
    REQUIRE(rejects_one(line));

    written = snprintf(line, sizeof(line), "sha1 %s default extra\n", hex);
    REQUIRE(written > 0 && (size_t)written < sizeof(line));
    REQUIRE(rejects_one(line));

    /* A line longer than the 256-byte bound is rejected even if it looks like
       a comment or has trailing padding. */
    written = snprintf(line, sizeof(line), "sha1 %s default", hex);
    REQUIRE(written > 0 && (size_t)written < sizeof(line));
    size_t base = (size_t)written;
    for (size_t i = base; i < 300u; i++) line[i] = ' ';
    line[300] = '\n';
    line[301] = '\0';
    REQUIRE(rejects_one(line));

    /* The bound applies to comments too: an over-long comment is rejected
       rather than silently ignored. */
    line[0] = '#';
    for (size_t i = 1u; i < 300u; i++) line[i] = ' ';
    line[300] = '\n';
    line[301] = '\0';
    REQUIRE(rejects_one(line));

    /* A malformed line does not stop the valid lines that follow it. */
    char mixed[512];
    written = snprintf(mixed, sizeof(mixed), "garbage\nsha1 %s default\n", hex);
    REQUIRE(written > 0 && (size_t)written < sizeof(mixed));
    ballercade_control_map_entry entries[4];
    size_t rejected = 0u;
    size_t stored = ballercade_control_map_parse(mixed, (size_t)written, entries, 4u,
                                                 &rejected);
    REQUIRE(stored == 1u && rejected == 1u);
    REQUIRE(strcmp(entries[0].preset_id, "default") == 0);
    return true;
}

static bool control_resolve_case(const char *cart_path) {
    uint8_t cart[IMAGE_8K_BYTES];
    REQUIRE(read_exact(cart_path, cart, sizeof(cart)));
    ballercade_cart_identity cart_identity;
    REQUIRE(ballercade_identity_compute((ballercade_span){cart, sizeof(cart)},
                                        &cart_identity));
    char cart_hex[BALLERCADE_SHA1_HEX_CHARS + 1];
    ballercade_identity_hex(&cart_identity, cart_hex);

    char other_hex[BALLERCADE_SHA1_HEX_CHARS + 1];
    make_hex(other_hex, 7u);
    ballercade_control_map_entry entries[2] = {
        {other_hex, "default"},
        {cart_hex, "default"}
    };

    /* A known option id wins over everything. */
    ballercade_preset_reason reason = BALLERCADE_PRESET_REASON_FALLBACK;
    const ballercade_preset *preset =
        ballercade_preset_resolve(&cart_identity, "default", entries, 2u, &reason);
    REQUIRE(preset != NULL && strcmp(preset->id, "default") == 0);
    REQUIRE(reason == BALLERCADE_PRESET_REASON_OPTION);

    /* auto falls through to the map. */
    preset = ballercade_preset_resolve(&cart_identity, BALLERCADE_CONTROL_OPTION_AUTO,
                                       entries, 2u, &reason);
    REQUIRE(preset != NULL);
    REQUIRE_MARKED(CONTROL_OVERRIDE_ORACLE, reason == BALLERCADE_PRESET_REASON_MAP);

    /* Without a map match the shipped table supplies the preset. */
    preset = ballercade_preset_resolve(&cart_identity, NULL, entries, 1u, &reason);
    REQUIRE(preset != NULL);
    REQUIRE(reason == BALLERCADE_PRESET_REASON_IDENTITY);

    /* An unknown cart with no map entry falls back, and an unknown option id
       is reported rather than silently treated as auto. */
    uint8_t unknown_bytes[64];
    fill_pattern(unknown_bytes, sizeof(unknown_bytes));
    ballercade_cart_identity unknown_identity;
    REQUIRE(ballercade_identity_compute((ballercade_span){unknown_bytes,
                                                          sizeof(unknown_bytes)},
                                        &unknown_identity));
    preset = ballercade_preset_resolve(&unknown_identity, NULL, entries, 2u, &reason);
    REQUIRE(preset != NULL);
    REQUIRE(reason == BALLERCADE_PRESET_REASON_FALLBACK);
    preset = ballercade_preset_resolve(&unknown_identity, "stale", entries, 2u, &reason);
    REQUIRE(preset != NULL);
    REQUIRE(reason == BALLERCADE_PRESET_REASON_OPTION_UNKNOWN);

    /* A known option id still wins for an unknown cart. */
    preset = ballercade_preset_resolve(&unknown_identity, "default", NULL, 0u, &reason);
    REQUIRE(preset != NULL);
    REQUIRE(reason == BALLERCADE_PRESET_REASON_OPTION);

    /* Negative control: an unknown 4 KiB cart has no shipped row and resolves
       to the safe default with the fallback reason. Every expected value is a
       literal or a NULL, never a value produced by the module. */
    uint8_t unknown_4k[IMAGE_4K_BYTES];
    memset(unknown_4k, 0xa5, sizeof(unknown_4k));
    ballercade_cart_identity unknown_4k_identity;
    REQUIRE(ballercade_identity_compute((ballercade_span){unknown_4k, sizeof(unknown_4k)},
                                        &unknown_4k_identity));
    REQUIRE_MARKED(CONTROL_FALLBACK_ORACLE,
                   ballercade_control_lookup(&unknown_4k_identity) == NULL);
    preset = ballercade_preset_resolve(&unknown_4k_identity, NULL, NULL, 0u, &reason);
    REQUIRE_MARKED(CONTROL_FALLBACK_ORACLE,
                   preset != NULL && strcmp(preset->id, "default") == 0);
    REQUIRE_MARKED(CONTROL_FALLBACK_ORACLE, reason == BALLERCADE_PRESET_REASON_FALLBACK);

    /* NULL inputs and a NULL reason pointer are safe. */
    preset = ballercade_preset_resolve(NULL, NULL, NULL, 0u, &reason);
    REQUIRE(preset != NULL);
    REQUIRE(reason == BALLERCADE_PRESET_REASON_FALLBACK);
    preset = ballercade_preset_resolve(NULL, NULL, NULL, 0u, NULL);
    REQUIRE(preset != NULL);
    preset = ballercade_preset_resolve(&cart_identity, NULL, NULL, 0u, &reason);
    REQUIRE(preset != NULL);
    REQUIRE(reason == BALLERCADE_PRESET_REASON_IDENTITY);

    /* Every reason has a stable name. */
    REQUIRE(strcmp(ballercade_preset_reason_name(BALLERCADE_PRESET_REASON_OPTION),
                   "option") == 0);
    REQUIRE(strcmp(ballercade_preset_reason_name(BALLERCADE_PRESET_REASON_OPTION_UNKNOWN),
                   "option-unknown") == 0);
    REQUIRE(strcmp(ballercade_preset_reason_name(BALLERCADE_PRESET_REASON_MAP), "map") == 0);
    REQUIRE(strcmp(ballercade_preset_reason_name(BALLERCADE_PRESET_REASON_IDENTITY),
                   "identity") == 0);
    REQUIRE(strcmp(ballercade_preset_reason_name(BALLERCADE_PRESET_REASON_FALLBACK),
                   "fallback") == 0);
    return true;
}

int main(int argc, char **argv) {
    const char *case_name = NULL;
    const char *cart_path = NULL;
    const char *pin_path = NULL;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--case") == 0 && i + 1 < argc) case_name = argv[++i];
        else if (strcmp(argv[i], "--cart") == 0 && i + 1 < argc) cart_path = argv[++i];
        else if (strcmp(argv[i], "--pin") == 0 && i + 1 < argc) pin_path = argv[++i];
        else { fprintf(stderr, "unknown test argument\n"); return 2; }
    }
    if (case_name == NULL || cart_path == NULL || pin_path == NULL) {
        fprintf(stderr, "test requires --case, --cart and --pin\n");
        return 2;
    }
    bool ok = false;
    if (strcmp(case_name, "sha1") == 0) ok = sha1_case(cart_path);
    else if (strcmp(case_name, "identity") == 0) ok = identity_case();
    else if (strcmp(case_name, "identity_fixtures") == 0) ok = identity_fixtures(cart_path);
    else if (strcmp(case_name, "table_provenance") == 0) ok = table_provenance(pin_path);
    else if (strcmp(case_name, "preset_default") == 0) ok = preset_default_case();
    else if (strcmp(case_name, "preset_validate") == 0) ok = preset_validate_case();
    else if (strcmp(case_name, "preset_port") == 0) ok = preset_port_case();
    else if (strcmp(case_name, "control_map_parse") == 0) ok = control_map_parse_case();
    else if (strcmp(case_name, "control_map_reject") == 0) ok = control_map_reject_case();
    else if (strcmp(case_name, "control_resolve") == 0) ok = control_resolve_case(cart_path);
    else { fprintf(stderr, "unknown test case\n"); return 2; }
    if (!ok) return 1;
    printf("%s: passed\n", case_name);
    return 0;
}
