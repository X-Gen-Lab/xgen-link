/**
 * \file            record.c
 * \brief           Canonical A record geometry, extensions and integrity
 * \author          X-Gen Lab
 * \version         2.2.0
 * \date            2026-12-04
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <xlink/codec/canonical.h>

#include "../bytes.h"
#include "../crc32c.h"
#include "record_internal.h"
#include <stdbool.h>
#include <string.h>

enum {
    BASE = XLINK_CANONICAL_BASE_HEADER,
    CRC_BYTES = XLINK_CANONICAL_CRC_BYTES,
    HOP_BYTES = 5,
    SAMPLE = 0x81,
    MESSAGE = 0x82,
    TRANSACTION = 0x83,
    OUTCOME = 0x84,
    ACK = 0x85,
    STREAM = 0x86,
    SAMPLE_BYTES = 20,
    MESSAGE_BYTES = 24,
    TRANSACTION_BYTES = 16,
    OUTCOME_BYTES = 1,
    ACK_BYTES = 9,
    STREAM_BYTES = 17,
    MESSAGE_HEADER = BASE + 2 + MESSAGE_BYTES,
    REQUEST_HEADER = MESSAGE_HEADER + 2 + TRANSACTION_BYTES,
    SAMPLE_BIT = 1U << ((SAMPLE & 0x7fU) - 1U),
    MESSAGE_BIT = 1U << ((MESSAGE & 0x7fU) - 1U),
    TRANSACTION_BIT = 1U << ((TRANSACTION & 0x7fU) - 1U),
    OUTCOME_BIT = 1U << ((OUTCOME & 0x7fU) - 1U),
    ACK_BIT = 1U << ((ACK & 0x7fU) - 1U),
    STREAM_BIT = 1U << ((STREAM & 0x7fU) - 1U)
};

typedef struct {
    uint8_t header_size;
    uint8_t required_entries;
} geometry_t;

static geometry_t geometry(uint8_t kind) {
    switch (kind) {
        case XLINK_CANONICAL_SAMPLE:
        case XLINK_CANONICAL_GROUP_SAMPLE:
            return (geometry_t){BASE + 2 + SAMPLE_BYTES, SAMPLE_BIT};
        case XLINK_CANONICAL_EVENT:
        case XLINK_CANONICAL_GROUP_EVENT:
            return (geometry_t){MESSAGE_HEADER, MESSAGE_BIT};
        case XLINK_CANONICAL_REQUEST:
            return (geometry_t){REQUEST_HEADER, MESSAGE_BIT | TRANSACTION_BIT};
        case XLINK_CANONICAL_RESPONSE:
            return (geometry_t){REQUEST_HEADER + 2 + OUTCOME_BYTES,
                                MESSAGE_BIT | TRANSACTION_BIT | OUTCOME_BIT};
        case XLINK_CANONICAL_ACK:
            return (geometry_t){MESSAGE_HEADER + 2 + ACK_BYTES,
                                MESSAGE_BIT | ACK_BIT};
        case XLINK_CANONICAL_STREAM:
            return (geometry_t){MESSAGE_HEADER + 2 + STREAM_BYTES,
                                MESSAGE_BIT | STREAM_BIT};
        default:
            return (geometry_t){0};
    }
}

static uint64_t get64(const uint8_t* p) {
    return ((uint64_t)xlink_get32(p + 4) << 32U) | xlink_get32(p);
}

static void put64(uint8_t* p, uint64_t v) {
    xlink_put32(p, (uint32_t)v);
    xlink_put32(p + 4, (uint32_t)(v >> 32U));
}

xlink_status_t xlink_canonical_size(uint8_t kind, uint16_t payload_size,
                                    size_t* record_size) {
    if (!record_size) {
        return XLINK_INVALID;
    }
    geometry_t g = geometry(kind);
    if (!g.header_size) {
        return XLINK_UNSUPPORTED;
    }
    if (kind == XLINK_CANONICAL_ACK && payload_size) {
        return XLINK_INVALID;
    }
    size_t overhead = (size_t)g.header_size + CRC_BYTES + HOP_BYTES;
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

static bool rpc_kind(uint8_t kind) {
    return kind == XLINK_CANONICAL_REQUEST || kind == XLINK_CANONICAL_RESPONSE;
}

static bool sample_kind(uint8_t kind) {
    return kind == XLINK_CANONICAL_SAMPLE ||
           kind == XLINK_CANONICAL_GROUP_SAMPLE;
}

static xlink_status_t check_ack(uint8_t stage, uint16_t payload_size) {
    if (stage != XLINK_CANONICAL_RECEIVED &&
        stage != XLINK_CANONICAL_DELIVERED) {
        return XLINK_UNSUPPORTED;
    }
    return payload_size ? XLINK_CORRUPT : XLINK_OK;
}

/* Negotiated credit and current stream progress belong to the endpoints. */
static xlink_status_t check_stream(uint8_t operation, uint16_t payload_size,
                                   uint32_t offset, uint32_t limit) {
    if (operation < XLINK_CANONICAL_STREAM_OPEN ||
        operation > XLINK_CANONICAL_STREAM_PROBE) {
        return XLINK_UNSUPPORTED;
    }
    if (operation == XLINK_CANONICAL_STREAM_DATA) {
        return payload_size && !limit && payload_size <= UINT32_MAX - offset
                   ? XLINK_OK
                   : XLINK_CORRUPT;
    }
    if (payload_size) {
        return XLINK_CORRUPT;
    }
    switch (operation) {
        case XLINK_CANONICAL_STREAM_OPEN:
        case XLINK_CANONICAL_STREAM_ACK:
            return offset <= limit ? XLINK_OK : XLINK_CORRUPT;
        case XLINK_CANONICAL_STREAM_FIN:
        case XLINK_CANONICAL_STREAM_FIN_ACK:
            return !limit ? XLINK_OK : XLINK_CORRUPT;
        case XLINK_CANONICAL_STREAM_ABORT:
        case XLINK_CANONICAL_STREAM_PROBE:
            return !offset && !limit ? XLINK_OK : XLINK_CORRUPT;
        default:
            return XLINK_UNSUPPORTED;
    }
}

static void write_message(const xlink_canonical_record_t* r, uint8_t* e) {
    e[0] = MESSAGE;
    e[1] = MESSAGE_BYTES;
    put64(e + 2, r->source_generation);
    put64(e + 18, r->target_generation);
    uint8_t* value = e + 10;
    e += 2 + MESSAGE_BYTES;
    switch (r->kind) {
        case XLINK_CANONICAL_REQUEST:
        case XLINK_CANONICAL_RESPONSE:
            put64(value, r->identity.rpc.message_id);
            e[0] = TRANSACTION;
            e[1] = TRANSACTION_BYTES;
            put64(e + 2, r->identity.rpc.requester_generation);
            put64(e + 10, r->identity.rpc.transaction_id);
            if (r->kind == XLINK_CANONICAL_RESPONSE) {
                e += 2 + TRANSACTION_BYTES;
                e[0] = OUTCOME;
                e[1] = OUTCOME_BYTES;
                e[2] = r->code;
            }
            break;
        case XLINK_CANONICAL_EVENT:
        case XLINK_CANONICAL_GROUP_EVENT:
            put64(value, r->identity.event.message_id);
            break;
        case XLINK_CANONICAL_ACK:
            put64(value, r->identity.ack.message_id);
            e[0] = ACK;
            e[1] = ACK_BYTES;
            put64(e + 2, r->identity.ack.reference);
            e[10] = r->code;
            break;
        case XLINK_CANONICAL_STREAM:
            put64(value, r->identity.stream.message_id);
            e[0] = STREAM;
            e[1] = STREAM_BYTES;
            put64(e + 2, r->identity.stream.stream_id);
            xlink_put32(e + 10, r->identity.stream.offset);
            xlink_put32(e + 14, r->identity.stream.limit);
            e[18] = r->code;
            break;
    }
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
        (rpc_kind(r->kind) &&
         r->identity.rpc.requester_generation !=
             (r->kind == XLINK_CANONICAL_REQUEST ? r->source_generation
                                                 : r->target_generation))) {
        return XLINK_DENIED;
    }
    if (r->kind == XLINK_CANONICAL_STREAM) {
        status =
            check_stream(r->code, r->payload_size, r->identity.stream.offset,
                         r->identity.stream.limit);
    } else if (r->kind == XLINK_CANONICAL_ACK) {
        status = check_ack(r->code, r->payload_size);
    }
    if (status != XLINK_OK) {
        return status == XLINK_CORRUPT ? XLINK_INVALID : status;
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
    if (sample_kind(r->kind)) {
        e[0] = SAMPLE;
        e[1] = SAMPLE_BYTES;
        put64(e + 2, r->source_generation);
        put64(e + 10, r->target_generation);
        xlink_put32(e + 18, r->identity.sequence);
    } else {
        write_message(r, e);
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
    const uint8_t* detail;
    uint8_t outcome;
} entries_t;

static xlink_status_t read_entries(const uint8_t* p, size_t left,
                                   uint8_t required, bool transit,
                                   entries_t* entries) {
    static const uint8_t widths[] = {SAMPLE_BYTES,      MESSAGE_BYTES,
                                     TRANSACTION_BYTES, OUTCOME_BYTES,
                                     ACK_BYTES,         STREAM_BYTES};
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
        if (n <= sizeof(widths)) {
            uint8_t bit = (uint8_t)(1U << (n - 1U));
            if (!(p[0] & 0x80U) || w != widths[n - 1U] || !(required & bit)) {
                return XLINK_CORRUPT;
            }
            seen |= bit;
            switch (p[0]) {
                case SAMPLE:
                case MESSAGE:
                    entries->identity = p + 2;
                    break;
                case TRANSACTION:
                case ACK:
                case STREAM:
                    entries->detail = p + 2;
                    break;
                case OUTCOME:
                    entries->outcome = p[2];
                    break;
            }
        } else if (!transit && (p[0] & 0x80U)) {
            return XLINK_UNSUPPORTED;
        }
        p += 2U + w;
        left -= 2U + w;
    }
    return seen == required ? XLINK_OK : XLINK_CORRUPT;
}

static xlink_status_t check_pdu(const uint8_t* wire, size_t size) {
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
    if (p[1] || !address_valid(p[2], xlink_get16(p + 14), xlink_get16(p + 6),
                               xlink_get16(p + 8), xlink_get16(p + 10),
                               xlink_get16(p + 12))) {
        return XLINK_DENIED;
    }
    return XLINK_OK;
}

xlink_status_t xlink_canonical_decode(const uint8_t* wire, size_t size,
                                      xlink_canonical_record_t* out) {
    if (!wire || !out) {
        return XLINK_INVALID;
    }
    xlink_status_t status = check_pdu(wire, size);
    if (status != XLINK_OK) {
        return status;
    }
    const uint8_t* p = wire + 1;
    uint8_t kind = p[0], h = p[3];
    uint16_t length = xlink_get16(p + 4);
    geometry_t g = geometry(kind);
    if (!g.header_size) {
        return XLINK_DENIED;
    }
    entries_t e = {0};
    status = read_entries(p + BASE, (size_t)(h - BASE), g.required_entries,
                          false, &e);
    if (status != XLINK_OK) {
        return status;
    }
    bool sample = sample_kind(kind);
    uint64_t source = get64(e.identity);
    uint64_t target = get64(e.identity + (sample ? 8U : 16U));
    uint64_t requester = kind == XLINK_CANONICAL_REQUEST ? source : target;
    if (!source || !target ||
        (rpc_kind(kind) && get64(e.detail) != requester)) {
        return XLINK_DENIED;
    }
    uint8_t code = e.outcome;
    uint32_t offset = 0, limit = 0;
    if (kind == XLINK_CANONICAL_STREAM) {
        offset = xlink_get32(e.detail + 8);
        limit = xlink_get32(e.detail + 12);
        code = e.detail[16];
        status = check_stream(code, length, offset, limit);
    } else if (kind == XLINK_CANONICAL_ACK) {
        code = e.detail[8];
        status = check_ack(code, length);
    }
    if (status != XLINK_OK) {
        return status;
    }
    *out =
        (xlink_canonical_record_t){.source_generation = source,
                                   .target_generation = target,
                                   .payload = p + h,
                                   .payload_size = length,
                                   .domain = xlink_get16(p + 14),
                                   .source = xlink_get16(p + 6),
                                   .destination = xlink_get16(p + 8),
                                   .source_endpoint = xlink_get16(p + 10),
                                   .destination_endpoint = xlink_get16(p + 12),
                                   .kind = kind,
                                   .traffic_class = p[2],
                                   .remaining_hops = wire[0],
                                   .code = code};
    if (sample) {
        out->identity.sequence = xlink_get32(e.identity + 16);
    } else if (rpc_kind(kind)) {
        out->identity.rpc =
            (xlink_canonical_rpc_t){.message_id = get64(e.identity + 8),
                                    .requester_generation = requester,
                                    .transaction_id = get64(e.detail + 8)};
    } else if (kind == XLINK_CANONICAL_EVENT ||
               kind == XLINK_CANONICAL_GROUP_EVENT) {
        out->identity.event.message_id = get64(e.identity + 8);
    } else if (kind == XLINK_CANONICAL_ACK) {
        out->identity.ack.message_id = get64(e.identity + 8);
        out->identity.ack.reference = get64(e.detail);
    } else {
        out->identity.stream =
            (xlink_canonical_stream_t){.message_id = get64(e.identity + 8),
                                       .stream_id = get64(e.detail),
                                       .offset = offset,
                                       .limit = limit};
    }
    return XLINK_OK;
}

xlink_status_t xlink_canonical_inspect(const uint8_t* wire, size_t size,
                                       xlink_canonical_hop_t* out) {
    if (!wire || !out) {
        return XLINK_INVALID;
    }
    xlink_status_t status = check_pdu(wire, size);
    if (status != XLINK_OK) {
        return status;
    }
    const uint8_t* p = wire + 1;
    status = xlink_canonical_header_inspect(p, p[3], out);
    if (status == XLINK_OK) {
        out->size = size;
        out->remaining_hops = wire[0];
    }
    return status;
}

xlink_status_t xlink_canonical_header_inspect(const uint8_t* p,
                                              size_t header_size,
                                              xlink_canonical_hop_t* out) {
    if (header_size < BASE || header_size != p[3]) {
        return XLINK_CORRUPT;
    }
    if (p[1] || !address_valid(p[2], xlink_get16(p + 14), xlink_get16(p + 6),
                               xlink_get16(p + 8), xlink_get16(p + 10),
                               xlink_get16(p + 12))) {
        return XLINK_DENIED;
    }
    uint8_t kind = p[0];
    geometry_t g = geometry(kind);
    if (!g.header_size) {
        return XLINK_DENIED;
    }
    entries_t e = {0};
    xlink_status_t status = read_entries(p + BASE, header_size - BASE,
                                         g.required_entries, true, &e);
    if (status != XLINK_OK) {
        return status;
    }
    bool sample = sample_kind(kind);
    uint64_t source = get64(e.identity);
    uint64_t target = get64(e.identity + (sample ? 8U : 16U));
    if (!source || !target) {
        return XLINK_DENIED;
    }
    *out = (xlink_canonical_hop_t){
        .source_generation = source,
        .target_generation = target,
        .serial = sample ? xlink_get32(e.identity + 16) : get64(e.identity + 8),
        .domain = xlink_get16(p + 14),
        .source = xlink_get16(p + 6),
        .destination = xlink_get16(p + 8),
        .source_endpoint = xlink_get16(p + 10),
        .destination_endpoint = xlink_get16(p + 12),
        .kind = kind,
        .traffic_class = p[2],
    };
    return XLINK_OK;
}

xlink_status_t xlink_canonical_forward(uint8_t* owned, size_t size,
                                       const xlink_canonical_hop_t* validated) {
    if (!owned || !validated || size < HOP_BYTES + BASE + CRC_BYTES ||
        size != validated->size || owned[0] != validated->remaining_hops) {
        return XLINK_INVALID;
    }
    if (!owned[0]) {
        return XLINK_DENIED;
    }
    --owned[0];
    xlink_put32(owned + size - CRC_BYTES,
                xlink_crc32c_value(owned, size - CRC_BYTES));
    return XLINK_OK;
}
