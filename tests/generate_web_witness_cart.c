/* Writes the web module's looping input witness cartridge.

   usage: ballercade_web_witness_cart_generator SIZE OUTPUT
   SIZE is 2048, 4096 or 8192. */
#include "libfuturo_web_witness.h"

#include <stdio.h>
#include <string.h>

int main(int argc, char **argv) {
  static uint8_t cart[INPUT_WITNESS_CART_BYTES];
  size_t bytes = 0;
  FILE *file;
  if (argc == 3 && strcmp(argv[1], "2048") == 0) {
    bytes = INPUT_WITNESS_CART_MIN_BYTES;
  } else if (argc == 3 && strcmp(argv[1], "4096") == 0) {
    bytes = INPUT_WITNESS_CART_4K_BYTES;
  } else if (argc == 3 && strcmp(argv[1], "8192") == 0) {
    bytes = INPUT_WITNESS_CART_BYTES;
  } else {
    (void)fputs(
        "usage: ballercade_web_witness_cart_generator 2048|4096|8192 OUTPUT\n",
        stderr);
    return 2;
  }
  if (!libfuturo_web_witness_cart(cart, bytes)) {
    (void)fputs("cannot build the witness cartridge\n", stderr);
    return 1;
  }
  file = fopen(argv[2], "wb");
  if (file == NULL) {
    (void)fprintf(stderr, "cannot open %s for writing\n", argv[2]);
    return 1;
  }
  if (fwrite(cart, 1u, bytes, file) != bytes) {
    (void)fprintf(stderr, "cannot write %s\n", argv[2]);
    (void)fclose(file);
    return 1;
  }
  if (fclose(file) != 0) {
    (void)fprintf(stderr, "cannot close %s\n", argv[2]);
    return 1;
  }
  return 0;
}
