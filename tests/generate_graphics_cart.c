#include "graphics_cart.h"

#include <stdio.h>
#include <string.h>

int main(int argc, char **argv) {
    int polled = 0;
    if (argc == 3 && strcmp(argv[1], "--polled") == 0) {
        polled = 1;
    } else if (argc != 2) {
        fputs("usage: ballercade_graphics_cart_generator [--polled] OUTPUT\n", stderr);
        return 2;
    }
    const char *output = argv[argc - 1];
    uint8_t cart[GRAPHICS_CART_BYTES];
    if (polled) {
        polled_cart_build(cart);
    } else {
        graphics_cart_build(cart);
    }
    FILE *file = fopen(output, "wb");
    if (file == NULL) {
        fprintf(stderr, "cannot open %s for writing\n", output);
        return 1;
    }
    if (fwrite(cart, 1u, sizeof(cart), file) != sizeof(cart)) {
        fprintf(stderr, "cannot write %s\n", output);
        (void)fclose(file);
        return 1;
    }
    if (fclose(file) != 0) {
        fprintf(stderr, "cannot close %s\n", output);
        return 1;
    }
    return 0;
}
