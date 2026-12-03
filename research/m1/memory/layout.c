/**
 * \file            layout.c
 * \brief           Compare dedicated records and a quota-protected bounded pool
 * \author          X-Gen Lab
 * \version         1.0.0
 * \date            2026-12-03
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include "layout.h"
#include <stddef.h>

typedef struct {
    uint32_t last_sequence;
    bool valid;
} cursor_t;

#if M1_POOL
enum { SLOT_COUNT = M1_NODES + 1 };
#else
enum { SLOT_COUNT = M1_NODES * 2 };
#endif

typedef struct {
    cursor_t cursors[M1_NODES];
    m1_sample_t samples[SLOT_COUNT];
#if M1_POOL
    uint8_t holder[SLOT_COUNT]; /**< Node index plus one, zero when free. */
    uint8_t count[M1_NODES];
    bool surplus_used;
#else
    uint8_t used_mask[M1_NODES];
#endif
} store_t;

static store_t s_store;

/* Read from the object before linking. No byte of this measurement record
 * contributes to the deployed image or its RAM. */
_Static_assert(sizeof(store_t) <= UINT8_MAX, "layout facts must fit one byte");
__attribute__((used, section(".m1_layout"))) static const uint8_t s_layout[] = {
    sizeof(void*),
    sizeof(size_t),
    sizeof(m1_sample_t),
    _Alignof(m1_sample_t),
    sizeof(cursor_t),
    _Alignof(cursor_t),
    SLOT_COUNT,
    sizeof(store_t),
    _Alignof(store_t),
    offsetof(store_t, samples),
#if M1_POOL
    offsetof(store_t, holder)
#else
    offsetof(store_t, used_mask)
#endif
};

static uint8_t claim(uint8_t node) {
#if M1_POOL
    /* Each inactive node retains one admission. One active node may hold
     * the surplus until its outstanding count drops from two to one. */
    if (s_store.count[node] != 0 && s_store.surplus_used) {
        return M1_FULL;
    }
    for (uint8_t slot = 0; slot < SLOT_COUNT; ++slot) {
        if (s_store.holder[slot] == 0) {
            s_store.holder[slot] = node + 1U;
            ++s_store.count[node];
            if (s_store.count[node] == 2) {
                s_store.surplus_used = true;
            }
            return slot;
        }
    }
#else
    for (uint8_t local = 0; local < 2; ++local) {
        uint8_t bit = (uint8_t)(1U << local);
        if ((s_store.used_mask[node] & bit) == 0) {
            s_store.used_mask[node] |= bit;
            return (uint8_t)(2U * node + local);
        }
    }
#endif
    return M1_FULL;
}

uint8_t m1_admit(uint8_t node, const m1_sample_t* sample) {
    if (node >= M1_NODES || sample == NULL) {
        return M1_REJECTED;
    }
    cursor_t* cursor = &s_store.cursors[node];
    uint32_t advance = sample->sequence - cursor->last_sequence;
    if (cursor->valid && (advance == 0 || advance > 1024U)) {
        return M1_REJECTED;
    }
    uint8_t slot = claim(node);
    if (slot < SLOT_COUNT) {
        s_store.samples[slot] = *sample;
        cursor->last_sequence = sample->sequence;
        cursor->valid = true;
    }
    return slot;
}

bool m1_return(uint8_t node, uint8_t slot, const m1_sample_t* expected) {
    if (node >= M1_NODES || slot >= SLOT_COUNT || expected == NULL) {
        return false;
    }
#if M1_POOL
    if (s_store.holder[slot] != node + 1U) {
        return false;
    }
#else
    uint8_t bit = (uint8_t)(1U << (slot % 2U));
    if (slot / 2U != node || (s_store.used_mask[node] & bit) == 0) {
        return false;
    }
#endif
    const m1_sample_t* stored = &s_store.samples[slot];
    if (stored->sequence != expected->sequence ||
        stored->linear_mm_s != expected->linear_mm_s ||
        stored->angular_mrad_s != expected->angular_mrad_s) {
        return false;
    }
#if M1_POOL
    s_store.holder[slot] = 0;
    if (s_store.count[node] == 2) {
        s_store.surplus_used = false;
    }
    --s_store.count[node];
#else
    s_store.used_mask[node] &= (uint8_t)~bit;
#endif
    return true;
}
