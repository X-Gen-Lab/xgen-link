/**
 * \file            configuration_internal.h
 * \brief           Shared journal facts and fixed-width plan identity
 * \author          X-Gen Lab
 * \version         5.0.0
 * \date            2026-12-11
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#ifndef XLINK_FABRIC_CONFIGURATION_INTERNAL_H
#define XLINK_FABRIC_CONFIGURATION_INTERNAL_H

#include <string.h>
#include <xlink/fabric/configuration.h>

#include "../codec/bytes.h"

enum { PLAN_ID_WIRE_SIZE = 32U + XLINK_FABRIC_PLAN_DIGEST_SIZE };

static inline uint64_t xlink_fabric_get64(const uint8_t* p) {
    return (uint64_t)xlink_get32(p) | ((uint64_t)xlink_get32(p + 4) << 32U);
}

static inline void xlink_fabric_put64(uint8_t* p, uint64_t value) {
    xlink_put32(p, (uint32_t)value);
    xlink_put32(p + 4, (uint32_t)(value >> 32U));
}

static inline void xlink_fabric_get_plan(const uint8_t* p,
                                         xlink_fabric_plan_id_t* id) {
    id->transaction = xlink_fabric_get64(p);
    id->base_revision = xlink_fabric_get64(p + 8);
    id->target_revision = xlink_fabric_get64(p + 16);
    id->authority = xlink_fabric_get64(p + 24);
    memcpy(id->digest, p + 32, sizeof(id->digest));
}

static inline void xlink_fabric_put_plan(uint8_t* p,
                                         const xlink_fabric_plan_id_t* id) {
    xlink_fabric_put64(p, id->transaction);
    xlink_fabric_put64(p + 8, id->base_revision);
    xlink_fabric_put64(p + 16, id->target_revision);
    xlink_fabric_put64(p + 24, id->authority);
    memcpy(p + 32, id->digest, sizeof(id->digest));
}

static inline bool xlink_fabric_same_plan(const xlink_fabric_plan_id_t* a,
                                          const xlink_fabric_plan_id_t* b) {
    return a->transaction == b->transaction && a->authority == b->authority &&
           a->base_revision == b->base_revision &&
           a->target_revision == b->target_revision &&
           !memcmp(a->digest, b->digest, sizeof(a->digest));
}

static inline bool
xlink_fabric_valid_plan_id(const xlink_fabric_plan_id_t* id) {
    static const uint8_t empty[XLINK_FABRIC_PLAN_DIGEST_SIZE] = {0};
    return id->transaction && id->authority &&
           id->target_revision > id->base_revision &&
           memcmp(id->digest, empty, sizeof(empty)) != 0;
}

static inline bool
xlink_fabric_valid_record(const xlink_fabric_configuration_record_t* record) {
    const xlink_fabric_plan_id_t empty = {0};
    if (record->phase == XLINK_FABRIC_JOURNAL_EMPTY) {
        return xlink_fabric_same_plan(&record->id, &empty);
    }
    return xlink_fabric_valid_plan_id(&record->id) &&
           record->phase <= XLINK_FABRIC_JOURNAL_ABORTED &&
           (record->participant ||
            (record->phase != XLINK_FABRIC_JOURNAL_PREPARED &&
             record->phase != XLINK_FABRIC_JOURNAL_QUIESCED)) &&
           (!record->participant ||
            record->phase != XLINK_FABRIC_JOURNAL_PROPOSED);
}

static inline bool
xlink_fabric_successor(const xlink_fabric_configuration_record_t* previous,
                       const xlink_fabric_plan_id_t* candidate) {
    if (previous->phase == XLINK_FABRIC_JOURNAL_EMPTY) {
        return true;
    }
    if (candidate->authority != previous->id.authority ||
        candidate->transaction <= previous->id.transaction) {
        return false;
    }
    return (previous->phase == XLINK_FABRIC_JOURNAL_COMPLETED &&
            candidate->base_revision == previous->id.target_revision) ||
           (previous->phase == XLINK_FABRIC_JOURNAL_ABORTED &&
            candidate->base_revision == previous->id.base_revision);
}

#endif /* XLINK_FABRIC_CONFIGURATION_INTERNAL_H */
