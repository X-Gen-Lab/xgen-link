/**
 * \file            pool.c
 * \brief           Bounded shared buffers with generation-bound last access
 * \author          X-Gen Lab
 * \version         5.0.0
 * \date            2026-12-11
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <string.h>
#include <xlink/fabric/pool.h>

#include "identity_internal.h"
#include "storage_internal.h"

enum { FREE, RESERVED, OFFERED, HELD, FENCING };

static xlink_status_t enter(xlink_fabric_pool_t* pool, uint64_t generation) {
    if (!pool || !generation) {
        return XLINK_INVALID;
    }
    if (!pool->sync.try_enter) {
        return pool->generation ? XLINK_DENIED : XLINK_INVALID;
    }
    if (!pool->sync.try_enter(pool->sync.context)) {
        return XLINK_BUSY;
    }
    if (!pool->config || pool->generation != generation) {
        pool->sync.leave(pool->sync.context);
        return XLINK_DENIED;
    }
    return XLINK_OK;
}

static xlink_status_t leave(xlink_fabric_pool_t* pool, xlink_status_t status) {
    pool->sync.leave(pool->sync.context);
    return status;
}

xlink_status_t
xlink_fabric_pool_init(xlink_fabric_pool_t* pool,
                       const xlink_fabric_pool_config_t* config) {
    if (!pool || !config || !config->generation || !config->capacity ||
        !config->block_size || !config->slots || !config->payload ||
        !config->sync.try_enter || !config->sync.leave ||
        !config->last_access || !xlink_fabric_domain_valid(&config->source) ||
        !xlink_fabric_domain_valid(&config->target) ||
        xlink_fabric_same_domain(&config->source, &config->target)) {
        return XLINK_INVALID;
    }
    if (pool->config) {
        return XLINK_BUSY;
    }
    if (config->generation <= pool->generation) {
        return XLINK_DENIED;
    }
    if (SIZE_MAX / config->capacity < sizeof(*config->slots) ||
        config->capacity > config->payload_bytes / config->block_size) {
        return XLINK_NO_SPACE;
    }
    if (!xlink_fabric_storage_valid(
            pool, sizeof(*pool), config, sizeof(*config), config->slots,
            (size_t)config->capacity * sizeof(*config->slots), config->payload,
            (size_t)config->capacity * config->block_size)) {
        return XLINK_INVALID;
    }
    memset(config->slots, 0, (size_t)config->capacity * sizeof(*config->slots));
    *pool = (xlink_fabric_pool_t){.config = config,
                                  .sync = config->sync,
                                  .generation = config->generation,
                                  .accepting = true};
    return XLINK_OK;
}

static uint8_t* block(const xlink_fabric_pool_config_t* config,
                      uint16_t index) {
    return config->payload + (size_t)index * config->block_size;
}

static xlink_fabric_pool_lease_t issue(const xlink_fabric_pool_t* pool,
                                       uint16_t index) {
    const xlink_fabric_pool_config_t* config = pool->config;
    return (xlink_fabric_pool_lease_t){.pool = pool,
                                       .generation = config->generation,
                                       .issue = config->slots[index].issue,
                                       .source = config->source,
                                       .target = config->target,
                                       .index = index};
}

static xlink_fabric_pool_slot_t*
find_slot(const xlink_fabric_pool_t* pool,
          const xlink_fabric_pool_lease_t* lease) {
    const xlink_fabric_pool_config_t* config = pool->config;
    if (lease->pool != pool || lease->index >= config->capacity ||
        !xlink_fabric_same_instance(&config->source, &lease->source) ||
        !xlink_fabric_same_instance(&config->target, &lease->target)) {
        return NULL;
    }
    xlink_fabric_pool_slot_t* slot = &config->slots[lease->index];
    return slot->state != FREE && slot->issue == lease->issue ? slot : NULL;
}

xlink_status_t xlink_fabric_pool_reserve(xlink_fabric_pool_t* pool,
                                         uint64_t generation,
                                         xlink_fabric_pool_lease_t* lease,
                                         uint8_t** data) {
    if (!lease || !data) {
        return XLINK_INVALID;
    }
    xlink_status_t status = enter(pool, generation);
    if (status != XLINK_OK) {
        return status;
    }
    if (!pool->accepting) {
        return leave(pool, XLINK_DENIED);
    }
    const xlink_fabric_pool_config_t* config = pool->config;
    for (uint16_t index = 0; index < config->capacity; ++index) {
        xlink_fabric_pool_slot_t* slot = &config->slots[index];
        /* A new reservation leaves enough serials for one borrow and
         * return. A provider cannot revive an old lease across wrap. */
        if (slot->state == FREE && slot->issue <= UINT64_MAX - 3U) {
            ++slot->issue;
            slot->state = RESERVED;
            ++pool->in_use;
            *lease = issue(pool, index);
            *data = block(config, index);
            return leave(pool, XLINK_OK);
        }
    }
    return leave(pool, pool->in_use ? XLINK_BUSY : XLINK_EXHAUSTED);
}

xlink_status_t
xlink_fabric_pool_offer(xlink_fabric_pool_t* pool,
                        const xlink_fabric_pool_lease_t* reservation,
                        xlink_fabric_pool_mode_t mode, uint16_t size,
                        xlink_fabric_pool_lease_t* loan) {
    if (!reservation || !loan || !size ||
        (mode != XLINK_FABRIC_BORROW && mode != XLINK_FABRIC_TRANSFER)) {
        return XLINK_INVALID;
    }
    xlink_status_t status = enter(pool, reservation->generation);
    if (status != XLINK_OK) {
        return status;
    }
    xlink_fabric_pool_slot_t* slot = find_slot(pool, reservation);
    if (!pool->accepting || !slot || slot->state != RESERVED) {
        return leave(pool, XLINK_DENIED);
    }
    if (size > pool->config->block_size) {
        return leave(pool, XLINK_NO_SPACE);
    }
    if (slot->issue > UINT64_MAX - (mode == XLINK_FABRIC_BORROW ? 2U : 1U)) {
        return leave(pool, XLINK_EXHAUSTED);
    }
    ++slot->issue;
    slot->size = size;
    slot->mode = mode;
    slot->state = OFFERED;
    *loan = issue(pool, reservation->index);
    return leave(pool, XLINK_OK);
}

xlink_status_t xlink_fabric_pool_take(xlink_fabric_pool_t* pool,
                                      const xlink_fabric_pool_lease_t* loan,
                                      xlink_fabric_pool_view_t* view) {
    if (!loan || !view) {
        return XLINK_INVALID;
    }
    xlink_status_t status = enter(pool, loan->generation);
    if (status != XLINK_OK) {
        return status;
    }
    xlink_fabric_pool_slot_t* slot = find_slot(pool, loan);
    if (!slot || slot->state != OFFERED) {
        return leave(pool, XLINK_DENIED);
    }
    uint8_t* data = block(pool->config, loan->index);
    *view = (xlink_fabric_pool_view_t){
        .data = data,
        .writable = slot->mode == XLINK_FABRIC_TRANSFER ? data : NULL,
        .size = slot->size};
    slot->state = HELD;
    return leave(pool, XLINK_OK);
}

static void release_slot(xlink_fabric_pool_t* pool,
                         xlink_fabric_pool_slot_t* slot) {
    slot->state = FREE;
    slot->size = 0;
    --pool->in_use;
}

xlink_status_t
xlink_fabric_pool_cancel(xlink_fabric_pool_t* pool,
                         const xlink_fabric_pool_lease_t* reservation) {
    if (!reservation) {
        return XLINK_INVALID;
    }
    xlink_status_t status = enter(pool, reservation->generation);
    if (status != XLINK_OK) {
        return status;
    }
    xlink_fabric_pool_slot_t* slot = find_slot(pool, reservation);
    if (!slot || slot->state != RESERVED) {
        return leave(pool, XLINK_DENIED);
    }
    release_slot(pool, slot);
    return leave(pool, XLINK_OK);
}

xlink_status_t xlink_fabric_pool_reclaim(xlink_fabric_pool_t* pool,
                                         const xlink_fabric_pool_lease_t* loan,
                                         xlink_fabric_pool_lease_t* returned) {
    if (!loan) {
        return XLINK_INVALID;
    }
    xlink_status_t status = enter(pool, loan->generation);
    if (status != XLINK_OK) {
        return status;
    }
    xlink_fabric_pool_slot_t* slot = find_slot(pool, loan);
    if (!slot || slot->state < OFFERED) {
        return leave(pool, XLINK_DENIED);
    }
    xlink_fabric_pool_mode_t mode = slot->mode;
    if (mode == XLINK_FABRIC_BORROW && !returned) {
        return leave(pool, XLINK_INVALID);
    }
    slot->state = FENCING;
    const xlink_fabric_pool_config_t* config = pool->config;
    leave(pool, XLINK_OK);

    status = config->last_access(config->context, loan, mode);
    if (status != XLINK_OK) {
        return status;
    }
    status = enter(pool, loan->generation);
    if (status != XLINK_OK) {
        return status;
    }
    if (mode == XLINK_FABRIC_BORROW) {
        ++slot->issue;
        slot->state = RESERVED;
        slot->size = 0;
        *returned = issue(pool, loan->index);
    } else {
        release_slot(pool, slot);
    }
    return leave(pool, XLINK_OK);
}

xlink_status_t xlink_fabric_pool_quiesce(xlink_fabric_pool_t* pool,
                                         uint64_t generation) {
    xlink_status_t status = enter(pool, generation);
    if (status != XLINK_OK) {
        return status;
    }
    pool->accepting = false;
    return leave(pool, XLINK_OK);
}

xlink_status_t xlink_fabric_pool_retire(xlink_fabric_pool_t* pool,
                                        uint64_t generation,
                                        xlink_fabric_ipc_fence_fn fence,
                                        void* context) {
    if (!fence) {
        return XLINK_INVALID;
    }
    xlink_status_t status = enter(pool, generation);
    if (status != XLINK_OK) {
        return status;
    }
    if (pool->accepting) {
        return leave(pool, XLINK_DENIED);
    }
    if (pool->in_use) {
        return leave(pool, XLINK_BUSY);
    }
    leave(pool, XLINK_OK);
    status = fence(context, generation);
    if (status != XLINK_OK) {
        return status;
    }
    status = enter(pool, generation);
    if (status != XLINK_OK) {
        return status;
    }
    const xlink_fabric_sync_t sync = pool->sync;
    pool->sync = (xlink_fabric_sync_t){0};
    pool->config = NULL;
    sync.leave(sync.context);
    return XLINK_OK;
}
