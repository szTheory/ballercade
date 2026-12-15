#ifndef BALLERCADE_TESTS_GRAPHICS_CART_H
#define BALLERCADE_TESTS_GRAPHICS_CART_H

/* The shared graphics cartridge and its literal per-frame expectations.

   The cart sets palette, tone and the expand register, enables a scanline
   interrupt, and from the handler draws three Magic writes with expansion,
   shift, flop and XOR each frame. This header includes nothing from the public
   API header so the Libretro test, the native runner dump, the libfuturo
   consumer and a reference comparison can all include it.

   The expected bytes are derived by hand from the documented transforms and are
   never regenerated from candidate output:
     Register 0x08 maps source bit 0 to color 0 and source bit 1 to color 2.
     Control 0x69 is expand, shift 1, flop, XOR.
     First write 0xb5: the high nibble expands to 0x8a, shift 1 gives 0x22, flop
       gives 0x88, XOR over the 0xc0 background gives 0x48.
     Second write: the low nibble expands to 0x22, shift 1 pulls in the carry
       0x8a giving 0x88, flop gives 0x22, XOR over 0x00 leaves 0x22.
     Flush write of 0x00: expands to 0x00, shift 1 pulls in carry 0x22 giving
       0x80, flop gives 0x02.
     The collision value 0x01 is the sticky low-nibble flag from the first write;
       the later writes clear bits 4 to 7 and leave bit 0 until port 0x08 is read. */

#include <stddef.h>
#include <stdint.h>
#include <string.h>

enum {
    GRAPHICS_CART_BYTES = 8192,
    GRAPHICS_CART_VECTOR_OFFSET = 0x100,
    GRAPHICS_CART_HANDLER_OFFSET = 0x180,
    GRAPHICS_SCREEN_BASE = 0x4000,
    GRAPHICS_SCREEN_ROW_BYTES = 40,
    GRAPHICS_VISIBLE_BYTES = 4080, /* 102 rows of 40 bytes. */
    /* Confirmed from the handler: LD HL with this address, then INC (HL), so
       screen byte 3 of row 0 holds the number of interrupts taken, which equals
       the frame number at the end of each frame. */
    GRAPHICS_COUNTER_ADDRESS = 0x4003,
    GRAPHICS_COLLISION_ADDRESS = 0x4028,
    GRAPHICS_COLLISION_VALUE = 0x01,
    GRAPHICS_TONE_STEP = 546,
    GRAPHICS_FRAMES = 3
};

static inline void graphics_cart_build(uint8_t *cart) {
    static const uint8_t startup[] = {
        0x31, 0x00, 0x50,             /* LD SP, 0x5000, below the visible rows. */
        0x3e, 0x02, 0xd3, 0x01,       /* Palette index 1, intensity 2. */
        0x3e, 0x04, 0xd3, 0x02,       /* Palette index 2, intensity 4. */
        0x3e, 0x07, 0xd3, 0x03,       /* Palette index 3, intensity 7. */
        0x3e, 0x1f, 0xd3, 0x10,       /* Tone A master. */
        0x3e, 0x03, 0xd3, 0x11,       /* Tone A divider. */
        0x3e, 0x08, 0xd3, 0x19,       /* Expand 0 to color 0 and 1 to color 2. */
        0x3e, 0x21, 0xed, 0x47,       /* LD I, 0x21 (via A). */
        0xed, 0x5e,                   /* IM 2. */
        0x3e, 0x00, 0xd3, 0x0d,       /* Vector at 0x2100. */
        0x3e, 0x28, 0xd3, 0x0f,       /* Home line 40. */
        0x3e, 0x08, 0xd3, 0x0e,       /* Enable scanline IRQ. */
        0xfb, 0x76, 0x18, 0xfc        /* EI, HALT, back to EI. */
    };
    static const uint8_t vector[] = {0x80, 0x21}; /* Handler at 0x2180. */
    static const uint8_t handler[] = {
        0x21, GRAPHICS_COUNTER_ADDRESS & 0xff, GRAPHICS_COUNTER_ADDRESS >> 8,
        0x34,                         /* Count interrupts. */
        0x7e, 0xd3, 0x16,             /* Tone A volume is the count. */
        0x3e, 0xc0, 0x32, 0x00, 0x40, /* Reset the background: c0 00 00. */
        0xaf, 0x32, 0x01, 0x40, 0x32, 0x02, 0x40,
        0x3e, 0x69, 0xd3, 0x0c,       /* Expand, shift 1, flop, XOR. */
        0x3e, 0xb5, 0x32, 0x00, 0x00, 0x32, 0x01, 0x00, /* Two Magic writes. */
        0xaf, 0x32, 0x02, 0x00,       /* Flush the shift carry. */
        0xdb, 0x08, 0x32, GRAPHICS_COLLISION_ADDRESS & 0xff,
        GRAPHICS_COLLISION_ADDRESS >> 8, /* Collision register to row 1. */
        0xfb, 0xed, 0x4d              /* EI, RETI. */
    };
    memset(cart, 0, GRAPHICS_CART_BYTES);
    memcpy(cart, startup, sizeof(startup));
    memcpy(cart + GRAPHICS_CART_VECTOR_OFFSET, vector, sizeof(vector));
    memcpy(cart + GRAPHICS_CART_HANDLER_OFFSET, handler, sizeof(handler));
}

/* Expected screen byte at `offset` from the screen base at the end of frame
   number `frame`. Offsets at or above GRAPHICS_VISIBLE_BYTES are not claimed:
   the last 16 screen bytes receive the interrupt's stack pushes because the
   program sets SP to 0x5000. */
static inline uint8_t graphics_cart_expected_byte(unsigned frame, unsigned offset) {
    static const uint8_t drawn[] = {0x48, 0x22, 0x02};
    if (offset >= (unsigned)GRAPHICS_VISIBLE_BYTES) return 0u;
    if (offset < sizeof(drawn)) return drawn[offset];
    if (offset == (unsigned)(GRAPHICS_COUNTER_ADDRESS - GRAPHICS_SCREEN_BASE))
        return (uint8_t)frame;
    if (offset == (unsigned)(GRAPHICS_COLLISION_ADDRESS - GRAPHICS_SCREEN_BASE))
        return (uint8_t)GRAPHICS_COLLISION_VALUE;
    return 0u;
}

static inline int graphics_cart_expected_peak_sample(unsigned frame) {
    return (int)frame * GRAPHICS_TONE_STEP;
}


/* Polled cart: the same drawing as the interrupt cart without any interrupt.

   The pinned MAME home driver never delivers the programmed interrupt vector,
   so a straight-line program is the one both machines can run. Interrupts stay
   disabled from reset. It sets the palette and expand registers, makes the
   same three Magic writes under control 0x69, reads port 0x08 once into the
   stored copy at 0x4028, writes the done marker 0xa5 at 0x4004 last, then
   spins. Its bytes are hand derived by the same derivation as the interrupt
   cart (first write 0xb5 gives 0x48 over the 0xc0 background, second write
   0x22, flush write 0x02, collision copy 0x01) and never regenerated from
   candidate output. */
enum {
    POLLED_CART_BYTES = 8192,
    POLLED_DONE_ADDRESS = 0x4004,
    POLLED_DONE_VALUE = 0xa5,
    POLLED_FRAMES = 1
};

static inline void polled_cart_build(uint8_t *cart) {
    static const uint8_t program[] = {
        0xf3,                         /* DI. */
        0x31, 0x00, 0x50,             /* LD SP, 0x5000. */
        0x3e, 0x02, 0xd3, 0x01,       /* Palette index 1, intensity 2. */
        0x3e, 0x04, 0xd3, 0x02,       /* Palette index 2, intensity 4. */
        0x3e, 0x07, 0xd3, 0x03,       /* Palette index 3, intensity 7. */
        0x3e, 0x08, 0xd3, 0x19,       /* Expand 0 to color 0 and 1 to color 2. */
        0x3e, 0xc0, 0x32, 0x00, 0x40, /* Reset the background: c0 00 00. */
        0xaf, 0x32, 0x01, 0x40, 0x32, 0x02, 0x40,
        0x3e, 0x69, 0xd3, 0x0c,       /* Expand, shift 1, flop, XOR. */
        0x3e, 0xb5, 0x32, 0x00, 0x00, 0x32, 0x01, 0x00, /* Two Magic writes. */
        0xaf, 0x32, 0x02, 0x00,       /* Flush the shift carry. */
        0xdb, 0x08, 0x32, 0x28, 0x40, /* Collision register to row 1. */
        0x3e, 0xa5, 0x32, 0x04, 0x40, /* Done marker, the last data write. */
        0x18, 0xfe                    /* JR to itself. */
    };
    memset(cart, 0, POLLED_CART_BYTES);
    memcpy(cart, program, sizeof(program));
}

/* Expected screen byte at `offset` from the screen base once the polled cart
   has finished. Offsets at or above 4080 are not claimed. */
static inline uint8_t polled_cart_expected_byte(unsigned offset) {
    static const uint8_t drawn[] = {0x48, 0x22, 0x02};
    if (offset >= (unsigned)GRAPHICS_VISIBLE_BYTES) return 0u;
    if (offset < sizeof(drawn)) return drawn[offset];
    if (offset == (unsigned)(POLLED_DONE_ADDRESS - GRAPHICS_SCREEN_BASE))
        return (uint8_t)POLLED_DONE_VALUE;
    if (offset == (unsigned)(GRAPHICS_COLLISION_ADDRESS - GRAPHICS_SCREEN_BASE))
        return (uint8_t)GRAPHICS_COLLISION_VALUE;
    return 0u;
}

#endif
