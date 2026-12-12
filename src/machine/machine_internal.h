#ifndef BALLERCADE_MACHINE_INTERNAL_H
#define BALLERCADE_MACHINE_INTERNAL_H

#include "ballercade.h"

typedef void *(*ballercade_allocate_fn)(void *context, size_t bytes);
typedef void (*ballercade_deallocate_fn)(void *context, void *allocation);

ballercade_machine *ballercade_machine_create_with_allocator(
    ballercade_allocate_fn allocate, ballercade_deallocate_fn deallocate,
    void *allocator_context);
void ballercade_machine_destroy_with_allocator(ballercade_machine **owned);

#endif
