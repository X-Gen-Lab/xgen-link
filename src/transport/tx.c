/**
 * \file            tx.c
 * \brief           Bounded per-interface admission, arbitration and drain
 * \author          X-Gen Lab
 * \version         2.0.0
 * \date            2026-12-03
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <xlink/transport/tx.h>

#include "../bindings/can/frame_internal.h"

#include <string.h>

enum {
    CLOSED = 1U,
    BLOCKED = 2U,
    TERMINAL = 4U,
    WRAP_WAIT = 8U,
    HAS_WIRE = 16U,
    NO_LANE = UINT8_MAX,
    FIXED_REGIONS = 5
};

_Static_assert(sizeof(xlink_transport_tx_slot_t) <= SIZE_MAX / UINT8_MAX &&
                   sizeof(xlink_transport_tx_lane_t) <= SIZE_MAX / UINT8_MAX,
               "transport table exceeds target size type");

typedef struct {
    const void* base;
    size_t size;
} region_t;

/* Addresses refer to caller-owned, live C objects. Use differences so that
 * an object ending at the top of the address space cannot wrap an end sum. */
static bool overlaps(region_t a, region_t b) {
    uintptr_t x = (uintptr_t)a.base;
    uintptr_t y = (uintptr_t)b.base;
    return a.size && b.size && (x >= y ? x - y < b.size : y - x < a.size);
}

static region_t region(const xlink_transport_tx_t* tx,
                       const xlink_transport_tx_config_t* c, unsigned i) {
    switch (i) {
        case 0:
            return (region_t){tx, sizeof(*tx)};
        case 1:
            return (region_t){c, sizeof(*c)};
        case 2:
            return (region_t){c->lanes, c->count * sizeof(*c->lanes)};
        case 3:
            return (region_t){c->slots, c->count * sizeof(*c->slots)};
        case 4:
            return (region_t){c->frame_data, c->frame_capacity};
        default: {
            const xlink_transport_tx_slot_t* slot =
                &c->slots[i - FIXED_REGIONS];
            return (region_t){slot->copy_data, slot->copy_capacity};
        }
    }
}

static bool disjoint(const xlink_transport_tx_t* tx,
                     const xlink_transport_tx_config_t* c) {
    for (unsigned i = 1; i < (unsigned)FIXED_REGIONS + c->count; ++i) {
        region_t current = region(tx, c, i);
        if (!current.base && current.size) {
            return false;
        }
        for (unsigned j = 0; j < i; ++j) {
            if (overlaps(current, region(tx, c, j))) {
                return false;
            }
        }
    }
    return true;
}

static xlink_status_t validate_lane(const xlink_transport_tx_config_t* c,
                                    unsigned i) {
    const xlink_transport_tx_lane_t* lane = &c->lanes[i];
    uint8_t mtu = xlink_transport_mtu(lane->mode);
    if (!mtu || !lane->generation || !lane->max_record ||
        !lane->max_lifetime_us || !lane->period_us || !lane->burst ||
        lane->can_id >= (UINT32_C(1) << 29) ||
        (lane->mode == XLINK_TRANSPORT_COMPACT && lane->max_record != 8U)) {
        return XLINK_INVALID;
    }
    if (c->frame_capacity < mtu) {
        return XLINK_NO_SPACE;
    }
    for (unsigned j = 0; j < i; ++j) {
        const xlink_transport_tx_lane_t* other = &c->lanes[j];
        if (xlink_transport_allocation_conflicts(lane->can_id, lane->mode,
                                                 other->can_id, other->mode)) {
            return XLINK_DUPLICATE;
        }
    }
    return XLINK_OK;
}

static void open_lane(const xlink_transport_tx_lane_t* lane,
                      xlink_transport_tx_slot_t* slot, uint64_t generation) {
    *slot = (xlink_transport_tx_slot_t){.copy_data = slot->copy_data,
                                        .copy_capacity = slot->copy_capacity,
                                        .generation = generation,
                                        .tokens = lane->burst,
                                        .next_transfer_id =
                                            lane->first_transfer_id};
}

xlink_status_t xlink_transport_tx_init(xlink_transport_tx_t* tx,
                                       const xlink_transport_tx_config_t* c) {
    if (!tx || !c || (uintptr_t)tx % _Alignof(xlink_transport_tx_t) ||
        (uintptr_t)c % _Alignof(xlink_transport_tx_config_t) || !c->count ||
        !c->max_active || c->max_active > c->count || !c->lanes || !c->slots ||
        !c->frame_data || !c->now || !c->offer ||
        (uintptr_t)c->lanes % _Alignof(xlink_transport_tx_lane_t) ||
        (uintptr_t)c->slots % _Alignof(xlink_transport_tx_slot_t)) {
        return XLINK_INVALID;
    }
    if (tx->config) {
        return XLINK_BUSY;
    }
    if (!disjoint(tx, c)) {
        return XLINK_INVALID;
    }
    for (unsigned i = 0; i < c->count; ++i) {
        xlink_status_t status = validate_lane(c, i);
        if (status != XLINK_OK) {
            return status;
        }
    }
    for (unsigned i = 0; i < c->count; ++i) {
        open_lane(&c->lanes[i], &c->slots[i], c->lanes[i].generation);
    }
    *tx = (xlink_transport_tx_t){.config = c, .held_lane = NO_LANE};
    return XLINK_OK;
}

static xlink_status_t access_lane(const xlink_transport_tx_t* tx, uint8_t lane,
                                  uint64_t generation) {
    if (!tx || !tx->config || lane >= tx->config->count) {
        return XLINK_INVALID;
    }
    if (tx->in_offer) {
        return XLINK_BUSY;
    }
    return tx->config->slots[lane].generation == generation ? XLINK_OK
                                                            : XLINK_DENIED;
}

/* Preserve partial token intervals while below capacity. Acceptance from an
 * idle, full bucket starts a new interval and discards excess idle time.
 */
static bool charge(const xlink_transport_tx_lane_t* lane,
                   xlink_transport_tx_slot_t* slot, uint64_t now) {
    if (now < slot->refill_us) {
        return false;
    }
    uint64_t elapsed = now - slot->refill_us;
    uint16_t missing = lane->burst - slot->tokens;
    if (elapsed >= (uint64_t)missing * lane->period_us) {
        slot->tokens = lane->burst;
        slot->refill_us = now;
    } else {
        uint16_t gained = (uint16_t)(elapsed / lane->period_us);
        if (!slot->tokens && !gained) {
            return false;
        }
        slot->tokens += gained;
        slot->refill_us += (uint64_t)gained * lane->period_us;
    }
    --slot->tokens;
    return true;
}

xlink_status_t xlink_transport_tx_submit(xlink_transport_tx_t* tx, uint8_t lane,
                                         uint64_t generation,
                                         const xlink_transport_tx_record_t* r) {
    xlink_status_t status = access_lane(tx, lane, generation);
    if (status != XLINK_OK) {
        return status;
    }
    const xlink_transport_tx_config_t* c = tx->config;
    const xlink_transport_tx_lane_t* plan = &c->lanes[lane];
    xlink_transport_tx_slot_t* s = &c->slots[lane];
    if (s->flags & CLOSED) {
        return XLINK_DENIED;
    }
    if (!r || !r->data || !r->size || r->ownership > XLINK_TRANSPORT_BORROW ||
        (r->ownership == XLINK_TRANSPORT_BORROW && !r->release) ||
        (plan->mode == XLINK_TRANSPORT_COMPACT && r->size != 8U)) {
        return XLINK_INVALID;
    }
    if (r->size > plan->max_record ||
        (r->ownership == XLINK_TRANSPORT_COPY && r->size > s->copy_capacity)) {
        return XLINK_NO_SPACE;
    }
    if (tx->serial == UINT64_MAX) {
        return XLINK_EXHAUSTED;
    }
    uint64_t now = c->now(c->clock_context);
    if (now >= r->deadline_us) {
        return XLINK_TIMEOUT;
    }
    if (r->deadline_us - now > plan->max_lifetime_us) {
        return XLINK_INVALID;
    }
    if (s->data || tx->active >= c->max_active ||
        ((s->flags & (WRAP_WAIT | HAS_WIRE)) == (WRAP_WAIT | HAS_WIRE) &&
         (now < s->last_access_us ||
          now - s->last_access_us < plan->residence_us))) {
        return XLINK_BUSY;
    }
    if (r->ownership == XLINK_TRANSPORT_BORROW) {
        region_t input = {r->data, r->size};
        for (unsigned i = 0; i < (unsigned)FIXED_REGIONS + c->count; ++i) {
            if (overlaps(input, region(tx, c, i))) {
                return XLINK_INVALID;
            }
        }
    }
    if (!charge(plan, s, now)) {
        return XLINK_BUSY;
    }
    s->data = r->data;
    if (r->ownership == XLINK_TRANSPORT_COPY) {
        memmove(s->copy_data, r->data, r->size);
        s->data = s->copy_data;
    }
    s->size = r->size;
    s->offset = 0;
    s->deadline_us = r->deadline_us;
    s->release = r->release;
    s->context = r->context;
    s->flags &= HAS_WIRE;
    if (plan->mode != XLINK_TRANSPORT_COMPACT && ++s->next_transfer_id == 0) {
        s->flags |= WRAP_WAIT;
    }
    ++tx->active;
    return XLINK_OK;
}

static void reclaim(xlink_transport_tx_t* tx, xlink_transport_tx_slot_t* slot) {
    slot->data = NULL;
    slot->release = NULL;
    slot->context = NULL;
    slot->flags &= CLOSED | WRAP_WAIT | HAS_WIRE;
    --tx->active;
}

static void finish(xlink_transport_tx_t* tx, uint8_t lane,
                   xlink_status_t outcome) {
    xlink_transport_tx_slot_t* slot = &tx->config->slots[lane];
    if (!(slot->flags & TERMINAL)) {
        slot->outcome = (uint8_t)outcome;
        slot->flags |= TERMINAL;
    }
    if (!slot->release && tx->held_lane != lane) {
        reclaim(tx, slot);
    }
}

static uint8_t select_lane(const xlink_transport_tx_t* tx, uint64_t now) {
    const xlink_transport_tx_config_t* c = tx->config;
    uint8_t selected = NO_LANE;
    for (unsigned i = 0; i < c->count; ++i) {
        const xlink_transport_tx_slot_t* s = &c->slots[i];
        if (!s->data) {
            continue;
        }
        if (s->flags & TERMINAL) {
            if (tx->held_lane != i) {
                return (uint8_t)i;
            }
        } else if (now >= s->deadline_us ||
                   (tx->serial == UINT64_MAX && s->offset < s->size)) {
            return (uint8_t)i;
        } else if (tx->held_lane == NO_LANE && !(s->flags & BLOCKED) &&
                   (selected == NO_LANE ||
                    c->lanes[i].can_id < c->lanes[selected].can_id)) {
            selected = (uint8_t)i;
        }
    }
    return selected;
}

bool xlink_transport_tx_next(const xlink_transport_tx_t* tx, uint64_t now_us,
                             uint64_t* wake_us) {
    if (!tx || !tx->config || !wake_us || !tx->active) {
        return false;
    }
    if (select_lane(tx, now_us) != NO_LANE) {
        *wake_us = now_us;
        return true;
    }
    bool found = false;
    for (unsigned i = 0; i < tx->config->count; ++i) {
        const xlink_transport_tx_slot_t* s = &tx->config->slots[i];
        if (s->data && !(s->flags & TERMINAL) &&
            (!found || s->deadline_us < *wake_us)) {
            *wake_us = s->deadline_us;
            found = true;
        }
    }
    return found;
}

static void offer_frame(xlink_transport_tx_t* tx, uint8_t lane) {
    const xlink_transport_tx_config_t* c = tx->config;
    const xlink_transport_tx_lane_t* plan = &c->lanes[lane];
    xlink_transport_tx_slot_t* s = &c->slots[lane];
    if (tx->serial == UINT64_MAX) {
        finish(tx, lane, XLINK_EXHAUSTED);
        return;
    }
    uint16_t next = s->size;
    uint8_t size = 8U;
    uint8_t flags = XLINK_TRANSPORT_EXTENDED;
    if (plan->mode == XLINK_TRANSPORT_COMPACT) {
        memcpy(c->frame_data, s->data, size);
    } else {
        uint8_t mtu = xlink_transport_mtu(plan->mode);
        if (mtu == XLINK_TRANSPORT_FD_MTU) {
            flags |= XLINK_TRANSPORT_FD;
        }
        xlink_status_t status = xlink_transport_segment_encode(
            mtu, (uint8_t)(s->next_transfer_id - 1U), s->data, s->size,
            s->offset, c->frame_data, c->frame_capacity, &size, &next);
        if (status != XLINK_OK) {
            finish(tx, lane, status);
            return;
        }
    }
    /* Lookup and encoding consume time. Check again at irrevocable handoff. */
    if (c->now(c->clock_context) >= s->deadline_us) {
        finish(tx, lane, XLINK_TIMEOUT);
        return;
    }
    tx->frame =
        (xlink_transport_frame_t){plan->can_id, c->frame_data, size, flags};
    xlink_transport_ticket_t ticket = {.generation = s->generation,
                                       .serial = ++tx->serial,
                                       .issuer = (uintptr_t)tx};
    tx->in_offer = true;
    xlink_transport_offer_t result =
        c->offer(c->driver_context, &tx->frame, ticket);
    tx->in_offer = false;
    if (result == XLINK_TRANSPORT_BUSY) {
        s->flags |= BLOCKED;
        return;
    }
    if (result != XLINK_TRANSPORT_COPIED &&
        result != XLINK_TRANSPORT_BORROWED) {
        finish(tx, lane, XLINK_IO);
        return;
    }
    s->offset = next;
    s->flags |= HAS_WIRE;
    if (result == XLINK_TRANSPORT_BORROWED) {
        tx->held_lane = lane;
    } else {
        s->last_access_us = c->now(c->clock_context);
        if (s->last_access_us >= s->deadline_us) {
            finish(tx, lane, XLINK_TIMEOUT);
        } else if (next == s->size) {
            finish(tx, lane, XLINK_OK);
        }
    }
}

xlink_status_t xlink_transport_tx_step(xlink_transport_tx_t* tx, size_t budget,
                                       size_t* processed) {
    if (!processed) {
        return XLINK_INVALID;
    }
    *processed = 0;
    if (!tx || !tx->config) {
        return XLINK_INVALID;
    }
    if (tx->stepping) {
        return XLINK_BUSY;
    }
    if (!budget) {
        return XLINK_OK;
    }
    tx->stepping = true;
    while (*processed < budget && tx->active) {
        const xlink_transport_tx_config_t* c = tx->config;
        uint64_t now = c->now(c->clock_context);
        uint8_t lane = select_lane(tx, now);
        if (lane == NO_LANE) {
            break;
        }
        xlink_transport_tx_slot_t* s = &c->slots[lane];
        if (s->flags & TERMINAL) {
            s->release(s->context, (xlink_status_t)s->outcome);
            reclaim(tx, s);
        } else if (now >= s->deadline_us) {
            finish(tx, lane, XLINK_TIMEOUT);
        } else {
            offer_frame(tx, lane);
        }
        ++*processed;
    }
    tx->stepping = false;
    return XLINK_OK;
}

xlink_status_t xlink_transport_tx_writable(xlink_transport_tx_t* tx,
                                           uint8_t lane, uint64_t generation) {
    xlink_status_t status = access_lane(tx, lane, generation);
    if (status == XLINK_OK) {
        tx->config->slots[lane].flags &= (uint8_t)~BLOCKED;
    }
    return status;
}

xlink_status_t xlink_transport_tx_complete(xlink_transport_tx_t* tx,
                                           xlink_transport_ticket_t ticket) {
    if (!tx || !tx->config) {
        return XLINK_INVALID;
    }
    if (tx->in_offer) {
        return XLINK_BUSY;
    }
    uint8_t lane = tx->held_lane;
    if (lane == NO_LANE || ticket.issuer != (uintptr_t)tx ||
        ticket.serial != tx->serial) {
        return XLINK_NOT_FOUND;
    }
    xlink_transport_tx_slot_t* s = &tx->config->slots[lane];
    if (ticket.generation != s->generation) {
        return XLINK_NOT_FOUND;
    }
    tx->held_lane = NO_LANE;
    s->last_access_us = tx->config->now(tx->config->clock_context);
    if (s->flags & TERMINAL) {
        finish(tx, lane, (xlink_status_t)s->outcome);
    } else if (s->last_access_us >= s->deadline_us) {
        finish(tx, lane, XLINK_TIMEOUT);
    } else if (s->offset == s->size) {
        finish(tx, lane, XLINK_OK);
    }
    return XLINK_OK;
}

xlink_status_t xlink_transport_tx_cancel(xlink_transport_tx_t* tx, uint8_t lane,
                                         uint64_t generation) {
    xlink_status_t status = access_lane(tx, lane, generation);
    if (status != XLINK_OK) {
        return status;
    }
    if (!tx->config->slots[lane].data) {
        return XLINK_NOT_FOUND;
    }
    finish(tx, lane, XLINK_CANCELLED);
    return XLINK_OK;
}

xlink_status_t xlink_transport_tx_stop(xlink_transport_tx_t* tx, uint8_t lane,
                                       uint64_t generation) {
    xlink_status_t status = access_lane(tx, lane, generation);
    if (status != XLINK_OK) {
        return status;
    }
    xlink_transport_tx_slot_t* s = &tx->config->slots[lane];
    s->flags |= CLOSED;
    if (s->data) {
        finish(tx, lane, XLINK_CANCELLED);
    }
    return XLINK_OK;
}

bool xlink_transport_tx_drained(const xlink_transport_tx_t* tx, uint8_t lane) {
    if (!tx || !tx->config || lane >= tx->config->count) {
        return false;
    }
    const xlink_transport_tx_slot_t* s = &tx->config->slots[lane];
    return (s->flags & CLOSED) && !s->data;
}

xlink_status_t
xlink_transport_tx_rebind(xlink_transport_tx_t* tx, uint8_t lane,
                          uint64_t generation,
                          const xlink_transport_barrier_t* barrier) {
    if (!tx || !tx->config || lane >= tx->config->count || !barrier) {
        return XLINK_INVALID;
    }
    if (tx->in_offer || !xlink_transport_tx_drained(tx, lane)) {
        return XLINK_BUSY;
    }
    const xlink_transport_tx_config_t* c = tx->config;
    const xlink_transport_tx_lane_t* plan = &c->lanes[lane];
    xlink_transport_tx_slot_t* s = &c->slots[lane];
    if (generation <= s->generation ||
        barrier->last_release_us < s->last_access_us ||
        !xlink_transport_barrier_ready(barrier, c->now(c->clock_context),
                                       plan->residence_us)) {
        return XLINK_DENIED;
    }
    /* The physical lane still contributes to the same admitted traffic
     * envelope. A generation change must not mint another full burst. */
    s->generation = generation;
    s->flags = 0;
    s->next_transfer_id = plan->first_transfer_id;
    return XLINK_OK;
}

xlink_status_t xlink_transport_tx_deinit(xlink_transport_tx_t* tx) {
    if (!tx || !tx->config) {
        return XLINK_INVALID;
    }
    if (tx->stepping) {
        return XLINK_BUSY;
    }
    for (unsigned i = 0; i < tx->config->count; ++i) {
        if (!xlink_transport_tx_drained(tx, (uint8_t)i)) {
            return XLINK_BUSY;
        }
    }
    *tx = (xlink_transport_tx_t){0};
    return XLINK_OK;
}
