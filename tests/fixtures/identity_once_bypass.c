/* Negative control for tests/check_identity_once.cmake.
   One real call is visible, and two more sit on the same line as a string
   containing a comment opener. A stripper that is not string-literal aware
   hides the latter two and sees only one call; a string-aware stripper sees
   all three and refuses the file. This fixture is scanned as text, never
   compiled. */

#include <stdbool.h>

typedef struct test_span {
    int size;
} test_span;

typedef struct test_identity {
    int size;
} test_identity;

void retro_load_game(void) {
    test_span cart = {0};
    test_identity identity = {0};
    (void)ballercade_identity_compute(cart, &identity);
    { const char *u = "http://example.invalid"; (void)ballercade_identity_compute(cart, &identity); (void)u; }
    { const char *v = "/*"; (void)ballercade_identity_compute(cart, &identity); const char *w = "*/"; (void)v; (void)w; }
}
