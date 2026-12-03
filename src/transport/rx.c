/**
 * \file            rx.c
 * \brief           Ordered CAN reception and static quotas
 * \author          X-Gen Lab
 * \version         2.0.0
 * \date            2026-12-03
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <xlink/transport/rx.h>

#include <stddef.h>
#include <string.h>

#include "../bindings/can/frame_internal.h"

enum { OPEN = 1U, SEEN = 2U, HELD = 4U, EXPIRED_COPY = 8U, OBSERVED = 16U };

typedef struct {
    const void* base;
    size_t size;
} region_t;

static region_t region(const xlink_transport_rx_t* rx,
                       const xlink_transport_rx_config_t* c, unsigned i) {
    switch (i) {
        case 0:
            return (region_t){rx, sizeof(*rx)};
        case 1:
            return (region_t){c, sizeof(*c)};
        case 2:
            return (region_t){c->lanes, c->lane_count * sizeof(*c->lanes)};
        case 3:
            return (region_t){c->slots, c->lane_count * sizeof(*c->slots)};
        default:
            return (region_t){c->slots[i - 4U].data, c->slots[i - 4U].capacity};
    }
}

static bool disjoint(const xlink_transport_rx_t* rx,
                     const xlink_transport_rx_config_t* c) {
    for (unsigned i = 0; i < 4U + c->lane_count; ++i) {
        region_t a = region(rx, c, i);
        uintptr_t p = (uintptr_t)a.base;
        if (!p || a.size - 1U > UINTPTR_MAX - p) {
            return false;
        }
        for (unsigned j = 0; j < i; ++j) {
            region_t b = region(rx, c, j);
            uintptr_t q = (uintptr_t)b.base;
            if (p <= q ? q - p < a.size : p - q < b.size) {
                return false;
            }
        }
    }
    return true;
}

static bool proven(const xlink_transport_rx_lane_t* lane) {
    const bool compact = lane->mode == XLINK_TRANSPORT_COMPACT;
    const uint32_t half = compact ? UINT32_C(0x80000000) : 128U;
    if (!lane->lifetime_us || lane->lifetime_us > lane->silence_us ||
        !lane->burst || lane->burst > lane->window || lane->window >= half) {
        return false;
    }
    /* ceil(rate * duration / 1e6) <= window - burst. Divide the known
     * allowance first so even maximum-rate inputs cannot overflow. */
    uint64_t duration = (uint64_t)lane->silence_us + lane->residence_us;
    uint64_t allowance =
        (uint64_t)(lane->window - lane->burst) * UINT32_C(1000000);
    return !lane->rate_hz || duration <= allowance / lane->rate_hz;
}

static xlink_status_t validate_lane(const xlink_transport_rx_config_t* c,
                                    unsigned i) {
    const xlink_transport_rx_lane_t* lane = &c->lanes[i];
    const bool compact = lane->mode == XLINK_TRANSPORT_COMPACT;
    if (!xlink_transport_mtu(lane->mode) ||
        lane->can_id >= UINT32_C(0x20000000) || !lane->max_record ||
        (compact && lane->max_record != 8U) || !proven(lane) ||
        !c->slots[i].data) {
        return XLINK_INVALID;
    }
    if (c->slots[i].capacity < lane->max_record) {
        return XLINK_NO_SPACE;
    }
    for (unsigned j = 0; j < i; ++j) {
        const xlink_transport_rx_lane_t* earlier = &c->lanes[j];
        if (xlink_transport_allocation_conflicts(
                lane->can_id, lane->mode, earlier->can_id, earlier->mode)) {
            return XLINK_DUPLICATE;
        }
    }
    return XLINK_OK;
}

xlink_status_t xlink_transport_rx_init(xlink_transport_rx_t* rx,
                                       const xlink_transport_rx_config_t* c) {
    if (!rx || !c || !c->accept || !c->lane_count || !c->max_active ||
        c->max_active > c->lane_count || !c->lanes || !c->slots ||
        (uintptr_t)c->lanes % _Alignof(xlink_transport_rx_lane_t) ||
        (uintptr_t)c->slots % _Alignof(xlink_transport_rx_slot_t)) {
        return XLINK_INVALID;
    }
    if (rx->config) {
        return XLINK_BUSY;
    }
    for (unsigned i = 0; i < c->lane_count; ++i) {
        xlink_status_t status = validate_lane(c, i);
        if (status != XLINK_OK) {
            return status;
        }
    }
    if (!disjoint(rx, c)) {
        return XLINK_INVALID;
    }
    for (unsigned i = 0; i < c->lane_count; ++i) {
        c->slots[i].generation = 0;
        c->slots[i].observed_us = 0;
        c->slots[i].flags = 0;
    }
    *rx = (xlink_transport_rx_t){.config = c};
    return XLINK_OK;
}

xlink_status_t xlink_transport_rx_deinit(xlink_transport_rx_t* rx) {
    if (!rx || !rx->config) {
        return XLINK_INVALID;
    }
    if (rx->delivering) {
        return XLINK_BUSY;
    }
    for (unsigned i = 0; i < rx->config->lane_count; ++i) {
        if (rx->config->slots[i].flags & OPEN) {
            return XLINK_BUSY;
        }
    }
    rx->config = NULL;
    return XLINK_OK;
}

static xlink_status_t lookup(const xlink_transport_rx_t* rx, uint32_t can_id,
                             unsigned* index) {
    if (!rx || !rx->config) {
        return XLINK_INVALID;
    }
    if (rx->delivering) {
        return XLINK_BUSY;
    }
    for (unsigned i = 0; i < rx->config->lane_count; ++i) {
        if (rx->config->lanes[i].can_id == can_id) {
            *index = i;
            return XLINK_OK;
        }
    }
    return XLINK_NOT_FOUND;
}

xlink_status_t xlink_transport_rx_bind(xlink_transport_rx_t* rx,
                                       uint32_t can_id, uint64_t generation,
                                       const xlink_transport_barrier_t* proof,
                                       uint64_t now_us) {
    unsigned i;
    xlink_status_t status = lookup(rx, can_id, &i);
    if (status != XLINK_OK) {
        return status;
    }
    const xlink_transport_rx_config_t* c = rx->config;
    const xlink_transport_rx_lane_t* lane = &c->lanes[i];
    xlink_transport_rx_slot_t* s = &c->slots[i];
    if (s->flags & OPEN) {
        return XLINK_BUSY;
    }
    if (now_us < s->observed_us || !generation || generation <= s->generation ||
        !xlink_transport_barrier_ready(proof, now_us, lane->residence_us)) {
        return XLINK_DENIED;
    }
    /* An already released old frame can legitimately arrive within the
     * residence interval. Later traffic on this lane disproves the claim. */
    if ((s->flags & OBSERVED) && s->observed_us > proof->last_release_us &&
        s->observed_us - proof->last_release_us > lane->residence_us) {
        return XLINK_DENIED;
    }
    for (unsigned j = 0; j < c->lane_count; ++j) {
        if ((c->slots[j].flags & OPEN) &&
            c->slots[j].generation == generation &&
            c->lanes[j].peer == lane->peer &&
            c->lanes[j].channel == lane->channel) {
            return XLINK_DUPLICATE;
        }
    }
    s->observed_us = now_us;
    s->reference_us = now_us;
    s->generation = generation;
    s->flags = OPEN;
    return XLINK_OK;
}

static void release(xlink_transport_rx_t* rx, xlink_transport_rx_slot_t* s) {
    if (s->flags & HELD) {
        s->flags &= (uint8_t)~HELD;
        --rx->active;
    }
}

static void expire(xlink_transport_rx_t* rx, unsigned i) {
    xlink_transport_rx_slot_t* s = &rx->config->slots[i];
    if (rx->config->lanes[i].mode == XLINK_TRANSPORT_COMPACT) {
        /* Preserve the retired physical copy in its dedicated buffer. A late
         * replay cannot acquire a new deadline after a refused adoption. */
        s->flags |= EXPIRED_COPY;
    }
    release(rx, s);
}

static void shut(xlink_transport_rx_t* rx, xlink_transport_rx_slot_t* s) {
    release(rx, s);
    s->flags &= OBSERVED;
}

xlink_status_t xlink_transport_rx_close(xlink_transport_rx_t* rx,
                                        uint32_t can_id, uint64_t generation) {
    unsigned i;
    xlink_status_t status = lookup(rx, can_id, &i);
    if (status != XLINK_OK) {
        return status;
    }
    xlink_transport_rx_slot_t* s = &rx->config->slots[i];
    if (!generation || s->generation != generation) {
        return XLINK_DENIED;
    }
    shut(rx, s);
    return XLINK_OK;
}

static xlink_status_t hand_up(xlink_transport_rx_t* rx, unsigned i) {
    const xlink_transport_rx_config_t* c = rx->config;
    const xlink_transport_rx_lane_t* lane = &c->lanes[i];
    xlink_transport_rx_slot_t* s = &c->slots[i];
    const xlink_transport_rx_record_t record = {.lane = lane,
                                                .interface_id = c->interface_id,
                                                .generation = s->generation,
                                                .started_us = s->deadline_us -
                                                              lane->lifetime_us,
                                                .deadline_us = s->deadline_us,
                                                .data = s->data,
                                                .size = s->total};
    rx->delivering = true;
    xlink_status_t status = c->accept(c->context, &record);
    rx->delivering = false;
    if (status != XLINK_BUSY) {
        if (status == XLINK_OK && lane->mode == XLINK_TRANSPORT_COMPACT) {
            /* Upper admission owns the SAMPLE cursor. Its timestamp refers to
             * this physical arrival even when adoption required a retry. */
            s->reference_us = record.started_us;
            s->flags |= SEEN;
        }
        release(rx, s);
    }
    return status;
}

xlink_status_t xlink_transport_rx_service(xlink_transport_rx_t* rx,
                                          uint32_t can_id, uint64_t now_us) {
    unsigned i;
    xlink_status_t status = lookup(rx, can_id, &i);
    if (status != XLINK_OK) {
        return status;
    }
    xlink_transport_rx_slot_t* s = &rx->config->slots[i];
    if (!(s->flags & OPEN) || now_us < s->observed_us) {
        return XLINK_DENIED;
    }
    if (!(s->flags & HELD)) {
        return XLINK_NOT_FOUND;
    }
    if (now_us >= s->deadline_us) {
        expire(rx, i);
        return XLINK_TIMEOUT;
    }
    return s->next == s->total ? hand_up(rx, i) : XLINK_BUSY;
}

static xlink_status_t reserve(xlink_transport_rx_t* rx, unsigned i,
                              uint16_t total, uint64_t now_us) {
    const xlink_transport_rx_config_t* c = rx->config;
    xlink_transport_rx_slot_t* s = &c->slots[i];
    if (UINT64_MAX - now_us < c->lanes[i].lifetime_us) {
        return XLINK_EXHAUSTED;
    }
    /* Idle receivers need no timer. A new allocation can reclaim any credit
     * whose original deadline has passed without invoking sibling callbacks. */
    if (rx->active == c->max_active) {
        for (unsigned j = 0; j < c->lane_count; ++j) {
            xlink_transport_rx_slot_t* held = &c->slots[j];
            if ((held->flags & HELD) && now_us >= held->deadline_us) {
                expire(rx, j);
            }
        }
        if (rx->active == c->max_active) {
            return XLINK_BUSY;
        }
    }
    ++rx->active;
    s->flags |= HELD;
    s->total = total;
    s->next = 0;
    s->deadline_us = now_us + c->lanes[i].lifetime_us;
    return XLINK_OK;
}

static xlink_status_t start_allowed(xlink_transport_rx_t* rx, unsigned i,
                                    uint8_t transfer, uint64_t now_us) {
    const xlink_transport_rx_lane_t* lane = &rx->config->lanes[i];
    xlink_transport_rx_slot_t* s = &rx->config->slots[i];
    const bool compact = lane->mode == XLINK_TRANSPORT_COMPACT;
    if (!compact && !(s->flags & SEEN)) {
        return XLINK_OK;
    }
    if (now_us - s->reference_us > lane->silence_us) {
        shut(rx, s);
        return XLINK_EXHAUSTED;
    }
    if (compact) {
        return XLINK_OK;
    }
    uint8_t distance = (uint8_t)(transfer - s->transfer_id);
    if (!distance) {
        return XLINK_DUPLICATE;
    }
    if (distance >= 128U) {
        return XLINK_DENIED;
    }
    if (distance > lane->window) {
        shut(rx, s);
        return XLINK_EXHAUSTED;
    }
    return XLINK_OK;
}

static xlink_status_t compact_frame(xlink_transport_rx_t* rx, unsigned i,
                                    const xlink_transport_frame_t* f,
                                    uint64_t now_us, bool* consumed) {
    xlink_transport_rx_slot_t* s = &rx->config->slots[i];
    if (f->size != 8) {
        return XLINK_CORRUPT;
    }
    if (s->flags & HELD) {
        if (!memcmp(s->data, f->data, 8)) {
            return XLINK_DUPLICATE;
        }
        *consumed = false;
        return XLINK_BUSY;
    }
    xlink_status_t status = start_allowed(rx, i, 0, now_us);
    if (status == XLINK_OK) {
        if ((s->flags & (SEEN | EXPIRED_COPY)) &&
            !memcmp(s->data, f->data, 8)) {
            return s->flags & EXPIRED_COPY ? XLINK_TIMEOUT : XLINK_DUPLICATE;
        }
        status = reserve(rx, i, 8, now_us);
    }
    if (status != XLINK_OK) {
        *consumed = status != XLINK_BUSY;
        return status;
    }
    s->flags &= (uint8_t) ~(SEEN | EXPIRED_COPY);
    memmove(s->data, f->data, 8);
    s->next = 8;
    return hand_up(rx, i);
}

static xlink_status_t segment_frame(xlink_transport_rx_t* rx, unsigned i,
                                    const xlink_transport_frame_t* f,
                                    uint8_t mtu, uint64_t now_us,
                                    bool* consumed) {
    const xlink_transport_rx_lane_t* lane = &rx->config->lanes[i];
    xlink_transport_rx_slot_t* s = &rx->config->slots[i];
    bool same =
        (s->flags & HELD) && f->size >= 2 && f->data[1] == s->transfer_id;
    if (f->size >= XLINK_TRANSPORT_SEGMENT_HEADER &&
        !(f->data[0] & XLINK_TRANSPORT_FIRST) && !same) {
        return XLINK_NOT_FOUND;
    }
    xlink_transport_segment_t part;
    if (xlink_transport_segment_decode(
            mtu, f->data, f->size, same ? s->total : 0, &part) != XLINK_OK ||
        part.total > lane->max_record || (same && s->total != part.total)) {
        if (same) {
            release(rx, s);
        }
        return XLINK_CORRUPT;
    }
    if (!same) {
        xlink_status_t status = start_allowed(rx, i, part.transfer_id, now_us);
        if (status != XLINK_OK) {
            return status;
        }
        status =
            s->flags & HELD ? XLINK_BUSY : reserve(rx, i, part.total, now_us);
        if (status != XLINK_OK) {
            *consumed = status != XLINK_BUSY;
            return status;
        }
        s->reference_us = now_us;
        s->transfer_id = part.transfer_id;
        s->flags |= SEEN;
    }
    if (part.offset != s->next) {
        if (part.offset < s->next && part.size <= s->next - part.offset &&
            !memcmp(s->data + part.offset, part.data, part.size)) {
            return XLINK_DUPLICATE;
        }
        release(rx, s);
        return XLINK_CORRUPT;
    }
    memmove(s->data + part.offset, part.data, part.size);
    s->next = (uint16_t)(part.offset + part.size);
    return part.last ? hand_up(rx, i) : XLINK_OK;
}

xlink_status_t xlink_transport_rx_feed(xlink_transport_rx_t* rx,
                                       const xlink_transport_frame_t* f,
                                       uint64_t now_us, bool* consumed) {
    if (!consumed) {
        return XLINK_INVALID;
    }
    *consumed = false;
    if (!f || (!f->data && f->size)) {
        return XLINK_INVALID;
    }
    unsigned i;
    xlink_status_t status = lookup(rx, f->can_id, &i);
    if (status != XLINK_OK) {
        return status;
    }
    const xlink_transport_rx_lane_t* lane = &rx->config->lanes[i];
    xlink_transport_rx_slot_t* s = &rx->config->slots[i];
    *consumed = true;
    if (now_us < s->observed_us) {
        return XLINK_DENIED;
    }
    uint8_t mtu = xlink_transport_mtu(lane->mode);
    if (!xlink_transport_frame_valid(f, mtu)) {
        return XLINK_CORRUPT;
    }
    /* Old devices may still transmit after close. Keep their physical
     * receipt as evidence even while upper admission is fenced. */
    s->observed_us = now_us;
    s->flags |= OBSERVED;
    if (!(s->flags & OPEN)) {
        return XLINK_DENIED;
    }
    if ((s->flags & HELD) && now_us >= s->deadline_us) {
        bool expired_input = lane->mode == XLINK_TRANSPORT_COMPACT
                                 ? f->size == 8 && !memcmp(s->data, f->data, 8)
                                 : f->size >= 2 && f->data[1] == s->transfer_id;
        expire(rx, i);
        if (expired_input) {
            if (lane->mode == XLINK_TRANSPORT_COMPACT) {
                status = start_allowed(rx, i, 0, now_us);
                if (status != XLINK_OK) {
                    return status;
                }
            }
            return XLINK_TIMEOUT;
        }
    }
    return lane->mode == XLINK_TRANSPORT_COMPACT
               ? compact_frame(rx, i, f, now_us, consumed)
               : segment_frame(rx, i, f, mtu, now_us, consumed);
}

bool xlink_transport_rx_next(const xlink_transport_rx_t* rx, uint64_t now_us,
                             uint32_t* can_id, uint64_t* wake_us) {
    if (!rx || !rx->config || !can_id || !wake_us) {
        return false;
    }
    const xlink_transport_rx_config_t* c = rx->config;
    unsigned earliest = c->lane_count;
    for (unsigned i = 0; i < c->lane_count; ++i) {
        const xlink_transport_rx_slot_t* s = &c->slots[i];
        if ((s->flags & HELD) &&
            (earliest == c->lane_count ||
             s->deadline_us < c->slots[earliest].deadline_us)) {
            earliest = i;
        }
    }
    if (earliest == c->lane_count) {
        return false;
    }
    uint64_t deadline = c->slots[earliest].deadline_us;
    *can_id = c->lanes[earliest].can_id;
    *wake_us = now_us < deadline ? deadline : now_us;
    return true;
}
