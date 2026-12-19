#include "content.h"

#include <string.h>

#define BALLERCADE_TABLE_ROW(size_value, sha1_text, short_name, description_text, \
                             preset_text, clone_text, provenance_text)          \
    { (size_value), (sha1_text), (short_name), (description_text),             \
      (preset_text), (clone_text), (provenance_text) },

static const ballercade_control_row rows[] = {
#include "control_table.inc"
};

#undef BALLERCADE_TABLE_ROW

size_t ballercade_control_row_count(void) {
    return sizeof(rows) / sizeof(rows[0]);
}

const ballercade_control_row *ballercade_control_row_at(size_t index) {
    if (index >= ballercade_control_row_count()) return NULL;
    return &rows[index];
}

const ballercade_control_row *ballercade_control_lookup(
    const ballercade_cart_identity *identity) {
    if (identity == NULL) return NULL;
    char hex[BALLERCADE_SHA1_HEX_CHARS + 1];
    ballercade_identity_hex(identity, hex);
    for (size_t i = 0; i < ballercade_control_row_count(); i++) {
        if (rows[i].size == identity->size && strcmp(rows[i].sha1_hex, hex) == 0)
            return &rows[i];
    }
    return NULL;
}

const ballercade_control_row *ballercade_control_find_shortname(
    const char *shortname) {
    if (shortname == NULL) return NULL;
    for (size_t i = 0; i < ballercade_control_row_count(); i++) {
        if (strcmp(rows[i].shortname, shortname) == 0) return &rows[i];
    }
    return NULL;
}
