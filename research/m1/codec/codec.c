/**
 * \file            codec.c
 * \brief           Independent bounded reader and writer for Canonical A
 * \author          X-Gen Lab
 * \version         1.0.0
 * \date            2026-12-03
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include "codec.h"

#include <string.h>

enum {
    BASE = 16,
    TRAILER = 4,
    HOP_OVERHEAD = 5,
    SAMPLE_TAG = 0x81,
    MESSAGE_TAG = 0x82,
    TRANSACTION_TAG = 0x83,
    OUTCOME_TAG = 0x84,
    SAMPLE_BYTES = 20,
    MESSAGE_BYTES = 24,
    TRANSACTION_BYTES = 16,
    OUTCOME_BYTES = 1
};

static uint16_t get16(const uint8_t* data) {
    return (uint16_t)((uint16_t)data[1] << 8 | data[0]);
}

static uint32_t get32(const uint8_t* data) {
    return (uint32_t)get16(data + 2) << 16 | get16(data);
}

static uint64_t get64(const uint8_t* data) {
    return (uint64_t)get32(data + 4) << 32 | get32(data);
}

static void put16(uint8_t* data, uint16_t value) {
    data[0] = (uint8_t)value;
    data[1] = (uint8_t)(value >> 8);
}

static void put32(uint8_t* data, uint32_t value) {
    put16(data, (uint16_t)value);
    put16(data + 2, (uint16_t)(value >> 16));
}

static void put64(uint8_t* data, uint64_t value) {
    put32(data, (uint32_t)value);
    put32(data + 4, (uint32_t)(value >> 32));
}

static uint32_t crc32c(const uint8_t* data, size_t size) {
    uint32_t crc = UINT32_MAX;
    for (size_t i = 0; i < size; ++i) {
        crc ^= data[i];
        for (unsigned bit = 0; bit < 8; ++bit) {
            uint32_t low = crc & 1U;
            crc >>= 1;
            if (low != 0) {
                crc ^= UINT32_C(0x82f63b78);
            }
        }
    }
    return ~crc;
}

static int supported(uint8_t kind) {
    return kind == M1_SAMPLE || kind == M1_REQUEST || kind == M1_RESPONSE;
}

static int addressed(const m1_identity* id) {
    return id->domain && id->source && id->destination && id->source_endpoint &&
           id->destination_endpoint;
}

static m1_result admit(const m1_binding* binding, const m1_message* message) {
    const m1_identity* id = &message->id;
    const m1_identity* expected = &binding->id;
    if (!supported(id->kind) || id->traffic_class > 3) {
        return M1_UNSUPPORTED;
    }
    if (!addressed(id) || id->source_generation == 0 ||
        id->target_generation == 0) {
        return M1_FIELDS;
    }
    if (id->kind != expected->kind || id->domain != expected->domain ||
        id->source != expected->source ||
        id->destination != expected->destination ||
        id->source_endpoint != expected->source_endpoint ||
        id->destination_endpoint != expected->destination_endpoint ||
        id->traffic_class != expected->traffic_class ||
        id->flow != expected->flow || id->schema != expected->schema) {
        return M1_MAPPING;
    }
    if (message->payload_size != binding->payload_size ||
        (message->payload_size && !message->payload)) {
        return M1_SCHEMA;
    }
    if (id->kind != M1_SAMPLE) {
        uint64_t generation = id->kind == M1_REQUEST ? id->source_generation
                                                     : id->target_generation;
        if (message->requester_generation != generation) {
            return M1_FIELDS;
        }
        if (id->kind == M1_RESPONSE && message->outcome != 0) {
            return M1_UNSUPPORTED;
        }
    }
    if (id->source_generation != expected->source_generation ||
        id->target_generation != expected->target_generation) {
        return M1_GENERATION;
    }
    return binding->required_capabilities == 0 ? M1_OK : M1_CAPABILITY;
}

static size_t header_size(uint8_t kind) {
    if (kind == M1_SAMPLE) {
        return BASE + 2 + SAMPLE_BYTES;
    }
    size_t header = BASE + 2 + MESSAGE_BYTES + 2 + TRANSACTION_BYTES;
    return kind == M1_RESPONSE ? header + 2 + OUTCOME_BYTES : header;
}

m1_result m1_encode(const m1_binding* binding, const m1_message* message,
                    size_t limit, uint8_t* out, size_t capacity,
                    size_t* written) {
    if (!binding || !message || !out || !written) {
        return M1_FIELDS;
    }
    m1_result result = admit(binding, message);
    if (result != M1_OK) {
        return result;
    }
    const m1_identity* id = &message->id;
    size_t header = header_size(id->kind);
    size_t overhead = header + TRAILER;
    size_t available = limit < capacity ? limit : capacity;
    if (available < overhead || message->payload_size > available - overhead) {
        return M1_CAPACITY;
    }
    out[0] = (uint8_t)(0xa0U | id->kind);
    out[1] = 0;
    out[2] = id->traffic_class;
    out[3] = (uint8_t)header;
    put16(out + 4, message->payload_size);
    put16(out + 6, id->source);
    put16(out + 8, id->destination);
    put16(out + 10, id->source_endpoint);
    put16(out + 12, id->destination_endpoint);
    put16(out + 14, id->domain);
    uint8_t* entry = out + BASE;
    if (id->kind == M1_SAMPLE) {
        entry[0] = SAMPLE_TAG;
        entry[1] = SAMPLE_BYTES;
        put64(entry + 2, id->source_generation);
        put64(entry + 10, id->target_generation);
        put32(entry + 18, message->sequence);
    } else {
        entry[0] = MESSAGE_TAG;
        entry[1] = MESSAGE_BYTES;
        put64(entry + 2, id->source_generation);
        put64(entry + 10, message->message_id);
        put64(entry + 18, id->target_generation);
        entry += 2 + MESSAGE_BYTES;
        entry[0] = TRANSACTION_TAG;
        entry[1] = TRANSACTION_BYTES;
        put64(entry + 2, message->requester_generation);
        put64(entry + 10, message->transaction_id);
        if (id->kind == M1_RESPONSE) {
            entry += 2 + TRANSACTION_BYTES;
            entry[0] = OUTCOME_TAG;
            entry[1] = OUTCOME_BYTES;
            entry[2] = message->outcome;
        }
    }
    size_t body = header + message->payload_size;
    if (message->payload_size) {
        memcpy(out + header, message->payload, message->payload_size);
    }
    put32(out + body, crc32c(out, body));
    *written = body + TRAILER;
    return M1_OK;
}

/* The transit reader checks entry boundaries and preserves unknown critical
 * values. Only the destination interprets operations and checks its binding. */
static m1_result entries(const uint8_t* data, size_t left, m1_message* message,
                         uint8_t kind) {
    static const uint8_t widths[] = {0, SAMPLE_BYTES, MESSAGE_BYTES,
                                     TRANSACTION_BYTES, OUTCOME_BYTES};
    unsigned seen = 0;
    uint8_t previous = 0;
    while (left) {
        if (left < 2) {
            return M1_TLV;
        }
        uint8_t tag = data[0];
        uint8_t number = tag & 0x7fU;
        uint8_t width = data[1];
        if (number <= previous || width > left - 2) {
            return M1_TLV;
        }
        previous = number;
        if (number < sizeof(widths)) {
            if (!(tag & 0x80U) || width != widths[number]) {
                return M1_TLV;
            }
            seen |= 1U << (number - 1);
            if (message) {
                const uint8_t* value = data + 2;
                switch (tag) {
                    case SAMPLE_TAG:
                        message->id.source_generation = get64(value);
                        message->id.target_generation = get64(value + 8);
                        message->sequence = get32(value + 16);
                        break;
                    case MESSAGE_TAG:
                        message->id.source_generation = get64(value);
                        message->message_id = get64(value + 8);
                        message->id.target_generation = get64(value + 16);
                        break;
                    case TRANSACTION_TAG:
                        message->requester_generation = get64(value);
                        message->transaction_id = get64(value + 8);
                        break;
                    case OUTCOME_TAG:
                        message->outcome = value[0];
                        break;
                }
            }
        } else if (message && (tag & 0x80U)) {
            return M1_UNSUPPORTED;
        }
        data += 2U + width;
        left -= 2U + width;
    }
    if (message) {
        unsigned required = kind == M1_SAMPLE ? 1U : 6U;
        if (kind == M1_RESPONSE) {
            required |= 8U;
        }
        if (seen != required) {
            return M1_FIELDS;
        }
    }
    return M1_OK;
}

static m1_result parse(const uint8_t* pdu, size_t size, size_t limit,
                       m1_message* message) {
    if (size > limit) {
        return M1_CAPACITY;
    }
    if (size < BASE + TRAILER) {
        return M1_LENGTH;
    }
    size_t head = pdu[3];
    size_t body = size - TRAILER;
    if (head < BASE || head > body || get16(pdu + 4) != body - head) {
        return M1_LENGTH;
    }
    if (get32(pdu + body) != crc32c(pdu, body)) {
        return M1_CRC;
    }
    uint8_t kind = pdu[0] & 0x0fU;
    if ((pdu[0] >> 4) != 0xaU || !supported(kind) || pdu[1] || pdu[2] > 3) {
        return M1_UNSUPPORTED;
    }
    m1_identity id = {.domain = get16(pdu + 14),
                      .source = get16(pdu + 6),
                      .destination = get16(pdu + 8),
                      .source_endpoint = get16(pdu + 10),
                      .destination_endpoint = get16(pdu + 12),
                      .kind = kind,
                      .traffic_class = pdu[2]};
    if (!addressed(&id)) {
        return M1_FIELDS;
    }
    if (message) {
        message->id = id;
        message->payload_size = get16(pdu + 4);
        message->payload = pdu + head;
    }
    return entries(pdu + BASE, head - BASE, message, kind);
}

m1_result m1_decode(const m1_binding* binding, const uint8_t* pdu, size_t size,
                    size_t limit, m1_message* message) {
    if (!binding || !pdu || !message) {
        return M1_FIELDS;
    }
    m1_message next = {0};
    m1_result result = parse(pdu, size, limit, &next);
    if (result == M1_OK) {
        next.id.flow = binding->id.flow;
        next.id.schema = binding->id.schema;
        result = admit(binding, &next);
    }
    if (result == M1_OK) {
        *message = next;
    }
    return result;
}

static m1_result envelope_body(const uint8_t* envelope, size_t size,
                               size_t limit) {
    if (!envelope) {
        return M1_FIELDS;
    }
    if (size < BASE + TRAILER + HOP_OVERHEAD) {
        return M1_LENGTH;
    }
    if (size - HOP_OVERHEAD > limit) {
        return M1_CAPACITY;
    }
    size_t body = size - TRAILER;
    return crc32c(envelope, body) == get32(envelope + body) ? M1_OK : M1_CRC;
}

static void seal(const uint8_t* pdu, size_t size, uint8_t remaining,
                 uint8_t* out) {
    out[0] = remaining;
    memcpy(out + 1, pdu, size);
    put32(out + 1 + size, crc32c(out, 1 + size));
}

m1_result m1_wrap(const uint8_t* pdu, size_t size, size_t limit,
                  uint8_t remaining, uint8_t* out, size_t capacity) {
    if (!pdu || !out) {
        return M1_FIELDS;
    }
    if (capacity < HOP_OVERHEAD || size > capacity - HOP_OVERHEAD) {
        return M1_CAPACITY;
    }
    m1_result result = parse(pdu, size, limit, NULL);
    if (result == M1_OK) {
        seal(pdu, size, remaining, out);
    }
    return result;
}

m1_result m1_forward(const uint8_t* envelope, size_t size, size_t limit,
                     uint8_t* out, size_t capacity) {
    if (!out) {
        return M1_FIELDS;
    }
    m1_result result = envelope_body(envelope, size, limit);
    if (result != M1_OK) {
        return result;
    }
    if (size > capacity) {
        return M1_CAPACITY;
    }
    result = parse(envelope + 1, size - HOP_OVERHEAD, limit, NULL);
    if (result != M1_OK) {
        return result;
    }
    if (!envelope[0]) {
        return M1_HOPS;
    }
    seal(envelope + 1, size - HOP_OVERHEAD, (uint8_t)(envelope[0] - 1), out);
    return M1_OK;
}

m1_result m1_local_hop(const m1_binding* binding, const uint8_t* envelope,
                       size_t size, size_t limit, m1_message* message) {
    m1_result result = envelope_body(envelope, size, limit);
    if (result != M1_OK) {
        return result;
    }
    return m1_decode(binding, envelope + 1, size - HOP_OVERHEAD, limit,
                     message);
}

static m1_result compact_binding(const m1_binding* binding,
                                 const m1_channel* channel) {
    /* The manifest installer owns key uniqueness across the arbitration bus. */
    if (!channel->active) {
        return M1_UNBOUND;
    }
    if (channel->key >= (UINT32_C(1) << 26) || channel->priority > 7 ||
        !channel->max_advance || channel->max_advance >= UINT32_C(0x80000000)) {
        return M1_MAPPING;
    }
    if (binding->id.kind != M1_SAMPLE ||
        binding->id.schema != M1_SCHEMA_VELOCITY_I16 ||
        binding->payload_size != 4) {
        return M1_SCHEMA;
    }
    return M1_OK;
}

static uint32_t can_id(const m1_channel* channel) {
    return ((uint32_t)channel->priority << 26) | channel->key;
}

m1_result m1_compact_encode(const m1_binding* binding,
                            const m1_channel* channel,
                            const m1_message* message, m1_frame* frame) {
    if (!binding || !channel || !message || !frame) {
        return M1_FIELDS;
    }
    m1_result result = compact_binding(binding, channel);
    if (result != M1_OK) {
        return result;
    }
    result = admit(binding, message);
    if (result == M1_OK) {
        frame->identifier = can_id(channel);
        put32(frame->data, message->sequence);
        memcpy(frame->data + 4, message->payload, 4);
    }
    return result;
}

static m1_result advance(uint32_t sequence, uint32_t previous,
                         uint32_t window) {
    uint32_t distance = sequence - previous;
    if (!distance) {
        return M1_DUPLICATE;
    }
    if (distance == UINT32_C(0x80000000)) {
        return M1_AMBIGUOUS;
    }
    if (distance > UINT32_C(0x80000000)) {
        return M1_STALE;
    }
    return distance <= window ? M1_OK : M1_GAP;
}

m1_result m1_compact_decode(const m1_binding* binding,
                            const m1_channel* channel, uint32_t identifier,
                            uint8_t extended_data, const uint8_t* data,
                            size_t size, const uint32_t* previous,
                            m1_message* message) {
    if (!binding || !channel || !data || !message) {
        return M1_FIELDS;
    }
    if (extended_data != 1 || (identifier >> 29) || size != 8) {
        return M1_FORMAT;
    }
    m1_result result = compact_binding(binding, channel);
    if (result != M1_OK) {
        return result;
    }
    if (identifier != can_id(channel)) {
        return M1_MAPPING;
    }
    m1_message next = {.id = binding->id,
                       .sequence = get32(data),
                       .payload_size = 4,
                       .payload = data + 4};
    result = admit(binding, &next);
    if (result == M1_OK && previous) {
        result = advance(next.sequence, *previous, channel->max_advance);
    }
    if (result == M1_OK) {
        *message = next;
    }
    return result;
}

int m1_matches(const m1_message* request, const m1_message* response) {
    if (!request || !response) {
        return 0;
    }
    const m1_identity* client = &request->id;
    const m1_identity* server = &response->id;
    return client->kind == M1_REQUEST && server->kind == M1_RESPONSE &&
           client->domain == server->domain &&
           client->source == server->destination &&
           client->destination == server->source &&
           client->source_endpoint == server->destination_endpoint &&
           client->destination_endpoint == server->source_endpoint &&
           client->source_generation == server->target_generation &&
           client->target_generation == server->source_generation &&
           request->requester_generation == response->requester_generation &&
           request->transaction_id == response->transaction_id;
}
