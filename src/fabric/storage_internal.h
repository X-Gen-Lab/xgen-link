/**
 * \file            storage_internal.h
 * \brief           Static Fabric workspace range checks
 * \author          X-Gen Lab
 * \version         5.0.0
 * \date            2026-12-11
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#ifndef XLINK_FABRIC_STORAGE_INTERNAL_H
#define XLINK_FABRIC_STORAGE_INTERNAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

static inline bool xlink_fabric_disjoint(const void* a, size_t a_size,
                                         const void* b, size_t b_size) {
    const uintptr_t first = (uintptr_t)a;
    const uintptr_t second = (uintptr_t)b;
    return first <= second ? second - first >= a_size
                           : first - second >= b_size;
}

static inline bool
xlink_fabric_storage_valid(const void* owner, size_t owner_size,
                           const void* config, size_t config_size,
                           const void* slots, size_t slot_bytes,
                           const void* payload, size_t payload_bytes) {
    return xlink_fabric_disjoint(owner, owner_size, config, config_size) &&
           xlink_fabric_disjoint(owner, owner_size, slots, slot_bytes) &&
           xlink_fabric_disjoint(owner, owner_size, payload, payload_bytes) &&
           xlink_fabric_disjoint(config, config_size, slots, slot_bytes) &&
           xlink_fabric_disjoint(config, config_size, payload, payload_bytes) &&
           xlink_fabric_disjoint(slots, slot_bytes, payload, payload_bytes);
}

#endif /* XLINK_FABRIC_STORAGE_INTERNAL_H */
