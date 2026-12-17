#ifndef BALLERCADE_MACHINE_DEBUG_H
#define BALLERCADE_MACHINE_DEBUG_H

/* Internal, not installed and not part of the host contract. Only the separate
   ballercade_machine_debug library defines the accessor; the shipped library,
   the Libretro module and the libfuturo provider do not contain it. */

#include "ballercade.h"

enum {
    BALLERCADE_DEBUG_SCREEN_BYTES = 4096,
    BALLERCADE_DEBUG_PALETTE_BYTES = 8
};

typedef struct ballercade_debug_snapshot {
    uint8_t screen[BALLERCADE_DEBUG_SCREEN_BYTES];
    uint8_t palette[BALLERCADE_DEBUG_PALETTE_BYTES];
    /* Pending Magic collision flags. Reading them through the snapshot does not
       clear them, unlike an IN of port 0x08 by the guest. */
    uint8_t port08;
} ballercade_debug_snapshot;

ballercade_status ballercade_debug_snapshot_read(const ballercade_machine *machine,
                                                 ballercade_debug_snapshot *out);

#endif
