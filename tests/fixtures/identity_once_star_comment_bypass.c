/* Negative control for tests/check_identity_once.cmake (CR-03).
   The first block comment below is terminated by extra stars (star star
   slash) and contains an apostrophe; the second block comment supplies the
   matching apostrophe. A stripper that accepts only a single-star terminator
   leaves both comments in the text, so the character-literal alternative spans
   from one apostrophe to the other and deletes the real call between them,
   leaving a single call that the guard accepts. This fixture is scanned as
   text, never compiled. */

#include <stdbool.h>

typedef struct test_span {
    int size;
} test_span;

typedef struct test_identity {
    int size;
} test_identity;

RETRO_API bool retro_load_game(const void *game) {
    test_span cart = {0};
    test_identity identity = {0};
    (void)game;
    (void)ballercade_identity_compute(cart, &identity);
    /* it's **/
    (void)ballercade_identity_compute(cart, &identity);
    /* don't */
    return true;
}

RETRO_API void retro_run(void) { }
RETRO_API void retro_reset(void) { }
RETRO_API void retro_unload_game(void) { }
RETRO_API void retro_deinit(void) { }
