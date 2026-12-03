/**
 * \file            record.c
 * \brief           Canonical A record geometry, extensions and integrity
 * \author          X-Gen Lab
 * \version         2.0.0
 * \date            2026-12-03
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <xlink/codec/canonical.h>

#include "../bytes.h"
#include "../crc32c.h"
#include <stdbool.h>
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
    return ((uint64_t)xlink_get32(p + 4) << 32U) | xlink_get32(p);
}

static void put64(uint8_t* p, uint64_t v) {
    xlink_put32(p, (uint32_t)v);
    xlink_put32(p + 4, (uint32_t)(v >> 32U));
}

static uint8_t header_size(uint8_t kind) {
    switch (kind) {
        case XLINK_CANONICAL_SAMPLE:
            return BASE + 2 + SAMPLE_BYTES;
        case XLINK_CANONICAL_REQUEST:
        case XLINK_CANONICAL_RESPONSE:
            return BASE + 2 + MESSAGE_BYTES + 2 + TRANSACTION_BYTES +
                   (kind == XLINK_CANONICAL_RESPONSE ? 3U : 0U);
        default:
            return 0;
    }
}

xlink_status_t xlink_canonical_size(uint8_t kind, uint16_t payload_size,
                                    size_t* record_size) {
    if (!record_size) {
        return XLINK_INVALID;
    }
    uint8_t h = header_size(kind);
    if (!h) {
        return XLINK_UNSUPPORTED;
    }
    size_t overhead = h + CRC_BYTES + HOP_BYTES;
#if SIZE_MAX <= UINT16_MAX
    if (payload_size > SIZE_MAX - overhead) {
        return XLINK_NO_SPACE;
    }
#endif
    *record_size = payload_size + overhead;
    return XLINK_OK;
}

static bool address_valid(uint8_t traffic, uint16_t domain, uint16_t src,
                          uint16_t dst, uint16_t src_ep, uint16_t dst_ep) {
    return traffic <= 3U && domain && src && dst && src_ep && dst_ep;
}

xlink_status_t xlink_canonical_encode(const xlink_canonical_record_t* r,
                                      uint8_t* out, size_t capacity,
                                      size_t* written) {
    if (!r || !out || !written || (r->payload_size && !r->payload)) {
        return XLINK_INVALID;
    }
    size_t size;
    xlink_status_t status =
        xlink_canonical_size(r->kind, r->payload_size, &size);
    if (status != XLINK_OK) {
        return status;
    }
    if (!address_valid(r->traffic_class, r->domain, r->source, r->destination,
                       r->source_endpoint, r->destination_endpoint) ||
        !r->source_generation || !r->target_generation ||
        (r->kind != XLINK_CANONICAL_SAMPLE &&
         r->identity.rpc.requester_generation !=
             (r->kind == XLINK_CANONICAL_REQUEST ? r->source_generation
                                                 : r->target_generation))) {
        return XLINK_DENIED;
    }
    if (size > capacity) {
        return XLINK_NO_SPACE;
    }
    uint8_t* p = out + 1;
    uint8_t h = (uint8_t)(size - r->payload_size - CRC_BYTES - HOP_BYTES);
    *out = r->remaining_hops;
    p[0] = r->kind;
    p[1] = 0;
    p[2] = r->traffic_class;
    p[3] = h;
    xlink_put16(p + 4, r->payload_size);
    xlink_put16(p + 6, r->source);
    xlink_put16(p + 8, r->destination);
    xlink_put16(p + 10, r->source_endpoint);
    xlink_put16(p + 12, r->destination_endpoint);
    xlink_put16(p + 14, r->domain);
    uint8_t* e = p + BASE;
    if (r->kind == XLINK_CANONICAL_SAMPLE) {
        e[0] = SAMPLE;
        e[1] = SAMPLE_BYTES;
        put64(e + 2, r->source_generation);
        put64(e + 10, r->target_generation);
        xlink_put32(e + 18, r->identity.sequence);
    } else {
        e[0] = MESSAGE;
        e[1] = MESSAGE_BYTES;
        put64(e + 2, r->source_generation);
        put64(e + 10, r->identity.rpc.message_id);
        put64(e + 18, r->target_generation);
        e += 2 + MESSAGE_BYTES;
        e[0] = TRANSACTION;
        e[1] = TRANSACTION_BYTES;
        put64(e + 2, r->identity.rpc.requester_generation);
        put64(e + 10, r->identity.rpc.transaction_id);
        if (r->kind == XLINK_CANONICAL_RESPONSE) {
            e += 2 + TRANSACTION_BYTES;
            e[0] = OUTCOME;
            e[1] = 1;
            e[2] = 0;
        }
    }
    if (r->payload_size) {
        memcpy(p + h, r->payload, r->payload_size);
    }
    size_t body = (size_t)size - HOP_BYTES - CRC_BYTES;
    xlink_put32(p + body, xlink_crc32c_value(p, body));
    xlink_put32(out + size - CRC_BYTES,
                xlink_crc32c_value(out, size - CRC_BYTES));
    *written = size;
    return XLINK_OK;
}

/* Borrow extension values until both syntax and identity checks succeed. This
 * keeps the caller's view atomic without stacking another full descriptor. */
typedef struct {
    const uint8_t* identity;
    const uint8_t* transaction;
} entries_t;

static xlink_status_t read_entries(const uint8_t* p, size_t left, uint8_t kind,
                                   entries_t* entries) {
    uint8_t previous = 0, seen = 0;
    while (left) {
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
                case MESSAGE:
                    entries->identity = p + 2;
                    break;
                case TRANSACTION:
                    entries->transaction = p + 2;
                    break;
                case OUTCOME:
                    if (p[2]) {
                        return XLINK_UNSUPPORTED;
                    }
                    break;
            }
        } else if (p[0] & 0x80U) {
            return XLINK_UNSUPPORTED;
        }
        p += 2U + w;
        left -= 2U + w;
    }
    uint8_t required = kind == XLINK_CANONICAL_SAMPLE
                           ? 1U
                           : (kind == XLINK_CANONICAL_REQUEST ? 6U : 14U);
    return seen == required ? XLINK_OK : XLINK_CORRUPT;
}

xlink_status_t xlink_canonical_decode(const uint8_t* wire, size_t size,
                                      xlink_canonical_record_t* out) {
    if (!wire || !out) {
        return XLINK_INVALID;
    }
    if (size < HOP_BYTES + BASE + CRC_BYTES) {
        return XLINK_CORRUPT;
    }
    const uint8_t* p = wire + 1;
    uint8_t h = p[3];
    uint16_t length = xlink_get16(p + 4);
    size_t body = size - HOP_BYTES - CRC_BYTES;
    if (h < BASE || h > body || length != body - h ||
        xlink_get32(wire + size - CRC_BYTES) !=
            xlink_crc32c_value(wire, size - CRC_BYTES) ||
        xlink_get32(p + body) != xlink_crc32c_value(p, body)) {
        return XLINK_CORRUPT;
    }
    uint16_t src = xlink_get16(p + 6), dst = xlink_get16(p + 8);
    uint16_t src_ep = xlink_get16(p + 10), dst_ep = xlink_get16(p + 12);
    uint16_t domain = xlink_get16(p + 14);
    if (!header_size(p[0]) || p[1] ||
        !address_valid(p[2], domain, src, dst, src_ep, dst_ep)) {
        return XLINK_DENIED;
    }
    entries_t e = {0};
    xlink_status_t status = read_entries(p + BASE, h - BASE, p[0], &e);
    if (status != XLINK_OK) {
        return status;
    }
    bool sample = p[0] == XLINK_CANONICAL_SAMPLE;
    uint64_t source = get64(e.identity);
    uint64_t target = get64(e.identity + (sample ? 8U : 16U));
    uint64_t requester = p[0] == XLINK_CANONICAL_REQUEST ? source : target;
    if (!source || !target || (!sample && get64(e.transaction) != requester)) {
        return XLINK_DENIED;
    }
    *out = (xlink_canonical_record_t){.source_generation = source,
                                      .target_generation = target,
                                      .payload = p + h,
                                      .payload_size = length,
                                      .domain = domain,
                                      .source = src,
                                      .destination = dst,
                                      .source_endpoint = src_ep,
                                      .destination_endpoint = dst_ep,
                                      .kind = p[0],
                                      .traffic_class = p[2],
                                      .remaining_hops = wire[0]};
    if (sample) {
        out->identity.sequence = xlink_get32(e.identity + 16);
    } else {
        out->identity.rpc =
            (xlink_canonical_rpc_t){.message_id = get64(e.identity + 8),
                                    .requester_generation = requester,
                                    .transaction_id = get64(e.transaction + 8)};
    }
    return XLINK_OK;
}
