/**
 * \file            owner.h
 * \brief           Run a static node pair from a serialized OS event queue
 * \author          X-Gen Lab
 */
#ifndef XLINK_EXAMPLE_OWNER_H
#define XLINK_EXAMPLE_OWNER_H

#include <stdint.h>

/** \brief Wait up to timeout_ms for one copied event. Zero reports timeout. */
typedef uint8_t (*owner_wait_fn)(void* context, uint32_t timeout_ms);

/** \brief Deliver two events in the owner task and drain both local nodes. */
int owner_run(owner_wait_fn wait, void* context);

#endif /* XLINK_EXAMPLE_OWNER_H */
