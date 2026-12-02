/**
 * \file            wire.c
 * \brief           Length-delimited packets with hop-invariant CRC32C
 * \author          X-Gen Lab
 * \version         1.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include "wire_internal.h"

#include <stdbool.h>
#include <string.h>

/** \brief           Advance the reflected Castagnoli accumulator without a
 * lookup table. */
static uint32_t crc_update(uint32_t crc, const uint8_t* bytes, size_t count) {
    while (count != 0U) {
        crc ^= *bytes++;
        for (uint8_t bit = 0; bit < 8U; ++bit) {
            uint32_t mask = (uint32_t)0U - (crc & 1U);
            crc = (crc >> 1U) ^ (UINT32_C(0x82f63b78) & mask);
        }
        --count;
    }
    return crc;
}

uint32_t xlink_crc32c(const uint8_t* bytes, size_t count) {
    return ~crc_update(UINT32_MAX, bytes, count);
}

/* Routing is permitted to modify only hop limit. Bindings protect this byte. */
static uint32_t packet_crc(const uint8_t* bytes, size_t count) {
    const uint8_t zero = 0;
    uint32_t crc = crc_update(UINT32_MAX, bytes, XLINK_WIRE_HOPS_OFFSET);
    crc = crc_update(crc, &zero, 1U);
    return ~crc_update(crc, bytes + XLINK_WIRE_HOPS_OFFSET + 1U,
                       count - XLINK_WIRE_HOPS_OFFSET - 1U);
}

/** \brief           Validate TLV boundaries before examining their typed
 * contents. */
static xlink_status_t validate_extensions(const xlink_msg_t* m,
                                          const uint8_t** reference,
                                          bool wire_flags) {
    const uint8_t* ref = NULL;
    bool security = false;
    size_t pos = 0U;
    size_t length = m->extensions_len;
    if ((length != 0U && m->extensions == NULL) ||
        length > UINT8_MAX - XLINK_WIRE_HEADER_SIZE) {
        return XLINK_INVALID;
    }
    while (pos < length) {
        if (length - pos < 2U) {
            return XLINK_INVALID;
        }
        const uint8_t* tlv = m->extensions + pos;
        size_t total = 2U + tlv[1];
        if (total > length - pos || tlv[0] == 0U) {
            return XLINK_INVALID;
        }
        pos += total;
        switch (tlv[0]) {
            case XLINK_EXT_REFERENCE:
                if (ref != NULL || total != XLINK_REFERENCE_SIZE) {
                    return XLINK_INVALID;
                }
                ref = tlv + 2U;
                break;
            case XLINK_EXT_SECURITY:
                if (total != XLINK_SECURITY_TLV_SIZE || pos != length) {
                    return XLINK_INVALID;
                }
                security = true;
                break;
            default:
                if ((tlv[0] & 0x80U) != 0U) {
                    return XLINK_UNSUPPORTED;
                }
                break;
        }
    }
    const bool needs_ref = m->type == XLINK_ACK || m->type == XLINK_RESPONSE;
    if ((ref != NULL) != needs_ref ||
        (wire_flags && security != ((m->flags & XLINK_F_SECURE) != 0U))) {
        return XLINK_INVALID;
    }
    if (reference != NULL) {
        *reference = ref;
    }
    return XLINK_OK;
}

/** \brief           Enforce type, address and protection contracts before
 * publication. */
static xlink_status_t validate(const xlink_msg_t* m) {
    if (m->type < XLINK_DATA || m->type > XLINK_ACK || m->priority > 7U ||
        (m->flags & ~(XLINK_F_RELIABLE | XLINK_F_SECURE)) != 0U ||
        m->source == 0U || m->source > XLINK_UNICAST_MAX ||
        m->destination == 0U || (m->payload_len != 0U && m->payload == NULL)) {
        return XLINK_INVALID;
    }
    if (m->destination >= XLINK_GROUP_MIN &&
        (m->flags != 0U || (m->type != XLINK_DATA && m->type != XLINK_EVENT))) {
        return XLINK_INVALID;
    }
    const size_t tag = (m->flags & XLINK_F_SECURE) ? XLINK_AEAD_TAG_SIZE : 0U;
    if (m->payload_len < tag ||
        (m->type == XLINK_ACK &&
         ((m->flags & XLINK_F_RELIABLE) != 0U || m->payload_len != tag))) {
        return XLINK_INVALID;
    }
    return validate_extensions(m, NULL, true);
}

xlink_status_t xlink_wire_measure(const xlink_msg_t* message, size_t* size) {
    if (message == NULL || size == NULL) {
        return XLINK_INVALID;
    }
    xlink_status_t status = validate(message);
    if (status != XLINK_OK) {
        return status;
    }
    size_t overhead =
        XLINK_WIRE_HEADER_SIZE + message->extensions_len + XLINK_WIRE_CRC_SIZE;
    if (message->payload_len > SIZE_MAX - overhead) {
        return XLINK_NO_SPACE;
    }
    *size = overhead + message->payload_len;
    return XLINK_OK;
}

void xlink_wire_header(const xlink_msg_t* m, uint8_t hops, uint8_t* output) {
    output[0] = (uint8_t)((XLINK_WIRE_VERSION << 4U) | m->type);
    output[1] = (uint8_t)(m->flags | m->priority);
    output[XLINK_WIRE_HOPS_OFFSET] = hops;
    output[3] = (uint8_t)(XLINK_WIRE_HEADER_SIZE + m->extensions_len);
    xlink_put16(output + 4U, m->source);
    xlink_put16(output + 6U, m->destination);
    xlink_put16(output + 8U, m->port);
    xlink_put16(output + 10U, m->sequence);
    xlink_put32(output + 12U, m->session);
    xlink_put16(output + 16U, m->payload_len);
    if (m->extensions_len != 0U) {
        memmove(output + XLINK_WIRE_HEADER_SIZE, m->extensions,
                m->extensions_len);
    }
}

xlink_status_t xlink_wire_encode(const xlink_msg_t* m, uint8_t* output,
                                 size_t capacity, size_t* written) {
    size_t size;
    if (output == NULL || written == NULL) {
        return XLINK_INVALID;
    }
    xlink_status_t status = xlink_wire_measure(m, &size);
    if (status != XLINK_OK) {
        return status;
    }
    if (size > capacity) {
        return XLINK_NO_SPACE;
    }
    xlink_wire_header(m, m->hops, output);
    if (m->payload_len != 0U) {
        memmove(output + output[3], m->payload, m->payload_len);
    }
    const size_t body_end = size - XLINK_WIRE_CRC_SIZE;
    xlink_put32(output + body_end, packet_crc(output, body_end));
    *written = size;
    return XLINK_OK;
}

xlink_status_t xlink_wire_decode(const uint8_t* input, size_t length,
                                 xlink_msg_t* message) {
    if (input == NULL || message == NULL) {
        return XLINK_INVALID;
    }
    if (length < XLINK_WIRE_HEADER_SIZE + XLINK_WIRE_CRC_SIZE) {
        return XLINK_CORRUPT;
    }
    size_t body_end = length - XLINK_WIRE_CRC_SIZE;
    uint8_t header = input[3];
    if (header < XLINK_WIRE_HEADER_SIZE || header > body_end ||
        body_end - header != xlink_get16(input + 16U)) {
        return XLINK_CORRUPT;
    }
    if (input[0] >> 4U != XLINK_WIRE_VERSION) {
        return XLINK_UNSUPPORTED;
    }
    xlink_msg_t m = {
        .type = input[0] & 0x0fU,
        .flags = input[1] & 0xf8U,
        .priority = input[1] & 7U,
        .hops = input[XLINK_WIRE_HOPS_OFFSET],
        .source = xlink_get16(input + 4U),
        .destination = xlink_get16(input + 6U),
        .port = xlink_get16(input + 8U),
        .sequence = xlink_get16(input + 10U),
        .session = xlink_get32(input + 12U),
        .extensions = input + XLINK_WIRE_HEADER_SIZE,
        .extensions_len = (uint8_t)(header - XLINK_WIRE_HEADER_SIZE),
        .payload = input + header,
        .payload_len = xlink_get16(input + 16U),
    };
    xlink_status_t status = validate(&m);
    if (status != XLINK_OK) {
        return status == XLINK_INVALID ? XLINK_CORRUPT : status;
    }
    if (packet_crc(input, body_end) != xlink_get32(input + body_end)) {
        return XLINK_CORRUPT;
    }
    *message = m;
    return XLINK_OK;
}

void xlink_wire_reference(uint8_t output[XLINK_REFERENCE_SIZE],
                          uint32_t session, uint16_t sequence) {
    xlink_put32(output + 2U, session);
    xlink_put16(output + 6U, sequence);
    output[0] = XLINK_EXT_REFERENCE;
    output[1] = XLINK_REFERENCE_SIZE - 2U;
}

xlink_status_t xlink_wire_get_reference(const xlink_msg_t* message,
                                        uint32_t* session, uint16_t* sequence) {
    if (message == NULL || session == NULL || sequence == NULL) {
        return XLINK_INVALID;
    }
    const uint8_t* ref = NULL;
    xlink_status_t status = validate_extensions(message, &ref, false);
    if (status != XLINK_OK) {
        return status;
    }
    if (ref == NULL) {
        return XLINK_NOT_FOUND;
    }
    *session = xlink_get32(ref);
    *sequence = xlink_get16(ref + 4U);
    return XLINK_OK;
}
