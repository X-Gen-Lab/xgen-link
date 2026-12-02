/**
 * \file            owner.h
 * \brief           Shared two-node deployment driven by one kernel owner
 * \author          X-Gen Lab
 */
#ifndef XLINK_EXAMPLE_OWNER_H
#define XLINK_EXAMPLE_OWNER_H

#include <stddef.h>
#include <stdint.h>

/** \brief           The task owns all protocol state; storage outlives run. */
typedef struct {
    _Alignas(max_align_t) uint8_t runtime[1536];
} owner_storage_t;

/** \brief           Wait for at most delay_ms; return one copied event or zero.
 */
typedef uint8_t (*owner_wait_fn)(void* context, uint32_t delay_ms);

/** \brief           Run two task-delivered events and release the runtime. */
int owner_run(owner_storage_t* storage, uint32_t (*clock_ms)(void),
              owner_wait_fn wait, void* context);

#endif /* XLINK_EXAMPLE_OWNER_H */
