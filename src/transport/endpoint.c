/**
 * \file            endpoint.c
 * \brief           Canonical A and Compact CAN kernel admission
 * \author          X-Gen Lab
 * \version         1.0.0
 * \date            2026-12-03
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <xlink/transport_endpoint.h>

#include "../codec/bytes.h"
#include "../codec/crc32c.h"
#include "compact_internal.h"
#include "frame_internal.h"

#include <string.h>

enum {
    BASE = 16,
    CRC_BYTES = 4,
    HOP_BYTES = 5,
    SAMPLE = 0x81,
    MESSAGE = 0x82,
    TRANSACTION = 0x83,
    OUTCOME = 0x84,
    SAMPLE_BYTES = 20,
    MESSAGE_BYTES = 24,
    TRANSACTION_BYTES = 16
};

static uint64_t get64(const uint8_t* p) {
    return (uint64_t)xlink_get32(p + 4) << 32U | xlink_get32(p);
}

static void put64(uint8_t* p, uint64_t v) {
    xlink_put32(p, (uint32_t)v);
    xlink_put32(p + 4, (uint32_t)(v >> 32U));
}

static uint8_t header_size(uint8_t kind) {
    if (kind == XLINK_KERNEL_SAMPLE) {
        return BASE + 2 + SAMPLE_BYTES;
    }
    return BASE + 2 + MESSAGE_BYTES + 2 + TRANSACTION_BYTES +
           (kind == XLINK_KERNEL_RESPONSE ? 3 : 0);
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
        if (!lane || !m->generation || lane->can_id > UINT32_C(0x1fffffff)) {
            return XLINK_INVALID;
        }
        if (!(m->requirements & XLINK_TRANSPORT_TRUSTED_LINK)) {
            return XLINK_DENIED;
        }
        if (m->requirements != XLINK_TRANSPORT_TRUSTED_LINK ||
            lane->mode > XLINK_TRANSPORT_COMPACT) {
            return XLINK_UNSUPPORTED;
        }
        xlink_kernel_binding_t b;
        xlink_status_t result = live(kernel, m, &b);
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
                f->schema != XLINK_TRANSPORT_VELOCITY_I16_SCHEMA ||
                f->size != 4U || f->window != lane->window ||
                lane->max_record != 8U) {
                return XLINK_UNSUPPORTED;
            }
        } else if ((uint32_t)header_size(f->kind) + HOP_BYTES + CRC_BYTES +
                       f->size >
                   lane->max_record) {
            return XLINK_NO_SPACE;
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

static void encode_canonical(const xlink_kernel_binding_t* b,
                             const xlink_kernel_message_t* m, uint8_t hops,
                             uint8_t* out, uint16_t size) {
    const xlink_kernel_flow_t* f = b->flow;
    uint8_t* p = out + 1;
    uint8_t h = header_size(f->kind);
    *out = hops;
    p[0] = (uint8_t)(0xa0U | f->kind);
    p[1] = 0;
    p[2] = f->traffic_class;
    p[3] = h;
    xlink_put16(p + 4, f->size);
    xlink_put16(p + 6, f->source);
    xlink_put16(p + 8, f->destination);
    xlink_put16(p + 10, f->source_endpoint);
    xlink_put16(p + 12, f->destination_endpoint);
    xlink_put16(p + 14, b->domain);
    uint8_t* e = p + BASE;
    if (f->kind == XLINK_KERNEL_SAMPLE) {
        e[0] = SAMPLE;
        e[1] = SAMPLE_BYTES;
        put64(e + 2, m->source_generation);
        put64(e + 10, m->target_generation);
        xlink_put32(e + 18, m->sequence);
    } else {
        e[0] = MESSAGE;
        e[1] = MESSAGE_BYTES;
        put64(e + 2, m->source_generation);
        put64(e + 10, m->rpc->message_id);
        put64(e + 18, m->target_generation);
        e += 2 + MESSAGE_BYTES;
        e[0] = TRANSACTION;
        e[1] = TRANSACTION_BYTES;
        put64(e + 2, m->rpc->requester_generation);
        put64(e + 10, m->rpc->transaction_id);
        if (f->kind == XLINK_KERNEL_RESPONSE) {
            e += 2 + TRANSACTION_BYTES;
            e[0] = OUTCOME;
            e[1] = 1;
            e[2] = m->rpc->outcome;
        }
    }
    if (m->size) {
        memcpy(p + h, m->data, m->size);
    }
    size_t body = (size_t)size - HOP_BYTES - CRC_BYTES;
    xlink_put32(p + body, xlink_crc32c_value(p, body));
    xlink_put32(out + size - CRC_BYTES,
                xlink_crc32c_value(out, size - CRC_BYTES));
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
    bool compact = map->lane->mode == XLINK_TRANSPORT_COMPACT;
    if (compact && remaining_hops != 0U) {
        return XLINK_UNSUPPORTED;
    }
    uint32_t size = compact ? 8U
                            : (uint32_t)header_size(f->kind) + CRC_BYTES +
                                  HOP_BYTES + f->size;
    if (size > capacity || size > map->lane->max_record) {
        return XLINK_NO_SPACE;
    }
    if (compact) {
        xlink_transport_compact_write(out, message->sequence, message->data);
    } else {
        encode_canonical(&b, message, remaining_hops, out, (uint16_t)size);
    }
    *written = (uint16_t)size;
    return XLINK_OK;
}

/* Unknown optional TLVs keep their covered bytes. Required identity widths,
 * critical bits and strict ordering are verified before kernel admission. */
static xlink_status_t entries(const uint8_t* p, size_t left, uint8_t kind,
                              xlink_kernel_message_t* m,
                              xlink_kernel_rpc_t* rpc) {
    uint8_t previous = 0, seen = 0;
    while (left != 0U) {
        if (left < 2U || p[1] > left - 2U) {
            return XLINK_CORRUPT;
        }
        uint8_t n = p[0] & 0x7fU, w = p[1];
        if (n <= previous) {
            return XLINK_CORRUPT;
        }
        previous = n;
        if (n <= 4U) {
            static const uint8_t widths[] = {SAMPLE_BYTES, MESSAGE_BYTES,
                                             TRANSACTION_BYTES, 1U};
            if (!(p[0] & 0x80U) || w != widths[n - 1U]) {
                return XLINK_CORRUPT;
            }
            seen |= (uint8_t)(1U << (n - 1U));
            switch (p[0]) {
                case SAMPLE:
                    m->source_generation = get64(p + 2);
                    m->target_generation = get64(p + 10);
                    m->sequence = xlink_get32(p + 18);
                    break;
                case MESSAGE:
                    m->source_generation = get64(p + 2);
                    rpc->message_id = get64(p + 10);
                    m->target_generation = get64(p + 18);
                    break;
                case TRANSACTION:
                    rpc->requester_generation = get64(p + 2);
                    rpc->transaction_id = get64(p + 10);
                    break;
                case OUTCOME:
                    if (p[2] != 0U) {
                        return XLINK_UNSUPPORTED;
                    }
                    rpc->outcome = p[2];
                    break;
            }
        } else if (p[0] & 0x80U) {
            return XLINK_UNSUPPORTED;
        }
        p += 2U + w;
        left -= 2U + w;
    }
    uint8_t required = kind == XLINK_KERNEL_SAMPLE
                           ? 1U
                           : (kind == XLINK_KERNEL_REQUEST ? 6U : 14U);
    return seen == required ? XLINK_OK : XLINK_CORRUPT;
}

static xlink_status_t decode_canonical(const xlink_kernel_binding_t* b,
                                       const xlink_transport_rx_record_t* r,
                                       xlink_kernel_message_t* m,
                                       xlink_kernel_rpc_t* rpc) {
    if (r->size < HOP_BYTES + BASE + CRC_BYTES) {
        return XLINK_CORRUPT;
    }
    const uint8_t* p = r->data + 1;
    uint8_t h = p[3];
    size_t body = (size_t)r->size - HOP_BYTES - CRC_BYTES;
    if (h < BASE || h > body || xlink_get16(p + 4) != body - h ||
        xlink_get32(r->data + r->size - CRC_BYTES) !=
            xlink_crc32c_value(r->data, r->size - CRC_BYTES) ||
        xlink_get32(p + body) != xlink_crc32c_value(p, body)) {
        return XLINK_CORRUPT;
    }
    const xlink_kernel_flow_t* f = b->flow;
    if (p[0] != (0xa0U | f->kind) || p[1] != 0 || p[2] != f->traffic_class ||
        xlink_get16(p + 6) != f->source ||
        xlink_get16(p + 8) != f->destination ||
        xlink_get16(p + 10) != f->source_endpoint ||
        xlink_get16(p + 12) != f->destination_endpoint ||
        xlink_get16(p + 14) != b->domain || body - h != f->size) {
        return XLINK_DENIED;
    }
    m->data = p + h;
    m->size = f->size;
    m->rpc = f->kind == XLINK_KERNEL_SAMPLE ? NULL : rpc;
    return entries(p + BASE, h - BASE, f->kind, m, rpc);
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
    if (r->lane != map->lane || r->generation != map->generation ||
        port->interface_id != r->interface_id ||
        r->started_us >= r->deadline_us || r->size > map->lane->max_record) {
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
    if (r->lane->mode != XLINK_TRANSPORT_COMPACT || r->size != 8U) {
        return XLINK_CORRUPT;
    }
    const xlink_kernel_message_t m = {.source_generation = b.source_generation,
                                      .target_generation = b.target_generation,
                                      .sequence = xlink_get32(r->data),
                                      .expires_us =
                                          map->freshness ? &expiry : NULL,
                                      .data = r->data + 4,
                                      .size = 4};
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
    xlink_kernel_message_t m = {.expires_us = map->freshness ? &expiry : NULL};
    xlink_kernel_rpc_t rpc = {0};
    result = decode_canonical(&b, r, &m, &rpc);
    if (result != XLINK_OK) {
        return result;
    }
    return xlink_kernel_ingress(port->kernel, map->flow_id, &m, r->started_us);
}
