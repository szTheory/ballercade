#ifndef BALLERCADE_TESTS_LIBFUTURO_WEB_WITNESS_H
#define BALLERCADE_TESTS_LIBFUTURO_WEB_WITNESS_H

/* The web module's input witness: the input witness cartridge with its ending
   replaced by a jump back to the first IN instruction. The twelve input ports
   are then copied to screen memory for as long as the program runs, so every
   frame shows the input it was advanced with. Where the base program writes its
   done marker, this one shows the last byte of the cartridge, which holds the
   same value: a loader that drops the end of the image shows 0xff instead.
   input_witness_cart.h stays straight-line for its other users. Shared by the
   web adapter tests and the web fixture generator. */

#include "input_witness_cart.h"

enum { LIBFUTURO_WEB_WITNESS_BOOT_BYTES = 8192 };

/* A boot image that only jumps to the cartridge at 0x2000. */
static inline void libfuturo_web_witness_boot(
    uint8_t firmware[LIBFUTURO_WEB_WITNESS_BOOT_BYTES]) {
  memset(firmware, 0, LIBFUTURO_WEB_WITNESS_BOOT_BYTES);
  firmware[0] = 0xc3; /* JP 0x2000. */
  firmware[2] = 0x20;
}

/* Build the looping witness at 2, 4 or 8 KiB. Returns 1 on success, and 0 for
   an unaccepted size or a base program that no longer ends as expected. */
static inline int libfuturo_web_witness_cart(uint8_t *cart, size_t bytes) {
  /* LD A,0xa5; LD (0x400c),A; JR to itself. */
  static const uint8_t tail[] = {0x3e, 0xa5, 0x32, 0x0c, 0x40, 0x18, 0xfe};
  static const uint8_t first_in[] = {0xdb, 0x10}; /* IN A,(0x10). */
  size_t target = 0;
  size_t done = 0; /* Where the replaced ending starts. */
  size_t end;
  unsigned last;
  if (!input_witness_cart_build(cart, bytes)) return 0;
  for (size_t at = 0; at + sizeof(tail) <= bytes; at++) {
    if (target == 0 && memcmp(cart + at, first_in, sizeof(first_in)) == 0) {
      target = at;
    }
    if (memcmp(cart + at, tail, sizeof(tail)) == 0) {
      done = at;
      break;
    }
  }
  /* The new ending is eight bytes. A relative jump reaches back at most 128
     bytes from the byte after it. */
  end = done + 8u;
  if (target == 0 || done == 0 || end - target > 128) return 0;
  last = 0x2000u + (unsigned)bytes - 1u;
  cart[bytes - 1u] = INPUT_WITNESS_DONE_VALUE;
  cart[done] = 0x3a; /* LD A,(last). */
  cart[done + 1u] = (uint8_t)last;
  cart[done + 2u] = (uint8_t)(last >> 8u);
  cart[done + 3u] = 0x32; /* LD (0x400c),A. */
  cart[done + 4u] = 0x0c;
  cart[done + 5u] = 0x40;
  cart[done + 6u] = 0x18; /* JR target. */
  cart[done + 7u] = (uint8_t)(0x100u - (unsigned)(end - target));
  return 1;
}

#endif
