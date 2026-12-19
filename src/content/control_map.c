#include "content.h"

#include <string.h>

/* Pure local-map parser and precedence resolver: no IO, no allocation and no
   libretro symbols. The adapter owns the file read and the warning log. */

static bool is_space(char character) {
    return character == ' ' || character == '\t';
}

static bool is_lower_hex(const char *text) {
    for (size_t i = 0u; i < BALLERCADE_SHA1_HEX_CHARS; i++) {
        char character = text[i];
        if (!((character >= '0' && character <= '9') ||
              (character >= 'a' && character <= 'f')))
            return false;
    }
    return true;
}

size_t ballercade_control_map_parse(char *text, size_t length,
                                    ballercade_control_map_entry *entries,
                                    size_t capacity, size_t *rejected_lines) {
    size_t stored = 0u;
    size_t rejected = 0u;
    if (text == NULL) {
        if (rejected_lines != NULL) *rejected_lines = 0u;
        return 0u;
    }
    /* A NULL destination stores nothing; valid lines then count as rejected,
       the same as a zero capacity. */
    if (entries == NULL) capacity = 0u;

    size_t position = 0u;
    while (position < length) {
        size_t start = position;
        size_t end = position;
        while (end < length && text[end] != '\n') end++;
        size_t line_end = end;
        if (line_end > start && text[line_end - 1u] == '\r') line_end--;
        bool too_long = line_end - start > BALLERCADE_CONTROL_MAP_LINE_BYTES;

        size_t first = start;
        while (first < line_end && is_space(text[first])) first++;
        size_t last = line_end;
        while (last > first && is_space(text[last - 1u])) last--;
        bool blank = first == last;
        bool comment = !blank && text[first] == '#';
        bool parseable = !blank && !comment;

        bool accepted = false;
        if (!too_long && parseable) {
            size_t token_start[4] = {0u, 0u, 0u, 0u};
            size_t token_end[4] = {0u, 0u, 0u, 0u};
            size_t token_count = 0u;
            size_t cursor = first;
            while (cursor < last) {
                while (cursor < last && is_space(text[cursor])) cursor++;
                if (cursor >= last) break;
                size_t token_begin = cursor;
                while (cursor < last && !is_space(text[cursor])) cursor++;
                if (token_count < 4u) {
                    token_start[token_count] = token_begin;
                    token_end[token_count] = cursor;
                }
                token_count++;
            }
            if (token_count == 3u &&
                token_end[0] - token_start[0] == 4u &&
                memcmp(text + token_start[0], "sha1", 4u) == 0 &&
                token_end[1] - token_start[1] == BALLERCADE_SHA1_HEX_CHARS &&
                is_lower_hex(text + token_start[1]) &&
                token_end[2] > token_start[2]) {
                size_t digest_start = token_start[1];
                size_t id_start = token_start[2];
                /* Terminate in place; id_end is at most `length`, which the
                   caller guarantees is writable. */
                text[token_end[1]] = '\0';
                text[token_end[2]] = '\0';
                const ballercade_preset *preset =
                    ballercade_preset_find(text + id_start);
                if (preset != NULL && stored < capacity) {
                    entries[stored].sha1_hex = text + digest_start;
                    entries[stored].preset_id = text + id_start;
                    stored++;
                    accepted = true;
                }
            }
        }
        /* The length bound applies before the comment/blank classification, so
           an over-long comment or blank line is rejected, not silently
           ignored. */
        if (too_long || (parseable && !accepted)) rejected++;
        position = end < length ? end + 1u : length;
    }

    if (rejected_lines != NULL) *rejected_lines = rejected;
    return stored;
}

const char *ballercade_preset_reason_name(ballercade_preset_reason reason) {
    switch (reason) {
        case BALLERCADE_PRESET_REASON_OPTION: return "option";
        case BALLERCADE_PRESET_REASON_OPTION_UNKNOWN: return "option-unknown";
        case BALLERCADE_PRESET_REASON_MAP: return "map";
        case BALLERCADE_PRESET_REASON_IDENTITY: return "identity";
        case BALLERCADE_PRESET_REASON_FALLBACK: return "fallback";
    }
    return "fallback";
}

const ballercade_preset *ballercade_preset_resolve(
    const ballercade_cart_identity *identity, const char *option_value,
    const ballercade_control_map_entry *entries, size_t entry_count,
    ballercade_preset_reason *reason) {
    const ballercade_preset *chosen = NULL;
    ballercade_preset_reason why = BALLERCADE_PRESET_REASON_FALLBACK;
    bool unknown_option = false;

    if (option_value != NULL &&
        strcmp(option_value, BALLERCADE_CONTROL_OPTION_AUTO) != 0) {
        chosen = ballercade_preset_find(option_value);
        if (chosen != NULL) why = BALLERCADE_PRESET_REASON_OPTION;
        else unknown_option = true;
    }

    /* The map compares hex only and never re-hashes. The last matching line
       wins, so a later entry overrides an earlier one. */
    if (chosen == NULL && identity != NULL && entries != NULL) {
        char hex[BALLERCADE_SHA1_HEX_CHARS + 1];
        ballercade_identity_hex(identity, hex);
        for (size_t i = 0u; i < entry_count; i++) {
            if (entries[i].sha1_hex == NULL || entries[i].preset_id == NULL) continue;
            if (strcmp(entries[i].sha1_hex, hex) != 0) continue;
            const ballercade_preset *found =
                ballercade_preset_find(entries[i].preset_id);
            if (found != NULL) {
                chosen = found;
                why = BALLERCADE_PRESET_REASON_MAP;
            }
        }
    }

    if (chosen == NULL && identity != NULL) {
        const ballercade_control_row *row = ballercade_control_lookup(identity);
        if (row != NULL) {
            const ballercade_preset *found =
                ballercade_preset_find(row->preset_id);
            if (found != NULL) {
                chosen = found;
                why = BALLERCADE_PRESET_REASON_IDENTITY;
            }
        }
    }

    if (chosen == NULL) {
        chosen = ballercade_preset_default();
        why = unknown_option ? BALLERCADE_PRESET_REASON_OPTION_UNKNOWN
                             : BALLERCADE_PRESET_REASON_FALLBACK;
    }
    if (reason != NULL) *reason = why;
    return chosen;
}
