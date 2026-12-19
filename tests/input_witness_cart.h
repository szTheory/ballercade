#ifndef BALLERCADE_TESTS_INPUT_WITNESS_CART_H
#define BALLERCADE_TESTS_INPUT_WITNESS_CART_H

/* The input witness cartridge: a straight-line program that copies the twelve
   input ports to screen memory so the provider's device mapping is
   guest-visible.

   It sets palette indices 1, 2 and 3 to intensities 2, 4 and 7, then for each
   of the twelve ports 0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x1c,
   0x1d, 0x1e and 0x1f executes IN A,(port) and LD (0x4000 + index),A. It writes
   the done marker 0xa5 at 0x400c last and spins. The program is straight-line
   and does not depend on interrupts, so it completes in the first frame.

   Screen offsets 0-3 hold the four digital port bytes, 4-7 the four keypad
   column bytes and 8-11 the four rotary bytes. The header includes nothing
   from the public API so the v2 consumer and a native comparison can both use
   it. */

#include <stddef.h>
#include <stdint.h>
#include <string.h>

enum {
    INPUT_WITNESS_CART_MIN_BYTES = 2048,
    INPUT_WITNESS_CART_4K_BYTES = 4096,
    INPUT_WITNESS_CART_BYTES = 8192,
    INPUT_WITNESS_PORT_COUNT = 12,
    INPUT_WITNESS_SCREEN_BASE = 0x4000,
    INPUT_WITNESS_DONE_OFFSET = 12,
    INPUT_WITNESS_DONE_VALUE = 0xa5
};

/* The I/O port whose byte is stored at screen offset `index`. */
static inline unsigned input_witness_cart_port(unsigned index) {
    static const unsigned ports[INPUT_WITNESS_PORT_COUNT] = {
        0x10u, 0x11u, 0x12u, 0x13u, 0x14u, 0x15u,
        0x16u, 0x17u, 0x1cu, 0x1du, 0x1eu, 0x1fu};
    return ports[index];
}

/* The screen offset that holds the byte read from `index`. */
static inline size_t input_witness_cart_port_offset(unsigned index) {
    return (size_t)index;
}

/* Build the witness cart at one of the three accepted sizes. Returns 1 on
   success and 0 for a NULL destination or an unaccepted size. */
static inline int input_witness_cart_build(uint8_t *cart, size_t bytes) {
    static const uint8_t program[] = {
        0xf3,                         /* DI. */
        0x31, 0x00, 0x50,             /* LD SP, 0x5000. */
        0x3e, 0x02, 0xd3, 0x01,       /* Palette index 1, intensity 2. */
        0x3e, 0x04, 0xd3, 0x02,       /* Palette index 2, intensity 4. */
        0x3e, 0x07, 0xd3, 0x03,       /* Palette index 3, intensity 7. */
        0xdb, 0x10, 0x32, 0x00, 0x40, /* IN 0x10 -> 0x4000. */
        0xdb, 0x11, 0x32, 0x01, 0x40,
        0xdb, 0x12, 0x32, 0x02, 0x40,
        0xdb, 0x13, 0x32, 0x03, 0x40,
        0xdb, 0x14, 0x32, 0x04, 0x40,
        0xdb, 0x15, 0x32, 0x05, 0x40,
        0xdb, 0x16, 0x32, 0x06, 0x40,
        0xdb, 0x17, 0x32, 0x07, 0x40,
        0xdb, 0x1c, 0x32, 0x08, 0x40,
        0xdb, 0x1d, 0x32, 0x09, 0x40,
        0xdb, 0x1e, 0x32, 0x0a, 0x40,
        0xdb, 0x1f, 0x32, 0x0b, 0x40,
        0x3e, 0xa5, 0x32, 0x0c, 0x40, /* Done marker at 0x400c. */
        0x18, 0xfe                    /* JR to itself. */
    };
    if (cart == NULL) return 0;
    if (bytes != (size_t)INPUT_WITNESS_CART_MIN_BYTES &&
        bytes != (size_t)INPUT_WITNESS_CART_4K_BYTES &&
        bytes != (size_t)INPUT_WITNESS_CART_BYTES) {
        return 0;
    }
    memset(cart, 0, bytes);
    memcpy(cart, program, sizeof(program));
    return 1;
}

#endif
