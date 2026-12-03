/**
 * \file            can.c
 * \brief           Bind router admission and origin traffic to segmented CAN
 * \author          X-Gen Lab
 * \version         2.2.0
 * \date            2026-12-04
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <xlink/network/can.h>

#include <xlink/base/requirements.h>

static xlink_status_t check_trust(uint8_t requirements) {
    if (!(requirements & XLINK_TRANSPORT_TRUSTED_LINK)) {
        return XLINK_DENIED;
    }
    return requirements == XLINK_TRANSPORT_TRUSTED_LINK ? XLINK_OK
                                                        : XLINK_UNSUPPORTED;
}

static xlink_status_t submit(const xlink_network_can_path_t* path,
                             uint64_t generation, const uint8_t* wire,
                             uint16_t size, uint64_t deadline) {
    if (!path || !path->tx || !path->now || !path->residence_us ||
        !generation || !wire || !size) {
        return XLINK_INVALID;
    }
    uint64_t now = path->now(path->clock_context);
    if (now >= deadline) {
        return XLINK_TIMEOUT;
    }
    if (deadline - now > path->residence_us) {
        deadline = now + path->residence_us;
    }
    const xlink_transport_tx_record_t record = {.data = wire,
                                                .size = size,
                                                .deadline_us = deadline,
                                                .ownership =
                                                    XLINK_TRANSPORT_COPY};
    return xlink_transport_tx_submit(path->tx, path->lane, generation, &record);
}

xlink_status_t xlink_network_can_send(void* context,
                                      const xlink_router_link_t* egress,
                                      uint64_t generation, const uint8_t* wire,
                                      uint16_t size, uint64_t deadline_us) {
    const xlink_network_can_tx_t* out = context;
    if (!out || !out->paths || !out->count || !egress) {
        return XLINK_INVALID;
    }
    const xlink_network_can_path_t* chosen = NULL;
    for (unsigned i = 0; i < out->count; ++i) {
        const xlink_network_can_path_t* path = &out->paths[i];
        if (path->interface_id != egress->interface_id ||
            path->peer != egress->peer) {
            continue;
        }
        if (chosen) {
            return XLINK_DUPLICATE;
        }
        chosen = path;
    }
    return chosen ? submit(chosen, generation, wire, size, deadline_us)
                  : XLINK_NOT_FOUND;
}

xlink_status_t
xlink_network_can_accept(void* context,
                         const xlink_transport_rx_record_t* record) {
    const xlink_network_can_rx_t* in = context;
    if (!in || !in->router || !in->inputs || !in->count || !in->now ||
        !record || !record->lane || !record->data || !record->generation) {
        return XLINK_INVALID;
    }
    xlink_status_t status = check_trust(in->requirements);
    if (status != XLINK_OK) {
        return status;
    }
    if (record->lane->mode != XLINK_TRANSPORT_SEGMENT_CLASSIC &&
        record->lane->mode != XLINK_TRANSPORT_SEGMENT_FD) {
        return XLINK_UNSUPPORTED;
    }
    if (record->size > record->lane->max_record) {
        return XLINK_NO_SPACE;
    }
    const xlink_network_can_ingress_t* match = NULL;
    for (unsigned i = 0; i < in->count; ++i) {
        const xlink_network_can_ingress_t* plan = &in->inputs[i];
        if (plan->interface_id != record->interface_id ||
            plan->lane != record->lane) {
            continue;
        }
        if (match) {
            return XLINK_DUPLICATE;
        }
        match = plan;
    }
    if (!match || match->link == XLINK_ROUTER_LOCAL ||
        match->generation != record->generation) {
        return XLINK_DENIED;
    }
    uint64_t now = in->now(in->clock_context);
    if (now < record->started_us) {
        return XLINK_INVALID;
    }
    return xlink_router_ingress(in->router, match->link, match->generation,
                                record->data, record->size, record->deadline_us,
                                now);
}

xlink_status_t
xlink_network_can_origin_send(void* context,
                              const xlink_canonical_record_t* record,
                              uint64_t deadline_us) {
    const xlink_network_can_origin_t* origin = context;
    if (!origin || !origin->path || !origin->scratch || !record) {
        return XLINK_INVALID;
    }
    xlink_status_t status = check_trust(origin->requirements);
    if (status != XLINK_OK) {
        return status;
    }
    xlink_canonical_record_t envelope = *record;
    envelope.remaining_hops = origin->hop_limit;
    size_t size;
    status = xlink_canonical_encode(&envelope, origin->scratch,
                                    origin->capacity, &size);
    return status == XLINK_OK
               ? submit(origin->path, origin->generation, origin->scratch,
                        (uint16_t)size, deadline_us)
               : status;
}
