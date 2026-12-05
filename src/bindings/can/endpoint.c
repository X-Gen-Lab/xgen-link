/**
 * \file            endpoint.c
 * \brief           Canonical A and Compact CAN kernel admission
 * \author          X-Gen Lab
 * \version         2.0.0
 * \date            2026-12-03
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <xlink/bindings/can/endpoint.h>

#include "channel_internal.h"
#include "frame_internal.h"
#include <xlink/codec/canonical.h>
#include <xlink/codec/compact.h>

static uint8_t canonical_kind(uint8_t local_kind) {
    switch (local_kind) {
        case XLINK_KERNEL_SAMPLE:
            return XLINK_CANONICAL_SAMPLE;
        case XLINK_KERNEL_REQUEST:
            return XLINK_CANONICAL_REQUEST;
        case XLINK_KERNEL_RESPONSE:
            return XLINK_CANONICAL_RESPONSE;
        default:
            return 0;
    }
}

static xlink_status_t live(xlink_kernel_t* kernel,
                           const xlink_transport_map_t* m,
                           xlink_kernel_binding_t* b) {
    xlink_status_t result = xlink_kernel_describe(kernel, m->flow_id, b);
    if (result != XLINK_OK) {
        return result;
    }
    if (b->source_peer == b->target_peer ||
        b->source_generation != m->source_generation ||
        b->target_generation != m->target_generation) {
        return XLINK_DENIED;
    }
    return XLINK_OK;
}

xlink_status_t xlink_transport_endpoint_init(xlink_transport_endpoint_t* port,
                                             xlink_kernel_t* kernel,
                                             uint16_t interface_id,
                                             const xlink_transport_map_t* maps,
                                             uint8_t count) {
    if (!port || !kernel || !maps || !count) {
        return XLINK_INVALID;
    }
    for (unsigned i = 0; i < count; ++i) {
        const xlink_transport_map_t* m = &maps[i];
        const xlink_transport_rx_lane_t* lane = m->lane;
        if (!lane || !m->generation ||
            lane->can_id > XLINK_CAN_EXTENDED_ID_MAX) {
            return XLINK_INVALID;
        }
        xlink_status_t result = xlink_can_trusted_only(m->requirements);
        if (result != XLINK_OK) {
            return result;
        }
        if (lane->mode != XLINK_TRANSPORT_COMPACT &&
            !xlink_can_segmented(lane->mode)) {
            return XLINK_UNSUPPORTED;
        }
        xlink_kernel_binding_t b;
        result = live(kernel, m, &b);
        if (result != XLINK_OK) {
            return result;
        }
        const xlink_kernel_flow_t* f = b.flow;
        if (f->timed != (m->freshness != NULL) ||
            (m->freshness &&
             m->freshness->age_at_first_us >= m->freshness->lifespan_us)) {
            return XLINK_DENIED;
        }
        if (lane->mode == XLINK_TRANSPORT_COMPACT) {
            if (f->kind != XLINK_KERNEL_SAMPLE ||
                f->schema != XLINK_COMPACT_VELOCITY_I16_SCHEMA ||
                f->size != XLINK_COMPACT_PAYLOAD_SIZE ||
                f->window != lane->window ||
                lane->max_record != XLINK_COMPACT_RECORD_SIZE) {
                return XLINK_UNSUPPORTED;
            }
        } else {
            size_t size;
            result =
                xlink_canonical_size(canonical_kind(f->kind), f->size, &size);
            if (result != XLINK_OK) {
                return result;
            }
            if (size > lane->max_record) {
                return XLINK_NO_SPACE;
            }
        }
        for (unsigned j = 0; j < i; ++j) {
            const xlink_transport_rx_lane_t* other = maps[j].lane;
            if (xlink_transport_allocation_conflicts(
                    lane->can_id, lane->mode, other->can_id, other->mode)) {
                return XLINK_DUPLICATE;
            }
        }
    }
    *port = (xlink_transport_endpoint_t){.kernel = kernel,
                                         .maps = maps,
                                         .count = count,
                                         .interface_id = interface_id};
    return XLINK_OK;
}

static const xlink_transport_map_t* find(const xlink_transport_endpoint_t* port,
                                         uint32_t id) {
    for (unsigned i = 0; i < port->count; ++i) {
        if (port->maps[i].lane->can_id == id) {
            return &port->maps[i];
        }
    }
    return NULL;
}

xlink_status_t xlink_transport_endpoint_encode(
    const xlink_transport_endpoint_t* port, uint32_t can_id,
    uint64_t generation, const xlink_kernel_message_t* message,
    uint8_t remaining_hops, uint64_t now_us, uint8_t* out, size_t capacity,
    uint16_t* written) {
    if (!port || !message || !out || !written) {
        return XLINK_INVALID;
    }
    const xlink_transport_map_t* map = find(port, can_id);
    if (!map) {
        return XLINK_NOT_FOUND;
    }
    if (generation != map->generation) {
        return XLINK_DENIED;
    }
    xlink_kernel_binding_t b;
    xlink_status_t status = live(port->kernel, map, &b);
    if (status != XLINK_OK) {
        return status;
    }
    const xlink_kernel_flow_t* f = b.flow;
    if (b.source_peer || message->source_generation != b.source_generation ||
        message->target_generation != b.target_generation) {
        return XLINK_DENIED;
    }
    if (message->size != f->size || (message->size && !message->data) ||
        f->timed != (message->expires_us != NULL) ||
        (f->kind != XLINK_KERNEL_SAMPLE) != (message->rpc != NULL)) {
        return XLINK_INVALID;
    }
    if (f->timed && now_us >= *message->expires_us) {
        return XLINK_TIMEOUT;
    }
    if (message->rpc &&
        (message->sequence || message->rpc->outcome ||
         message->rpc->requester_generation != (f->kind == XLINK_KERNEL_REQUEST
                                                    ? b.source_generation
                                                    : b.target_generation))) {
        return XLINK_DENIED;
    }
    if (capacity > map->lane->max_record) {
        capacity = map->lane->max_record;
    }
    if (map->lane->mode == XLINK_TRANSPORT_COMPACT) {
        if (remaining_hops) {
            return XLINK_UNSUPPORTED;
        }
        status = xlink_compact_encode(message->sequence, message->data,
                                      message->size, out, capacity);
        if (status == XLINK_OK) {
            *written = XLINK_COMPACT_RECORD_SIZE;
        }
        return status;
    }
    xlink_canonical_record_t record = {.source_generation = b.source_generation,
                                       .target_generation = b.target_generation,
                                       .payload = message->data,
                                       .payload_size = message->size,
                                       .domain = b.domain,
                                       .source = f->source,
                                       .destination = f->destination,
                                       .source_endpoint = f->source_endpoint,
                                       .destination_endpoint =
                                           f->destination_endpoint,
                                       .kind = canonical_kind(f->kind),
                                       .traffic_class = f->traffic_class,
                                       .remaining_hops = remaining_hops};
    if (message->rpc) {
        record.identity.rpc = (xlink_canonical_rpc_t){
            .message_id = message->rpc->message_id,
            .requester_generation = message->rpc->requester_generation,
            .transaction_id = message->rpc->transaction_id};
    } else {
        record.identity.sequence = message->sequence;
    }
    size_t size;
    status = xlink_canonical_encode(&record, out, capacity, &size);
    if (status == XLINK_OK) {
        /* The checked capacity includes the lane's u16 transfer limit. */
        *written = (uint16_t)size;
    }
    return status;
}

static xlink_status_t incoming(xlink_transport_endpoint_t* port,
                               const xlink_transport_rx_record_t* r,
                               const xlink_transport_map_t** out,
                               xlink_kernel_binding_t* b, uint64_t* expiry) {
    if (!port || !r || !r->lane || !r->data) {
        return XLINK_INVALID;
    }
    const xlink_transport_map_t* map = find(port, r->lane->can_id);
    if (!map) {
        return XLINK_NOT_FOUND;
    }
    if (!xlink_can_rx_on_lane(r, map->lane, port->interface_id) ||
        r->generation != map->generation || r->started_us >= r->deadline_us ||
        r->size > map->lane->max_record) {
        return XLINK_DENIED;
    }
    xlink_status_t status = live(port->kernel, map, b);
    if (status != XLINK_OK || !b->source_peer) {
        return status == XLINK_OK ? XLINK_DENIED : status;
    }
    if (map->freshness) {
        uint32_t remaining =
            map->freshness->lifespan_us - map->freshness->age_at_first_us;
        if (r->started_us > UINT64_MAX - remaining) {
            return XLINK_INVALID;
        }
        *expiry = r->started_us + remaining;
    }
    *out = map;
    return XLINK_OK;
}

xlink_status_t
xlink_transport_compact_accept(void* context,
                               const xlink_transport_rx_record_t* r) {
    xlink_transport_endpoint_t* port = context;
    xlink_kernel_binding_t b;
    const xlink_transport_map_t* map;
    uint64_t expiry;
    xlink_status_t result = incoming(port, r, &map, &b, &expiry);
    if (result != XLINK_OK) {
        return result;
    }
    if (r->lane->mode != XLINK_TRANSPORT_COMPACT) {
        return XLINK_CORRUPT;
    }
    xlink_compact_sample_t sample;
    result = xlink_compact_decode(r->data, r->size, &sample);
    if (result != XLINK_OK) {
        return result;
    }
    const xlink_kernel_message_t m = {.source_generation = b.source_generation,
                                      .target_generation = b.target_generation,
                                      .sequence = sample.sequence,
                                      .expires_us =
                                          map->freshness ? &expiry : NULL,
                                      .data = sample.payload,
                                      .size = XLINK_COMPACT_PAYLOAD_SIZE};
    return xlink_kernel_ingress(port->kernel, map->flow_id, &m, r->started_us);
}

xlink_status_t
xlink_transport_endpoint_accept(void* context,
                                const xlink_transport_rx_record_t* r) {
    if (r && r->lane && r->lane->mode == XLINK_TRANSPORT_COMPACT) {
        return xlink_transport_compact_accept(context, r);
    }
    xlink_transport_endpoint_t* port = context;
    xlink_kernel_binding_t b;
    const xlink_transport_map_t* map;
    uint64_t expiry;
    xlink_status_t result = incoming(port, r, &map, &b, &expiry);
    if (result != XLINK_OK) {
        return result;
    }
    xlink_canonical_record_t record;
    result = xlink_canonical_decode(r->data, r->size, &record);
    if (result != XLINK_OK) {
        return result;
    }
    if (record.kind == XLINK_CANONICAL_RESPONSE && record.code) {
        return XLINK_UNSUPPORTED;
    }
    const xlink_kernel_flow_t* f = b.flow;
    if (record.kind != canonical_kind(f->kind) ||
        record.traffic_class != f->traffic_class || record.domain != b.domain ||
        record.source != f->source || record.destination != f->destination ||
        record.source_endpoint != f->source_endpoint ||
        record.destination_endpoint != f->destination_endpoint ||
        record.payload_size != f->size) {
        return XLINK_DENIED;
    }
    xlink_kernel_message_t m = {.source_generation = record.source_generation,
                                .target_generation = record.target_generation,
                                .expires_us = map->freshness ? &expiry : NULL,
                                .data = record.payload,
                                .size = record.payload_size};
    xlink_kernel_rpc_t rpc;
    if (f->kind == XLINK_KERNEL_SAMPLE) {
        m.sequence = record.identity.sequence;
    } else {
        rpc = (xlink_kernel_rpc_t){
            .message_id = record.identity.rpc.message_id,
            .requester_generation = record.identity.rpc.requester_generation,
            .transaction_id = record.identity.rpc.transaction_id};
        m.rpc = &rpc;
    }
    return xlink_kernel_ingress(port->kernel, map->flow_id, &m, r->started_us);
}
